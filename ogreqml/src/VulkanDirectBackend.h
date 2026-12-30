#pragma once

#include "DirectFenceGate.h"
#include "DirectHandover.h"
#include "OverlayBackend.h"

// The handles below are the real Vulkan handle types. VK_NO_PROTOTYPES is set the way
// Qt's own Vulkan headers set it: nothing in this component calls the loader directly
// (the calls go through QVulkanDeviceFunctions), so no prototype is even declared.
// Ogre's plugin headers - the ones that pull in volk/VMA, see vulkan-shim/ - stay
// confined to VulkanDirectBackend.cpp.
#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan.h>

#include <cstdint>
#include <memory>

class QVulkanDeviceFunctions;
class QVulkanInstance;

/// Zero-copy overlay for Ogre's Vulkan render system (PLAN.md §7 stretch): Qt Quick's
/// scene graph renders into the Ogre texture's own VkImage, so a QML frame never
/// travels through system memory.
///
/// This is the only translation unit that knows Ogre's Vulkan plugin exists. Ogre
/// offers no way to import an external image, so the direction has to be the other
/// way round: Qt gets Ogre's `VkInstance`/`VkDevice` (QVulkanInstance::setVkInstance +
/// QQuickGraphicsDevice::fromDeviceObjects) and Ogre's image as the scene graph's
/// render target (QQuickRenderTarget::fromVulkanImage). Both sides then draw on one
/// device and, because Qt is handed Ogre's graphics queue family, on one queue - which
/// is what makes the layout handover below order-safe without any semaphore.
class VulkanDirectBackend final : public OverlayBackend
{
public:
    VulkanDirectBackend() = default;
    ~VulkanDirectBackend() override;

    // Owns a QVulkanInstance and Vk handles it did not create; a copy would
    // destroy them twice.
    VulkanDirectBackend(const VulkanDirectBackend&) = delete;
    VulkanDirectBackend& operator=(const VulkanDirectBackend&) = delete;
    VulkanDirectBackend(VulkanDirectBackend&&) = delete;
    VulkanDirectBackend& operator=(VulkanDirectBackend&&) = delete;

    QSGRendererInterface::GraphicsApi graphicsApi() const override
    {
        return QSGRendererInterface::Vulkan;
    }

    /// Adopts Ogre's VkInstance/VkDevice; creates no device of its own. The render
    /// target comes from renderTargetForOgreTexture(), so the caller has to create the
    /// Ogre texture before the Quick resources.
    bool create(Ogre::RenderWindow* win, int w, int h) override;

    /// Not used in this mode: the target is the Ogre texture, and recreating it is the
    /// caller's job (it owns the VkImage). Warns and returns null.
    QQuickRenderTarget resize(int w, int h) override;

    QQuickGraphicsDevice graphicsDevice() const override;
    QQuickRenderTarget renderTarget() const override;

    /// Vulkan has no per-thread context, there is nothing to make current.
    bool makeCurrent() override
    {
        return true;
    }
    void doneCurrent() override
    {
        // Vulkan has no thread-current state to release - nothing to do here.
    }

    QImage readback() override;

    /// Vulkan has no per-thread context to activate; there is always one usable.
    bool activateOgreContext() override
    {
        return true;
    }

    bool isDirect() const override
    {
        return true;
    }
    QVulkanInstance* vulkanInstance() const override
    {
        return mInst.get();
    }
    QQuickRenderTarget renderTargetForOgreTexture(Ogre::Texture* tex, int w, int h) override;
    bool prepareDirectFrame() override;
    bool finalizeDirectFrame() override;
    bool waitForPendingFrames() override;

private:
    /// Finds Ogre's Vulkan render system and its device/queue handles.
    bool resolveOgreDevice();

    /// Submits one step of the handover: maps the layout pair onto driver layouts and
    /// derives the access masks and stages from the direction (and from whether the
    /// source layout is known - see DirectHandover.h). False when nothing was submitted,
    /// so the caller leaves its record where it was.
    bool submitStep(const HandoverStep& step);

    /// Records and submits one layout-transition barrier on Ogre's graphics queue,
    /// reusing the single command buffer. Waits the previous barrier's fence first -
    /// that is what makes re-recording safe and keeps the fence unsignaled for the
    /// submit. False when nothing was submitted, so the image stays where it was.
    bool submitLayoutBarrier(VkImageLayout from, VkImageLayout to, VkAccessFlags srcAccess, VkAccessFlags dstAccess,
                             VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage);

    /// The record step of submitLayoutBarrier(), run inside DirectFenceGate's
    /// in-flight bookkeeping: re-records the single command buffer with the barrier
    /// and submits it on Ogre's graphics queue. False when any step failed, so the
    /// gate keeps the fence untracked (nothing was submitted).
    bool recordAndSubmitBarrier(VkImageLayout from, VkImageLayout to, VkAccessFlags srcAccess, VkAccessFlags dstAccess,
                                VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage);

    Ogre::RenderWindow* mWin = nullptr;

    /// Wraps Ogre's VkInstance; QVulkanInstance does not own that handle. Held by
    /// unique_ptr - the destructor is in the .cpp, where the type is complete.
    std::unique_ptr<QVulkanInstance> mInst;

    /// Qt's entry points, resolved against Ogre's device. The whole component is built
    /// with Qt's Vulkan headers, which define VK_NO_PROTOTYPES, so the plain loader
    /// functions are not even declared here; going through Qt's table also means no
    /// second copy of libvulkan has to be loaded. Owned by mInst.
    QVulkanDeviceFunctions* mFns = nullptr;

    VkInstance mVkInstance = VK_NULL_HANDLE;
    VkPhysicalDevice mPhysDevice = VK_NULL_HANDLE;
    VkDevice mDevice = VK_NULL_HANDLE;
    VkQueue mQueue = VK_NULL_HANDLE; // Ogre's graphics queue
    uint32_t mQueueFamily = 0;
    uint32_t mQueueIndex = 0;

    /// Our own command buffer + fence, used only for the layout transitions. The buffer
    /// is allocated once in create() and re-recorded twice a frame (the pool carries
    /// RESET_COMMAND_BUFFER_BIT for that); the fence wait at the head of
    /// submitLayoutBarrier() is what makes re-recording safe.
    VkCommandPool mCmdPool = VK_NULL_HANDLE;
    VkCommandBuffer mCmdBuffer = VK_NULL_HANDLE;
    VkFence mFence = VK_NULL_HANDLE;
    /// Tracks mFence's state - in flight while a barrier submit has not been waited and
    /// reset yet - and the failure policy around it (issue #103): the bit may only flip
    /// back to false together with a successful vkResetFences, and a failed drain is
    /// reported as not drained, so callers keep their retired resources pending and
    /// teardown does not destroy the fence or command pool while the queue may still
    /// work on them. The decisions are a tested helper (DirectFenceGate.h,
    /// tests/test_direct_fence_gate.cpp); this class only adapts the driver calls.
    DirectFenceGate mFenceGate;

    /// The image the scene graph is currently drawing into (null until the first
    /// accepted renderTargetForOgreTexture()). A rejected candidate leaves it alone,
    /// because the scene graph still holds the old target and the caller rolls back
    /// to that image; its handed-over identity is tracked in DirectHandover.
    VkImage mImage = VK_NULL_HANDLE;

    /// Which half of the ping-pong the image is in and which half-step is due next.
    /// Neither side can be asked to change its expectation: the scene graph was handed the
    /// image as COLOR_ATTACHMENT_OPTIMAL (fromVulkanImage) and Ogre's texture records
    /// SHADER_READ_ONLY_OPTIMAL - measured on 14.5.2 with getCurrentLayout(), which already
    /// says so when the target is created and on every frame afterwards - so the image
    /// moves between the two once per frame in each direction. The decisions are a tested
    /// helper (DirectHandover.h, tests/test_direct_handover.cpp); this class only maps them
    /// onto driver values.
    DirectHandover mHandover;
    int mWidth = 0;
    int mHeight = 0;

    QQuickRenderTarget mTarget;
};
