#include "ThreadedGlBackend.h"

#include <OgreHardwarePixelBuffer.h>

#include <QDebug>
#include <QMetaObject>
#include <rhi/qrhi.h>

#include <cstring>
#include <utility>

namespace
{
    /// Returns a claimed slot even when validation or the Ogre upload fails.
    /// The frame is then dropped rather than leaving the producer permanently
    /// flow-controlled.
    struct ClaimCompletion
    {
        ClaimCompletion(const ClaimCompletion&) = delete;
        ClaimCompletion& operator=(const ClaimCompletion&) = delete;
        ClaimCompletion(ClaimCompletion&&) = delete;
        ClaimCompletion& operator=(ClaimCompletion&&) = delete;

        ClaimCompletion(ThreadedFrameSlots& storage, HandoverFrame claimed)
            : frameSlots(&storage), frame(std::move(claimed))
        {
        }
        ~ClaimCompletion()
        {
            frameSlots->complete(frame);
        }

        ThreadedFrameSlots* frameSlots;
        HandoverFrame frame;
    };
} // namespace

ThreadedGlBackend::ThreadedGlBackend() = default;

ThreadedGlBackend::~ThreadedGlBackend()
{
    // If the owner did not release through the worker, stopDedicatedThread()
    // still runs releaseResources() there (which deletes mRhi with the context
    // current). The delete below is only a fallback for a worker that never
    // ran; a successful teardown leaves mRhi null.
    ThreadedGlBackend::stopDedicatedThread(); // NOSONAR - non-virtual teardown call in destructor
    mRhi.reset();

    // The context was moved back to the host by releaseResources(). Destroy
    // the FBO/context/surface here, on the thread that created the surface.
    if (mCtx && mCtx->thread() == QThread::currentThread() && mSurface)
    {
        mCtx->makeCurrent(mSurface.get());
        mFbo.reset();
        mCtx->doneCurrent();
    }
    destroyContextAndSurface();
}

bool ThreadedGlBackend::startDedicatedThread()
{
    if (mThread.isRunning())
        return true;
    if (mWorker)
        return false;

    // QOffscreenSurface must be created on the GUI thread. The context is
    // created beside it and then moved to the render thread, matching Qt's
    // threaded QQuickRenderControl example.
    if (!createContextAndSurface())
        return false;
    mHostThread = QThread::currentThread();

    // Start the thread before handing any object to it: if the platform
    // refuses to create the thread, the context has not been moved yet and can
    // still be destroyed on this thread. QThread::start() sets running before
    // returning (and leaves it false when thread creation failed).
    mThread.start();
    if (!mThread.isRunning())
    {
        qCritical() << "ThreadedGlBackend: could not start the QML render thread";
        destroyContextAndSurface();
        return false;
    }
    mCtx->moveToThread(&mThread);

    // The worker has no parent. QThread::finished -> deleteLater is the standard
    // Qt worker lifetime pair: the object is deleted by its own thread as the
    // event loop finishes, never by the host thread behind its back. It is
    // created only once the thread is running, so a start failure cannot leave
    // an undeleted worker behind.
    auto worker = std::make_unique<QObject>();
    mWorker = worker.get();
    mWorker->moveToThread(&mThread);
    QObject::connect(&mThread, &QThread::finished, mWorker, &QObject::deleteLater);
    (void)worker.release(); // the finished/deleteLater connection now owns the worker
    return true;
}

bool ThreadedGlBackend::runOnDedicatedThread(const std::function<void()>& fn)
{
    if (!mWorker)
        return false;
    if (QThread::currentThread() == &mThread)
    {
        fn();
        return true;
    }
    return QMetaObject::invokeMethod(mWorker, fn, Qt::BlockingQueuedConnection);
}

bool ThreadedGlBackend::postToDedicatedThread(const std::function<void()>& fn)
{
    if (!mWorker)
        return false;
    if (QThread::currentThread() == &mThread)
    {
        fn();
        return true;
    }
    return QMetaObject::invokeMethod(mWorker, fn, Qt::QueuedConnection);
}

void ThreadedGlBackend::stopDedicatedThread()
{
    if (mThread.isRunning())
    {
        if (mWorker)
        {
            // Release GL handles before the event loop goes away. QmlRenderTarget
            // normally does this after destroying its render control; this second
            // call is intentionally idempotent and also covers direct backend users.
            // Qualified so the destructor path is not a virtual call; no derived
            // class overrides these hooks (issue #102 analyzer finding).
            if (QThread::currentThread() == &mThread)
                ThreadedGlBackend::releaseResources();
            else if (!QMetaObject::invokeMethod(
                         mWorker, [this] { ThreadedGlBackend::releaseResources(); }, Qt::BlockingQueuedConnection))
                qWarning() << "ThreadedGlBackend: could not release GL resources on the worker";
        }

        mThread.quit();
        if (QThread::currentThread() != &mThread)
            mThread.wait();
    }
    // The thread is stopped (or was never started, in which case no worker was
    // created either); the finished/deleteLater connection owns the worker
    // from here on and Qt processed its deferred deletion as the thread ended.
    mWorker = nullptr;
}

void ThreadedGlBackend::releaseResources()
{
    // The GL objects belong to the worker thread whenever it is running. If a
    // caller on another thread asks for release while the worker is alive, forward
    // it there instead of touching a foreign-thread context; the host fallback is
    // only for a worker that never started or has already stopped.
    if (mThread.isRunning() && mWorker && QThread::currentThread() != &mThread)
    {
        // Qualified for the same destructor-path reason as stopDedicatedThread().
        if (!ThreadedGlBackend::runOnDedicatedThread([this] { ThreadedGlBackend::releaseResources(); }))
            qWarning() << "ThreadedGlBackend: could not dispatch GL resource release to the worker";
        return;
    }

    if (QThread::currentThread() == &mThread)
    {
        if (!mWorkerResourcesReleased)
            releaseWorkerResources();
        mSlots.resize(0, 0);
        return;
    }

    // Called without a running worker (for example before start): release on
    // the calling thread, which is also where the surface was created.
    QtGlBackend::releaseResources();
    mSlots.resize(0, 0);
}

void ThreadedGlBackend::releaseWorkerResources()
{
    if (mCtx && mSurface)
    {
        mCtx->makeCurrent(mSurface.get());
        mFbo.reset();
        mRhi.reset();
        mCtx->doneCurrent();

        if (mHostThread && mHostThread != QThread::currentThread())
            mCtx->moveToThread(mHostThread);
    }
    mPixelBuf.clear();
    mReadFormatChecked = false;
    mReadFormatOk = false;
    // Keep mWin/mWinName until destroyContextAndSurface(): QmlRenderTarget
    // destroys Ogre textures on the host after the worker stops and needs
    // activateOgreContext() to restore Ogre's own context first.
    mWorkerResourcesReleased = true;
}

bool ThreadedGlBackend::create(Ogre::RenderWindow* win, int w, int h)
{
    if (!QtGlBackend::create(win, w, h))
        return false;

    mWorkerResourcesReleased = false;

    // Create the QRhi explicitly with the fallback surface Qt requires for the
    // GL backend (QRhi::create with null params crashes on this stack; PLAN.md
    // §7d item 2). The render control then wraps this QRhi instead of creating
    // one privately, so its lifetime is owned here on the worker thread.
    QRhiGles2InitParams params;
    params.format = mCtx->format();
    params.fallbackSurface = mSurface.get();
    QRhiGles2NativeHandles importDev;
    importDev.context = mCtx.get();
    mRhi.reset(QRhi::create(QRhi::OpenGLES2, &params, {}, &importDev));
    if (!mRhi)
    {
        qCritical() << "ThreadedGlBackend: failed to create QRhi for the QML context";
        mCtx->doneCurrent();
        return false;
    }

    mSlots.resize(w, h);
    return true;
}

QQuickGraphicsDevice ThreadedGlBackend::graphicsDevice() const
{
    if (mRhi)
        return QQuickGraphicsDevice::fromRhi(mRhi.get());
    return QtGlBackend::graphicsDevice();
}

bool ThreadedGlBackend::frameHandoverFailed(FrameHandoverStage stage) const
{
    return stage == FrameHandoverStage::Readback ? mReadbackFailed.load() : mUploadFailed.load();
}

QQuickRenderTarget ThreadedGlBackend::resize(int w, int h)
{
    QQuickRenderTarget target = QtGlBackend::resize(w, h);
    // QtGlBackend::resize leaves the context current on success for the caller
    // to install the new target. On the split path the window lives on the GUI
    // thread, so the target is returned by value and the worker releases the
    // context first. Failure paths already released it inside QtGlBackend.
    if (QThread::currentThread() == &mThread && !target.isNull())
    {
        if (mCtx)
            mCtx->doneCurrent();
        // Old published slots are discarded; ThreadedHandover keeps the sequence
        // monotonic across the rebuild.
        mSlots.resize(w, h);
    }
    return target;
}

QImage ThreadedGlBackend::readback()
{
    mReadbackFailed.store(false);
    const auto token = mSlots.acquireForWriting();
    if (!token.has_value())
        return {}; // both slots are published or consumed: skip, never overwrite

    // Use the existing, measured GL readback implementation on the worker. Its
    // QImage is only a temporary view; write() copies it into the owned slot
    // while holding the slot mutex, so resize cannot invalidate the copy.
    const QImage source = QtGlBackend::readback();
    if (source.isNull())
    {
        // A full slot pool is normal flow control; a failed GL read is not.
        mReadbackFailed.store(true);
        if (!mReadbackFailedWarningReported)
        {
            mReadbackFailedWarningReported = true;
            qWarning() << "ThreadedGlBackend: GL readback failed - keeping the previous overlay frame";
        }
        mSlots.abort(*token);
        return {};
    }
    if (!mSlots.write(*token, source) || !mSlots.publish(*token))
    {
        mReadbackFailed.store(true);
        mSlots.abort(*token);
        return {};
    }

    // The threaded caller only needs a non-null success indicator. The source is
    // the backend's temporary readback view, not a slot view; published pixels
    // are consumed exclusively through ThreadedFrameSlots::copy().
    return source;
}

bool ThreadedGlBackend::readbackInto(Ogre::HardwarePixelBuffer& buf)
{
    mUploadFailed.store(false);
    const auto claimed = mSlots.claimNewest();
    if (!claimed.has_value())
        return false; // no newly published frame: the previous texture stays valid
    ClaimCompletion completion(mSlots, *claimed);

    const QImage image = mSlots.copy(*claimed);
    if (image.isNull())
    {
        mUploadFailed.store(true);
        return false;
    }

    if (int(buf.getWidth()) < image.width() || int(buf.getHeight()) < image.height())
    {
        mUploadFailed.store(true);
        if (!mUploadWarningReported)
        {
            qWarning() << "ThreadedGlBackend: overlay texture is smaller than the published frame";
            mUploadWarningReported = true;
        }
        return false;
    }
    if (buf.getFormat() != Ogre::PF_A8R8G8B8)
    {
        mUploadFailed.store(true);
        if (!mUploadWarningReported)
        {
            qWarning() << "ThreadedGlBackend: the overlay texture must use PF_A8R8G8B8";
            mUploadWarningReported = true;
        }
        return false;
    }

    // The Ogre context belongs to the scene thread, not the Qt worker, and
    // unlock() uploads through it. Check it before taking the lock: a failed
    // activation then returns without an open lock, so unlock() never runs on
    // whatever context the scene thread happens to have (or none).
    if (!activateOgreContext())
    {
        mUploadFailed.store(true);
        return false;
    }

    const int w = image.width();
    const int h = image.height();
    const Ogre::PixelBox& dst = buf.lock(Ogre::Box(0, 0, w, h), Ogre::HardwareBuffer::HBL_WRITE_ONLY);
    if (!dst.data)
    {
        mUploadFailed.store(true);
        qWarning() << "ThreadedGlBackend: could not lock the overlay texture buffer";
        buf.unlock();
        return false;
    }

    // PixelBox::rowPitch counts pixels in Ogre 14. Copy only the frame rows;
    // a grow-only Ogre allocation may be wider/taller than the QML target.
    auto* destination = static_cast<uchar*>(dst.data);
    const size_t dstRowBytes = dst.rowPitch * Ogre::PixelUtil::getNumElemBytes(dst.format);
    for (int row = 0; row < h; ++row)
        std::memcpy(destination + size_t(row) * dstRowBytes, image.constScanLine(row), size_t(w) * 4);

    // Context is active (checked before lock); unlock() performs the upload.
    buf.unlock();
    return true;
}
