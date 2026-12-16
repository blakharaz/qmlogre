#pragma once

#include <format>
#include <string>
#include <string_view>

/// The per-instance and private material names of the overlay panels (issues
/// #3/#87), free of Ogre's resource manager so the naming rules can be tested
/// headless. The suffix keeps two instances from deleting each other's globally
/// named Ogre resources.

inline constexpr int overlayMaterialNameAttempts = 32;

struct OverlayInstanceNames
{
    std::string overlay;
    std::string panel;
    std::string material;
};

inline OverlayInstanceNames overlayInstanceNames(int id)
{
    return {std::format("QmlOverlay{}", id), std::format("QmlPanel{}", id), std::format("QmlOverlayMaterial{}", id)};
}

inline std::string privatePanelMaterialName(std::string_view elementName, int id)
{
    return std::format("{}_QmlPanelMat{}", elementName, id);
}
