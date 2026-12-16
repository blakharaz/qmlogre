#pragma once

#include <optional>

/// The render-host timer/pump rules behind QmlOverlayHost (issues #3/#87), free
/// of QTimer and Ogre types so the interval precedence and gating can be tested
/// headless.

/// The interval a start uses: an explicit value wins, then a pin, then 16 ms.
inline int frameTimerIntervalMs(std::optional<int> explicitIntervalMs, std::optional<int> pinnedIntervalMs)
{
    return explicitIntervalMs.value_or(pinnedIntervalMs.value_or(16));
}

struct RenderLoopIntervalUpdate
{
    std::optional<int> pinnedIntervalMs;
    bool rearm = false;
};

/// Applies a setRenderLoopInterval() request. A non-positive value clears the pin
/// without re-arming a running timer (a zero-delay re-arm would spin); a positive
/// one stores the pin and re-arms only a running loop - a not-yet-started loop
/// picks the pin up in startRenderLoop() instead.
inline RenderLoopIntervalUpdate applyRenderLoopInterval(int intervalMs, bool timerActive)
{
    if (intervalMs <= 0)
        return {std::nullopt, false};
    return {intervalMs, timerActive};
}

inline int normalizedPumpIntervalMs(int ms)
{
    return ms > 0 ? ms : 0;
}

/// The pump only runs while the frame loop runs (quit handling and the host event
/// poll stay on the frame timer) and only for a non-zero interval.
inline bool overlayPumpShouldRun(int normalizedPumpMs, bool loopTimerActive)
{
    return normalizedPumpMs > 0 && loopTimerActive;
}

/// The shared loop puts the QML frame into the same renderOneFrame() call; with a
/// separate pump rate the pump timer renders it on its own tick instead.
inline bool sharedLoopRendersQuickFrame(int normalizedPumpMs)
{
    return normalizedPumpMs == 0;
}
