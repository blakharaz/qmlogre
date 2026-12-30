#pragma once

#include <QImage>
#include <QQuickGraphicsDevice>
#include <QQuickRenderTarget>
#include <QSGRendererInterface>
#include <QString>
#include <QtGlobal>

#include <functional>
#include <memory>

QT_BEGIN_NAMESPACE
class QVulkanInstance;
class QThread;
QT_END_NAMESPACE

namespace Ogre
{
    class RenderWindow;
    class RenderSystem;
    class Texture;
    class HardwarePixelBuffer;
} // namespace Ogre

/// The stage of a threaded CPU handover that reported a detected failure.
enum class FrameHandoverStage
{
    Readback, ///< producer: GL readback/slot publication on the worker
    Upload    ///< consumer: CPU slot upload on the scene thread
};

/// The driver-specific half of the QML overlay: everything that has to know which
/// graphics API Qt Quick and Ogre are speaking.
///
/// The cut follows the "Reference: what is API-specific today" list in PLAN.md -
/// a Qt-side context/device/render-target for the scene graph, a readback of the
/// rendered frame, and Ogre's own context. Everything else in `QmlRenderTarget`
/// (QQuickRenderControl, the QML engine, input forwarding, the Ogre manual texture
/// and the panel UV) is render-system agnostic and stays there.
///
/// The synchronous CPU-readback implementations fuse `readbackInto()` with the
/// texture upload as a transaction (the frame lands in temporary CPU storage
/// and reaches the Ogre buffer only when both the read and the Ogre context
/// activation succeeded - issue #104; the default keeps the portable `readback()`
/// + `blitFromMemory` pair). A
/// dedicated-thread GL backend instead uses `readback()` on its worker to publish
/// a CPU slot and `readbackInto()` on the scene thread to upload that slot.
/// Direct texture sharing (PLAN.md §7 stretch) is the second implementation of this
/// seam: the scene graph is pointed at the Ogre texture itself
/// (`renderTargetForOgreTexture()`) and no readback ever happens, which is exactly
/// why the seam lives at this boundary.
class OverlayBackend
{
public:
    virtual ~OverlayBackend() = default;

    /// Value for the global QQuickWindow::setGraphicsApi(). It must be applied
    /// before any QQuickWindow, and therefore any scene graph, is created.
    virtual QSGRendererInterface::GraphicsApi graphicsApi() const = 0;

    /// Creates the Qt-side device/context/surface and a w x h render target for
    /// rendering the QML scene. `win` is kept to reach that window's own graphics
    /// context later (activateOgreContext()); it is not shared with the Qt-side one.
    /// On success the device is left **current**: creating the
    /// QQuickRenderControl, setting the graphics device and calling initialize()
    /// all have to happen with it current, so the caller does that and then calls
    /// doneCurrent(). On failure nothing is current.
    virtual bool create(Ogre::RenderWindow* win, int w, int h) = 0;

    /// Recreates the render target for the new size and returns it; the old one
    /// is released. The caller hands the result to QQuickWindow::setRenderTarget()
    /// - the previous target is owned by the scene graph, which still holds a
    /// reference to it until this call.
    ///
    /// Postcondition differs by backend: a synchronous backend leaves the device
    /// current on return (the caller releases it with doneCurrent()). A
    /// dedicated-thread backend owns its device on the worker thread, so a caller
    /// must invoke resize() on that worker (runOnDedicatedThread()) and the
    /// backend releases the device again before returning the value-typed target
    /// (the QQuickWindow lives on the GUI thread). A caller that needs the device
    /// current afterwards must re-bind it in the same worker callback with
    /// makeCurrent() and check the result.
    virtual QQuickRenderTarget resize(int w, int h) = 0;

    /// Device and target describing the current render target, for
    /// QQuickWindow::setGraphicsDevice() and setRenderTarget().
    virtual QQuickGraphicsDevice graphicsDevice() const = 0;
    virtual QQuickRenderTarget renderTarget() const = 0;

    /// Bracket the scene-graph frame (beginFrame()..endFrame()) and readback().
    virtual bool makeCurrent() = 0;
    virtual void doneCurrent() = 0;

    // --- optional dedicated-thread path (issue #94) -----------------------
    //
    // A threaded backend runs its Qt GL context, QRhi, scene-graph rendering
    // and readback on one dedicated thread. QQuickRenderControl/QQuickWindow
    // and the QML item tree stay on the GUI thread (Qt's supported split via
    // QQuickRenderControl::prepareThread): polish/input/item-tree access happen
    // there, while sync/render/readback run on the worker. The host uses the
    // invocation entry points below for that worker-side work; the default
    // implementation is the existing synchronous path and is what Vulkan
    // readback/direct continues to use.
    virtual bool usesDedicatedThread() const
    {
        return false;
    }

    /// The worker thread the caller must hand to
    /// QQuickRenderControl::prepareThread() before initialize(). Nullptr means
    /// there is no dedicated render thread.
    virtual QThread* dedicatedThread()
    {
        return nullptr;
    }

    /// Starts the worker (creating host-side surface/context where required)
    /// before the first create()/render-control setup call. Idempotent. False
    /// means the caller must not initialize a threaded backend.
    virtual bool startDedicatedThread()
    {
        return true;
    }

    /// Runs fn on the backend's owning thread and waits for it. This is used for
    /// initialization, resize and teardown, where the caller needs the result
    /// before continuing. The default runs inline.
    virtual bool runOnDedicatedThread(const std::function<void()>& fn)
    {
        fn();
        return true;
    }

    /// Queues fn on the owning thread without waiting. Rendering uses this so a
    /// slow GL readback does not block the scene thread. False means the frame
    /// was not accepted; the default runs inline.
    virtual bool postToDedicatedThread(const std::function<void()>& fn)
    {
        return runOnDedicatedThread(fn);
    }

    /// Stops the worker after the owner has torn down its Qt objects. Idempotent.
    virtual void stopDedicatedThread()
    {
        // Synchronous backends own no worker thread.
    }

    /// Releases backend-owned graphics resources on the owning thread. The
    /// default is for backends without resources of their own.
    virtual void releaseResources()
    {
        // Synchronous backends own no graphics resources through this hook.
    }

    /// Copies the rendered frame out of the render target, always
    /// ARGB32_Premultiplied (the upload convention the panel material's
    /// ONE/ONE_MINUS_SRC_ALPHA blend expects), size of the last create()/resize().
    /// Null image on failure. Never called on a backend that reports isDirect().
    /// GL backends return a VIEW on the backend's own
    /// buffer - it is valid only until the next readback() or resize(), so callers
    /// upload immediately. The row order is described by readbackIsBottomUp();
    /// readbackInto() is the intended fused entry point for synchronous backends.
    /// A dedicated-thread backend uses this on its worker to publish a CPU slot;
    /// the scene thread must then call readbackInto() to upload that slot.
    virtual QImage readback() = 0;

    /// Reports a detected failure at one stage of a threaded CPU handover. The
    /// synchronous default is false: those backends report failure through the
    /// bool result of readback()/readbackInto() directly. Dedicated-thread
    /// backends use this to distinguish an empty drain or intentional full-slot
    /// skip (no failure) from a failed frame that the owner should retry.
    virtual bool frameHandoverFailed(FrameHandoverStage) const
    {
        return false;
    }

    /// Makes the *Ogre* render window's context current. Required before touching
    /// an Ogre texture from application code (`blitFromMemory`), since that context
    /// is not shared with the Qt-side one. False means no usable context exists
    /// (e.g. an unknown render system tried through BackendFallback::Gl) and the
    /// caller must not allocate, upload or grow a texture. Render systems without
    /// a per-thread context (Vulkan) have nothing to activate: they release ours
    /// and report success.
    virtual bool activateOgreContext() = 0;

    /// Readback and upload in one entry point for synchronous backends: copies
    /// the last create()/resize() frame into the top-left `w x h` region of the
    /// Ogre texture buffer (the texture may be a larger grow-only
    /// allocation), publishing only when the GL read completed and the Ogre
    /// context could be activated - a failed attempt writes nothing and the
    /// texture keeps its last good frame (issue #104; the ordering policy lives
    /// in FusedReadback.h). A dedicated-thread backend is explicitly two-phase
    /// instead:
    /// its worker must first call readback() and publish a CPU slot, then this
    /// method uploads the newest published slot on the scene thread. Calling
    /// readbackInto() without that producer step is a false/no-frame result, not
    /// an upload. What lands is
    /// premultiplied A8R8G8B8 - the upload convention of the whole seam, matching
    /// the panel material's ONE/ONE_MINUS_SRC_ALPHA blend. **Precondition:** `buf`
    /// is a `PF_A8R8G8B8` buffer (the format the component allocates). The fused
    /// write produces exactly that layout, so a fused backend rejects any other
    /// format outright - another four-byte format would pass a size check and
    /// still composite with swapped channels or a misread alpha. The portable
    /// default instead goes through `blitFromMemory()`, which uploads through
    /// Ogre's own buffer path and converts when the source format is not one the
    /// render system accepts for an upload. The backend owns the Ogre-context
    /// handover around the publish, since it alone knows which context the
    /// upload needs. The default keeps the portable baseline for
    /// backends without a fused path: `readback()` (converting to premultiplied
    /// if the backend returned straight alpha) plus one `blitFromMemory()` of its
    /// image. Returns whether the handover was completed with a usable
    /// destination: false on any refusal, an empty threaded drain, or *detected*
    /// failure (the reason is logged by the backend), so a caller counting produced
    /// frames does not count one the panel never received. What a backend can
    /// detect differs:
    /// the ES tier checks every read here, while desktop GL relies on the
    /// core-guaranteed format/type pair and deliberately does not call
    /// glGetError() per frame - that implicit sync is what the fused path was
    /// built to remove. A device-level desktop failure surfaces through
    /// renderOneFrame() ending the loop, not through this result.
    /// A destination smaller than the frame is refused, not clipped and
    /// reported as a success.
    virtual bool readbackInto(Ogre::HardwarePixelBuffer& buf);

    /// The row order readback()/readbackInto() leave in memory: true keeps GL's
    /// native bottom-up order (no flip in the copy path at all - whoever samples
    /// the texture compensates, see mapQmlPanelTexture), false means top-down like
    /// the QImage itself. A backend that flips must do it in both entry points.
    virtual bool readbackIsBottomUp() const
    {
        return false;
    }

    // --- direct (zero-copy) path: PLAN.md §7 stretch ----------------------
    //
    // A direct backend points the scene graph at the Ogre texture's own storage, so
    // no frame ever travels through memory. Everything here has a default that says
    // "not on this backend": readback stays the portable baseline, and the only
    // option on OpenGL (see the §7 findings in PLAN.md).

    /// True when the scene graph draws into the Ogre texture itself. The caller then
    /// never reads back or uploads, and keeps texture and window the same size.
    virtual bool isDirect() const
    {
        return false;
    }

    /// The QVulkanInstance the scene graph has to use when the backend shares
    /// Ogre's device with Qt, and therefore also Ogre's VkInstance. Nullptr = none.
    virtual QVulkanInstance* vulkanInstance() const
    {
        return nullptr;
    }

    /// Describes `tex`'s storage as a `w` x `h` render target for the scene graph.
    /// Called instead of resize() whenever the Ogre texture is (re)created; null
    /// when this backend cannot describe an Ogre texture at all.
    virtual QQuickRenderTarget renderTargetForOgreTexture(Ogre::Texture*, int, int)
    {
        return {};
    }

    /// Before the scene graph draws a frame, with the shared image back in the layout
    /// the render target was handed over as. Neither side can be asked to give up its
    /// expectation - the scene graph emits a layout transition of its own assuming the
    /// layout it was told about, so the image has to be in it before Qt submits, not
    /// just after. Queue order does the rest: this submit lands after Ogre's sampled
    /// reads of the previous frame and before Qt's draws.
    /// Returns false when the image could not be put there: the caller must not let the
    /// scene graph draw into it, because from here on both sides' layout assumptions
    /// are wrong.
    virtual bool prepareDirectFrame()
    {
        // Readback path: nothing shared to bring back into a drawable layout.
        return true;
    }

    /// After the scene graph submitted its frame, before Ogre samples the texture:
    /// puts the image back into the layout Ogre's sampler expects. Together with
    /// prepareDirectFrame() that is one pair of transitions per frame, one in each
    /// direction, which is also what makes the pair self-consistent: the image is in
    /// the drawable layout for the whole time the scene graph may use it, whatever Qt
    /// decides to submit in between.
    /// Returns false when the image is not in Ogre's sampled layout: the caller must
    /// not count that frame, and this backend keeps its state so the next frame retries
    /// from where it failed.
    virtual bool finalizeDirectFrame()
    {
        // Readback path: the frame already left the GPU through memory, there is
        // no shared image to transition.
        return true;
    }

    /// Blocks until nothing is in flight on the shared device. Needed before
    /// destroying a texture the scene graph was still drawing into.
    /// True when the queue is drained (including device loss, after which no
    /// in-flight work can touch the image); false leaves caller-retired textures
    /// pending for a later attempt.
    virtual bool waitForPendingFrames()
    {
        // Readback path: the scene graph never touches an Ogre resource, so
        // nothing can be in flight that the texture destructor would race with.
        return true;
    }
};

/// What to do with a render system the component has no backend for.
///
/// The default is deliberately strict: silently drawing the overlay through GL on a
/// render system the component was never tested with turns a configuration mistake
/// into a mystery picture (PLAN.md §13: an Experimental-tier mismatch has to fail
/// loudly, not quietly keep working).
enum class BackendFallback
{
    None, ///< no backend, no overlay: `createOverlayBackend()` returns nullptr
    Gl,   ///< assume the OpenGL backend and warn
};

/// How a QML frame reaches the texture Ogre samples (PLAN.md §7 and its stretch).
enum class OverlayRenderPath
{
    /// The portable baseline: the scene graph draws into a target of the backend's
    /// own, the frame is read into memory and uploaded to an Ogre texture.
    Readback,
    /// Zero-copy: the scene graph draws into the Ogre texture itself. Only the
    /// Vulkan render system can do it (both sides have to share one device); a
    /// backend that cannot is reported and falls back to Readback.
    Direct,
};

/// Chooses the backend for the render system Ogre actually ended up using
/// (`RenderSystem::getName()`, i.e. after config restore / dialog). `path` asks for
/// the zero-copy path; a render system whose backend cannot share its device with
/// Qt logs the reason and stays on the readback path.
std::unique_ptr<OverlayBackend> createOverlayBackend(const Ogre::RenderSystem& renderSystem,
                                                     BackendFallback fallback = BackendFallback::None,
                                                     OverlayRenderPath path = OverlayRenderPath::Readback);

/// Checks early whether Qt's OpenGL and the Ogre window's GL context can be paired
/// on this platform — the failure PLAN.md measured without it: Qt's default xcb GL
/// integration (GLX) cannot make its context current while Ogre's EGL context is,
/// and that otherwise only surfaces as a dead overlay mid frame loop. Returns an
/// empty string when the pairing works, otherwise the reason and its fix. Needs a
/// QGuiApplication to exist; `win` may be null, which checks the Qt side only.
/// Side effect: with an OpenGL window the probe may leave that window's context
/// current on the calling thread - harmless before the first frame.
QString checkGlIntegration(Ogre::RenderWindow* win = nullptr);

/// The render system names `createOverlayBackend()` has a backend for, for the
/// "no backend for X" message and for whoever adds one.
QStringList knownOverlayBackends();

/// Empty when the overlay is expected to work with this render system, otherwise a
/// human-readable reason why it cannot. Currently only the desktop GLES2 case: its
/// windowing backends are EAGL/Android only, so it cannot create a window (and
/// therefore a GLCONTEXT) on X11 at all (PLAN.md §10). This is a desktop-only
/// judgement - §12 revisits it per platform.
QString overlayUnsupportedReason(const Ogre::RenderSystem& renderSystem);
