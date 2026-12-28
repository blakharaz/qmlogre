#pragma once

#include <QString>

/// The pure rule behind the demo's headless smoke run (issue #4), free of Ogre and
/// Qt types so it can be unit tested without a display or a GPU. `--frames N` arms a
/// frame budget; the run composites render-loop frames and, once the budget is
/// reached, passes only if the QML overlay pump actually produced a frame. PLAN.md
/// §7c's whole point is that pump, so "N composited frames, zero overlay frames" is
/// the exact silent breakage this test exists to catch. main.cpp feeds it the two
/// counters (the render-loop frame count and `QmlRenderTarget::overlayFrames()`);
/// the decision is pure arithmetic, the wiring that reads them is what needs a GPU.
namespace SmokeRules
{

    /// One step of the smoke decision, evaluated after each composited frame.
    enum class Decision
    {
        /// No frame budget (`--frames` not given): the run is not a smoke run.
        NotRequested,
        /// Budgeted, but the render loop has not composited enough frames yet.
        Continue,
        /// Budget reached and the overlay produced at least one frame.
        Pass,
        /// Budget reached but the overlay produced nothing: the pump is dead.
        Fail,
    };

    /// True when `framesRequested` (the `--frames` value) arms a smoke run. 0 means the
    /// flag was not given and the run is ended only by closing the window.
    constexpr bool armed(int framesRequested)
    {
        return framesRequested > 0;
    }

    /// Reads a frame budget from text - `--frames <count>` and `OGREQML_FRAMES` share
    /// this, so both reject the same nonsense: anything that is not a positive integer
    /// is an error. Without the check a typo silently becomes an unbounded run, which
    /// in CI is a job that times out instead of one that says what was wrong.
    ///
    /// Empty text is the one difference: an unset `OGREQML_FRAMES` means "not given"
    /// (the default), but QCommandLineParser reports `--frames=` as *set* with an empty
    /// value (measured with Qt 6.12.1: isSet=1, value=<>), so the CLI passes
    /// `emptyMeansUnset=false` to reject it rather than silently dropping the budget.
    inline int parseFrameBudget(const QString& text, bool& ok, bool emptyMeansUnset = true)
    {
        if (text.isEmpty())
        {
            ok = emptyMeansUnset;
            return 0;
        }

        bool isNumber = false;
        const int frames = text.toInt(&isNumber);
        if (!isNumber || frames <= 0)
        {
            ok = false;
            return 0;
        }

        ok = true;
        return frames;
    }

    /// How long the threaded path may wait past the budget for its first overlay
    /// frame: the dedicated render thread publishes asynchronously, so the first
    /// upload lands a couple of scene ticks after the first composited frame
    /// (measured on GL3+ threaded: `--frames=1` and `--frames=2` reported zero
    /// overlay frames, `--frames=3` passed). At the default 60 Hz loop this is half
    /// a second - enough for the upload, still a hard bound for a stalled pump.
    inline constexpr int threadedUploadGraceFrames = 30;

    /// Decide the smoke outcome from the two frame counters.
    ///
    /// `compositedFrames` counts render-loop frames; `overlayFrames` is
    /// `QmlRenderTarget::overlayFrames()` - overlay frames actually pumped. Requiring
    /// only one overlay frame (not one per composited frame) is deliberate: the dirty
    /// flag and a separate pump interval legitimately decouple the two rates (§7c), so
    /// the honest assertion is "the pump ran at all", which is what a broken pump
    /// violates. `startupGraceFrames` allows that many frames past the budget without
    /// an overlay frame before failing (0 = the synchronous verdict at the budget;
    /// the threaded path passes `threadedUploadGraceFrames` so a tiny budget cannot
    /// reject a working asynchronous first upload).
    constexpr Decision evaluate(int framesRequested, unsigned long long compositedFrames,
                                unsigned long long overlayFrames, int startupGraceFrames = 0)
    {
        using enum Decision; // C++20: one spelled-out enum name is enough here
        if (!armed(framesRequested))
            return NotRequested;
        const auto budget = static_cast<unsigned long long>(framesRequested);
        if (compositedFrames < budget)
            return Continue;
        if (overlayFrames > 0)
            return Pass;
        if (startupGraceFrames > 0 && compositedFrames - budget < static_cast<unsigned long long>(startupGraceFrames))
            return Continue;
        return Fail;
    }

    /// The process exit code for a decision: only a Pass is green. `Continue` never
    /// reaches the caller's exit path (the run is still going); it maps to non-zero so a
    /// mistaken exit can never report success.
    constexpr int exitCode(Decision decision)
    {
        using enum Decision;
        return decision == Pass ? 0 : 1;
    }

} // namespace SmokeRules
