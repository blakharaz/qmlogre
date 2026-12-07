#pragma once

#include "QtGlBackend.h"

/// Ogre's Vulkan render system ("Vulkan Rendering Subsystem"). QML stays on Qt's
/// OpenGL - PLAN.md §11 keeps the CPU readback as the meeting point - so the Qt Quick
/// side is exactly the shared QtGlBackend one. The only difference is the Ogre side:
/// Vulkan has no per-thread context to make current before writing to an Ogre texture.
class VulkanBackend final : public QtGlBackend
{
public:
    VulkanBackend() = default;

    bool activateOgreContext() override;
};
