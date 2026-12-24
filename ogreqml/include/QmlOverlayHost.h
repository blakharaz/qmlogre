#pragma once

#include "QmlOverlayPanel.h"
#include "QmlRenderTarget.h"

#include <Ogre.h>

#include <QHash>
#include <QMetaObject>
#include <QObject>
#include <QSize>
#include <QString>
#include <QTimer>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace Ogre
{
    class OverlaySystem;
}
namespace OgreBites
{
    class InputListener;
}

class QmlInputForwarder; // internal, defined in the .cpp

/// The windowing-host-independent half of a QML overlay application (PLAN.md §13):
/// the QML render target, the panel that draws it, the input forwarder, the frame
/// loop, and the plumbing that keeps them in step across a resize.
///
/// `QmlOverlayApplication` is the thin Bites adapter over this. An application with
/// its own window host or render loop can use the host directly - all it has to
/// supply is where input listeners get registered, and how its events get pumped.
class QmlOverlayHost
{
public:
    using AddInputListener = std::function<void(OgreBites::InputListener*)>;

    QmlOverlayHost();
    ~QmlOverlayHost();

    /// Every set* below has to happen before initialize().

    /// QML source: file name, Qt resource path (":/overlay.qml") or URL.
    void setQmlSource(const QString& source)
    {
        mQmlSource = source;
    }

    /// The size the QML layout was designed for, and the natural initial window
    /// size for the host. Defaults to 1024x768.
    void setDesignSize(int w, int h)
    {
        mDesign = QSize(w, h);
    }
    int designWidth() const
    {
        return mDesign.width();
    }
    int designHeight() const
    {
        return mDesign.height();
    }

    /// "none" (reflow, fixed text) | "area" | "width" | "height".
    void setUiScaleMode(const QString& mode)
    {
        mUiScaleMode = mode;
    }

    /// The window's device pixel ratio (issue #64): the overlay's texture and
    /// render target follow it (physical pixels) while the QML layout and the
    /// forwarded input stay at the window's own size. Callable before
    /// initialize() or mid-run; the host caches it and applies it to a live
    /// target immediately. 1 is the default - the ratio arrives from the
    /// windowing host, which is the only side that can know it.
    void setDevicePixelRatio(qreal dpr);
    qreal devicePixelRatio() const
    {
        return mDpr;
    }

    /// Exact pointer position for forwarded mouse events (fractional window-logical
    /// pixels); see QmlRenderTarget::setPointerPositionProvider(). Call after
    /// initialize() while the overlay is live (ignored when there is no target).
    void setPointerPositionProvider(std::function<QPointF()> position);

    /// What to do with a render system the component has no backend for: by default
    /// the overlay stays off with a clear message, `BackendFallback::Gl` assumes the
    /// OpenGL backend so an untested renderer can be tried out.
    void setBackendFallback(BackendFallback fallback)
    {
        mBackendFallback = fallback;
    }

    /// Asks for the zero-copy path (the scene graph draws into the Ogre texture
    /// itself). A request, not a promise: only Ogre's Vulkan render system can share
    /// one device with Qt, and every step back to the readback path is logged.
    void setRenderPath(OverlayRenderPath path)
    {
        mRenderPath = path;
    }

    /// Exposes a QObject to the QML file under `name` (the control bridge).
    void addContextObject(const QString& name, QObject* object)
    {
        mContextObjects.insert(name, object);
    }

    /// Per-device input ownership, callable before initialize() *or* while the
    /// loop is running (issue #60). The host caches the state and applies it to
    /// a live target immediately. Scene listeners are unaffected either way.
    void setUiMouseEnabled(bool on);
    bool uiMouseEnabled() const
    {
        return mUiMouseEnabled;
    }
    void setUiKeysEnabled(bool on);
    bool uiKeysEnabled() const
    {
        return mUiKeysEnabled;
    }

    /// Creates the render target and the panel drawing its texture, applies the
    /// graphics API the Qt Quick scene graph has to use (a global setting, so it
    /// must be set here, before any other QQuickWindow exists), and registers the
    /// input forwarder through `addInputListener`.
    ///
    /// `winW`/`winH` are the window's logical size - pass them when the render
    /// window does not report logical pixels at DPR > 1 (Qt host with the app
    /// adapter, Vulkan RS; see QmlRenderTarget::initialize).
    ///
    /// Returns false when the overlay could not be created. The host can carry on
    /// without it - renderFrame() still renders the scene. A second call while the
    /// overlay is live is rejected: call shutdown() first (the application then has
    /// to unregister the old input forwarder before re-registering the new one).
    bool initialize(Ogre::RenderWindow* win, const AddInputListener& addInputListener, int winW = 0, int winH = 0);

    /// The overlay is drawn by the `OverlaySystem` render-queue listener, and Bites
    /// registers that on its internal dummy scene only. Every scene manager that
    /// should show the overlay has to be attached here; forgetting it is the
    /// "texture has content but nothing is drawn" failure.
    ///
    /// The host stores the raw scene-manager pointer. If a scene manager can be
    /// destroyed while the host outlives it (a scene switch, or `Ogre::Root::shutdown()`
    /// before host destruction), call detachSceneManager() first; shutdown() only
    /// dereferences managers Ogre's Root still owns while initialized, and skips the
    /// rest (including after `Root::shutdown()` cleared the scene-manager registry).
    void attachSceneManager(Ogre::SceneManager* smgr, Ogre::OverlaySystem* overlaySystem);

    /// Removes the overlay listener from `smgr` (when it is still alive) and drops
    /// the stored link. Call before destroying a scene manager the host was
    /// attached to while the host outlives it. Safe to call for an unknown or
    /// already-detached pointer.
    void detachSceneManager(Ogre::SceneManager* smgr);

    /// Window geometry changed (in the window's own - logical - pixels, the same
    /// space the Bites input arrives in): re-layout the QML and re-map the panel.
    void resize(int w, int h);
    /// Logical window size and device pixel ratio changed together: apply both
    /// in one step so the render target allocates only for the final geometry.
    /// Also updates the cached ratio for a host whose overlay is not live yet.
    void resize(int w, int h, qreal dpr);

    /// One frame: the QML scene when it asked for one, then Ogre. Ends the
    /// application when the render system goes away (renderOneFrame() -> false).
    /// With a separate overlay pump interval (> 0) the QML half is not done
    /// here - the pump timer did it on its own rate and this only draws the
    /// latest texture (see setOverlayPumpInterval).
    void renderFrame(Ogre::Root* root);

    /// renderFrame() every `intervalMs`, after `pollHostEvents` (SDL has no Qt
    /// event loop feeding it, so its input, resize and close events need pumping).
    /// Warns when no scene manager was attached, because that is otherwise silent.
    /// `intervalMs` is optional: when supplied it is explicit and wins; when
    /// omitted the rate pinned by setRenderLoopInterval() is used, else 16 ms.
    void startRenderLoop(Ogre::Root* root, std::function<void()> pollHostEvents,
                         std::optional<int> intervalMs = std::nullopt);
    void stopRenderLoop();

    /// Re-rate the running loop (8 ms targets 120 fps instead of the 16 ms/60).
    /// Before startRenderLoop() this pins the rate used when no explicit
    /// interval is supplied. 0 clears the pin; a running timer is left alone
    /// rather than re-armed with a zero delay, and takes effect on restart.
    void setRenderLoopInterval(int intervalMs);

    /// Decouples the overlay's render rate (the QQuickRenderControl pump and the
    /// texture upload) from the scene loop's. 0 (the default) pumps inside every
    /// renderFrame() - the single shared loop. > 0 pumps on a second timer at
    /// `ms`, so the UI can run at 30 Hz while the scene runs at 120, or the
    /// reverse. Both timers still fire on this object's thread. For a dedicated
    /// GL backend, scene-graph rendering is serialized on its worker and the
    /// host only uploads published CPU slots; Vulkan direct/readback keeps the
    /// existing synchronous serialization. Callable at any time:
    /// before startRenderLoop() it only stores the rate, during the loop it
    /// starts/stops the pump timer immediately.
    void setOverlayPumpInterval(int ms);

    /// True when an interactive QML control is under this window position - what a
    /// scene camera controller checks so dragging the UI does not orbit the scene.
    bool wantsMouse(float x, float y) const;

    /// The overlay, or nullptr before initialize() and after shutdown().
    QmlRenderTarget* overlay() const
    {
        return mTarget.get();
    }

    /// The input listener registered with the host, so the host can unregister it.
    OgreBites::InputListener* inputForwarder() const;

    /// Panel first (its material samples the texture), then the render target.
    /// Idempotent; the destructor calls it too.
    void shutdown();

private:
    struct SceneManagerLink
    {
        Ogre::SceneManager* smgr = nullptr;
        Ogre::OverlaySystem* system = nullptr;
    };

    std::unique_ptr<QmlRenderTarget> mTarget;
    std::unique_ptr<QmlInputForwarder> mForwarder;
    QmlOverlayPanel mPanel;
    QTimer mTimer;
    QMetaObject::Connection mFrameConnection;
    QTimer mPumpTimer;
    QMetaObject::Connection mPumpConnection;
    int mOverlayPumpInterval = 0;
    /// nullopt = not pinned; setRenderLoopInterval() stores the requested rate
    /// so it survives a later startRenderLoop() that supplies no explicit rate.
    std::optional<int> mPinnedIntervalMs;
    std::function<void()> mPollHostEvents;

    /// Starts or stops mPumpTimer to match setOverlayPumpInterval() and whether
    /// the frame loop is running (the pump only ever runs with the loop).
    void applyPumpTimer();
    /// Mirrors the target's committed geometry (cached ratio plus panel texture
    /// and UVs) after any applied resize, including a deferred direct resize.
    void syncGeometryFromTarget();
    std::vector<SceneManagerLink> mSceneManagers;

    QString mQmlSource;
    QString mUiScaleMode = QStringLiteral("none");
    QHash<QString, QObject*> mContextObjects;
    /// The design size, see setDesignSize().
    QSize mDesign{1024, 768};
    BackendFallback mBackendFallback = BackendFallback::None;
    OverlayRenderPath mRenderPath = OverlayRenderPath::Readback;
    bool mUiMouseEnabled = true;
    bool mUiKeysEnabled = true;
    /// Cached device pixel ratio, see setDevicePixelRatio(); 1 = no scaling.
    qreal mDpr = 1.0;
};
