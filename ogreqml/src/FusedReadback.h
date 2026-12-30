#pragma once

#include <cstddef>
#include <cstring>
#include <utility>

/// The synchronous fused readback upload as a transaction (issue #104).
///
/// QtGlBackend::readbackInto() used to read the FBO straight into the locked
/// Ogre texture buffer and unlock() it unconditionally: a driver-rejected ES
/// read published a mixture of new and stale rows, and a failed Ogre context
/// activation still ran the unlock - the texture upload then happened without a
/// usable context. HardwarePixelBuffer offers no way to cancel a publish, so
/// the frame now lands in temporary CPU storage first, and the destination is
/// locked, written and unlocked only after both the read and the activation
/// succeeded. A failed attempt touches nothing and leaves the frame retryable:
/// the caller re-flags the next pump tick (QmlRenderTarget::renderIfDirty())
/// and the whole sequence runs again from the read.
///
/// These decisions live here, free of GL/Ogre types, so the failure ordering
/// can be tested headless (tests/test_fused_readback.cpp); QtGlBackend adapts
/// Ogre::HardwarePixelBuffer onto IFusedDestination. The threaded GL backends
/// do not use this path - ThreadedGlBackend::readbackInto() uploads a published
/// CPU slot and checks the activation before locking (PLAN.md §7d). The only
/// backend running it today is VulkanBackend (QML on OpenGL, Ogre's Vulkan
/// render system through the texture's staging buffer).

/// What one transactional attempt achieved.
enum class FusedReadbackResult
{
    Published,      ///< the complete frame was written to the destination and unlocked.
    ReadFailed,     ///< the GL read reported an incomplete frame; the destination is untouched.
    ActivateFailed, ///< no usable Ogre context; the destination is untouched, nothing unlocked.
    LockFailed,     ///< the destination refused the lock; it was unlocked again, nothing written.
};

/// The destination side of the transaction: a frame region of an Ogre hardware
/// pixel buffer (the overlay texture). The publish side effect - GL: texSubImage
/// in Ogre's context; Vulkan: the staging-buffer handover - belongs to
/// unlockFrame(), which is why the runner only calls it after lockFrame()
/// succeeded, and (for the write case) after writeFrame() ran.
class IFusedDestination
{
public:
    virtual ~IFusedDestination() = default;

    /// Locks the `width` x `height` frame region for CPU writing. False when
    /// the lock failed; the runner then calls unlockFrame() to balance Ogre's
    /// lock accounting and gives up without writing.
    virtual bool lockFrame(int width, int height) = 0;

    /// Copies the complete frame from the tight temporary storage (`width` * 4
    /// bytes per row) into the locked region, which may be wider - a grow-only
    /// texture allocation. Implementations go through copyFrameRows().
    virtual void writeFrame(const unsigned char* staging, int width, int height) = 0;

    /// Unlocks the region - the publish. Only ever called after lockFrame()
    /// succeeded; after writeFrame() ran, except on the lock-failure path where
    /// it balances the refused lock.
    virtual void unlockFrame() = 0;
};

/// Copies `height` rows of `width` * 4 bytes from the tight staging storage
/// into a destination region with its own row pitch (`dstRowBytes`, in bytes).
/// `dstRowBytes` must be at least `width` * 4 - the backend's size pre-check
/// (destination at least as large as the frame) guarantees it; this helper
/// assumes it and would otherwise write past the region. Pure address math -
/// the backend adapter cannot run headless, so this is tested directly in
/// tests/test_fused_readback.cpp.
inline void copyFrameRows(unsigned char* dst, std::size_t dstRowBytes, const unsigned char* staging, int width,
                          int height)
{
    const std::size_t frameBytes = std::size_t(width) * 4;
    for (int row = 0; row < height; ++row)
    {
        std::memcpy(dst + std::size_t(row) * dstRowBytes, staging + std::size_t(row) * frameBytes, frameBytes);
    }
}

/// Runs one transactional attempt, in publish order: read -> activate -> lock
/// -> write -> unlock.
///
/// `readFrame` fills the caller's temporary CPU storage (tight, `width` * 4
/// bytes per row) and returns whether the frame is complete - only the ES tier
/// can detect a rejected read, so the desktop tier always reports success.
/// `activateOgre` reports whether Ogre's side is usable for the upload (a GL
/// render system switches to its own context; Vulkan has nothing to activate).
///
/// A failed stage stops the transaction: the destination sees no
/// lockFrame()/writeFrame()/unlockFrame() at all unless every stage before it
/// succeeded, so a failed read or activation publishes nothing and the texture
/// keeps its last good frame. A failed lock unlocks again (Ogre's accounting)
/// without writing. Nothing is kept between attempts - the frame stays
/// retryable, and any non-Published result sends the caller back to the next
/// pump tick.
template <typename ReadFrame, typename ActivateOgre>
FusedReadbackResult runFusedReadback(IFusedDestination& destination, unsigned char* staging, int width, int height,
                                     ReadFrame&& readFrame, ActivateOgre&& activateOgre)
{
    if (!std::forward<ReadFrame>(readFrame)(staging))
        return FusedReadbackResult::ReadFailed;
    if (!std::forward<ActivateOgre>(activateOgre)())
        return FusedReadbackResult::ActivateFailed;
    if (!destination.lockFrame(width, height))
    {
        destination.unlockFrame(); // balance the refused lock; nothing was written
        return FusedReadbackResult::LockFailed;
    }
    destination.writeFrame(staging, width, height);
    destination.unlockFrame(); // the publish: a complete frame, both stages green
    return FusedReadbackResult::Published;
}