#pragma once

#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <vector>

/// The material-clone rules behind QmlPanelMaterial (issues #3/#87), free of Ogre
/// types so the technique classification and ownership decisions can be tested
/// headless.

/// True when a technique is an RTSS-generated copy of the authored recipe: it
/// carries a scheme name other than "Default" (MaterialManager's default scheme)
/// and always comes with the GPU programs RTSS wrote. The program half matters:
/// an application technique written for a custom hardware scheme has to survive,
/// otherwise a material without a "Default" technique would leave an unbindable
/// clone.
inline bool isShaderGeneratedTechnique(std::string_view schemeName, bool hasGpuProgram)
{
    return schemeName != "Default" && hasGpuProgram;
}

struct PanelTechniqueInfo
{
    bool shaderGenerated = false;
};

/// True when the first technique/pass/texture-unit chain the panel rebind walks
/// exists. Ogre's Technique::getPass(0) and Pass::getTextureUnitState(0) are
/// at() lookups that throw std::out_of_range on an empty list, so every
/// consumer checks the counts of the level above before indexing. An
/// application material may carry a technique without a pass (createTechnique()
/// without createPass(), or an empty script technique) - that is the case this
/// guard turns into a clean "keep the current sampler" instead of an exception
/// out of the frame loop.
inline bool panelMaterialHasSampler(std::size_t techniqueCount, std::size_t passCount, std::size_t textureUnitCount)
{
    return techniqueCount > 0 && passCount > 0 && textureUnitCount > 0;
}

/// Indices to remove from the technique list, highest first so removing one does
/// not move the ones still to visit. Empty when no authored technique survives: a
/// material whose recipe is entirely generated would otherwise leave an empty
/// clone that cannot be rebound, and the swap would fail instead of keeping the
/// smaller problem of a stale sampler.
inline std::vector<size_t> shaderGeneratedTechniqueRemovals(const std::vector<PanelTechniqueInfo>& techniques)
{
    bool anyAuthored = false;
    for (const PanelTechniqueInfo& technique : techniques)
        if (!technique.shaderGenerated)
        {
            anyAuthored = true;
            break;
        }
    if (!anyAuthored)
        return {};

    std::vector<size_t> removals;
    removals.reserve(techniques.size());
    for (size_t i = techniques.size(); i > 0; --i)
        if (techniques[i - 1].shaderGenerated)
            removals.push_back(i - 1);
    return removals;
}

/// Name candidate for clone attempt N: the base name first, then `_1`, `_2`, ...
inline std::string cloneMaterialCandidate(std::string_view base, int attempt)
{
    if (attempt == 0)
        return std::string(base);
    return std::format("{}_{}", base, attempt);
}

/// The ownership removal rule: only a material this plumbing created earlier
/// (non-empty, and not the replacement the panel now samples) goes away.
inline bool shouldRemoveSupersededMaterial(std::string_view ownedName, std::string_view replacementName)
{
    return !ownedName.empty() && ownedName != replacementName;
}
