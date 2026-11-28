#include <QCommandLineParser>
#include <QGuiApplication>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QTimer>
#include <QWindow>

#include <OgreApplicationContext.h>
#include <OgreApplicationContextQt.h>
#include <OgreLogManager.h>
#include <OgreOverlaySystem.h>
#include <OgreRoot.h>

#include <SDL.h>

#include <functional>
#include <memory>
#include <optional>
#include <type_traits>

#include "OgreApp.h"
#include "QmlRenderTarget.h"
#include "SceneControls.h"
#include "XcbSyncAck.h"

class QmlInputForwarder : public OgreBites::InputListener
{
public:
    explicit QmlInputForwarder(QmlRenderTarget* overlay) : mOverlay(overlay)
    {
    }
    bool mousePressed(const OgreBites::MouseButtonEvent& evt) override
    {
        return mOverlay ? mOverlay->mousePressed(evt) : false;
    }
    bool mouseReleased(const OgreBites::MouseButtonEvent& evt) override
    {
        return mOverlay ? mOverlay->mouseReleased(evt) : false;
    }
    bool mouseMoved(const OgreBites::MouseMotionEvent& evt) override
    {
        return mOverlay ? mOverlay->mouseMoved(evt) : false;
    }

private:
    QmlRenderTarget* mOverlay;
};

namespace {

/// Ogre's Vulkan window logs its present mode every time the swapchain is
/// recreated, and sometimes a "swapchain suboptimal" line when present reports the
/// old size. Both are the normal consequence of a resize, but they fire once per
/// resize step, so dragging the window fills the console with them. Drop exactly
/// those two messages at LML_NORMAL: the render system's real failures are logged
/// at LML_CRITICAL and stay visible, as does everything else.
class SwapchainLogFilter final : public Ogre::LogListener
{
public:
    void messageLogged(const Ogre::String& message, Ogre::LogMessageLevel level,
                       bool, const Ogre::String&, bool& skipThisMessage) override
    {
        if (level != Ogre::LML_NORMAL)
            return;
        if (message.find("] presentMode = ") != Ogre::String::npos
            || message.find("] swapchain suboptimal or out fo date") != Ogre::String::npos)
            skipThisMessage = true;
    }
};

} // namespace

/// Registers the filter on Ogre's default (console + ogre.log) log. Called from
/// oneTimeConfig(), i.e. after Root created the log and before any window exists,
/// so the first swapchain line is already covered.
static void installSwapchainLogFilter()
{
    // Leaked on purpose: the listener has to outlive Ogre's log, which outlives main().
    static auto* filter = new SwapchainLogFilter;
    static bool installed = false;
    if (installed)
        return;
    if (Ogre::LogManager* logs = Ogre::LogManager::getSingletonPtr()) {
        if (Ogre::Log* log = logs->getDefaultLog()) {
            log->addListener(filter);
            installed = true;
        }
    }
}

/// Initial window size. The QML layout is designed for this size (see
/// QmlRenderTarget's kDesignWidth/kDesignHeight). It must not come from the render
/// system's "Video Mode" default: that differs per system (legacy GL defaults to
/// 320x200, GL3+ to 1024x768), so the window would change size with --renderer.
static constexpr uint32_t kInitialWidth = 1024;
static constexpr uint32_t kInitialHeight = 768;

/// The app-level half of the windowing host, shared by both Bites contexts
/// (PLAN.md §12): renderer selection, an explicit initial window size, and a
/// resize hook. Bites itself does not tell applications about geometry changes.
template <typename Base> class QmlApplicationContextT : public Base
{
public:
    using Base::Base;

    void setResizeHandler(std::function<void(int, int)> handler)
    {
        mResizeHandler = std::move(handler);
    }

    /// Renderer to force instead of restoring/saving the Bites config. A name that
    /// matches no installed render system makes oneTimeConfig() fail, and main()
    /// then exits - silently keeping the default would hide the typo.
    void setRenderer(const QString& name)
    {
        mRenderer = name;
    }

    /// True when startup was rejected (bad --renderer value or an unsupported
    /// render system); main() then exits without touching the window.
    bool configFailed() const
    {
        return mConfigFailed;
    }

    /// The native Qt window Bites created for the first render window. Only the Qt
    /// host has one: with SDL the handle is an SDL_Window*. Bites stores the handle
    /// opaquely, so the pointer round-trip through reinterpret_cast is the only option.
    QWindow* nativeWindow() const
    {
        static_assert(std::is_base_of_v<OgreBites::ApplicationContextQt, Base>,
                      "nativeWindow() is only available with --windowing=qt");
        return this->mWindows.empty() ? nullptr : reinterpret_cast<QWindow*>(this->mWindows[0].native); // NOSONAR
    }

    /// The app owns its initial window size (the QML design size); see
    /// kInitialWidth. Bites would otherwise use the render system's "Video Mode".
    /// The using-declaration keeps the host's other createWindow overloads
    /// visible - declaring this one would otherwise hide them by name.
    using Base::createWindow;
    OgreBites::NativeWindowPair createWindow(const Ogre::String& name, uint32_t w = 0, uint32_t h = 0,
                                             Ogre::NameValuePairList miscParams = Ogre::NameValuePairList()) override
    {
        if (w == 0 && h == 0)
        {
            w = kInitialWidth;
            h = kInitialHeight;
        }
        return Base::createWindow(name, w, h, std::move(miscParams));
    }

    void windowResized(Ogre::RenderWindow* win) override
    {
        Base::windowResized(win);
        if (mResizeHandler && win)
            mResizeHandler(int(win->getWidth()), int(win->getHeight()));
    }

    /// Feed OS window events (input, resize, close) into the app. The Qt host
    /// gets them from the Qt event loop; the SDL host has to be pumped.
    void pumpWindowEvents()
    {
        if constexpr (!std::is_base_of_v<OgreBites::ApplicationContextQt, Base>)
            this->pollEvents();
    }

protected:
    /// Reports that --renderer= matched nothing; lists the substring candidates
    /// when there were any, else the full set of installed render systems.
    void reportUnmatchedRenderer()
    {
        if (mMatches.isEmpty())
            for (const Ogre::RenderSystem* avail : this->mRoot->getAvailableRenderers())
                mMatches << QString::fromStdString(avail->getName());

        qCritical().noquote() << "Unknown renderer" << mRenderer
                              << (mMatches.isEmpty() ? QStringLiteral(".")
                                                     : QStringLiteral(": no render system matched."));
        for (const QString& candidate : mMatches)
            qCritical().noquote() << "   " << candidate;
    }

    /// Replaces Bites' restoreConfig()/config-dialog pair when a renderer was
    /// requested; the pair stays in charge otherwise.
    bool oneTimeConfig() override
    {
        installSwapchainLogFilter();

        if (mRenderer.isEmpty())
        {
            if (!Base::oneTimeConfig())
                return false;
        }
        else
        {
            Ogre::RenderSystem* rs = findRenderSystem(mRenderer, mMatches);
            if (!rs)
            {
                reportUnmatchedRenderer();
                mConfigFailed = true;
                return false;
            }

            this->mRoot->setRenderSystem(rs);
        }

        // Refuse a render system the overlay is known not to work with *before*
        // setup() tries to create a window with it, so the failure is a clear
        // message instead of an Ogre exception or a half-initialised window.
        if (const Ogre::RenderSystem* rs = this->mRoot->getRenderSystem();
            rs && !overlayUnsupportedReason(*rs).isEmpty())
        {
            qCritical().noquote() << "Render system" << QString::fromStdString(rs->getName())
                                  << "is not supported:" << overlayUnsupportedReason(*rs);
            mConfigFailed = true;
            return false;
        }
        return true;
    }

    /// Media scoping. Bites reads the installed resources.cfg, whose "General" group
    /// points at every sample's media; that also means parsing every sample material
    /// script, most of which need sample setup this app does not have. The scene
    /// declares its own media instead (see declareSceneResources).
    void locateResources() override
    {
        declareSceneResources(Base::getDefaultMediaDir());
    }

    void loadResources() override
    {
        loadSceneResources(Base::getDefaultMediaDir());
    }

    /// Exact name first, then a case-insensitive substring, so short but unique
    /// fragments of the Ogre names work (`--renderer=3+`, `--renderer=gl3plus`,
    /// `--renderer=es 2`). A fragment that matches several systems is *not*
    /// resolved: `matches` collects the candidates and the caller reports them.
    Ogre::RenderSystem* findRenderSystem(const QString& requested, QStringList& matches) const
    {
        const QString lower = requested.toLower();
        Ogre::RenderSystem* partial = nullptr;
        int partialCount = 0;

        // getAvailableRenderers() hands out the Root-owned RenderSystem*s; we
        // only forward them, so no const-casting is involved.
        for (Ogre::RenderSystem* rs : this->mRoot->getAvailableRenderers())
        {
            const QString name = QString::fromStdString(rs->getName());
            if (name == requested)
                return rs;
            if (name.toLower().contains(lower))
            {
                matches << name;
                partial = rs;
                ++partialCount;
            }
        }

        if (partialCount == 1)
            return partial;
        matches.clear();
        return nullptr;
    }

private:
    std::function<void(int, int)> mResizeHandler;
    QString mRenderer;
    QStringList mMatches;
    bool mConfigFailed = false;
};

/// Bites' two desktop hosts. Both run the same app; only event pumping and the
/// X11-specific workaround differ.
using QmlApplicationContext = QmlApplicationContextT<OgreBites::ApplicationContextQt>;
using QmlApplicationContextSdl = QmlApplicationContextT<OgreBites::ApplicationContextSDL>;

/// Command line / environment configuration read before Ogre comes up, so that
/// --help and a bad --renderer/--windowing value never start the engine.
struct AppSettings
{
    /// Overlay scaling rule: --ui-scale=none|area|width|height. QmlRenderTarget validates it.
    QString uiScaleMode;
    /// Render system name to force instead of the Bites config file (--renderer=).
    QString renderer;
    /// Window host: "qt" (Bites' QWindow) or "sdl" (SDL2 window).
    QString windowing;
};

static AppSettings settingsFromCommandLine(const QCoreApplication& app)
{
    QCommandLineParser parser;
    parser.setApplicationDescription("Ogre3D 14 + Qt Quick overlay prototype");
    parser.addHelpOption();

    QCommandLineOption scaleOption(QStringLiteral("ui-scale"),
                                   QStringLiteral("How the overlay UI scales with the window: "
                                                  "none|area|width|height (default: none).\n"
                                                  "Can also be set with OGREQML_UI_SCALE."),
                                   QStringLiteral("mode"));
    parser.addOption(scaleOption);

    QCommandLineOption rendererOption(QStringLiteral("renderer"),
                                      QStringLiteral("Render system to use: exact Ogre name, or a fragment that "
                                                     "matches exactly one (\"3+\", \"gl3plus\"). Default: whatever "
                                                     "ogre.cfg remembers.\n"
                                                     "Can also be set with OGREQML_RENDERER."),
                                      QStringLiteral("name"));
    parser.addOption(rendererOption);

    QCommandLineOption windowingOption(QStringLiteral("windowing"),
                                       QStringLiteral("Window host: qt (Bites' Qt window) or sdl (SDL2 window).\n"
                                                      "Can also be set with OGREQML_WINDOWING."),
                                       QStringLiteral("backend"));
    parser.addOption(windowingOption);

    parser.process(app);

    AppSettings settings;
    settings.uiScaleMode =
        parser.isSet(scaleOption) ? parser.value(scaleOption) : qEnvironmentVariable("OGREQML_UI_SCALE", "none");
    settings.renderer =
        parser.isSet(rendererOption) ? parser.value(rendererOption) : qEnvironmentVariable("OGREQML_RENDERER");
    settings.windowing =
        parser.isSet(windowingOption) ? parser.value(windowingOption) : qEnvironmentVariable("OGREQML_WINDOWING", "qt");
    return settings;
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

/// Everything after the windowing host has been chosen. Template on the context
/// so both Bites hosts share one code path; the `if constexpr` blocks are the
/// only places where they differ.
template <typename Context> static int runApp(Context& ctx, const AppSettings& settings, QGuiApplication& app)
{
    constexpr bool kQtWindow = std::is_base_of_v<OgreBites::ApplicationContextQt, Context>;

    if (!glEnvironmentUsable())
        return 1;

    if constexpr (kQtWindow)
    {
        // With the Qt host, Bites hands Ogre the handle of the QWindow it created,
        // so that window has to come from a windowing system Ogre can open a
        // display on. This Ogre build's GL plugins only know X11 (PLAN.md §12):
        // - Wayland: Bites' Qt window is a Wayland surface, which the X11-only
        //   windowing cannot use - and the EGL/Wayland support in this build
        //   segfaults inside Mesa as soon as it opens the display.
        // - eglfs/linuxfb/vkkhrdisplay: no windowing system to share, and Bites'
        //   Qt path does not hand over a native display at all.
        // The other hosts are not usable either (no window to see), but xcb is the
        // one that is actually exercised here, so that is what we require.
        if (QGuiApplication::platformName() != QLatin1String("xcb"))
        {
            qCritical().noquote() << "Qt platform plugin" << QGuiApplication::platformName()
                                  << "is not supported with --windowing=qt: this Ogre build only has X11"
                                  << "windowing. Use QT_QPA_PLATFORM=xcb (see run.sh); --windowing=sdl only"
                                  << "helps where an X11 display exists (SDL opens its own X11 window).";
            return 1;
        }

        ctx.useQtEventLoop(true);
    }
    else
    {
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
    }

    if (!settings.renderer.isEmpty())
        ctx.setRenderer(settings.renderer);
    ctx.initApp();
    if (ctx.configFailed())
        return 1;

    auto* win = ctx.getRenderWindow();
    auto* root = ctx.getRoot();

    // What we asked for, and what Ogre actually ended up with - the overlay backend
    // is chosen from the latter, so it is worth having in the log.
    if (!settings.renderer.isEmpty())
        qInfo().noquote() << "Requested renderer" << settings.renderer;
    qInfo().noquote() << "Using render system" << QString::fromStdString(root->getRenderSystem()->getName()) << "with"
                      << (kQtWindow ? "Qt" : "SDL") << "windowing";

    auto scene = setupScene(root, win);

    // Single owner of the head pose / wireframe state, shared by the QML
    // controls and the mouse orbit.
    SceneControls controls(scene.headNode, scene.headEntity);

    // Bites only registers its OverlaySystem on the internal dummy scene.
    // Our own scene manager needs the render-queue listener for overlays.
    scene.smgr->addRenderQueueListener(ctx.getOverlaySystem());

    // Owned here, used by the resize handler, the hit test, the input
    // forwarder and the frame timer - all of which only need a raw pointer.
    auto qmlOverlay = std::make_unique<QmlRenderTarget>(win);
    // The Qt Quick scene graph must use the same graphics API as the render system
    // Ogre actually ended up with (the overlay picks its backend from it). This is
    // a global setting and it has to be applied before any QQuickWindow exists,
    // i.e. before initialize() creates one.
    QQuickWindow::setGraphicsApi(qmlOverlay->graphicsApi());

    qmlOverlay->setUiScaleMode(settings.uiScaleMode);
    qmlOverlay->setContextObject("sceneControls", &controls);
    if (!qmlOverlay->initialize("overlay.qml"))
    {
        qWarning() << "Failed to initialize QML overlay, continuing without it";
    }
    QmlRenderTarget* overlay = qmlOverlay.get();

    QmlOverlayStage stage;
    if (overlay->isInitialized())
    {
        stage = setupQmlOverlay(overlay->getOgreTexture(), overlay->width(), overlay->height());
    }

    ctx.setResizeHandler(
        [overlay, stage](int w, int h)
        {
            if (overlay->isInitialized())
            {
                overlay->resize(w, h);
                resizeQmlOverlay(stage, overlay->getOgreTexture(), w, h);
            }
        });

    OrbitInput input;
    input.setUiHitTest([overlay](float x, float y) { return overlay->wantsMouse(x, y); });
    input.setRotateHandler([&controls](float pitch, float yaw) { controls.rotateBy(pitch, yaw); });
    ctx.addInputListener(&input);

    QmlInputForwarder qmlInput(overlay);
    ctx.addInputListener(&qmlInput);

    // Answer KWin's _NET_WM_SYNC_REQUEST if the Qt host is in play: Qt only drives
    // the window's XSync counter from the QWidget paint path, which a bare QWindow
    // does not have (see PLAN.md §14 - the first drag-resize stall is still
    // unresolved). optional (not a local in the block): the installed filter must
    // outlive the event loop and still be destroyed before `app` is.
    std::optional<XcbSyncAck> syncAck;
    if constexpr (kQtWindow)
    {
        syncAck.emplace(static_cast<unsigned>(ctx.nativeWindow()->winId()));
        app.installNativeEventFilter(&*syncAck);
    }
    else
    {
        // Bites ignores SDL_WINDOWEVENT_CLOSE, and SDL only posts SDL_QUIT once the
        // last window is *destroyed* - which never happens here, so the window's
        // close button would do nothing at all. Treat the WM's close request as
        // "quit the app". The watch runs on this thread inside ctx.pollEvents().
        SDL_AddEventWatch(
            [](void*, SDL_Event* e) -> int {
                if (e->type == SDL_WINDOWEVENT && e->window.event == SDL_WINDOWEVENT_CLOSE)
                    QMetaObject::invokeMethod(QCoreApplication::instance(), &QCoreApplication::quit, Qt::QueuedConnection);
                return 0;
            },
            nullptr);
    }

    QTimer renderTimer;
    QObject::connect(&renderTimer, &QTimer::timeout,
                     [overlay, root, &ctx]
                     {
                         // SDL has no Qt event loop feeding it, so its input, resize and close
                         // events have to be pumped here; the Qt host's pump is a no-op.
                         ctx.pumpWindowEvents();

                         // A quit request that Bites understands (SDL_QUIT, Qt's QEvent::Quit,
                         // its config dialog buttons) ends up as Root::queueEndRendering(). We
                         // drive frames from this timer instead of Root::startRendering(), so
                         // nothing else looks at that flag.
                         if (root->endRenderingQueued())
                         {
                             qInfo() << "Render loop ended by a quit request, quitting";
                             QCoreApplication::quit();
                             return;
                         }

                         overlay->renderIfDirty();

                         overlay->activateOgreContext();
                         if (!root->renderOneFrame())
                         {
                             // Ogre says the render system is gone (window destroyed, context
                             // lost, ...). Calling it again would only walk a half-dead engine,
                             // so end the loop instead of spinning on it.
                             qWarning() << "Ogre render system shut down, quitting";
                             QCoreApplication::quit();
                         }
                     });
    renderTimer.start(16);

    const int status = QGuiApplication::exec();

    // Ordered teardown. The resize handler lives in ctx, which is destroyed after
    // these locals, so it can still fire while the overlay is already gone:
    // unregister first, then destroy the overlay.
    renderTimer.stop();
    ctx.setResizeHandler(nullptr);
    qmlOverlay.reset();

    return status;
}

int main(int argc, char* argv[])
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

    // Read the configuration before Ogre comes up, so --help does not start the engine.
    const AppSettings settings = settingsFromCommandLine(app);

    const QString windowing = settings.windowing.trimmed().toLower();
    if (windowing != QLatin1String("qt") && windowing != QLatin1String("sdl"))
    {
        qCritical().noquote() << "Unknown windowing backend" << settings.windowing << "- use qt or sdl.";
        return 1;
    }

    if (windowing == QLatin1String("sdl"))
    {
        // SDL makes its own window and pumps its own events, so this host also
        // covers desktops Ogre cannot open a display on (see the platform check in
        // runApp). SDL2 would pick Wayland on a Wayland session, but this Ogre
        // build's GL plugins only have X11 windowing and Bites' SDL path only
        // forwards an X11 window handle (PLAN.md §12), so stay on X11 unless the
        // user picked a driver.
        if (qEnvironmentVariableIsEmpty("SDL_VIDEODRIVER"))
            qputenv("SDL_VIDEODRIVER", "x11");

        QmlApplicationContextSdl ctx("OgreQmlProto");
        return runApp(ctx, settings, app);
    }

    QmlApplicationContext ctx("OgreQmlProto");
    return runApp(ctx, settings, app);
}
