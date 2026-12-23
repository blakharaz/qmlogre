#pragma once

#include "QmlOverlayHost.h"

#include <OgreApplicationContext.h>
#include <OgreApplicationContextQt.h>

#include <QDebug>
#include <QObject>
#include <QPointF>
#include <QString>
#include <QStringList>
#include <QWindow>

#include <functional>
#include <optional>
#include <type_traits>

namespace Ogre
{
    class RenderSystem;
    class Root;
} // namespace Ogre

/// @internal Implemented in QmlOverlayApplication.cpp, so that neither SDL nor X11
/// headers, nor the details of the two host workarounds, reach whoever includes this.
void installSdlCloseWatch();
void installXcbSyncAck(const QWindow* window);
void installSwapchainLogFilter();
Ogre::RenderSystem* findRenderSystem(Ogre::Root* root, const QString& requested, QStringList& matches);
/// @internal Reports a --renderer= request findRenderSystem() could not resolve:
/// the partial matches it collected, or - when nothing matched at all - every
/// available system, so the log answers "what could I have typed?".
void reportUnknownRenderer(const QString& renderer, QStringList& matches, Ogre::Root* root);
/// Re-describes the render window to the render system at the framebuffer's
/// physical size (Qt host; see `windowResized` and PLAN.md §19).
void resizeOgreWindowToPixels(Ogre::RenderWindow* win, const QWindow* qtWindow, qreal dpr);
/// @internal Installs the Qt primary-window event watch on the application
/// object. It reports QEvent::DevicePixelRatioChange (which Bites' filter does
/// not forward) and the raw fractional pointer position (before Bites rounds
/// QMouseEvent::x()/y() to int). Installed after Bites installed its own filter
/// so the reverse-order filter list runs this one first. Returns the filter
/// object for uninstallQtPrimaryWindowWatch().
QObject* installQtPrimaryWindowWatch(QWindow* primary, std::function<void()> onGeometryChanged,
                                     std::function<void(const QPointF&)> onPointerPosition);
void uninstallQtPrimaryWindowWatch(QObject* watch);

/// Fills an omitted per-window VSync parameter from the application's default;
/// an explicit "vsync" miscParam from the caller keeps priority.
inline void applyDefaultVSyncParameter(Ogre::NameValuePairList& miscParams, bool vsyncOn)
{
    if (!miscParams.contains("vsync"))
        miscParams["vsync"] = vsyncOn ? "true" : "false";
}

/// Bites application context with a QML overlay on top - the "new Bite" of
/// PLAN.md §13.
///
/// On top of plain Bites it does everything a QML overlay needs the host to do:
///  - picks the render system (`setRenderer`), and refuses one the overlay cannot
///    work with before a window is created;
///  - starts the window at the QML design size instead of the render system's
///    video mode, and follows `windowResized` with the overlay and its panel;
///  - after setup(): creates the overlay, its panel and the input forwarder, and
///    runs the frame loop (QML only when it asked for a frame, then Ogre);
///  - works around two host quirks: KWin's `_NET_WM_SYNC_REQUEST` on the Qt/X11
///    host (PLAN.md §14) and SDL's ignored close request.
///
/// What stays with the application: the scene itself (override `createScene`), the
/// media it uses (override `locateResources`/`loadResources`), its own input
/// listeners, and `attachSceneManager` for every scene manager that should draw the
/// overlay.
///
/// Note on ending the application: `shutdownOverlay()` first (the QML engine dies
/// with the objects the application exposed to it still alive), and beware that
/// Bites' `closeApp()` additionally calls `Root::saveConfig()` - which writes the
/// render system of the current run into ogre.cfg, so an application whose renderer
/// choice is a per-run override should end with `shutdown()` instead.
///
/// Both Bites desktop hosts are supported; the aliases below are what an
/// application usually derives from.
template <typename Base> class QmlOverlayApplicationT : public Base
{
public:
    /// True when this host's window is a QWindow (Bites' Qt host), which decides
    /// the native-window access and the host-specific workarounds.
    static constexpr bool kQtWindow = std::is_base_of_v<OgreBites::ApplicationContextQt, Base>;

    explicit QmlOverlayApplicationT(const Ogre::String& appName = Ogre::String("OgreQmlApp")) : Base(appName)
    {
        // The frame loop is ours (a timer on the application's event loop), so Bites
        // must not run its own; without this the Qt host would also pump its events
        // twice per frame.
        if constexpr (kQtWindow)
            this->useQtEventLoop(true);
    }

    ~QmlOverlayApplicationT() override
    {
        uninstallQtPrimaryWindowWatch(mQtWatch);
        mQtWatch = nullptr;
        // Unhook the overlay's input listener before the base takes the window down:
        // Bites dispatches to its listener list, and the forwarder dies with the host.
        // Qualified call (not through this->): the listener API is virtual, but the
        // teardown must run at exactly this hierarchy level even if an application
        // overrides it.
        if (!this->mWindows.empty() && mHost.inputForwarder())
            Base::removeInputListener(this->mWindows[0].native, mHost.inputForwarder());

        mHost.shutdown();
    }

    // --- configuration, before initApp() ----------------------------------

    /// QML source: file name, Qt resource path (":/overlay.qml") or URL.
    void setQmlSource(const QString& source)
    {
        mHost.setQmlSource(source);
    }

    /// The size the QML layout was designed for; also the initial window size.
    void setDesignSize(int w, int h)
    {
        mHost.setDesignSize(w, h);
    }

    /// How the UI scales with the window: "none" (reflow, fixed text), "area",
    /// "width" or "height".
    void setUiScaleMode(const QString& mode)
    {
        mHost.setUiScaleMode(mode);
    }

    /// Opt in to assuming the OpenGL backend for a render system the component has
    /// no backend for; without it such a run logs the reason and runs without overlay.
    void setBackendFallback(BackendFallback fallback)
    {
        mHost.setBackendFallback(fallback);
    }

    /// Asks for the zero-copy overlay path (see QmlOverlayHost::setRenderPath).
    void setRenderPath(OverlayRenderPath path)
    {
        mHost.setRenderPath(path);
    }

    /// Per-device input ownership (issue #60). Callable before initApp() or at
    /// runtime: false hands the device to the scene while the overlay keeps
    /// drawing. Scene key/mouse listeners still get every event - only QML
    /// delivery and the overlay's mouse hit test are gated.
    void setUiMouseEnabled(bool on)
    {
        mHost.setUiMouseEnabled(on);
    }
    bool uiMouseEnabled() const
    {
        return mHost.uiMouseEnabled();
    }
    void setUiKeysEnabled(bool on)
    {
        mHost.setUiKeysEnabled(on);
    }
    bool uiKeysEnabled() const
    {
        return mHost.uiKeysEnabled();
    }

    /// Exposes a QObject to the QML file under `name`.
    void addContextObject(const QString& name, QObject* object)
    {
        mHost.addContextObject(name, object);
    }

    /// Render system to use instead of what ogre.cfg remembers: an exact Ogre name
    /// or a fragment matching exactly one. A name that matches nothing fails
    /// startup - silently keeping the default would hide the typo.
    void setRenderer(const QString& name)
    {
        mRenderer = name;
    }

    /// Window VSync as a *creation* parameter (the "vsync" miscParam every supported
    /// render system honors). Ogre's Vulkan RS has no working runtime toggle - its
    /// RenderWindow::setVSyncEnabled is the base no-op - so this is the only way to
    /// lift the 60 Hz present cap there (the demo's Tick 120 needs --no-vsync on it).
    void setVSyncEnabled(bool on)
    {
        mVSyncOn = on;
    }

    /// True when startup was rejected (bad renderer name, or an unsupported render
    /// system); the caller should then exit without touching the window.
    bool configFailed() const
    {
        return mConfigFailed;
    }

    // --- after initApp() --------------------------------------------------

    /// The overlay's render target: nullptr before setup() ran, or if the overlay
    /// could not be created.
    QmlRenderTarget* overlay() const
    {
        return mHost.overlay();
    }

    /// The window's device pixel ratio as the component last saw it (the Qt
    /// host reads it from the QWindow, the SDL host is always 1). Independent
    /// of the overlay's applied ratio: a rejected overlay resize leaves it at
    /// the window's ratio, which is the space scene input coordinates live in.
    /// Applications whose own listeners convert event coordinates need it
    /// (issue #64).
    qreal devicePixelRatio() const
    {
        return mWindowDpr;
    }

    /// The primary window's last mouse position as Qt delivered it, in
    /// fractional window-logical pixels (Qt host). Bites forwards
    /// QMouseEvent::x()/y(), which Qt rounds to int; scaling that rounded value
    /// by a fractional DPR can land on the wrong physical pixel or one past the
    /// window edge, so scene picking uses this exact position instead. Unused
    /// on the SDL host, whose deltas and coordinates are already exact.
    QPointF pointerPosition() const
    {
        return mPointerPosition;
    }

    /// True when an interactive QML control is under this window position - what a
    /// camera controller should check so dragging the UI does not move the scene.
    bool wantsMouse(float x, float y) const
    {
        return mHost.wantsMouse(x, y);
    }

    /// Draws the overlay in `smgr` (see QmlOverlayHost::attachSceneManager).
    void attachSceneManager(Ogre::SceneManager* smgr)
    {
        mHost.attachSceneManager(smgr, this->getOverlaySystem());
    }

    /// Stops drawing in `smgr` and drops the host's link to it (see
    /// QmlOverlayHost::detachSceneManager); call before destroying a scene manager
    /// the host outlives.
    void detachSceneManager(Ogre::SceneManager* smgr)
    {
        mHost.detachSceneManager(smgr);
    }

    /// Renders QML (when dirty) + Ogre every `intervalMs`, pumping the host's
    /// events first.
    void startRenderLoop(std::optional<int> intervalMs = std::nullopt)
    {
        // SDL has no Qt event loop feeding it, so its input, resize and close
        // events have to be pumped here; Qt pumps its own on the loop the frame
        // timer lives on.
        if constexpr (kQtWindow)
            mHost.startRenderLoop(this->getRoot(), nullptr, intervalMs);
        else
            mHost.startRenderLoop(this->getRoot(), [this] { this->pollEvents(); }, intervalMs);
    }

    void stopRenderLoop()
    {
        mHost.stopRenderLoop();
    }

    /// Takes the overlay down: frame loop, panel, render target, and the input
    /// listener the component registered. Idempotent, and called by the destructor
    /// - but an application whose own objects are exposed to QML should call it
    /// while they are still alive, because destroying the QML engine can evaluate
    /// bindings against them.
    void shutdownOverlay()
    {
        removeWindowInputListener(mHost.inputForwarder());
        mHost.shutdown();
    }

    /// Counterpart of `addInputListener()` for a listener the application
    /// registered itself: Bites' overload needs the native window handle, which only
    /// the context has. Unhook a listener before destroying it.
    void removeWindowInputListener(OgreBites::InputListener* listener)
    {
        if (!this->mWindows.empty() && listener)
            this->removeInputListener(this->mWindows[0].native, listener);
    }

    /// The native Qt window Bites created for the first render window. Only the Qt
    /// host has one: with SDL the handle is an SDL_Window*.
    QWindow* nativeWindow() const
    {
        static_assert(kQtWindow, "nativeWindow() is only available with the Qt host");
        // reinterpret_cast, not static_cast: Bites' NativeWindowType is SDL_Window*
        // in this build regardless of host, while the Qt host stores a QWindow*
        // there - no static cast between them is valid.
        return this->mWindows.empty() ? nullptr : reinterpret_cast<QWindow*>(this->mWindows[0].native); // NOSONAR
    }

    /// The overlay pieces, for an application that wants to drive them itself.
    QmlOverlayHost& host()
    {
        return mHost;
    }

    // --- Bites overrides --------------------------------------------------

    // Keep the host's other createWindow overloads (e.g. the QWindow* one on the
    // Qt side) visible: an override in this class would otherwise hide them.
    using Base::createWindow;

    /// The app's own window size: the QML design size. Bites would otherwise use
    /// the render system's "Video Mode", which differs per system (legacy GL
    /// defaults to 320x200, GL3+ to 1024x768), so the window would change size with
    /// --renderer.
    /// NOSONAR on the declaration: S1242 says a base function is hidden, but this is
    /// the Bites virtual (the `override` keyword is compile-enforced proof). The rule
    /// fires because ApplicationContextQt also declares a non-virtual
    /// createWindow(QWindow*) overload, which the analyzer then treats as the whole
    /// name being hidden - see the deliberate shadow below.
    OgreBites::NativeWindowPair createWindow(const Ogre::String& name, uint32_t w = 0, uint32_t h = 0, // NOSONAR
                                             Ogre::NameValuePairList miscParams = Ogre::NameValuePairList()) override
    {
        if (w == 0 && h == 0)
        {
            w = uint32_t(mHost.designWidth());
            h = uint32_t(mHost.designHeight());
        }
        applyDefaultVSyncParameter(miscParams, mVSyncOn);
        return Base::createWindow(name, w, h, std::move(miscParams));
    }

    /// The Qt host's pre-created-window overload (not virtual, so this shadows rather
    /// than overrides): Bites' own createWindow(QWindow*) merges the caller's
    /// miscParams into the render window description, so a window created through it
    /// - an extra window, or a caller that reaches it via `using Base::createWindow` -
    /// would otherwise never see the context VSync default. Shadowing *is* the point
    /// here (hence the NOSONAR for S1242); the base's other overloads stay visible
    /// through the `using` declaration above.
    OgreBites::NativeWindowPair createWindow(QWindow* window, // NOSONAR
                                             Ogre::NameValuePairList miscParams = Ogre::NameValuePairList())
    {
        applyDefaultVSyncParameter(miscParams, mVSyncOn);
        return Base::createWindow(window, std::move(miscParams));
    }

    void windowResized(Ogre::RenderWindow* win) override
    {
        Base::windowResized(win);
        if (!win)
            return;

        if constexpr (kQtWindow)
        {
            // The callback names the render window that resized; match it to
            // its own QWindow. Reading nativeWindow() here would apply the
            // main window's size and ratio to a secondary window.
            const QWindow* qt = qtWindowFor(win);
            const qreal dpr = qt ? qt->devicePixelRatio() : 1.0;
            resizeOgreWindowToPixels(win, qt, dpr);

            // Only the primary render window owns the QML overlay. A secondary
            // window still gets its own viewport re-described above, but must
            // not move the overlay or change its ratio.
            if (win != this->getRenderWindow())
                return;

            // Scene input converts from the window's coordinate space, so this
            // ratio tracks the QWindow even when the overlay resize below fails
            // and the target keeps its old applied ratio.
            mWindowDpr = dpr;

            // HiDPI (issue #64): the Qt host's framebuffer is physical while
            // Bites describes the window and its events in the QWindow's logical
            // pixels (measured, PLAN.md §19). Re-read the ratio (a move to a
            // differently scaled screen changes it), put the render window back
            // at the drawable's physical size, and hand the overlay the logical
            // size and ratio together - one geometry update, so only the final
            // physical extent is allocated.
            if (qt)
                mHost.resize(qt->width(), qt->height(), dpr);
            else
                mHost.resize(int(win->getWidth()), int(win->getHeight()), dpr);
        }
        else if (win == this->getRenderWindow())
            mHost.resize(int(win->getWidth()), int(win->getHeight()));
    }

protected:
    /// Override point: the window, the render system and the resource groups all
    /// exist here, and this runs *before* the QML overlay is created - so objects
    /// exposed to QML can be built from the scene.
    /// Build the scene, register context objects for QML, attach scene managers.
    /// Runs after the window exists and before the QML overlay is created.
    virtual void createScene()
    {
        // Nothing by default: an application with no scene still gets the overlay.
    }

    /// Replaces Bites' restoreConfig()/config-dialog pair when a renderer was
    /// requested; the pair stays in charge otherwise.
    bool oneTimeConfig() override
    {
        // Root's log exists by now and no window has been created yet, so the very
        // first swapchain line is covered too.
        installSwapchainLogFilter();

        if (mRenderer.isEmpty())
        {
            if (!Base::oneTimeConfig())
                return false;
        }
        else
        {
            qInfo().noquote() << "Requested renderer" << mRenderer;
            Ogre::RenderSystem* rs = findRenderSystem(this->getRoot(), mRenderer, mMatches);
            if (!rs)
            {
                ::reportUnknownRenderer(mRenderer, mMatches, this->getRoot());
                mConfigFailed = true;
                return false;
            }

            this->getRoot()->setRenderSystem(rs);
        }

        // Refuse a render system the overlay is known not to work with *before*
        // setup() tries to create a window with it, so the failure is a clear
        // message instead of an Ogre exception or a half-initialised window.
        if (const Ogre::RenderSystem* rs = this->getRoot()->getRenderSystem())
        {
            // Which system the application will actually get: ogre.cfg, the
            // config dialog and a requested name all end up here.
            qInfo().noquote() << "Using render system" << QString::fromStdString(rs->getName()) << "with"
                              << (kQtWindow ? "Qt" : "SDL") << "windowing";

            const QString reason = overlayUnsupportedReason(*rs);
            if (!reason.isEmpty())
            {
                qCritical().noquote() << "Render system" << QString::fromStdString(rs->getName())
                                      << "is not supported:" << reason;
                mConfigFailed = true;
                return false;
            }
        }
        return true;
    }

    /// Bites: Root::initialise(), the window, the resource groups. Then the scene,
    /// then the overlay - and the host-specific workarounds once there is a window.
    void setup() override
    {
        Base::setup();

        if constexpr (kQtWindow)
        {
            // Watch the primary window for ratio-only screen changes (Bites only
            // forwards QEvent::Resize) and for raw fractional pointer positions
            // before Bites' filter rounds and dispatches them. Installed after
            // Base::setup(), which made Bites install its own application filter.
            if (QWindow* qt = nativeWindow())
                mQtWatch = installQtPrimaryWindowWatch(
                    qt,
                    [this]
                    {
                        const QWindow* window = nativeWindow();
                        Ogre::RenderWindow* win = this->getRenderWindow();
                        if (!window || !win)
                            return;
                        const qreal dpr = window->devicePixelRatio();
                        mWindowDpr = dpr;
                        resizeOgreWindowToPixels(win, window, dpr);
                        mHost.resize(window->width(), window->height(), dpr);
                    },
                    [this](const QPointF& position) { mPointerPosition = position; });

            // The device pixel ratio has to reach the host before the overlay is
            // built - its texture and render target are allocated at the
            // physical size from the first frame (issue #64). The render window
            // itself is only re-described afterwards: the overlay reads its
            // logical size from the window during initialize().
            if (const QWindow* qt = nativeWindow())
            {
                mWindowDpr = qt->devicePixelRatio();
                mHost.setDevicePixelRatio(mWindowDpr);
            }
        }

        createScene();

        // The overlay lays out at the window's *logical* size: on the Qt host
        // that is the QWindow's, not the render window's (the latter is
        // physical at DPR > 1 - the Vulkan RS even reports physical pixels
        // before any re-description; issue #64).
        if constexpr (kQtWindow)
        {
            const QWindow* qt = nativeWindow();
            mHost.initialize(
                this->getRenderWindow(), [this](OgreBites::InputListener* listener)
                { this->addInputListener(listener); }, qt ? qt->width() : 0, qt ? qt->height() : 0);
            // QML delivery and the demo's control veto must see the same exact
            // logical point (Bites' event ints are rounded; see PLAN.md §19).
            mHost.setPointerPositionProvider([this] { return mPointerPosition; });
        }
        else
            mHost.initialize(this->getRenderWindow(),
                             [this](OgreBites::InputListener* listener) { this->addInputListener(listener); });

        if constexpr (kQtWindow)
        {
            if (const QWindow* win = nativeWindow())
            {
                resizeOgreWindowToPixels(this->getRenderWindow(), win, mWindowDpr);
                // Answer KWin's _NET_WM_SYNC_REQUEST ourselves: Qt only drives the
                // window's XSync counter from the QWidget paint path, which a bare
                // QWindow does not have, so the first drag-resize would stall for
                // 10 s (PLAN.md §14).
                installXcbSyncAck(win);
            }
        }
        else
        {
            // Bites ignores SDL_WINDOWEVENT_CLOSE, and SDL only posts SDL_QUIT once
            // the last window is *destroyed* - which never happens here, so the
            // window's close button would do nothing at all.
            installSdlCloseWatch();
        }
    }

private:
    /// The QWindow paired with `win` in Bites' window list, or nullptr when the
    /// render window has no Qt native window (secondary windows created through
    /// a non-Qt path on the Qt host, or an unknown handle).
    QWindow* qtWindowFor(Ogre::RenderWindow* win) const
    {
        static_assert(kQtWindow, "qtWindowFor() is only available with the Qt host");
        if (!win)
            return nullptr;
        // NativeWindowType is SDL_Window* in this build; the Qt host stores a QWindow*
        // in the same field.
        for (const auto& pair : this->mWindows)
            if (pair.render == win)
                return reinterpret_cast<QWindow*>(pair.native); // NOSONAR
        return nullptr;
    }

    /// Bites destroys render windows through this hook (shutdown()'s loop and
    /// destroyWindow()). Tear the overlay down while the primary window is still
    /// alive: the backend activates Ogre's context through that window pointer,
    /// and unregistering the input listener needs the native handle too.
    void _destroyWindow(const OgreBites::NativeWindowPair& win) override
    {
        if (!this->mWindows.empty() && win.render == this->mWindows[0].render)
            shutdownOverlay();
        Base::_destroyWindow(win);
    }

    QmlOverlayHost mHost;

    /// Qt host: the raw pointer position from the primary window's event watch,
    /// in fractional window-logical pixels (see pointerPosition()).
    QPointF mPointerPosition;
    /// Qt host: the primary window's last observed device pixel ratio, kept
    /// separate from the overlay's applied ratio (see devicePixelRatio()).
    qreal mWindowDpr = 1.0;
    QObject* mQtWatch = nullptr;

    QString mRenderer;
    bool mVSyncOn = true;
    QStringList mMatches;
    bool mConfigFailed = false;
};

/// The two Bites desktop hosts (PLAN.md §12). Both run the same application class;
/// only event pumping and the native window differ, behind `kQtWindow`.
using QmlOverlayApplication = QmlOverlayApplicationT<OgreBites::ApplicationContextQt>;
using QmlOverlayApplicationSdl = QmlOverlayApplicationT<OgreBites::ApplicationContextSDL>;
