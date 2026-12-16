#pragma once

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
    const std::string suffix = std::to_string(id);
    return {"QmlOverlay" + suffix, "QmlPanel" + suffix, "QmlOverlayMaterial" + suffix};
}

inline std::string privatePanelMaterialName(std::string_view elementName, int id)
{
    return std::string(elementName) + "_QmlPanelMat" + std::to_string(id);
}
