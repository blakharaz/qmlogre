/*
 * Build shim for Ogre's Vulkan plugin headers (PLAN.md §7 stretch).
 *
 * OgreVulkanDevice.h / OgreVulkanQueue.h / OgreVulkanTextureGpu.h include
 * "vk_mem_alloc.h" just to store VmaAllocator / VmaAllocation members. VMA is a
 * private part of Ogre's source tree as well (not installed with the plugin), and we
 * never allocate anything through it - the images and buffers stay Ogre's.
 *
 * VK_DEFINE_HANDLE expands identically here and in VMA (same Vulkan headers, same
 * platform), so these are the same pointer types the plugin was compiled with; we
 * still never dereference them.
 */
#pragma once

#include <vulkan/vulkan.h>

VK_DEFINE_HANDLE(VmaAllocator)
VK_DEFINE_HANDLE(VmaAllocation)
