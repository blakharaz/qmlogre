#pragma once

#include <cstddef>
#include <limits>
#include <span>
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
///
/// Safe C++ scope (issue #106): the frame regions travel as spans and every
/// extent is verified before a byte is touched; there is no raw pointer
/// arithmetic and no unchecked indexing in this header.

/// What one transactional attempt achieved.
enum class FusedReadbackResult
{
    Published,      ///< the complete frame was written to the destination and unlocked.
    ReadFailed,     ///< the GL read reported an incomplete frame; the destination is untouched.
    ActivateFailed, ///< no usable Ogre context; the destination is untouched, nothing unlocked.
    LockFailed,     ///< the destination refused the lock; it was unlocked again, nothing written.
    WriteFailed,    ///< the frame does not fit the locked region; it was unlocked again, nothing written.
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
    /// texture allocation. Implementations go through copyFrameRows(), which
    /// verifies the extent first: false means the frame did not fit and not a
    /// single byte was written.
    virtual bool writeFrame(std::span<const unsigned char> staging, int width, int height) = 0;

    /// Unlocks the region - the publish. On the success path it runs after
    /// writeFrame() with a complete frame; on the lock/write-failure path it
    /// runs without a write to balance Ogre's accounting.
    virtual void unlockFrame() = 0;
};

/// Copies `height` rows of `width` * 4 bytes from the tight staging storage
/// into a destination region with its own row pitch (`dstRowBytes`, in bytes).
/// `dst` is the whole locked destination region and `staging` the tight
/// temporary storage; the described extents are verified first, and false is
/// returned - having written nothing - when the dimensions are negative, a
/// frame row would overflow `size_t` (32-bit guard; `int` widths cannot get
/// there on 64-bit), the pitch is narrower than one frame row, or either span
/// is smaller than the described rows. Pure address math, tested directly in
/// tests/test_fused_readback.cpp.
inline bool copyFrameRows(std::span<unsigned char> dst, std::size_t dstRowBytes, std::span<const unsigned char> staging,
                          int width, int height)
{
    if (width < 0 || height < 0)
        return false;
    if (std::size_t(width) > std::numeric_limits<std::size_t>::max() / 4)
        return false; // a frame row would overflow size_t (32-bit guard)
    const std::size_t frameBytes = std::size_t(width) * 4;
    if (dstRowBytes < frameBytes)
        return false; // rows would overlap
    if (frameBytes == 0 || height == 0)
        return true; // nothing to copy, whatever the pitch

    // Staging is tight: `height` rows of frameBytes (exact, overflow-free check).
    if (std::size_t(height) > staging.size() / frameBytes)
        return false;
    // Destination extent: the last row starts within `dst` and one frame row
    // fits after it, checked without adding.
    if (std::size_t(height - 1) > std::numeric_limits<std::size_t>::max() / dstRowBytes)
        return false;
    if (const std::size_t lastRowStart = dstRowBytes * std::size_t(height - 1);
        lastRowStart > dst.size() || frameBytes > dst.size() - lastRowStart)
        return false;

    for (int row = 0; row < height; ++row)
    {
        const std::size_t dstRow = dstRowBytes * std::size_t(row);
        const std::size_t srcRow = frameBytes * std::size_t(row);
        // Per-row slices, so the inner loop copies through bounds-known spans
        // instead of two guarded byte indexes per byte. Safe C++ v0.5.32
        // rejects std::memcpy/copy_n/copy to an output iterator (SCX0028 /
        // SCX0140) but accepts subspan slices; the compiler still turns the
        // inner loop into bulk moves (g++ -O3 probe, 1920x1080: per-byte 5.18
        // ms -> sliced 1.05 ms; clang++ -O3 already vectorized both at ~1.0
        // ms; memcpy baseline 0.72 ms).
        if (dstRow > dst.size() || frameBytes > dst.size() - dstRow)
            return false;
        if (srcRow > staging.size() || frameBytes > staging.size() - srcRow)
            return false;
        const std::span<unsigned char> dstSlice = dst.subspan(dstRow, frameBytes);
        const std::span<const unsigned char> srcSlice = staging.subspan(srcRow, frameBytes);
        for (std::size_t b = 0; b < frameBytes; ++b)
            dstSlice[b] = srcSlice[b];
    }
    return true;
}

/// Runs one transactional attempt, in publish order: read -> activate -> lock
/// -> write -> unlock.
///
/// `readFrame` fills the caller's temporary CPU storage (tight, `width` * 4
/// bytes per row, passed as the staging span) and returns whether the frame is
/// complete - only the ES tier can detect a rejected read, so the desktop tier
/// always reports success. `activateOgre` reports whether Ogre's side is usable
/// for the upload (a GL render system switches to its own context; Vulkan has
/// nothing to activate).
///
/// A failed stage stops the transaction: the destination sees no
/// lockFrame()/writeFrame()/unlockFrame() at all unless every stage before it
/// succeeded, so a failed read or activation publishes nothing and the texture
/// keeps its last good frame. A failed lock or write unlocks again (Ogre's
/// accounting) without writing. Nothing is kept between attempts - the frame
/// stays retryable, and any non-Published result sends the caller back to the
/// next pump tick.
template <typename ReadFrame, typename ActivateOgre>
FusedReadbackResult runFusedReadback(IFusedDestination& destination, std::span<unsigned char> staging, int width,
                                     int height, ReadFrame&& readFrame, ActivateOgre&& activateOgre)
{
    using enum FusedReadbackResult;
    if (!std::forward<ReadFrame>(readFrame)(staging))
        return ReadFailed;
    if (!std::forward<ActivateOgre>(activateOgre)())
        return ActivateFailed;
    if (!destination.lockFrame(width, height))
    {
        destination.unlockFrame(); // balance the refused lock; nothing was written
        return LockFailed;
    }
    if (!destination.writeFrame(staging, width, height))
    {
        destination.unlockFrame(); // balance the refused write; nothing was written
        return WriteFailed;
    }
    destination.unlockFrame(); // the publish: a complete frame, both stages green
    return Published;
}
