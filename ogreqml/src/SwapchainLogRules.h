#pragma once

#include <string_view>

/// The Vulkan swapchain log-noise rule (issue #3/#87), kept free of Ogre's log
/// types so the filter predicate can be unit tested headless.
///
/// Ogre's Vulkan window logs its present mode every time the swapchain is
/// recreated, and sometimes a "swapchain suboptimal" line when present reports the
/// old size. Both are the normal consequence of a resize, but they fire once per
/// resize step, so dragging the window fills the console with them. Drop exactly
/// those two messages at LML_NORMAL: the render system's real failures are logged
/// at LML_CRITICAL and stay visible, as does everything else.
inline bool shouldSkipSwapchainLog(std::string_view message, bool normalLevel)
{
    if (!normalLevel)
        return false;
    return message.find("] presentMode = ") != std::string_view::npos ||
           message.find("] swapchain suboptimal or out fo date") != std::string_view::npos;
}
