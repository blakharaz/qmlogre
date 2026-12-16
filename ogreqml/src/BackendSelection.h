#pragma once

#include <QString>
#include <QStringList>

#include <string_view>

/// The backend-selection rules behind `createOverlayBackend()` (issue #3/#87),
/// kept free of Ogre and driver types so the decision matrix can be unit tested
/// headless. `OverlayBackend.cpp` maps the decision onto the concrete backend
/// classes and logs the warnings it requests.

enum class OverlayBackendChoice
{
    None,
    VulkanDirect,
    VulkanReadback,
    Gl3Plus,
    GlLegacy,
};

struct OverlayBackendDecision
{
    OverlayBackendChoice choice = OverlayBackendChoice::None;
    /// Direct path requested for a non-Vulkan renderer: the caller logs that the
    /// frame stays on the readback path.
    bool directUnsupported = false;
    /// Direct path requested on Vulkan, but this build lacks the plugin headers.
    bool directMissingFromBuild = false;
    /// Unknown render system under BackendFallback::Gl -> assume OpenGL 3+.
    bool unknownFellBackToGl = false;
    /// Unknown render system without a fallback -> no backend, overlay stays off.
    bool unknownStayedOff = false;
};

inline OverlayBackendDecision selectOverlayBackend(std::string_view renderSystemName, bool directRequested,
                                                   bool glFallback, bool hasVulkanDirect)
{
    constexpr std::string_view vulkan = "Vulkan Rendering Subsystem";
    constexpr std::string_view gl3Plus = "OpenGL 3+ Rendering Subsystem";
    constexpr std::string_view glLegacy = "OpenGL Rendering Subsystem";

    OverlayBackendDecision decision;
    if (renderSystemName == vulkan)
    {
        if (directRequested)
        {
            if (hasVulkanDirect)
            {
                decision.choice = OverlayBackendChoice::VulkanDirect;
            }
            else
            {
                decision.choice = OverlayBackendChoice::VulkanReadback;
                decision.directMissingFromBuild = true;
            }
            return decision;
        }
        decision.choice = OverlayBackendChoice::VulkanReadback;
        return decision;
    }

    if (directRequested)
        decision.directUnsupported = true;

    // Both OpenGL subsystems give us an OpenGL context to activate before writing
    // to an Ogre texture; each still gets its own backend because each is bound to
    // its plugin's own context header (PLAN.md §10).
    if (renderSystemName == gl3Plus)
    {
        decision.choice = OverlayBackendChoice::Gl3Plus;
        return decision;
    }
    if (renderSystemName == glLegacy)
    {
        decision.choice = OverlayBackendChoice::GlLegacy;
        return decision;
    }

    if (glFallback)
    {
        decision.choice = OverlayBackendChoice::Gl3Plus;
        decision.unknownFellBackToGl = true;
        return decision;
    }

    decision.choice = OverlayBackendChoice::None;
    decision.unknownStayedOff = true;
    return decision;
}

inline QStringList knownOverlayBackendNames()
{
    return {QStringLiteral("OpenGL 3+ Rendering Subsystem"), QStringLiteral("OpenGL Rendering Subsystem"),
            QStringLiteral("Vulkan Rendering Subsystem")};
}

inline QString overlayUnsupportedReasonFor(std::string_view renderSystemName)
{
    // GLES2 only has EAGL/Android windowing backends in Ogre 14, so on desktop it
    // cannot create a render window (and with it a GLCONTEXT) at all - both halves
    // of the overlay need one (PLAN.md §10).
    if (renderSystemName == "OpenGL ES 2.x Rendering Subsystem")
        return QStringLiteral("its windowing backends are EAGL/Android only, so it cannot "
                              "create a window on X11; use the GL3+ or legacy GL render system");
    return {};
}
