/*
 * Build shim for Ogre's Vulkan plugin headers (PLAN.md §7 stretch).
 *
 * OgreVulkanPrerequisites.h does `#include <volk.h>`, and volk is a private part of
 * Ogre's source tree - an Ogre install ships the plugin headers but not volk. We do
 * not want volk either: it force-defines VK_NO_PROTOTYPES and routes every call
 * through a dispatch table that only its own loaded instance has. This component only
 * *reads* Ogre's handles and calls Vulkan through the system loader, so the shim here
 * supplies exactly what the plugin headers need to compile - the Vk* declarations -
 * and nothing else.
 *
 * Added to the include path only for the direct (zero-copy) backend's translation
 * unit; nothing else in the tree includes a file named volk.h.
 */
#pragma once

#include <vulkan/vulkan.h>
