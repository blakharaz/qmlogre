#pragma once

#include <functional>

/// Orders one manually driven QQuickRenderControl frame across the GUI/render
/// thread boundary (issue #94).
///
/// `polish` runs on the caller (the QML/GUI thread). `beginAndSync` runs on the
/// render thread through `invoke`, which must be a blocking invocation: Qt
/// requires the GUI thread to stay blocked for the duration of sync().
/// `finish` (render, endFrame, readback) is queued through `post`, so rendering
/// and the readback can continue after the caller returns. The callbacks are
/// supplied by QmlRenderTarget; this helper contains no Qt object affinity
/// assumptions and is headless-testable.
class ThreadedFramePump
{
public:
    using Fn = std::function<void()>;
    using Invoke = std::function<bool(const Fn&)>;
    using Post = std::function<bool(const Fn&)>;

    /// Returns false when begin/sync cannot be dispatched or the frame cannot be
    /// begun, or when the asynchronous finish cannot be queued. `beginAndSync`
    /// returns true once beginFrame() ran; a failed sync() is still a begun
    /// frame, so finish (at least endFrame) is posted for it. If queueing finish
    /// fails after that point, `abort` runs through `invoke` on the render thread
    /// to close the begun frame before returning false.
    template <typename Polish, typename BeginAndSync, typename Finish, typename Abort, typename InvokeFn,
              typename PostFn>
    bool run(const Polish& polish, const BeginAndSync& beginAndSync, const Finish& finish, const Abort& abort,
             const InvokeFn& invoke, const PostFn& post) const
    {
        polish();

        if (bool begun = false; !invoke([&begun, &beginAndSync] { begun = beginAndSync(); }) || !begun)
            return false;

        if (post(finish))
            return true;

        // The frame was begun; close it so the render control is not left
        // recording. Best effort: if the render thread is gone, invoke fails
        // and teardown has to handle the half-open frame.
        invoke(abort);
        return false;
    }
};
