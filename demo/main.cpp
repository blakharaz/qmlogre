#include <QCommandLineParser>
#include <QEvent>
#include <QGuiApplication>
#include <QString>
#include <QWindow>

#include <array>
#include <functional>
#include <memory>

#include "CameraMoveInput.h"
#include "FpsCounters.h"
#include "HeavyScene.h"
#include "HostPointer.h"
#include "InputModeControls.h"
#include "LoopControls.h"
#include "OgreApp.h"
#include "QmlOverlayApplication.h"
#include "SceneClickInput.h"
#include "SceneControls.h"
#include "SceneFireInput.h"
#include "SceneInputRules.h"
#include "SceneLookInput.h"
#include "SmokeRules.h"

/// Demo toggle for the split frame loop (issue #20): 'u' cycles the overlay pump
/// between the shared loop and its own timer, so the QML UI renders at its own
/// rate while the scene keeps the frame-loop rate.
class PumpToggleInput : public OgreBites::InputListener
{
public:
    explicit PumpToggleInput(LoopControls* controls) : mControls(controls)
    {
    }

    bool keyPressed(const OgreBites::KeyboardEvent& evt) override
    {
        // SDL-style keycode: printable keys carry their ASCII value (the same
        // convention OgreInput.h's SDLK_SPACE uses).
        if (evt.keysym.sym != int('u'))
            return false;
        // Share one state with the UI 30 button: both go through LoopControls,
        // so the HUD always reflects the interval the host was actually given.
        mControls->cyclePumpInterval();
        const int ms = mControls->pumpIntervalMs();
        qInfo() << "Overlay pump:"
                << (ms == 0 ? QStringLiteral("shared frame loop") : QStringLiteral("%1 ms own timer").arg(ms));
        return true;
    }

private:
    /// The shared loop-rate bridge; the app owns it for the whole run.
    LoopControls* mControls;
};

/// Scene-side shortcuts for input ownership (issues #62, #63): F2 hands the mouse
/// to the scene, F3 the keyboard. They live in a *scene* listener on purpose -
/// scene listeners always receive keys whatever the mode switches say, so no mode
/// combination can lock the user out of toggling back.
class InputModeToggleInput : public OgreBites::InputListener
{
public:
    explicit InputModeToggleInput(InputModeControls* modes) : mModes(modes)
    {
    }

    bool keyPressed(const OgreBites::KeyboardEvent& evt) override
    {
        // Holding a shortcut makes Bites repeat the press (it forwards every
        // repeat with `repeat` set); answering them all would leave the device
        // with whoever the key was held longest, not with the user's intent.
        if (isShortcutPress(evt.keysym.sym, Qt::Key_F2, kSdlF2, evt.repeat))
        {
            mModes->toggleSceneMouse();
            qInfo() << "Mouse belongs to" << (mModes->sceneMouse() ? "the scene" : "the QML overlay");
            return true;
        }
        if (isShortcutPress(evt.keysym.sym, Qt::Key_F3, kSdlF3, evt.repeat))
        {
            mModes->toggleSceneKeys();
            qInfo() << "Keyboard belongs to" << (mModes->sceneKeys() ? "the scene" : "the QML overlay");
            return true;
        }
        return false;
    }

private:
    InputModeControls* mModes;
};

/// Watches the native window for "the user went to another application" (issue
/// #63, review on PR #82). A deactivated window never delivers the key release of
/// a key the user is still holding, and neither host tells its input listeners
/// about the focus change: the Qt bridge's filter only forwards input and resize
/// events, and Bites' SDL loop drops every window event that is not a resize
/// (measured: `OgreApplicationContextSDL.cpp:159-160`). So the window itself is
/// watched here, on the Qt host, and the listener is told to forget what it holds.
class WindowFocusInput : public QObject
{
public:
    WindowFocusInput(QWindow* window, std::function<void()> onFocusLost) : mOnFocusLost(std::move(onFocusLost))
    {
        if (!window)
            return;
        mWindow = window;
        // Bites' own filter stays in front: this one never eats an event, it only
        // reads the activation change off the top of the queue.
        mWindow->installEventFilter(this);
    }

    ~WindowFocusInput() override
    {
        if (mWindow)
            mWindow->removeEventFilter(this);
    }

    bool eventFilter(QObject* watched, QEvent* event) override
    {
        // A top-level QWindow gets FocusOut when keyboard focus leaves it;
        // ActivationChange is what Qt posts when the window's active state
        // changes (QWindow docs: focusOutEvent, active/isActive). Take either
        // one, and let isActive() decide: a FocusOut while focus merely moves
        // inside the window keeps the camera moving. No Bites listener sees
        // either event, which is why this filter exists at all.
        if (watched == mWindow && (event->type() == QEvent::FocusOut || event->type() == QEvent::ActivationChange) &&
            !mWindow->isActive())
            mOnFocusLost();
        return false;
    }

private:
    QWindow* mWindow = nullptr;
    std::function<void()> mOnFocusLost;
};

/// Ends a headless smoke run after a render-loop frame budget (issue #4). Counts
/// composited frames, and once the budget is reached applies the SmokeRules decision
/// (pass iff the overlay pump produced a frame; the threaded path may wait out its
/// bounded first-upload grace past the budget) and asks Ogre to end the loop. The
/// decision logic itself is `SmokeRules::evaluate` (headless-tested); this class is
/// the Ogre/display half that reads the two real counters: the render-loop frame
/// count here, and `QmlRenderTarget::overlayFrames()` (§7c's pump counter).
class SmokeWatch : public Ogre::FrameListener
{
public:
    /// Self-registers as a frame listener (like FpsCounters): it lives between
    /// `initApp()` and the end of the run in main.cpp.
    SmokeWatch(int frameBudget, int startupGraceFrames, Ogre::Root* root, QmlRenderTarget* overlay, bool quitAtBudget)
        : mBudget(frameBudget), mStartupGraceFrames(startupGraceFrames), mRoot(root), mOverlay(overlay),
          mQuitAtBudget(quitAtBudget)
    {
        mRoot->addFrameListener(this);
    }

    ~SmokeWatch() override
    {
        // Skipped when Root is already gone (the QObject tree can go last).
        if (Ogre::Root* root = Ogre::Root::getSingletonPtr())
            root->removeFrameListener(this);
    }

    SmokeWatch(const SmokeWatch&) = delete;
    SmokeWatch& operator=(const SmokeWatch&) = delete;

    /// frameEnded (not frameStarted) so a vetoed or half frame never counts toward
    /// the budget.
    bool frameEnded(const Ogre::FrameEvent&) override
    {
        if (mDecided)
            return true; // already ended; let the queueEndRendering teardown unwind

        using enum SmokeRules::Decision; // the four decision names appear below
        ++mComposited;
        const SmokeRules::Decision decision =
            SmokeRules::evaluate(mBudget, mComposited, mOverlay ? mOverlay->overlayFrames() : 0, mStartupGraceFrames);
        if (decision == Continue || decision == NotRequested)
            return true;

        mDecided = true;
        mExitCode = SmokeRules::exitCode(decision);
        qInfo().noquote() << (decision == Pass ? QStringLiteral("Smoke run PASSED")
                                               : QStringLiteral("Smoke run FAILED"))
                          << QStringLiteral(": %1 composited frames, %2 overlay frames (budget %3)")
                                 .arg(mComposited)
                                 .arg(mOverlay ? mOverlay->overlayFrames() : 0)
                                 .arg(mBudget);
        // `--exit` ends the process when the verdict is reached (at the budget, or
        // at the end of the threaded startup grace); without it the verdict is logged
        // and the window stays open for a human to look at (the decision is read off
        // exitCode() when the run finally ends).
        if (mQuitAtBudget)
            mRoot->queueEndRendering(); // the host's renderFrame() stops the loop on this
        return true;
    }

    /// True once the run decided (budget reached); `exitCode` is then meaningful.
    bool decided() const
    {
        return mDecided;
    }
    int exitCode() const
    {
        return mExitCode;
    }

private:
    int mBudget;
    int mStartupGraceFrames;
    Ogre::Root* mRoot;
    QmlRenderTarget* mOverlay;
    bool mQuitAtBudget;
    unsigned long long mComposited = 0;
    bool mDecided = false;
    int mExitCode = 0;
};

/// The prototype's application: the ogreqml component plus a demo scene. What is
/// left here is exactly what the component cannot know: the scene itself, the media
/// it uses, and who the pointer and the keys belong to.
template <typename Base> class QmlProtoAppT : public Base
{
public:
    using Base::Base;

    /// QML reads the pose through this; it exists from createScene() on.
    SceneControls* controls()
    {
        return mControls.get();
    }

    /// The hud's counters, also a QML context property ("fpsControls").
    FpsCounters* fpsCounters()
    {
        return mFps.get();
    }

    /// The loop-rate toggles, also a QML context property ("loopControls").
    LoopControls* loopControls()
    {
        return mLoop.get();
    }

    /// The stress-scene toggle, also a QML context property ("heavyScene").
    HeavyScene* heavyScene()
    {
        return mHeavy.get();
    }

    /// The pointer glue, so main can hand it the window and the mode change.
    HostPointer* pointer()
    {
        return mPointer.get();
    }

    /// The mouse-look listener, so "Reset view" can put the view back too.
    SceneLookInput* look()
    {
        return mLook.get();
    }

    /// The input-ownership bridge, also a QML context property ("inputModes").
    InputModeControls* inputModes()
    {
        return mModes.get();
    }

    /// Build the scene without `ogrehead.mesh` (--no-media, issue #4): the QML
    /// overlay needs no Ogre media, so a headless smoke run works on a toolchain
    /// with no sample media. Set before initApp(); it only drives createScene().
    void setMediaFree(bool on)
    {
        mMediaFree = on;
    }

    /// Destroys the objects the app registered - after they were unhooked from
    /// Bites and the QML engine went down, before the context itself unwinds.
    void dropSceneObjects()
    {
        // Every listener this object owns has to be unhooked before it goes away.
        // The order is not arbitrary: the shot markers destroy their billboard set
        // and material through the scene manager, so they go first, while it and
        // the QML engine are still up.
        if (mLook)
        {
            this->removeWindowInputListener(mLook.get());
            mLook.reset();
        }
        if (mFire)
        {
            this->removeWindowInputListener(mFire.get());
            mFire.reset();
        }
        if (mSceneClick)
        {
            this->removeWindowInputListener(mSceneClick.get());
            mSceneClick.reset();
        }
        if (mCameraMove)
        {
            this->removeWindowInputListener(mCameraMove.get());
            mCameraMove.reset();
        }
        if (mModeToggle)
        {
            this->removeWindowInputListener(mModeToggle.get());
            mModeToggle.reset();
        }
        if (mPumpToggle)
        {
            this->removeWindowInputListener(mPumpToggle.get());
            mPumpToggle.reset();
        }
        mPointer.reset();
        mModes.reset();
        mFps.reset();
        mHeavy.reset();
        mControls.reset();
    }

protected:
    /// Component hook: the window, the render system and the resource groups all
    /// exist here, and it runs before the QML overlay is created, so the bridge
    /// exposed to QML can be built from the scene.
    void createScene() override
    {
        mScene = setupScene(this->getRoot(), this->getRenderWindow(), /*withHeadEntity=*/!mMediaFree);

        // Bites registers its OverlaySystem on its internal dummy scene only, so
        // every scene manager that should draw the overlay has to be attached.
        this->attachSceneManager(mScene.smgr);

        mControls = std::make_unique<SceneControls>();
        mControls->setTarget(mScene.headNode, mScene.headEntity);
        this->addContextObject(QStringLiteral("sceneControls"), mControls.get());

        // The counters are a separate bridge from the pose one: they only read,
        // and the hud is their only consumer (see FpsCounters).
        mFps = std::make_unique<FpsCounters>();
        this->addContextObject(QStringLiteral("fpsControls"), mFps.get());

        // Loop rates are the third measurement bridge: the component owns both
        // timers, this only forwards the two user-facing rates.
        mLoop = std::make_unique<LoopControls>();
        this->addContextObject(QStringLiteral("loopControls"), mLoop.get());
        // The stress scene is measurement infrastructure too: its own bridge and
        // FrameListener, so SceneControls stays pose-only and the counters read-only.
        mHeavy = std::make_unique<HeavyScene>(mScene.smgr);
        // Where a retry of a missing sphere.mesh re-indexes media files: the
        // same models location locateResources() scoped for the scene.
        mHeavy->setModelsLocation(Base::getDefaultMediaDir() + "/models");
        this->addContextObject(QStringLiteral("heavyScene"), mHeavy.get());

        // Pointer ownership (issue #62) starts with the window: while the scene
        // owns the pointer the host hides it and drives the view from motion, and
        // the way it does that is host-specific (HostPointer.h).
        mPointer = std::make_unique<HostPointer>();
        if constexpr (Base::kQtWindow)
            mPointer->setQtWindow(this->nativeWindow());
        else
            mPointer->setSdlWindow(this->mWindows.empty() ? nullptr
                                                          : static_cast<SDL_Window*>(this->mWindows[0].native));

        // Input ownership. The bridge is the single source of truth: the hud
        // button, --scene-mouse and F2 all end up here, and its changer (installed
        // in main) is the component's switch.
        mModes = std::make_unique<InputModeControls>();
        this->addContextObject(QStringLiteral("inputModes"), mModes.get());

        // Mouse-look while the scene owns the pointer: the pointer turns the
        // camera, and its pitch goes to the hud because a turned camera cannot be
        // checked from a log any other way.
        mLook = std::make_unique<SceneLookInput>(mScene, *mPointer);
        mLook->setQtHost(Base::kQtWindow);
        // At DPR > 1 Bites' deltas are logical pixels of a physically larger
        // sweep (issue #64); the look calibration is per on-screen pixel. The
        // ratio is read per event so a screen change needs no rewiring.
        mLook->setDevicePixelRatio([this] { return this->devicePixelRatio(); });
        mLook->setEnabled([this] { return mModes->sceneMouse(); });
        mLook->setPitchHandler([this](double degrees) { mModes->setCameraPitch(degrees); });
        // "Reset View" is one reset for both halves of the scene: the head pose
        // (SceneControls) and the camera orientation mouse-look changed. The QML
        // button and the middle mouse button (while the scene owns the pointer)
        // both go through it, so neither can reset only half the view.
        mControls->setResetHandler([this] { mLook->resetLook(); });
        mLook->setResetHandler([this] { mControls->resetView(); });
        this->addInputListener(mLook.get());

        // A click in that same mode fires a particle burst out of the camera -
        // visual proof that the pointer is the scene's. Shots and the live marker
        // count go to the hud for the same reason.
        mFire = std::make_unique<SceneFireInput>(mScene);
        mFire->setEnabled([this] { return mModes->sceneMouse(); });
        mFire->setFireHandler([this] { mModes->registerShot(); });
        mFire->setAliveHandler([this](int live) { mModes->setLiveParticles(live); });
        this->addInputListener(mFire.get());

        // While the overlay owns the pointer, a click into the viewport picks:
        // a head hit toggles wireframe through the pose bridge, so the QML
        // checkbox follows, and a click into empty scene space does nothing. A
        // press over a QML control is the control's - the veto is the component's
        // own wantsMouse, so no panel geometry is duplicated here. Only a hit
        // counts in the hud, so missing the head is visibly a no-op.
        mSceneClick = std::make_unique<SceneClickInput>(mScene, this->getRenderWindow());
        mSceneClick->setMode([this] { return mModes->sceneMouse(); });
        // The render window speaks physical pixels at DPR > 1 (the component
        // re-describes it at the framebuffer size); the pick point from Bites
        // is logical and has to be converted before the ray query (issue #64).
        // Read the ratio per click so a screen change takes effect immediately.
        mSceneClick->setDevicePixelRatio([this] { return this->devicePixelRatio(); });
        if constexpr (Base::kQtWindow)
            mSceneClick->setPointerPosition([this] { return this->pointerPosition(); });
        mSceneClick->setControlAtPoint([this](float x, float y) { return this->wantsMouse(x, y); });
        mSceneClick->setClickHandler(
            [this](bool hitHead)
            {
                if (!hitHead)
                    return;
                mModes->registerScenePick();
                mControls->setWireframe(!mControls->wireframe());
            });
        this->addInputListener(mSceneClick.get());

        // WASD drives the camera once the scene owns the keyboard (issue #63).
        // The listener is registered either way and gates on the mode, because
        // Bites delivers keys to every listener regardless of what the component
        // forwards to QML.
        mCameraMove = std::make_unique<CameraMoveInput>(mScene);
        mCameraMove->setEnabled([this] { return mModes->sceneKeys(); });
        mCameraMove->setTravelHandler([this](double units) { mModes->addCameraTravel(units); });
        this->addInputListener(mCameraMove.get());
        // The keyboard going back to the overlay is an edge, not a level: the
        // per-frame check inside the listener only sees it if the mode stays off
        // for a whole frame, and a scene -> overlay -> scene round trip can
        // complete between two frames. The bridge knows exactly when it happens.
        // Context is the bridge itself: the switch and the camera listener are
        // both the app's, and this wiring must work on both hosts (Bites' SDL
        // context is not a QObject, so it cannot be the receiver).
        // Connected through QObject::connect (not this->): Bites' SDL context is
        // not a QObject, so only the bridge is.
        QObject::connect(mModes.get(), &InputModeControls::sceneKeysChanged, mModes.get(),
                         [this]
                         {
                             if (mCameraMove)
                                 mCameraMove->stopMovement();
                         });
        if constexpr (Base::kQtWindow)
        {
            // Same story for the window losing the user: no release arrives for a
            // key that is still held, so the held key has to be dropped at the
            // activation change (see WindowFocusInput for why only here).
            mWindowFocus =
                std::make_unique<WindowFocusInput>(this->nativeWindow(), [this] { mCameraMove->stopMovement(); });
        }
        // One reset button restores the head pose (SceneControls) and both halves
        // of the camera pose: the orientation mouse-look turned and the position
        // the WASD glide moved. The handler is installed after both listeners.
        mControls->setResetHandler(
            [this]
            {
                mLook->resetLook();
                mCameraMove->resetPose();
            });

        // 'u' cycles the overlay pump rate (issue #20) - the demo's way to drive
        // the split the component only exposes as an API.
        mPumpToggle = std::make_unique<PumpToggleInput>(mLoop.get());
        this->addInputListener(mPumpToggle.get());

        // F2 hands the mouse to the scene, from a scene listener so it works in
        // every mode combination.
        mModeToggle = std::make_unique<InputModeToggleInput>(mModes.get());
        this->addInputListener(mModeToggle.get());
    }

    /// Media scoping: only what setupScene() uses, not the whole installed media
    /// tree (see declareSceneResources for why). A media-free run (--no-media)
    /// registers nothing and parses no script - the CI toolchain has no `models` or
    /// `materials` under Media at all (measured by listing the toolchain tarball).
    void locateResources() override
    {
        declareSceneResources(Base::getDefaultMediaDir(), /*withHeadEntity=*/!mMediaFree);
    }
    void loadResources() override
    {
        loadSceneResources(Base::getDefaultMediaDir(), /*withHeadEntity=*/!mMediaFree);
    }

private:
    Scene mScene;
    std::unique_ptr<SceneControls> mControls;
    std::unique_ptr<FpsCounters> mFps;
    std::unique_ptr<LoopControls> mLoop;
    std::unique_ptr<HeavyScene> mHeavy;
    std::unique_ptr<HostPointer> mPointer;
    std::unique_ptr<InputModeControls> mModes;
    std::unique_ptr<SceneLookInput> mLook;
    std::unique_ptr<SceneFireInput> mFire;
    std::unique_ptr<SceneClickInput> mSceneClick;
    std::unique_ptr<CameraMoveInput> mCameraMove;
    /// Declared after the listener it clears, so it is gone before that one is.
    std::unique_ptr<WindowFocusInput> mWindowFocus;
    std::unique_ptr<PumpToggleInput> mPumpToggle;
    std::unique_ptr<InputModeToggleInput> mModeToggle;
    bool mMediaFree = false;
};

using QmlProtoApp = QmlProtoAppT<QmlOverlayApplication>;
using QmlProtoAppSdl = QmlProtoAppT<QmlOverlayApplicationSdl>;

/// Command line / environment configuration read before Ogre comes up, so that
/// --help and a bad --renderer/--windowing value never start the engine.
struct AppSettings
{
    /// Overlay scaling rule: --ui-scale=none|area|width|height (the component validates it).
    QString uiScaleMode;
    /// Render system to force instead of ogre.cfg: --renderer / OGREQML_RENDERER.
    QString renderer;
    /// Window host: "qt" or "sdl" (--windowing / OGREQML_WINDOWING).
    QString windowing = QStringLiteral("qt");
    /// Window VSync (--no-vsync / OGREQML_VSYNC=0). Vulkan only honors VSync at
    /// window creation, so Tick 120 on Vulkan needs this switch to lift the 60 Hz
    /// present cap.
    bool vsync = true;
    /// Zero-copy overlay (--direct / OGREQML_DIRECT): Qt Quick draws into the Ogre
    /// texture itself. Only Ogre's Vulkan render system can do it.
    bool direct = false;
    /// Start with the scene owning the mouse (--scene-mouse / OGREQML_SCENE_MOUSE):
    /// the overlay keeps drawing but takes no clicks (issue #62).
    bool sceneMouse = false;
    /// Start with the scene owning the keyboard (--scene-keys / OGREQML_SCENE_KEYS):
    /// WASD drives the camera and no QML field can be typed in (issue #63).
    bool sceneKeys = false;
    /// Headless smoke run (issue #4): composite at most this many render-loop
    /// frames, then decide pass/fail and end. 0 (default) = no budget, run until the
    /// window closes. --frames / OGREQML_FRAMES.
    int frames = 0;
    /// Build a media-free scene (--no-media / OGREQML_MEDIA_FREE=1): no
    /// `ogrehead.mesh`. The QML overlay needs no Ogre media, so a smoke run can
    /// exercise the pump on a toolchain that has no sample media installed.
    bool mediaFree = false;
    /// End the process when the frame budget is reached (--exit). Without it a
    /// `--frames` run still decides pass/fail and logs it, but leaves the window open.
    bool exitOnFrames = false;
    /// False when the arguments were rejected (or --help was asked for).
    bool ok = true;
};

/// Parses the command line over the `OGREQML_*` environment defaults. Returns with
/// `ok` false for an unknown --windowing; --help is handled by the parser itself,
/// which ends the process before Ogre is loaded.
static AppSettings settingsFromCommandLine(const QStringList& arguments)
{
    AppSettings settings;
    settings.uiScaleMode = qEnvironmentVariable("OGREQML_UI_SCALE");
    settings.renderer = qEnvironmentVariable("OGREQML_RENDERER");
    settings.windowing = qEnvironmentVariable("OGREQML_WINDOWING", settings.windowing);
    const QString vsyncEnv = qEnvironmentVariable("OGREQML_VSYNC").toLower();
    settings.vsync =
        !(vsyncEnv == QLatin1String("0") || vsyncEnv == QLatin1String("false") || vsyncEnv == QLatin1String("no"));
    const QString directEnv = qEnvironmentVariable("OGREQML_DIRECT").toLower();
    settings.direct =
        directEnv == QLatin1String("1") || directEnv == QLatin1String("true") || directEnv == QLatin1String("yes");
    const QString sceneMouseEnv = qEnvironmentVariable("OGREQML_SCENE_MOUSE").toLower();
    settings.sceneMouse = sceneMouseEnv == QLatin1String("1") || sceneMouseEnv == QLatin1String("true") ||
                          sceneMouseEnv == QLatin1String("yes");
    const QString sceneKeysEnv = qEnvironmentVariable("OGREQML_SCENE_KEYS").toLower();
    settings.sceneKeys = sceneKeysEnv == QLatin1String("1") || sceneKeysEnv == QLatin1String("true") ||
                         sceneKeysEnv == QLatin1String("yes");
    bool framesEnvOk = true;
    settings.frames = SmokeRules::parseFrameBudget(qEnvironmentVariable("OGREQML_FRAMES"), framesEnvOk);
    if (!framesEnvOk)
    {
        qCritical().noquote() << "OGREQML_FRAMES expects a positive frame count, got"
                              << qEnvironmentVariable("OGREQML_FRAMES");
        settings.ok = false;
        return settings;
    }
    const QString mediaFreeEnv = qEnvironmentVariable("OGREQML_MEDIA_FREE").toLower();
    settings.mediaFree = mediaFreeEnv == QLatin1String("1") || mediaFreeEnv == QLatin1String("true") ||
                         mediaFreeEnv == QLatin1String("yes");

    QCommandLineParser parser;
    parser.setApplicationDescription("Ogre 3D + Qt Quick (QML) overlay prototype.\n"
                                     "The QML panel on top takes its own clicks; dragging over the scene does nothing. "
                                     "F2 or --scene-mouse hands the mouse to the scene: moving turns the camera, "
                                     "click fires, middle click resets the view.");
    parser.addHelpOption();
    parser.addOption({{QStringLiteral("u"), QStringLiteral("ui-scale")},
                      "Overlay scaling: none (reflow, fixed text), area, width, height. "
                      "Can also be set with OGREQML_UI_SCALE.",
                      QStringLiteral("mode")});
    parser.addOption({{QStringLiteral("r"), QStringLiteral("renderer")},
                      "Render system name or fragment, for example vulkan, 3+, es 2, Direct3D9 "
                      "Rendering Subsystem. Overrides what ogre.cfg remembers. "
                      "Can also be set with OGREQML_RENDERER.",
                      QStringLiteral("name")});
    parser.addOption({{QStringLiteral("w"), QStringLiteral("windowing")},
                      "Window host: qt (Bites' Qt host) or sdl. "
                      "Can also be set with OGREQML_WINDOWING.",
                      QStringLiteral("host")});
    parser.addOption({QStringLiteral("no-vsync"), "Create the window without VSync (present mode IMMEDIATE where the "
                                                  "render system supports it). On Vulkan, VSync is a creation-only "
                                                  "setting, so this is what lets Tick 120 exceed the 60 Hz cap. "
                                                  "Can also be set with OGREQML_VSYNC=0."});
    parser.addOption({QStringLiteral("direct"), "Zero-copy overlay: Qt Quick renders into the Ogre texture itself "
                                                "instead of copying each frame through memory. Needs the Vulkan "
                                                "render system; other render systems stay on the readback path. "
                                                "Can also be set with OGREQML_DIRECT=1."});
    parser.addOption({QStringLiteral("scene-mouse"), "Start with the Ogre scene owning the mouse: the QML overlay "
                                                     "keeps drawing but takes no clicks anywhere on the window. "
                                                     "The hud button and F2 switch it at runtime. Can also be set "
                                                     "with OGREQML_SCENE_MOUSE=1."});
    parser.addOption({QStringLiteral("scene-keys"),
                      "Start with the Ogre scene owning the keyboard: WASD dollies and "
                      "strafes the camera and no QML field can be typed in. The F3 key "
                      "switches it at runtime. Can also be set with OGREQML_SCENE_KEYS=1."});
    parser.addOption({QStringLiteral("frames"),
                      "Headless smoke run: composite at most this many render-loop frames, then "
                      "end with exit 0 only if the QML overlay pump produced at least one frame "
                      "(exit 1 otherwise). Intended for CI under a virtual display. Can also be "
                      "set with OGREQML_FRAMES.",
                      QStringLiteral("count")});
    parser.addOption({QStringLiteral("exit"),
                      "With --frames, end the process once the frame budget is reached. Without "
                      "--frames it has no effect (the run still ends by closing the window)."});
    parser.addOption({QStringLiteral("no-media"),
                      "Build a media-free scene (no ogrehead.mesh). The QML overlay needs no Ogre "
                      "media, so this lets a smoke run work on a toolchain without sample media. "
                      "Can also be set with OGREQML_MEDIA_FREE=1."});

    parser.process(arguments);

    // Keep the OGREQML_UI_SCALE default when the flag was not given; assigning
    // parser.value() unconditionally would replace it with an empty string.
    if (parser.isSet(QStringLiteral("ui-scale")))
        settings.uiScaleMode = parser.value(QStringLiteral("ui-scale"));
    if (!parser.value(QStringLiteral("renderer")).isEmpty())
        settings.renderer = parser.value(QStringLiteral("renderer"));
    if (!parser.value(QStringLiteral("windowing")).isEmpty())
        settings.windowing = parser.value(QStringLiteral("windowing"));
    if (parser.isSet(QStringLiteral("no-vsync")))
        settings.vsync = false;
    if (parser.isSet(QStringLiteral("direct")))
        settings.direct = true;
    if (parser.isSet(QStringLiteral("scene-mouse")))
        settings.sceneMouse = true;
    if (parser.isSet(QStringLiteral("scene-keys")))
        settings.sceneKeys = true;

    if (parser.isSet(QStringLiteral("frames")))
    {
        bool framesOk = true;
        const QString requested = parser.value(QStringLiteral("frames"));
        // `--frames=` is a *set* option with an empty value in QCommandLineParser, so
        // empty is an error here even though an unset OGREQML_FRAMES is not.
        settings.frames = SmokeRules::parseFrameBudget(requested, framesOk, /*emptyMeansUnset=*/false);
        if (!framesOk)
        {
            qCritical().noquote() << "--frames expects a positive frame count, got" << requested;
            settings.ok = false;
            return settings;
        }
    }
    if (parser.isSet(QStringLiteral("no-media")))
        settings.mediaFree = true;
    const bool exitRequested = parser.isSet(QStringLiteral("exit"));

    if (exitRequested && settings.frames <= 0)
    {
        qCritical().noquote() << "--exit needs --frames N: with no frame budget there is no point "
                              << "at which the smoke run would end.";
        settings.ok = false;
        return settings;
    }
    settings.exitOnFrames = exitRequested;
    if (settings.windowing != QStringLiteral("qt") && settings.windowing != QStringLiteral("sdl"))
    {
        qCritical().noquote() << "Unknown windowing host" << settings.windowing << R"(- expected "qt" or "sdl".)";
        settings.ok = false;
        return settings;
    }
    return settings;
}

/// True when Qt is running on X11. This Ogre build's windowing plugins only know
/// X11 (PLAN.md §12): Wayland surfaces, eglfs and linuxfb cannot hand over a display
/// Bites' Qt path understands, so the Qt host requires the xcb plugin.
static bool qtXcbPlatform()
{
    return QGuiApplication::platformName() == QLatin1String("xcb");
}

/// Environment settings that cannot work with this Ogre build whatever the windowing host:
/// its EGL/Wayland windowing crashes inside Mesa on display open (PLAN.md §12), and its GL
/// contexts are EGL-based, so a Qt context from another integration cannot pair with them -
/// the overlay fails to initialize while the render loop keeps running. main() supplies the
/// integration default; this refuses an explicit contradiction instead of half-starting.
static bool glEnvironmentUsable()
{
    if (qEnvironmentVariable("EGL_PLATFORM").toLower() == QLatin1String("wayland"))
    {
        qCritical().noquote() << "EGL_PLATFORM=wayland is not supported: this Ogre build's EGL/Wayland"
                              << "windowing crashes when it opens the display. Use EGL_PLATFORM=x11 (see run.sh).";
        return false;
    }
    // Only the xcb plugin reads this variable; on another Qt platform the integration is
    // chosen elsewhere and the value is not ours to police.
    if (const QString glIntegration = qEnvironmentVariable("QT_XCB_GL_INTEGRATION").toLower();
        QGuiApplication::platformName() == QLatin1String("xcb") && glIntegration != QLatin1String("xcb_egl"))
    {
        qCritical().noquote() << "QT_XCB_GL_INTEGRATION=" + glIntegration
                              << "cannot be paired with this Ogre build (EGL-based): the QML overlay"
                              << "would fail to initialize. Unset it or use xcb_egl (see run.sh).";
        return false;
    }
    return true;
}

/// Starts the app, creates its window and scene, then drives the QML + Ogre frame
/// loop on the Qt event loop. One implementation for both hosts: they share the
/// Bites interface and only differ in how the native window is reached.
template <typename App> int runApp(const AppSettings& settings)
{
    if (!glEnvironmentUsable())
        return 1;

    App context(Ogre::String("OgreQmlProto"));

    // The overlay's QML lives in a Qt resource, compiled in by qt_add_resources.
    context.setQmlSource(QStringLiteral(":/overlay.qml"));
    context.setUiScaleMode(settings.uiScaleMode);
    context.setRenderer(settings.renderer);
    context.setVSyncEnabled(settings.vsync);
    context.setRenderPath(settings.direct ? OverlayRenderPath::Direct : OverlayRenderPath::Readback);
    context.setMediaFree(settings.mediaFree);

    context.initApp();
    if (context.configFailed())
        return 1;

    // Fail early with the reason when the platform's GL integration cannot pair the
    // Qt and Ogre contexts - otherwise the overlay just goes dead mid-run, which is
    // how this misconfiguration looked before run.sh existed (PLAN.md).
    if (const QString why = checkGlIntegration(context.getRenderWindow()); !why.isEmpty())
    {
        qCritical().noquote() << "GL integration check:" << why;
        // The panel samples the texture through OverlayManager: take the overlay
        // down while the engine and the bridges it uses are still alive.
        context.shutdownOverlay();
        context.shutdown();
        return 1;
    }

    // Input ownership (issue #62): the demo's bridge is the single source of truth
    // for who owns the mouse, and its changer is the component's switch - worded
    // the other way round, since the component says what the *overlay* owns. The
    // overlay came up inside initApp() with the switch at its default and no input
    // is pumped before QGuiApplication::exec(), so applying the flag here cannot
    // let a click through in the wrong mode.
    context.inputModes()->setMouseChanger([&context](bool sceneOwnsMouse)
                                          { context.setUiMouseEnabled(!sceneOwnsMouse); });
    // The host pointer follows the same switch: blanked / grabbed while the scene
    // owns it, back to the arrow when the overlay does. Connected before the flag
    // is applied so the startup mode hides it too.
    QObject::connect(context.inputModes(), &InputModeControls::sceneMouseChanged,
                     [&context]
                     {
                         if (HostPointer* pointer = context.pointer())
                             pointer->setHidden(context.inputModes()->pointerHidden());
                     });
    context.inputModes()->setSceneMouse(settings.sceneMouse);
    // Same for the keyboard (issue #63): the component's switch says whether QML
    // receives keys, the demo's mode says whether the scene does.
    context.inputModes()->setKeyChanger([&context](bool sceneOwnsKeys) { context.setUiKeysEnabled(!sceneOwnsKeys); });
    context.inputModes()->setSceneKeys(settings.sceneKeys);

    // The overlay's frame counter feeds the hud's UI number; the render-loop
    // number the same object counts through its FrameListener.
    context.fpsCounters()->setOverlayTarget(context.overlay());

    // Headless smoke run (issue #4): a frame-budget listener that ends the loop at
    // the budget and decides pass/fail from whether the overlay pump produced a
    // frame. `context.overlay()` may be null when the overlay failed to come up -
    // SmokeWatch then reads 0 overlay frames and the run correctly fails.
    std::unique_ptr<SmokeWatch> smoke;
    if (SmokeRules::armed(settings.frames))
        smoke = std::make_unique<SmokeWatch>(
            settings.frames,
            // The dedicated render thread publishes its first frame asynchronously;
            // allow a bounded grace past the budget for that upload (a failed or
            // synchronous overlay keeps the immediate verdict).
            context.overlay() && context.overlay()->isThreaded() ? SmokeRules::threadedUploadGraceFrames : 0,
            context.getRoot(), context.overlay(), settings.exitOnFrames);

    // Tick 120 re-rates the component's shared loop (8 ms). A 60 Hz display
    // would cap it at 60, so the fast rate also drops VSync; the config's choice
    // is restored when toggling back. Render systems without runtime VSync
    // control ignore that part. UI 30 puts the overlay pump on its own 33 ms
    // timer (0 = share the scene tick again) - same thread, separate rate.
    const bool vsyncAtStart = context.getRenderWindow()->isVSyncEnabled();
    context.loopControls()->setTickChanger(
        [&context, vsyncAtStart](int intervalMs)
        {
            context.host().setRenderLoopInterval(intervalMs);
            if (Ogre::RenderWindow* win = context.getRenderWindow())
                win->setVSyncEnabled(intervalMs >= 16 ? vsyncAtStart : false);
        });
    context.loopControls()->setUiPumpChanger([&context](int intervalMs)
                                             { context.host().setOverlayPumpInterval(intervalMs); });

    context.startRenderLoop();
    QGuiApplication::exec();

    // The controls bridge is exposed to QML: take the overlay (and with it the QML
    // engine) down while both are still alive, then the objects the app registered
    // itself.
    context.shutdownOverlay();
    context.dropSceneObjects();

    // Bites' closeApp() additionally calls Root::saveConfig(), which would write the
    // render system of *this* run into ogre.cfg - so a single --renderer=vulkan run
    // would silently change the default of every later one. shutdown() is the same
    // teardown without the save; the Root object stays for the process to reclaim.
    context.shutdown();

    // A smoke run's process status is its verdict, not the Qt event loop's. A run
    // that ended without reaching the budget (window closed early) never decided, so
    // it is not a pass - report the failure rather than the loop's exit status.
    if (smoke)
        return smoke->decided() ? smoke->exitCode() : 1;
    return 0;
}

int main(int argc, char** argv)
{
    // Qt picks its xcb GL integration when the platform plugin starts, so the default has
    // to be in place before QGuiApplication: this Ogre build renders through EGL and a
    // Qt context from another integration cannot pair with it - the overlay then fails to
    // initialize while the render loop keeps running (PLAN.md §12). run.sh exports the
    // same value; this is what a direct launch gets when the variable is unset, and
    // glEnvironmentUsable() refuses an explicit different value.
    if (qEnvironmentVariableIsEmpty("QT_XCB_GL_INTEGRATION"))
        qputenv("QT_XCB_GL_INTEGRATION", "xcb_egl");

    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName(QStringLiteral("OgreQmlProto"));

    // Read the arguments after Qt had its say: -platform xcb and other Qt-owned
    // options must not be reported as unknown by our own parser.
    const AppSettings settings = settingsFromCommandLine(QGuiApplication::arguments());
    if (!settings.ok)
        return 1;

    if (settings.windowing == QStringLiteral("sdl"))
    {
        // SDL makes its own window and pumps its own events, so this host also
        // covers desktops Ogre cannot open a display on (see the guards below).
        // SDL2 would pick Wayland on a Wayland session, but this Ogre build's GL
        // plugins only have X11 windowing and Bites' SDL path only forwards an X11
        // window handle (PLAN.md §12), so stay on X11 unless the user picked a driver.
        if (qEnvironmentVariableIsEmpty("SDL_VIDEODRIVER"))
            qputenv("SDL_VIDEODRIVER", "x11");

        // The SDL host brings its own window, so Bites never hands Ogre a Qt window -
        // but Qt's GL and that window still have to sit on one display, and this Ogre
        // build's windowing is X11-only (PLAN.md §12). The cases below used to die
        // inside Ogre/Mesa instead of reporting anything.
        if (const QString videoDriver = qEnvironmentVariable("SDL_VIDEODRIVER", QStringLiteral("x11")).toLower();
            videoDriver != QLatin1String("x11"))
        {
            qCritical().noquote() << "--windowing=sdl needs SDL's x11 video driver: SDL_VIDEODRIVER is" << videoDriver
                                  << ", and an SDL window on another driver cannot be"
                                  << "paired with this Ogre build's X11-only windowing.";
            return 1;
        }

        if (qEnvironmentVariableIsEmpty("DISPLAY"))
        {
            qCritical().noquote() << "--windowing=sdl needs an X11 display: SDL uses its x11 video driver"
                                  << "and DISPLAY is not set, so neither SDL's window nor Ogre's X11 windowing"
                                  << "can be created. Run under X11/XWayland (see run.sh), or use"
                                  << "--windowing=qt with QT_QPA_PLATFORM=xcb.";
            return 1;
        }

        if (const QString platform = QGuiApplication::platformName();
            platform != QLatin1String("xcb") && platform != QLatin1String("wayland"))
        {
            // offscreen/minimal/eglfs/linuxfb/vkkhrdisplay have no X11 display for
            // SDL's window to match, and Ogre's X11 windowing then dies with BadAccess
            // in X_GLXMakeCurrent.
            qCritical().noquote() << "Qt platform plugin" << platform
                                  << "has no X11 display to share with --windowing=sdl (SDL_VIDEODRIVER=x11)."
                                  << "Use QT_QPA_PLATFORM=xcb, or --windowing=qt on an X11 display.";
            return 1;
        }

        return runApp<QmlProtoAppSdl>(settings);
    }

    if (!qtXcbPlatform())
    {
        qCritical().noquote() << "Qt platform plugin" << QGuiApplication::platformName()
                              << "is not supported with --windowing=qt: this Ogre build only has X11"
                              << "windowing. Use QT_QPA_PLATFORM=xcb (see run.sh); --windowing=sdl only"
                              << "helps where an X11 display exists (SDL opens its own X11 window).";
        return 1;
    }
    return runApp<QmlProtoApp>(settings);
}
