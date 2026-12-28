#pragma once

#include <atomic>
#include <format>
#include <optional>
#include <string>
#include <utility>
#include <vector>

/// Failure-path rules of QmlRenderTarget's direct texture lifecycle, free of Ogre
/// types so the decisions can be tested headless (issue #97 findings 4/5).

/// True when a frame both drew and was handed over. Anything less leaves the
/// previous frame on screen and is not counted; the caller keeps the target dirty
/// so the next pump tick retries from where the backend failed.
inline bool overlayFrameProduced(bool drew, bool handedOver)
{
    return drew && handedOver;
}

/// True when a threaded frame needs another attempt. An empty drain or a
/// full-slot skip is normal flow control; only a detected handover failure with
/// no produced frame re-arms the dirty flag.
inline bool threadedHandoverNeedsRetry(bool frameProduced, bool handoverFailed)
{
    return !frameProduced && handoverFailed;
}

/// Texture destruction needs both a drained scene queue and a verified Ogre
/// context. A drained worker alone does not make glDeleteTextures safe.
inline bool teardownMayReleaseTextures(bool queueDrained, bool contextActive)
{
    return queueDrained && contextActive;
}

/// Marks `name` as superseded by a resize. The old Ogre texture has to stay
/// registered: the scene graph may still hold a render target built on its image
/// until a frame rendered through the replacement was handed over. Empty names
/// (no previous texture) are ignored.
inline void retireSupersededTexture(std::vector<std::string>& pending, std::string name)
{
    if (!name.empty())
        pending.push_back(std::move(name));
}

/// True when a failed frame left retired textures pending and the retry frame
/// just succeeded: the caller drains the shared queue and frees them. A failed
/// retry keeps them pending; no pending texture means no wait is needed.
inline bool pumpRetryReleasesRetiredTextures(bool direct, bool frameProduced, bool hasRetired)
{
    return direct && frameProduced && hasRetired;
}

/// The pending names that may now be freed. Only a handed-over frame whose queue
/// drain succeeded lets the scene graph release its reference to the old target;
/// a failed frame or drain keeps the whole pending set for the next attempt.
inline std::vector<std::string> releasableTexturesAfterFrame(std::vector<std::string>& pending, bool handedOver,
                                                             bool queueDrained)
{
    if (!handedOver || !queueDrained)
        return {};
    std::vector<std::string> releasable;
    releasable.swap(pending);
    return releasable;
}

/// True when a drain attempt left retired textures pending: the caller keeps
/// the target dirty so the next pump tick retries instead of waiting for an
/// unrelated UI change to produce another frame.
inline bool retryRetiredTextureDrain(bool drainAttempted, bool stillPending)
{
    return drainAttempted && stillPending;
}

/// True when a direct-mode resize may allocate its replacement texture. A
/// still-pending retirement means the previous replacement never handed over a
/// frame (or its queue drain failed), so accepting another extent would only
/// accumulate allocations on Ogre's shared device; the resize is refused until a
/// later frame drains and releases the pending set. Readback has no retirement.
inline bool directResizeMayAllocate(bool direct, bool hasRetired)
{
    return !direct || !hasRetired;
}

/// Records a direct resize refused by the allocation guard, keeping only the
/// latest request so a burst of blocked resizes replays the final geometry.
template <typename Geometry> inline void rememberBlockedResize(std::optional<Geometry>& pending, Geometry geometry)
{
    pending = std::move(geometry);
}

/// True when a blocked direct resize can be replayed now: there is a pending
/// request, the target is direct, and no retirement is still pending (the same
/// condition as directResizeMayAllocate() restricted to direct targets).
inline bool pendingResizeReadyToReplay(bool hasPending, bool direct, bool hasRetired)
{
    return hasPending && direct && !hasRetired;
}

/// Automatic replay attempts for a deferred direct resize. A recoverable failure
/// is retried on the next pump tick, but a persistently failing request stops
/// retrying after this many attempts (and waits for a new geometry request)
/// instead of repeating the GPU allocation and its log every tick.
constexpr int deferredResizeReplayAttempts = 3;

inline bool deferredResizeMayRetry(int failedAttempts)
{
    return failedAttempts < deferredResizeReplayAttempts;
}

/// True when a pending direct resize should be replayed automatically on this
/// pump tick: the geometry is replayable and the bounded retry budget is not
/// exhausted. Separate from pendingResizeReadyToReplay() so the frame loop can
/// resume drawing the old target once retries stop.
inline bool pendingResizeMayReplay(bool hasPending, bool direct, bool hasRetired, int failedAttempts)
{
    return pendingResizeReadyToReplay(hasPending, direct, hasRetired) && deferredResizeMayRetry(failedAttempts);
}

/// Everything still pending, for teardown when no further frame will run.
inline std::vector<std::string> takePendingTextures(std::vector<std::string>& pending)
{
    std::vector<std::string> all;
    all.swap(pending);
    return all;
}

/// Process-wide sequence for overlay texture names. A teardown whose drain fails
/// leaves textures registered in Ogre's TextureManager; a later target instance
/// in the same process must not request one of those occupied names again.
inline std::string nextOverlayTextureName()
{
    static std::atomic<unsigned long> serial{0};
    return std::format("QmlOverlay_{}", serial.fetch_add(1) + 1);
}
