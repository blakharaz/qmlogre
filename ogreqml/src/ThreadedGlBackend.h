#pragma once

#include "QtGlBackend.h"
#include "ThreadedFrameSlots.h"

#include <QObject>
#include <QThread>

class QRhi;

#include <functional>

/// OpenGL backend with all Qt Quick/GL work pinned to one dedicated thread.
///
/// The leaf classes supply only the Ogre plugin's context binding. This class
/// owns the worker and the CPU handover: readback() runs on the worker and
/// publishes a slot; readbackInto() runs on the scene thread, claims that slot
/// and uploads it without touching the Qt GL context. The render control and
/// QQuickWindow themselves are driven through the generic OverlayBackend
/// invocation methods by QmlRenderTarget.
class ThreadedGlBackend : public QtGlBackend
{
public:
    ThreadedGlBackend() = default;
    ~ThreadedGlBackend() override;

    bool usesDedicatedThread() const override
    {
        return true;
    }
    QThread* dedicatedThread() const override
    {
        return const_cast<QThread*>(&mThread);
    }
    bool startDedicatedThread() override;
    bool runOnDedicatedThread(const std::function<void()>& fn) override;
    bool postToDedicatedThread(const std::function<void()>& fn) override;
    void stopDedicatedThread() override;
    void releaseResources() override;

    bool create(Ogre::RenderWindow* win, int w, int h) override;
    QQuickRenderTarget resize(int w, int h) override;
    QQuickGraphicsDevice graphicsDevice() const override;

    /// Worker-side capture: read the current FBO into a free CPU slot and publish
    /// it. A full slot pool skips the frame instead of overwriting a live one.
    QImage readback() override;

    /// Scene-thread-side upload: claim the newest published slot and write it to
    /// the Ogre buffer. No Qt object or Qt GL call is made on this thread.
    bool readbackInto(Ogre::HardwarePixelBuffer& buf) override;

private:
    QThread mThread;
    /// The thread that created the context and offscreen surface (normally the
    /// GUI thread). The context is moved back here during releaseResources().
    QThread* mHostThread = nullptr;
    /// Owned by the QThread::finished/deleteLater connection after start. The
    /// pointer is null while no worker exists; see start/stopDedicatedThread().
    QObject* mWorker = nullptr;
    ThreadedFrameSlots mSlots;
    /// QRhi created on the worker against the GUI-thread surface; handed to
    /// the render control through QQuickGraphicsDevice::fromRhi() and destroyed
    /// on the worker before the context moves back.
    QRhi* mRhi = nullptr;
    /// Set once releaseResources() has released the worker-owned GL objects and
    /// moved the context back to the host thread; makes the second call (from
    /// stopDedicatedThread) a no-op instead of touching a foreign-thread context.
    bool mWorkerResourcesReleased = false;
    bool mUploadWarningReported = false;
    bool mReadbackFailedWarningReported = false;
};
