#pragma once

#include "OverlayBackend.h"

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
///
/// The Vk* handles are stored as void* so that no other file in the component needs
/// Vulkan headers or Ogre's plugin headers (those pull in volk/VMA, see vulkan-shim/).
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
    void finalizeDirectFrame() override;
    void waitForPendingFrames() override;

private:
    /// Finds Ogre's Vulkan render system and its device/queue handles.
    bool resolveOgreDevice();

    Ogre::RenderWindow* mWin = nullptr;

    /// Wraps Ogre's VkInstance; QVulkanInstance does not own that handle. Held by
    /// unique_ptr - the destructor is in the .cpp, where the type is complete.
    std::unique_ptr<QVulkanInstance> mInst;

    /// Qt's entry points, resolved against Ogre's device. The whole component is built
    /// with Qt's Vulkan headers, which define VK_NO_PROTOTYPES, so the plain loader
    /// functions are not even declared here; going through Qt's table also means no
    /// second copy of libvulkan has to be loaded. Owned by mInst.
    QVulkanDeviceFunctions* mFns = nullptr;

    void* mVkInstance = nullptr; // VkInstance
    void* mPhysDevice = nullptr; // VkPhysicalDevice
    void* mDevice = nullptr;     // VkDevice
    void* mQueue = nullptr;      // VkQueue, Ogre's graphics queue
    uint32_t mQueueFamily = 0;
    uint32_t mQueueIndex = 0;

    /// Our own one-shot command buffer + fence, used only for the layout transition.
    void* mCmdPool = nullptr;     // VkCommandPool
    void* mCmdBuffer = nullptr;   // VkCommandBuffer
    void* mFence = nullptr;       // VkFence
    bool mBarrierPending = false; // a barrier submit is waiting in the queue

    /// The image the scene graph is currently drawing into (nullptr before the first
    /// renderTargetForOgreTexture() and after a failed one).
    void* mImage = nullptr; // VkImage
    int mWidth = 0;
    int mHeight = 0;

    QQuickRenderTarget mTarget;
};
