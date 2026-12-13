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
    /// this, so both reject the same nonsense. An empty string means "not given" (0,
    /// not an error); anything else has to be a positive integer. Without the check a
    /// typo (`--frames=abc`) silently becomes an unbounded run, which in CI is a job
    /// that times out instead of one that says what was wrong.
    inline int parseFrameBudget(const QString& text, bool& ok)
    {
        if (text.isEmpty())
        {
            ok = true;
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

    /// Decide the smoke outcome from the two frame counters.
    ///
    /// `compositedFrames` counts render-loop frames; `overlayFrames` is
    /// `QmlRenderTarget::overlayFrames()` - overlay frames actually pumped. Requiring
    /// only one overlay frame (not one per composited frame) is deliberate: the dirty
    /// flag and a separate pump interval legitimately decouple the two rates (§7c), so
    /// the honest assertion is "the pump ran at all", which is what a broken pump
    /// violates.
    constexpr Decision evaluate(int framesRequested, unsigned long long compositedFrames,
                                unsigned long long overlayFrames)
    {
        using enum Decision; // C++20: one spelled-out enum name is enough here
        if (!armed(framesRequested))
            return NotRequested;
        if (compositedFrames < static_cast<unsigned long long>(framesRequested))
            return Continue;
        return overlayFrames > 0 ? Pass : Fail;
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
