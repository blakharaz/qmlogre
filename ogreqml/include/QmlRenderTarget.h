#pragma once

#include "OverlayBackend.h"

#include <QEvent>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QPointF>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickRenderControl>
#include <QQuickRenderTarget>
#include <QQuickWindow>
#include <QSize>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include <Ogre.h>
#include <OgreInput.h>

class HeldPressEvents; // internal seam, defined in ogreqml/src/HeldPressEvents.h

// Field/method counts (S1820/S1448): this class is one overlay's state hub - the
// fields are the three resource groups (Ogre texture, Qt Quick view, backend) and
// the methods are mostly their accessors. Splitting to satisfy the metric would
// scatter the measured teardown and resize order across objects, so the size is
// kept and deliberately accepted here.
class QmlRenderTarget : public QObject // NOSONAR
{
    Q_OBJECT
public:
    /// `fallback` decides what an unknown render system does: by default the overlay
    /// stays off with a clear message; BackendFallback::Gl assumes the OpenGL backend
    /// (the only way to try the component on a renderer it has no backend for).
    ///
    /// `path` asks for the zero-copy path (the scene graph draws into the Ogre texture
    /// itself). It is a request, not a promise: only Ogre's Vulkan render system can
    /// share one device with Qt, and the overlay follows whatever the backend actually
    /// is (`OverlayBackend::isDirect()`).
    explicit QmlRenderTarget(Ogre::RenderWindow* win, BackendFallback fallback = BackendFallback::None,
                             OverlayRenderPath path = OverlayRenderPath::Readback);
    ~QmlRenderTarget() override;

    /// Graphics API the chosen backend needs, for the global
    /// QQuickWindow::setGraphicsApi(). Must be applied before initialize() (and
    /// before any other QQuickWindow exists).
    QSGRendererInterface::GraphicsApi graphicsApi() const;

    /// Build the overlay: backend + Qt resources, the QML component, and the
    /// Ogre texture it feeds. `winW`/`winH` are the window's **logical** size -
    /// the size the QML layout and the forwarded input work in. Pass them when
    /// the render window does not report logical pixels (the Qt host's window
    /// is re-described in physical ones at DPR > 1, and the Vulkan RS already
    /// reports the physical surface extent); without them the current window
    /// extent is used, which is right while both spaces coincide.
    bool initialize(const QString& qmlFile, int winW = 0, int winH = 0);
    /// The per-frame entry point: renders the QML scene into the FBO and copies
    /// it into the Ogre texture, but only when the scene graph actually asked
    /// for a new frame (see mDirty). Cheap to call every timer tick.
    void renderIfDirty();

    /// Uploads the newest frame published by a dedicated-thread backend without
    /// requesting another QML render. The host calls this on every scene frame,
    /// and renderIfDirty() also calls it on a separate overlay-pump tick; it is
    /// a no-op for the synchronous and direct paths.
    void uploadPendingFrame();

    /// True when Qt Quick's GL context, QRhi, sync/render and readback run on a
    /// dedicated render thread; the window and QML item tree stay on this thread.
    bool isThreaded() const
    {
        return mBackend && mBackend->usesDedicatedThread();
    }

    /// Overlay frames actually produced (scene-graph render plus upload or
    /// direct handover). Never resets; callers derive rates from deltas. Counted
    /// per pumped frame, so a separate overlay pump interval (see
    /// QmlOverlayHost::setOverlayPumpInterval) shows up here as its own rate.
    unsigned long long overlayFrames() const
    {
        return mOverlayFrames;
    }

    void resize(int w, int h);
    /// Re-describes the window's logical size *and* device pixel ratio as one
    /// geometry change, so only the final physical extent drives texture/target
    /// allocation (a simultaneous DPR + size change must not allocate an
    /// intermediate extent first).
    void resize(int w, int h, qreal dpr);

    /// True when an interactive Qt Quick control is under this window position.
    /// The position is a Bites event coordinate (window logical pixels, measured
    /// per host in PLAN.md §19) - the same space the QML layout and the
    /// forwarded input live in. Used to keep scene-orbiting and UI handling from
    /// fighting; always false while the mouse belongs to the scene.
    bool wantsMouse(float x, float y) const;

    /// How the QML UI scales with the window: "none" (fixed pixel design),
    /// "area", "width" or "height". Must be set before initialize(); it is
    /// handed to the QML file as part of the "overlayConfig" context property.
    void setUiScaleMode(const QString& mode)
    {
        mUiScaleMode = mode;
    }
    QString uiScaleMode() const
    {
        return mUiScaleMode;
    }

    /// The size the QML layout was designed for, handed to the QML file as
    /// `overlayConfig.designWidth/Height`; the "area"/"width"/"height" scale modes
    /// are all relative to it. Must be set before initialize().
    void setDesignSize(int w, int h)
    {
        mDesignW = w;
        mDesignH = h;
    }
    int designWidth() const
    {
        return mDesignW;
    }
    int designHeight() const
    {
        return mDesignH;
    }

    Ogre::TexturePtr getOgreTexture() const
    {
        return mTexture;
    }
    bool isInitialized() const
    {
        return mInitialized;
    }

    /// True when the readback leaves the overlay texture's rows in GL's native
    /// bottom-up order (no flip in the copy path at all), so the panel has to
    /// sample the region with inverted V. False for top-down backends.
    bool textureIsBottomUp() const
    {
        return mBackend && mBackend->readbackIsBottomUp();
    }

    /// True when the scene graph draws into the Ogre texture itself (zero-copy), so
    /// there is no readback, no upload and the texture is exactly the window.
    bool isDirect() const
    {
        return mBackend && mBackend->isDirect();
    }

    /// The overlay's current size in the QML layout / input space (window
    /// logical pixels; at devicePixelRatio > 1 the render target and texture are
    /// larger, see pixelWidth()/pixelHeight()). Valid after initialize();
    /// follows resize().
    int width() const
    {
        return mWidth;
    }
    int height() const
    {
        return mHeight;
    }

    /// The physical size the render target and the Ogre texture work at: the
    /// window size times the device pixel ratio, rounded to the framebuffer
    /// (HiDpiScaling.h; issue #64). Equals width()/height() at ratio 1.
    int pixelWidth() const
    {
        return mPixelW;
    }
    int pixelHeight() const
    {
        return mPixelH;
    }

    /// The window's device pixel ratio: 1 (the default) keeps every space
    /// identical; > 1 renders the QML scene at `ratio x` the layout size, so the
    /// overlay is physically right-sized and the text crisp on HiDPI displays.
    /// The host supplies it from its own window (the component never inspects
    /// the platform window); callable before initialize() or mid-run - a change
    /// updates the target's ratio and, when the physical extent moves, re-runs
    /// the resize with the new geometry.
    void setDevicePixelRatio(qreal dpr);
    qreal devicePixelRatio() const
    {
        return mDpr;
    }

    /// Look up a QML item by its objectName (used to wire controls from C++).
    QQuickItem* itemByName(const QString& objectName) const;

    /// Exposes a C++ object to the QML file under the given name, e.g. the
    /// "sceneControls" bridge behind the sliders. Must be set before
    /// initialize(); the overlay keeps ownership with the caller.
    void setContextObject(const QString& name, QObject* object)
    {
        mContextObjects[name] = object;
    }

    /// Makes Ogre's context current for texture access. False when the backend
    /// cannot provide one (e.g. GL fallback on a non-GL render system); callers
    /// must then skip allocation/upload instead of writing through no context.
    bool activateOgreContext();

    /// Per-device input ownership (issue #60). Both default to true - today's
    /// behaviour. Callable at any time, before initialize() or mid-run:
    /// turning the mouse off stops mouse delivery and makes wantsMouse() false
    /// everywhere (the scene owns drags even over the panels); turning the
    /// keyboard off stops key delivery to QML. Scene listeners always receive
    /// every event either way - Bites ignores listener return values.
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

    // Input forwarding. Event positions are window logical pixels, like
    // wantsMouse(); the Quick window carries the device pixel ratio, so they
    // need no rescale on the way in (measured per host, PLAN.md §19).
    //
    /// Exact pointer position for the event being forwarded, in fractional
    /// window-logical pixels. Bites' Qt bridge rounds QMouseEvent::position() to
    /// ints; when the host can supply the unrounded position, forwarding and
    /// wantsMouse() then evaluate the same logical point. Unset falls back to the
    /// event's integer x/y (exact on the SDL host, ratio 1).
    void setPointerPositionProvider(std::function<QPointF()> position)
    {
        mPointerPosition = std::move(position);
    }
    bool mousePressed(const OgreBites::MouseButtonEvent& evt);
    bool mouseReleased(const OgreBites::MouseButtonEvent& evt);
    bool mouseMoved(const OgreBites::MouseMotionEvent& evt) const;
    bool keyPressed(const OgreBites::KeyboardEvent& evt) const;
    bool keyReleased(const OgreBites::KeyboardEvent& evt) const;

signals:
    /// Emitted after a live geometry request was applied (including a direct
    /// resize replayed once a pending texture retirement cleared), so the host
    /// can keep its cached ratio and panel mapping in step.
    void geometryApplied();

private:
    /// The two Ogre-texture allocation halves of initialize(): direct mode wants
    /// exactly the window's physical extent before the scene graph is pointed at
    /// it; readback wants the grow-only blit target, big enough for any window
    /// on this screen. Each reports its own failure and returns false.
    bool allocateDirectTexture();
    bool allocateReadbackTexture();

    /// Hands an input event (mouse or key) to the Quick window, see the
    /// definition for why synchronous delivery is required. The event is
    /// borrowed, not owned.
    void deliverToQuick(QEvent& evt) const;
    /// Shared conversion + gated delivery for both key ends; returns false
    /// when the event was not handed to Quick (off switch, unknown sym).
    bool deliverKeyEvent(const OgreBites::KeyboardEvent& evt, QEvent::Type type) const;

    /// The logical point Bites' integer event should be delivered at: the exact
    /// host pointer when available, otherwise the event ints.
    QPointF eventPosition(int x, int y) const;

    /// The two halves of a QML frame; only renderIfDirty() calls them, so the
    /// readback can never run against an FBO that was not just redrawn. Each
    /// returns false when its half did not run at all (no resources, or the
    /// context switch failed); a readback the backend itself rejects is reported
    /// by the backend.
    bool render();
    bool updateOgreTexture();

    /// Executes fn on the backend's owning thread, waiting when a result is
    /// needed. The default backend runs it inline; the GL backend queues it to
    /// its worker. Keeping this behind OverlayBackend keeps QmlRenderTarget free
    /// of QOpenGL and driver includes.
    bool runOnRenderThread(const std::function<void()>& fn) const;
    bool postToRenderThread(const std::function<void()>& fn) const;

    /// Set by QQuickRenderControl::renderRequested/sceneChanged.
    void markDirty()
    {
        mDirty = true;
    }

    /// Backend create + QQuickRenderControl/QQuickWindow setup around it.
    bool createQuickResources();
    /// Creates the QML engine/component and root item on the GUI thread.
    bool createQmlRootObject(const QString& qmlFile);
    /// Recreates the backend's render target on its owning thread; a null
    /// target means the threaded dispatch or backend resize failed.
    QQuickRenderTarget resizeBackendTarget(int w, int h);
    /// Threaded setup: creates the backend's FBO/QRhi and initializes the
    /// render control on the render thread, with its context current.
    bool initializeSceneGraphOnThread();
    /// Starts one hand-driven frame: polish on this thread, beginFrame+sync
    /// blocking on the render thread, then render/endFrame/readback queued
    /// there. Sets and clears mFrameInFlight around the asynchronous half.
    /// False when the frame could not be started (the caller restores mDirty
    /// so the next pump tick retries).
    bool renderThreadedFrame();
    /// Allocates the Ogre texture at exactly w x h. The caller has to release any
    /// texture it still holds (destroyOgreTexture()); in direct mode it deliberately
    /// keeps the old one alive until the scene graph let go of it.
    bool createOgreTexture(int w, int h);
    /// Grows the Ogre texture only when the window exceeds the current allocation.
    /// Normal resizes never touch the texture, so the panel's sampler is never
    /// rebound - which is what kept the GPU sampling a stale, original-size object.
    /// Grows the persistent texture when needed. False when no Ogre context is
    /// available and the allocation had to be skipped.
    /// Readback path only: direct mode has no UV sub-region, its texture is the window.
    bool ensureOgreTexture(int w, int h);
    /// Direct mode's resize: new texture, new render target, and the old texture only
    /// freed once the scene graph is done with it. `dpr` is the already-normalized
    /// ratio to install, committed only once the resize succeeds. A replay keeps
    /// the pending request until that commit so a recoverable failure can retry.
    void resizeDirect(int w, int h, qreal dpr, bool deferredReplay = false);
    /// Replays the latest pending direct resize once its geometry can be applied
    /// (no retirement pending and the retry budget is not exhausted).
    void replayPendingResize();
    void destroyOgreTexture();
    /// Frees direct-mode textures whose image the scene graph may still reference
    /// until a frame through the replacement was handed over (RenderTargetRules.h).
    void releasePendingTextures();
    /// Frees retired textures once a handed-over frame and a successful queue drain
    /// make them releasable (RenderTargetRules.h); otherwise keeps them pending.
    void releaseRetiredTextures(bool handedOver, bool queueDrained);
    /// Shared implementation of resize()/setDevicePixelRatio(): applies a logical
    /// size and ratio together and only allocates once at the final geometry.
    void applyGeometry(int w, int h, qreal dpr, bool deferredReplay = false);
    /// Drops a pending direct resize and its retry budget after it was applied,
    /// superseded, or committed.
    void clearPendingResize();

    /// Validates mUiScaleMode, warning and falling back to "none" if unknown.
    QString normalizedScaleMode() const;

    Ogre::RenderWindow* mWindow;

    /// The layout in the QML file was designed for this size; see setDesignSize().
    int mDesignW = 1024;
    int mDesignH = 768;

    Ogre::TexturePtr mTexture;
    Ogre::String mTexName;
    /// Direct-mode textures superseded by a resize but not yet safe to free: the
    /// scene graph may still reference their image until a frame rendered through
    /// the replacement was handed over and the queue drained.
    std::vector<Ogre::String> mRetiredTextures;
    /// True after a direct resize was refused because a retirement was still
    /// pending, so the refusal is logged once per blocked resize spell.
    bool mDirectResizeBlocked = false;
    /// Geometry of the latest direct resize waiting to be applied: refused while
    /// a retirement was pending, or left over from a recoverable failure. Kept
    /// until resizeDirect() commits it, so a replay failure can retry
    /// (RenderTargetRules.h).
    struct PendingResize
    {
        int width = 0;
        int height = 0;
        qreal dpr = 1.0;
    };
    std::optional<PendingResize> mPendingResize;
    /// Failed automatic attempts to apply mPendingResize, bounded by
    /// deferredResizeReplayAttempts (RenderTargetRules.h).
    int mPendingResizeFailures = 0;
    /// Allocated texture dimensions; >= mWidth/mHeight and only ever grow.
    int mTexW = 0;
    int mTexH = 0;

    /// The driver-specific half: Qt-side context/surface/render target, readback,
    /// and Ogre's own context. Chosen from the render system Ogre actually uses.
    std::unique_ptr<OverlayBackend> mBackend;

    std::unique_ptr<QQuickRenderControl> mRenderControl;
    std::unique_ptr<QQuickWindow> mQuickWindow;
    std::unique_ptr<QQmlEngine> mQmlEngine;
    /// Explicitly owned: QQmlComponent(QQmlEngine*) does not parent it.
    std::unique_ptr<QQmlComponent> mQmlComponent;
    std::unique_ptr<QObject> mRootObject;

    int mWidth = 0;
    int mHeight = 0;
    /// The physical size last applied to target and texture (HiDpiScaling.h).
    int mPixelW = 0;
    int mPixelH = 0;
    /// The window's device pixel ratio, see setDevicePixelRatio(); 1 = no scaling.
    qreal mDpr = 1.0;
    bool mInitialized = false;

    /// Set whenever the scene graph needs a new frame (Qt's
    /// QQuickRenderControl::renderRequested/sceneChanged) and after a resize.
    /// renderIfDirty() clears it; without it we would render + read back +
    /// upload at the timer's rate even when the UI is completely idle.
    bool mDirty = true;

    /// Produced overlay frames, see overlayFrames().
    unsigned long long mOverlayFrames = 0;

    /// "none" | "area" | "width" | "height", see setUiScaleMode().
    QString mUiScaleMode = QStringLiteral("none");

    /// Extra QML context properties (name -> object), see setContextObject().
    QHash<QString, QObject*> mContextObjects;
    /// True between dispatching the async render/readback half of a threaded
    /// frame and its completion on the render thread. Keeps one frame in flight
    /// so the GUI sync is never blocked behind an earlier readback.
    std::atomic<bool> mFrameInFlight{false};

    /// Buttons currently held down, needed so that mouse-move events carry
    /// Qt's `buttons` field (Qt Quick uses it to tell drag from hover).
    Qt::MouseButtons mButtons = Qt::NoButton;

    /// Press events whose Quick grabs are still live, one per held button.
    /// Defined in the src/ seam so the public header stays free of Qt GUI
    /// event types and internal ownership rules.
    std::unique_ptr<HeldPressEvents> mPressedEvents;

    /// Exact host pointer position provider, see setPointerPositionProvider().
    std::function<QPointF()> mPointerPosition;

    /// The rules these two flags drive live in the headless-tested
    /// UiInputOwnership seam (src/InputOwnership.h).
    bool mUiMouseEnabled = true;
    bool mUiKeysEnabled = true;
};
