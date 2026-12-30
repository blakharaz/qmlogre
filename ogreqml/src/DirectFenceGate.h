#pragma once

#include <utility>

/// The fence/queue lifecycle policy of the direct render path's layout barriers
/// (issue #103).
///
/// VulkanDirectBackend submits one command buffer per layout transition and
/// tracks it with a single fence: vkQueueSubmit with a signaled fence is
/// undefined, so every path that submits must first wait for the previous
/// barrier's fence and reset it, and every path that releases GPU resources
/// must first drain the queue. A failed wait, reset or drain must not flip the
/// in-flight state, or the next submit can run on a fence that is still
/// signaled - and teardown must not destroy the fence or command pool while
/// the queue may still work on them.
///
/// These decisions live here, free of driver types, so the failure paths can be
/// tested headless with a fake function table (tests/test_direct_fence_gate.cpp);
/// the backend adapts QVulkanDeviceFunctions onto IFenceQueue. The command
/// buffer recording itself stays in the backend - it is Vulkan plumbing, not
/// policy - and reaches the machine as the `recordAndSubmit` step of submit().

/// What a vkQueueWaitIdle drain achieved, as the policy reads it.
enum class QueueDrain
{
    Drained,    ///< VK_SUCCESS: the queue is idle and the fence can be reset.
    DeviceLost, ///< VK_ERROR_DEVICE_LOST: no in-flight work can touch the image
                ///  any more, so the release is as safe as after a success.
    Failed,     ///< anything else: the queue state is unknown and work may
                ///  still be in flight.
};

/// The Vulkan calls the gate makes, as outcomes it can reason about.
class IFenceQueue
{
public:
    virtual ~IFenceQueue() = default;

    /// Waits for the in-flight barrier fence (vkWaitForFences, unlimited
    /// timeout). False when the wait itself failed.
    virtual bool waitForFence() = 0;

    /// Resets the barrier fence (vkResetFences). Resetting an already-unsignaled
    /// fence is a legal no-op; an implementation with no fence to reset reports
    /// success without calling the driver.
    virtual bool resetFence() = 0;

    /// Drains the graphics queue (vkQueueWaitIdle).
    virtual QueueDrain queueWaitIdle() = 0;
};

/// The in-flight state of the layout-barrier fence, and the policy around it.
/// Nothing here calls the driver directly; the caller supplies the outcomes
/// through IFenceQueue, and the command recording between the fence reset and
/// the submit as `recordAndSubmit`.
class DirectFenceGate
{
public:
    /// Runs one barrier submit: waits for and resets the previous fence while
    /// one is in flight, then runs `recordAndSubmit` (the backend's
    /// command-buffer record + vkQueueSubmit) and marks the fence in flight
    /// only if that succeeded.
    ///
    /// A failure never loses track of the fence: a failed wait or reset keeps
    /// the previous barrier in flight - the fence may still be signaled, and
    /// submitting on it is undefined - and `recordAndSubmit` does not run, so
    /// the caller's record stays where it was and the next attempt retries. A
    /// failed record/submit leaves the fence untracked: the wait/reset already
    /// unsignaled it and nothing was submitted. The bit is cleared before
    /// `recordAndSubmit` runs, so a failure there cannot strand a
    /// tracked-but-unsignaled fence (the next submit would then wait on a
    /// fence nobody signals).
    template <typename RecordAndSubmit> bool submit(IFenceQueue& queue, RecordAndSubmit&& recordAndSubmit)
    {
        if (mInFlight)
        {
            if (!queue.waitForFence())
                return false; // keep tracking: the previous barrier may still run
            if (!queue.resetFence())
                return false; // keep tracking: the next submit retries the reset
            mInFlight = false;
        }
        if (!std::forward<RecordAndSubmit>(recordAndSubmit)())
            return false; // nothing was submitted; the fence stays unsignaled
        mInFlight = true;
        return true;
    }

    /// Drains the queue and releases the fence. Returns whether releasing GPU
    /// resources is safe - a drained queue, or device loss. A failed reset
    /// after a successful drain still counts as drained (the queue is idle, so
    /// texture release and teardown are safe) but keeps the fence tracked: the
    /// fence may still be signaled, and the next submit waits and retries the
    /// reset rather than submitting on it. A failed drain leaves the queue
    /// state unknown: the fence stays tracked and the caller keeps retired
    /// resources pending for a later attempt.
    bool drain(IFenceQueue& queue)
    {
        switch (queue.queueWaitIdle())
        {
        case QueueDrain::DeviceLost:
            mInFlight = false; // no in-flight work can touch the image any more
            return true;
        case QueueDrain::Failed:
            return false; // queue state unknown: keep tracking, keep resources pending
        case QueueDrain::Drained:
            break;
        }
        if (!queue.resetFence())
            return true; // the queue itself is drained; the fence stays tracked
        mInFlight = false;
        return true;
    }

    /// Exactly the fence's state: true while a barrier submit has not been
    /// waited and reset yet.
    bool inFlight() const
    {
        return mInFlight;
    }

private:
    bool mInFlight = false;
};