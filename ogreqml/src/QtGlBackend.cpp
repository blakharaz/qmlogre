#include "QtGlBackend.h"

#include "FusedReadback.h"
#include "PixelLayout.h"

#include <QDebug>
#include <QOpenGLFunctions>
#include <QThread>

#include <OgreHardwarePixelBuffer.h>
#include <OgreRenderWindow.h>

#include <limits>
#include <span>
#include <utility>

// Not every GL2 header Qt's function wrappers pull in defines these.
#ifndef GL_BGRA
#define GL_BGRA 0x80E0
#endif
#ifndef GL_PACK_ROW_LENGTH
#define GL_PACK_ROW_LENGTH 0x0D02
#endif

namespace
{
    /// Empties glGetError()'s queue and reports how many errors came out of it.
    /// glGetError() is sticky and reports anything that failed on this context
    /// since the last read - including Qt Quick's own rendering through it - so a
    /// call that wants to ask "did *this* call fail?" has to drain first.
    int drainGlErrors(QOpenGLFunctions* gl)
    {
        int drained = 0;
        while (gl->glGetError() != GL_NO_ERROR)
            ++drained;
        return drained;
    }

    /// Whether the described frame (rows `dstRowBytes` apart, `w` x `h` pixels
    /// of 4 bytes) fits in the destination span `dst`. The same contract the
    /// span-based helpers verify; checked here before glReadPixels writes, so a
    /// bad size never reaches the GL call. Overflow-safe for `int` dimensions.
    bool frameFitsInSpan(std::span<const unsigned char> dst, std::size_t dstRowBytes, int w, int h)
    {
        if (w < 0 || h < 0)
            return false;
        if (std::size_t(w) > std::numeric_limits<std::size_t>::max() / 4)
            return false;
        const std::size_t frameBytes = std::size_t(w) * 4;
        if (dstRowBytes < frameBytes)
            return false;
        if (frameBytes == 0 || h == 0)
            return true;
        if (std::size_t(h - 1) > std::numeric_limits<std::size_t>::max() / dstRowBytes)
            return false;
        const std::size_t lastRowStart = dstRowBytes * std::size_t(h - 1);
        return lastRowStart <= dst.size() && frameBytes <= dst.size() - lastRowStart;
    }

    /// Adapts Ogre::HardwarePixelBuffer onto IFusedDestination for the
    /// transactional fused upload (FusedReadback.h, issue #104). lockFrame()
    /// locks only the frame-sized region; writeFrame() copies the tight
    /// temporary-storage rows into the destination's own pitch; unlockFrame()
    /// is the publish itself (GL: texSubImage in Ogre's context; Vulkan: the
    /// staging-buffer handover through Ogre's device).
    class PixelBufferDestination : public IFusedDestination
    {
    public:
        explicit PixelBufferDestination(Ogre::HardwarePixelBuffer& buf) : mBuf(buf)
        {
        }

        bool lockFrame(int width, int height) override
        {
            const Ogre::PixelBox& box = mBuf.lock(Ogre::Box(0, 0, width, height), Ogre::HardwareBuffer::HBL_WRITE_ONLY);
            if (!box.data)
                return false;
            // PixelBox::rowPitch counts PIXELS in Ogre 14 (measured: a 1920-wide
            // locked region reports 1920, not 7680), so byte addressing needs the
            // format size.
            mDst = static_cast<unsigned char*>(box.data);
            mDstRowBytes = box.rowPitch * Ogre::PixelUtil::getNumElemBytes(box.format);
            return true;
        }

        bool writeFrame(std::span<const unsigned char> staging, int width, int height) override
        {
            // The locked region's extent is its pitch times the locked height;
            // copyFrameRows() verifies the frame against it before copying.
            // Guard the span construction itself: negative heights, an empty
            // pitch or a product that would wrap never reach the copy.
            if (height < 0 || mDstRowBytes == 0 ||
                std::size_t(height) > std::numeric_limits<std::size_t>::max() / mDstRowBytes)
                return false;
            const std::size_t lockedBytes = mDstRowBytes * std::size_t(height);
            return copyFrameRows(std::span<unsigned char>(mDst, lockedBytes), mDstRowBytes, staging, width, height);
        }

        void unlockFrame() override
        {
            mBuf.unlock();
        }

    private:
        Ogre::HardwarePixelBuffer& mBuf;
        unsigned char* mDst = nullptr;
        std::size_t mDstRowBytes = 0;
    };
} // namespace

QtGlBackend::~QtGlBackend()
{
    QtGlBackend::releaseResources(); // NOSONAR - destructor must bypass the threaded override
}

void QtGlBackend::releaseResources()
{
    // The FBO holds GL handles of our context, so destroy it while that context
    // is still around and current. The threaded backend overrides this to run
    // the worker-owned half and moves the context back for host teardown.
    if (mCtx && mSurface)
        mCtx->makeCurrent(mSurface.get());

    mFbo.reset();
    if (mCtx)
        mCtx->doneCurrent();
    destroyContextAndSurface();
}

bool QtGlBackend::createContextAndSurface()
{
    if (mCtx && mSurface)
        return true;

    QSurfaceFormat format;
    format.setDepthBufferSize(24);
    format.setStencilBufferSize(8);

    mCtx = std::make_unique<QOpenGLContext>();
    mCtx->setFormat(format);
    if (!mCtx->create())
    {
        qCritical() << "QtGlBackend: failed to create QOpenGLContext for QML";
        mCtx.reset();
        return false;
    }

    mSurface = std::make_unique<QOffscreenSurface>();
    // Use the format the context actually got, not the requested one.
    mSurface->setFormat(mCtx->format());
    mSurface->create();
    if (!mSurface->isValid())
    {
        qCritical() << "QtGlBackend: failed to create offscreen surface for QML";
        mSurface.reset();
        mCtx.reset();
        return false;
    }
    return true;
}

void QtGlBackend::destroyContextAndSurface()
{
    mFbo.reset();
    mSurface.reset();
    mCtx.reset();
    mPixelBuf.clear();
    mReadFormatChecked = false;
    mReadFormatOk = false;
    mWin = nullptr;
    mWinName.clear();
}

bool QtGlBackend::create(Ogre::RenderWindow* win, int w, int h)
{
    mWin = win;
    mWinName = win ? win->getName() : Ogre::String();

    if (!createContextAndSurface())
        return false;

    if (mCtx->thread() != QThread::currentThread())
    {
        qCritical() << "QtGlBackend: QOpenGLContext belongs to a different thread";
        return false;
    }

    if (!mCtx->makeCurrent(mSurface.get()))
    {
        qCritical() << "QtGlBackend: failed to make the QML context current";
        return false;
    }

    if (!createFbo(w, h))
    {
        mCtx->doneCurrent();
        return false;
    }

    // Intentionally left current: QmlRenderTarget creates the render control and sets
    // the graphics device next, which needs it (see OverlayBackend::create()).
    return true;
}

bool QtGlBackend::createFbo(int w, int h)
{
    // Transactional: the old, working FBO stays alive until the replacement is
    // valid, so a failed resize leaves both the resource and the dimensions the
    // caller reports in step. Both objects are (de)allocated with our context
    // current, which is the precondition for calling this method.
    auto fbo = std::make_unique<QOpenGLFramebufferObject>(w, h, QOpenGLFramebufferObject::CombinedDepthStencil);
    if (!fbo->isValid())
    {
        qCritical() << "QtGlBackend: FBO" << w << "x" << h << "is not valid";
        return false;
    }

    mFbo = std::move(fbo);
    mWidth = w;
    mHeight = h;
    return true;
}

QQuickRenderTarget QtGlBackend::resize(int w, int h)
{
    if (!mCtx || !mSurface)
    {
        qWarning() << "QtGlBackend: resize before create()";
        return QQuickRenderTarget();
    }

    if (!mCtx->makeCurrent(mSurface.get()))
    {
        qWarning() << "QtGlBackend: resize failed, QML context not current";
        return QQuickRenderTarget();
    }

    if (!createFbo(w, h))
    {
        mCtx->doneCurrent();
        return QQuickRenderTarget();
    }

    // Left current: the caller sets the new render target on the Quick window
    // before releasing the context.
    return renderTarget();
}

QQuickGraphicsDevice QtGlBackend::graphicsDevice() const
{
    // Hand our context to the scene graph instead of letting QRhi create a private
    // one. Required for QQuickRenderTarget::fromOpenGLTexture.
    return QQuickGraphicsDevice::fromOpenGLContext(mCtx.get());
}

QQuickRenderTarget QtGlBackend::renderTarget() const
{
    if (!mFbo)
        return QQuickRenderTarget();

    return QQuickRenderTarget::fromOpenGLTexture(mFbo->texture(), QSize(mWidth, mHeight));
}

bool QtGlBackend::makeCurrent()
{
    if (!mCtx || !mSurface)
        return false;
    return mCtx->makeCurrent(mSurface.get());
}

void QtGlBackend::doneCurrent()
{
    if (mCtx)
        mCtx->doneCurrent();
}

QImage QtGlBackend::readback()
{
    if (!mFbo)
        return QImage();

    // One glReadPixels for the whole rectangle into a reused buffer (PLAN.md §7c
    // candidates 1+2, issues #17-#18): toImage() allocated a fresh QImage per
    // frame and a per-row read loop existed only to undo the bottom-up order -
    // 768 driver calls at 1024x768. The order is now kept (readbackIsBottomUp())
    // and the flip moves to where it is free: the panel samples the region with
    // an inverted V. The pixels stay premultiplied, exactly as the scene graph
    // drew them (QmlPanelMaterial composites with ONE/ONE_MINUS_SRC_ALPHA).
    const int stride = mWidth * 4;
    if (const qsizetype bytes = qsizetype(stride) * mHeight; mPixelBuf.size() != bytes)
        mPixelBuf.resize(bytes);

    if (!readFboRect(std::span<uchar>(reinterpret_cast<uchar*>(mPixelBuf.data()), std::size_t(mPixelBuf.size())),
                     mWidth, mHeight, size_t(stride)))
        // Failed read: report it the way the seam's callers already handle it (a
        // null image), so nothing half-written gets uploaded.
        return QImage();

    // The QImage is a view on our buffer (owned, alive until the next readback -
    // the caller uploads immediately, which is the contract around readback()).
    // It is bottom-up: QImage's first row is the bottom of the frame. The
    // ARGB32_Premultiplied tag matters: these are the scene graph's native
    // premultiplied bytes, NOT straight-alpha ARGB32 - the panel composites them
    // with ONE/ONE_MINUS_SRC_ALPHA and the fallback upload converts from here.
    return QImage(reinterpret_cast<const uchar*>(mPixelBuf.constData()), mWidth, mHeight, stride,
                  QImage::Format_ARGB32_Premultiplied);
}

bool QtGlBackend::readFboRect(std::span<uchar> dst, int w, int h, size_t dstRowBytes)
{
    // Verify the extent against the destination span BEFORE any GL call writes
    // to it. A frame that does not fit is a programming error in the caller;
    // warn once and report a failed read so the transactional path publishes
    // nothing.
    if (!frameFitsInSpan(dst, dstRowBytes, w, h))
    {
        if (!mReadExtentWarningReported)
        {
            qWarning() << "QtGlBackend: readback destination too small for the requested frame";
            mReadExtentWarningReported = true;
        }
        return false;
    }
    QOpenGLFunctions* gl = mCtx->functions();
    mFbo->bind(); // binds GL_FRAMEBUFFER (read too)
    // The desktop/ES split decides the FORM first: GL_BGRA with
    // GL_UNSIGNED_INT_8_8_8_8_REV is a desktop-GL pair, so every desktop shape
    // of the read (tight or pitched) uses it, and ES never sees it.
    bool ok = true;
    if (mCtx->format().renderableType() == QSurfaceFormat::OpenGL)
    {
        // glReadPixels writes PACK state, never UNPACK. Tight destination rows
        // are already 4-byte aligned (w * 4) and read in one call at the default
        // alignment/row length; wider destination rows (the grow-only texture is
        // screen-sized while the window is smaller) use GL_PACK_ROW_LENGTH, which
        // desktop GL has since 1.1 and ES forbids (the ES tier reads rows). A
        // local probe measured it honoured on this Mesa 4.6 - one pitched read
        // equals per-row reads byte for byte.
        if (dstRowBytes == size_t(w) * 4)
        {
            gl->glPixelStorei(GL_PACK_ROW_LENGTH, 0);
            gl->glPixelStorei(GL_PACK_ALIGNMENT, 4);
        }
        else
        {
            gl->glPixelStorei(GL_PACK_ALIGNMENT, 1);
            gl->glPixelStorei(GL_PACK_ROW_LENGTH, int(dstRowBytes / 4)); // in pixels
        }
        gl->glReadPixels(0, 0, w, h, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, dst.data());
        // Back to GL defaults (no query in QOpenGLFunctions; nothing else in
        // this context sets PACK state - QRhi only uses it for debug captures).
        gl->glPixelStorei(GL_PACK_ROW_LENGTH, 0);
        gl->glPixelStorei(GL_PACK_ALIGNMENT, 4);
    }
    else
    {
        ok = readFboRectEs(gl, dst, w, h, dstRowBytes);
    }

    mFbo->release();
    // Restore the default: this is the same context QRhi renders with
    // (graphicsDevice()), so the pixel-store state must not leak into its transfers.
    gl->glPixelStorei(GL_PACK_ALIGNMENT, 4);
    return ok;
}

bool QtGlBackend::readFboRectEs(QOpenGLFunctions* gl, std::span<uchar> dst, int w, int h, size_t dstRowBytes)
{
    // ES contexts have no GL_PACK_ROW_LENGTH, and GL_BGRA with
    // GL_UNSIGNED_INT_8_8_8_8_REV is not a valid ES read pair either:
    // GL_BGRA is accepted only with GL_UNSIGNED_BYTE and only when
    // GL_EXT_read_format_bgra is reported. A rejected read would leave the
    // destination untouched, so the ES tier reads what the spec guarantees.
    //
    // Drain first, then read: glGetError() is sticky and also reports failures
    // from anything else that used this context (Qt Quick renders through it), so
    // the check after the reads has to start from a clean queue. Draining after
    // the reads instead would consume exactly the errors we want to see.
    drainGlErrors(gl);
    const bool bgraExt = mCtx->hasExtension("GL_EXT_read_format_bgra");
    const GLenum format = bgraExt ? GL_BGRA : GL_RGBA;
    for (int row = 0; row < h; ++row)
        gl->glReadPixels(0, row, w, 1, format, GL_UNSIGNED_BYTE, dst.data() + size_t(row) * dstRowBytes);
    if (!bgraExt && !swapRedBlueInPlace(dst, dstRowBytes, w, h))
        // RGBA lands as R,G,B,A bytes; everything downstream (the premultiplied
        // A8R8G8B8 upload convention) wants B,G,R,A. ES is the fallback tier in
        // this project, so the in-place swap is acceptable there. The swap's
        // false branch is unreachable - readFboRect() verified the same extent
        // before the reads - but treated as a failed read rather than
        // publishing unconverted bytes.
        return false;

    // Only the ES tier checks: the desktop form/type pair is core-guaranteed,
    // and glGetError() is an implicit sync point that would stall the tight
    // desktop path every frame. A failed read leaves some rows written and some
    // not, so it is reported (warn once - the cause does not flip) and the
    // caller decides what to do with a half-written destination.
    const bool ok = gl->glGetError() == GL_NO_ERROR;
    // Warn once: a permanently rejected form is already caught by
    // readFormatUsable() before any upload starts, so reaching this every
    // frame means one context-level failure repeating - no use flooding the log.
    if (!ok && !mEsReadbackWarningReported)
    {
        qWarning() << "QtGlBackend: ES glReadPixels failed - overlay may show stale pixels";
        mEsReadbackWarningReported = true;
    }
    return ok;
}

bool QtGlBackend::readFormatUsable()
{
    if (mCtx->format().renderableType() == QSurfaceFormat::OpenGL)
        return true; // the desktop BGRA/UNSIGNED_INT_8_8_8_8_REV pair is core

    if (mReadFormatChecked)
        return mReadFormatOk;
    mReadFormatChecked = true;

    // One 1x1 read with the exact form readFboRectEs() would use, then the
    // error check: cheap enough to afford once per backend, and it decides
    // before any destination is touched.
    //
    // The answer is cached, so it has to be about the read format and nothing
    // else: glGetError() reports errors from earlier work on this same context
    // too (Qt Quick renders through it), and without draining that queue a
    // leftover error would blacklist the format for the whole session.
    QOpenGLFunctions* gl = mCtx->functions();
    const GLenum format = mCtx->hasExtension("GL_EXT_read_format_bgra") ? GL_BGRA : GL_RGBA;
    mFbo->bind();
    gl->glPixelStorei(GL_PACK_ALIGNMENT, 1);
    if (const int leftover = drainGlErrors(gl); leftover > 0)
        qWarning() << "QtGlBackend: ignored" << leftover
                   << "GL error(s) left on the context before probing the overlay read format";
    uint probe = 0;
    gl->glReadPixels(0, 0, 1, 1, format, GL_UNSIGNED_BYTE, &probe);
    mReadFormatOk = gl->glGetError() == GL_NO_ERROR;
    mFbo->release();
    gl->glPixelStorei(GL_PACK_ALIGNMENT, 4);

    if (!mReadFormatOk)
        qWarning() << "QtGlBackend: this ES context rejects the overlay's pixel read format -"
                      " the overlay keeps its last good frame";
    return mReadFormatOk;
}

bool QtGlBackend::readbackInto(Ogre::HardwarePixelBuffer& buf)
{
    if (!mFbo)
        return false;

    // The result means a complete frame reached the destination. A caller that
    // supplies a smaller (but correctly formatted) buffer would get a clipped
    // corner plus true, so reject that before locking anything. The component's
    // grow-only allocation is always large enough; this is for direct callers.
    if (int(buf.getWidth()) < mWidth || int(buf.getHeight()) < mHeight)
    {
        if (!mSmallDestinationWarningReported)
        {
            qWarning() << "QtGlBackend: overlay texture is smaller than the frame -"
                          " the fused readback needs a full-size destination";
            mSmallDestinationWarningReported = true;
        }
        return false;
    }

    // A read form this context rejects would leave the frame half-written: the
    // probe decides once, before the transaction runs, so a rejected form never
    // reaches the destination and the texture keeps its last good frame.
    if (!readFormatUsable())
        return false;

    // Reject an incompatible destination BEFORE locking. On Vulkan a write-only
    // lock does not copy the existing texture into the staging area, and unlock()
    // copies that unwritten staging back - so locking first would destroy the
    // last good frame instead of preserving it. The fused write also produces a
    // specific premultiplied A8R8G8B8 layout, not merely 32 bits per pixel:
    // another four-byte format would pass a size check and still composite with
    // swapped channels or a misread alpha.
    if (buf.getFormat() != Ogre::PF_A8R8G8B8)
    {
        if (!mFormatWarningReported)
        {
            qWarning() << "QtGlBackend: the overlay texture must use PF_A8R8G8B8 -"
                          " the fused readback writes exactly that layout";
            mFormatWarningReported = true;
        }
        return false;
    }

    // Transactional upload (issue #104, FusedReadback.h): the read lands in a
    // reused temporary CPU buffer, and the destination is locked, written and
    // unlocked only after both the read and the Ogre context activation
    // succeeded - a failed attempt publishes nothing, the texture keeps its last
    // good frame, and the caller's pump retries. The old fused form read
    // straight into the locked buffer and ran unlock() unconditionally: a
    // rejected ES read went out mixed and a failed activation still attempted
    // the upload without a usable context, because HardwarePixelBuffer offers
    // no way to cancel a publish. Against PLAN.md §7c's zero-copy fused form
    // this costs one full-frame memcpy per uploaded dirty frame - the price of
    // a publish that can be refused.
    const int w = qMin(mWidth, int(buf.getWidth()));
    const int h = qMin(mHeight, int(buf.getHeight()));

    // Temporary CPU storage: tight frame rows, reused across frames and resized
    // only when the frame size changes - never per frame (the mPixelBuf pattern,
    // issue #17). Separate from mPixelBuf because readback() hands a QImage view
    // of that buffer to its caller, which must stay valid until the next readback.
    const size_t stagingRowBytes = size_t(w) * 4;
    if (const qsizetype bytes = qsizetype(stagingRowBytes) * h; mFusedReadBuf.size() != bytes)
        mFusedReadBuf.resize(bytes);

    // The staging buffer is the transactional destination's temporary CPU
    // storage: a span over the whole reused allocation (sized exactly to the
    // tight frame), passed to the read and the destination's write.
    const std::span<unsigned char> staging(reinterpret_cast<unsigned char*>(mFusedReadBuf.data()),
                                           std::size_t(mFusedReadBuf.size()));
    PixelBufferDestination destination(buf);
    switch (const FusedReadbackResult result = runFusedReadback(
                destination, staging, w, h, [this, w, h, stagingRowBytes](std::span<unsigned char> stagingSpan)
                { return readFboRect(stagingSpan, w, h, stagingRowBytes); }, [this] { return activateOgreContext(); });
            result)
    {
    case FusedReadbackResult::Published:
        return true;
    case FusedReadbackResult::ReadFailed:
        // readFboRectEs() has already warned once; the desktop tier cannot
        // detect a rejected read here. The destination was never touched - the
        // texture keeps its last good frame and the caller retries.
        break;
    case FusedReadbackResult::ActivateFailed:
        qWarning() << "QtGlBackend: no usable Ogre context for the texture upload";
        break;
    case FusedReadbackResult::LockFailed:
        qWarning() << "QtGlBackend: could not lock the overlay texture buffer";
        break;
    case FusedReadbackResult::WriteFailed:
        qWarning() << "QtGlBackend: the frame does not fit the locked overlay texture region";
        break;
    }
    return false;
}
