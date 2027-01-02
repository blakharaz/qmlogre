#pragma once

#include "OverlayBackend.h"

#include <OgreString.h>

#include <QByteArray>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFramebufferObject>
#include <QOpenGLFunctions>

#include <memory>
#include <span>

namespace Ogre
{
    class RenderWindow;
    class HardwarePixelBuffer;
} // namespace Ogre

/// The Qt Quick side of OverlayBackend, shared by every render system that keeps
/// QML on OpenGL: our own GL context + offscreen surface, a w x h FBO handed to the
/// scene graph as render target, and the CPU readback of that FBO.
///
/// The two render systems meet through the CPU frame: on the synchronous path
/// readbackInto() reads the frame into temporary CPU storage and publishes it
/// into an Ogre pixel buffer only when both the read and the Ogre context
/// activation succeeded (transactional, issue #104), while readback() hands back
/// the same pixels as a QImage for callers that upload themselves. The threaded
/// subclass publishes readback() on its worker and overrides readbackInto() to
/// upload that CPU slot instead.
/// What differs per render system is how (or whether) Ogre's own
/// context has to be activated, so `activateOgreContext()` is left to the
/// subclasses: GlBackend (GL3+/legacy GL) and VulkanBackend.
class ThreadedGlBackend;

class QtGlBackend : public OverlayBackend
{
public:
    QtGlBackend() = default;
    ~QtGlBackend() override;

    /// Destroys the FBO, surface and context in that order, with the context
    /// current on the thread that owns them. Also used by the threaded backend
    /// before its worker stops.
    void releaseResources() override;

    QSGRendererInterface::GraphicsApi graphicsApi() const override
    {
        return QSGRendererInterface::OpenGL;
    }

    bool create(Ogre::RenderWindow* win, int w, int h) override;
    QQuickRenderTarget resize(int w, int h) override;

    QQuickGraphicsDevice graphicsDevice() const override;
    QQuickRenderTarget renderTarget() const override;

    bool makeCurrent() override;
    void doneCurrent() override;

    QImage readback() override;

    /// The synchronous fused path (issue #104): glReadPixels lands in a reused
    /// temporary CPU buffer first, and the Ogre buffer is locked, written and
    /// unlocked only after both the read and the context activation succeeded -
    /// a failed attempt publishes nothing (FusedReadback.h, unit tested in
    /// tests/test_fused_readback.cpp). Keeps GL's bottom-up row order
    /// (readbackIsBottomUp()).
    bool readbackInto(Ogre::HardwarePixelBuffer& buf) override;

    /// readback()/readbackInto() keep the FBO's native bottom-up rows - the only
    /// flip is the panel's inverted V (see mapQmlPanelTexture).
    bool readbackIsBottomUp() const override
    {
        return true;
    }

protected:
    /// The Ogre window handed to create(); GlBackend's activateOgreContext()
    /// reaches its GLCONTEXT through this.
    Ogre::RenderWindow* ogreWindow() const
    {
        return mWin;
    }
    /// Name captured with mWin while it was alive, used to check that the saved
    /// pointer is still registered before dereferencing it.
    const Ogre::String& ogreWindowName() const
    {
        return mWinName;
    }

    /// Creates the Qt side context and offscreen surface on the calling thread
    /// (the GUI thread in the threaded backend: QOffscreenSurface must live
    /// there). Leaves the context unbound so the worker can make it current.
    bool createContextAndSurface();

    /// (Re)allocates the FBO; must be called with the GL context current.
    bool createFbo(int w, int h);

    /// Releases the host-side context/surface pair. Only valid on the thread
    /// that created them (and after the worker has stopped).
    void destroyContextAndSurface();

private:
    friend class ThreadedGlBackend;

    /// Ogre window and Qt GL resources. The threaded backend is a friend because
    /// it moves the context to its worker and releases the resources in order.
    Ogre::RenderWindow* mWin = nullptr;
    Ogre::String mWinName;

    // Declared context -> surface -> fbo: the implicit member teardown then
    // destroys them in the required reverse order (FBO while the context is
    // still alive).
    std::unique_ptr<QOpenGLContext> mCtx;
    std::unique_ptr<QOffscreenSurface> mSurface;
    std::unique_ptr<QOpenGLFramebufferObject> mFbo;

    int mWidth = 0;
    int mHeight = 0;

    /// Cached result of the ES read-format probe (readFormatUsable()): whether
    /// this context accepts the form readFboRect() would use. Desktop GL never
    /// probes.
    bool mReadFormatChecked = false;
    bool mReadFormatOk = false;

    /// Reused readback target (issue #17): one allocation covering the current
    /// FBO, resized only when the FBO size changes - never per frame.
    QByteArray mPixelBuf;

    /// Temporary storage of the transactional fused upload (issue #104): tight
    /// frame rows, one allocation resized only when the frame size changes -
    /// never per frame. Separate from mPixelBuf because readback() hands a
    /// QImage view of that buffer to its caller, which must stay valid until
    /// the next readback().
    QByteArray mFusedReadBuf;

    /// Per-instance warning state. A function-static flag would be shared by
    /// every backend and could be touched concurrently by different workers.
    bool mEsReadbackWarningReported = false;
    bool mSmallDestinationWarningReported = false;
    bool mFormatWarningReported = false;
    bool mReadExtentWarningReported = false;

    /// Reads the current FBO rect (bottom-up, readbackIsBottomUp()) into `dst`,
    /// a view over the whole destination region the caller owns. The frame
    /// extent (`dstRowBytes` per row, `w` x `h` pixels of 4 bytes) is verified
    /// against the span before any GL call; a frame that does not fit is
    /// rejected (warn once) without touching the destination. Desktop GL: one
    /// glReadPixels, pitched destinations via GL_PACK_ROW_LENGTH (probe-measured
    /// honoured on this Mesa). ES contexts delegate to readFboRectEs().
    /// Restores the pixel-store state for QRhi, which renders through this same
    /// context. False means the frame may be only partially written (only the
    /// ES tier can detect that - see readFboRectEs); the transactional
    /// readbackInto() publishes nothing on that result.
    bool readFboRect(std::span<uchar> dst, int w, int h, size_t dstRowBytes);

    /// ES branch of readFboRect(): per-row reads in a format the ES spec
    /// guarantees (GL_EXT_read_format_bgra when reported, else GL_RGBA with an
    /// in-place R/B swap), then one glGetError() - the only tier where checking
    /// is affordable, and the reason readFboRect() can report a failed read.
    bool readFboRectEs(QOpenGLFunctions* gl, std::span<uchar> dst, int w, int h, size_t dstRowBytes);

    /// Does this context accept the pixel read form readFboRect() would use?
    /// Desktop GL: yes, the pair is core. ES: one 1x1 probe, cached for the
    /// lifetime of the backend - a rejected form leaves the destination
    /// untouched, so the fused upload must not start at all (readbackInto()
    /// then keeps the texture's last good frame instead of publishing a mixture
    /// of new and stale rows).
    bool readFormatUsable();
};
