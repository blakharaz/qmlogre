#include "VulkanDirectBackend.h"

#include <OgreRenderSystem.h>
#include <OgreRoot.h>
#include <OgreTexture.h>

// Ogre's Vulkan plugin headers. They are the only way to reach the VkInstance,
// VkDevice and VkImage Ogre owns (the engine has no import/external-memory API), and
// they need the two vulkan-shim/ headers to compile; we read their members only and
// never call into the plugin, so it does not have to be linked here.
#include <OgreVulkanDevice.h>
#include <OgreVulkanQueue.h>
#include <OgreVulkanRenderSystem.h>
#include <OgreVulkanTextureGpu.h>

#include <QDebug>
#include <QVulkanFunctions>
#include <QVulkanInstance>

namespace
{

    /// Same table as Ogre's own VulkanMappings::get(PixelFormat, hwGamma) for the formats
    /// a manual overlay texture can reasonably be created with. Re-implemented rather than
    /// called: VulkanMappings lives in the plugin, and linking a plugin that Ogre dlopens
    /// at runtime is not worth it for a handful of cases.
    VkFormat vkFormatFor(Ogre::PixelFormat fmt, bool hwGamma)
    {
        switch (fmt)
        {
        case Ogre::PF_A8R8G8B8:
        case Ogre::PF_X8R8G8B8:
            return hwGamma ? VK_FORMAT_B8G8R8A8_SRGB : VK_FORMAT_B8G8R8A8_UNORM;
        case Ogre::PF_A8B8G8R8:
        case Ogre::PF_X8B8G8R8:
            return hwGamma ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
        case Ogre::PF_R8G8B8:
            return hwGamma ? VK_FORMAT_R8G8B8_SRGB : VK_FORMAT_R8G8B8_UNORM;
        case Ogre::PF_B8G8R8:
            return hwGamma ? VK_FORMAT_B8G8R8_SRGB : VK_FORMAT_B8G8R8_UNORM;
        default:
            return VK_FORMAT_UNDEFINED;
        }
    }

    const char* vkResultName(VkResult r)
    {
        switch (r)
        {
        case VK_SUCCESS:
            return "VK_SUCCESS";
        case VK_TIMEOUT:
            return "VK_TIMEOUT";
        case VK_NOT_READY:
            return "VK_NOT_READY";
        case VK_INCOMPLETE:
            return "VK_INCOMPLETE";
        case VK_ERROR_OUT_OF_HOST_MEMORY:
            return "VK_ERROR_OUT_OF_HOST_MEMORY";
        case VK_ERROR_OUT_OF_DEVICE_MEMORY:
            return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
        case VK_ERROR_DEVICE_LOST:
            return "VK_ERROR_DEVICE_LOST";
        default:
            return "VkResult failure";
        }
    }

} // namespace

VulkanDirectBackend::~VulkanDirectBackend()
{
    // The scene graph may still be drawing into an image Ogre is about to free.
    waitForPendingFrames();

    if (mFns)
    {
        if (mFence)
            mFns->vkDestroyFence(VkDevice(mDevice), VkFence(mFence), nullptr);
        if (mCmdPool)
            mFns->vkDestroyCommandPool(VkDevice(mDevice), VkCommandPool(mCmdPool), nullptr);
    }

    // Does not destroy Ogre's VkInstance: QVulkanInstance only owns instances it
    // created itself (QBasicPlatformVulkanInstance's destructor checks m_ownsVkInst).
    mInst.reset();
}

bool VulkanDirectBackend::resolveOgreDevice()
{
    Ogre::Root* root = Ogre::Root::getSingletonPtr();
    Ogre::RenderSystem* rs = root ? root->getRenderSystem() : nullptr;
    if (!rs || rs->getName() != "Vulkan Rendering Subsystem")
    {
        qCritical() << "VulkanDirectBackend: the render system is not Ogre's Vulkan one";
        return false;
    }

    // The name above is the check: createOverlayBackend() only builds this class for
    // that render system, and VulkanRenderSystem is the only implementation of it.
    auto* vkRs = static_cast<Ogre::VulkanRenderSystem*>(rs);

    Ogre::VulkanDevice* dev = vkRs->getVulkanDevice();
    if (!dev || !dev->mDevice || !dev->mPhysicalDevice)
    {
        qCritical() << "VulkanDirectBackend: Ogre has no Vulkan device yet";
        return false;
    }

    mVkInstance = reinterpret_cast<void*>(vkRs->getVkInstance());
    mPhysDevice = reinterpret_cast<void*>(dev->mPhysicalDevice);
    mDevice = reinterpret_cast<void*>(dev->mDevice);
    mQueueFamily = dev->mGraphicsQueue.getFamilyIdx();
    mQueueIndex = dev->mGraphicsQueue.mQueueIdx;
    return true;
}

bool VulkanDirectBackend::create(Ogre::RenderWindow* win, int w, int h)
{
    mWin = win;
    mWidth = w;
    mHeight = h;

    if (!resolveOgreDevice())
        return false;

    mInst = std::make_unique<QVulkanInstance>();
    // Hand over Ogre's instance instead of letting Qt create a second one: a device and
    // an image only have meaning inside the instance they were created in.
    mInst->setVkInstance(VkInstance(mVkInstance));
    if (!mInst->create())
    {
        qCritical() << "VulkanDirectBackend: QVulkanInstance::create() failed on Ogre's"
                    << "VkInstance - error code" << mInst->errorCode();
        mInst.reset();
        return false;
    }

    mFns = mInst->deviceFunctions(VkDevice(mDevice));
    if (!mFns)
    {
        qCritical() << "VulkanDirectBackend: no Vulkan entry points for Ogre's device";
        return false;
    }

    mFns->vkGetDeviceQueue(VkDevice(mDevice), mQueueFamily, mQueueIndex, reinterpret_cast<VkQueue*>(&mQueue));
    if (!mQueue)
    {
        qCritical() << "VulkanDirectBackend: no Vulkan graphics queue";
        return false;
    }

    // Our own one-shot command buffer, used only for the layout handover. A pool of our
    // own on Ogre's queue family; nothing else is created on this device.
    VkCommandPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    poolInfo.queueFamilyIndex = mQueueFamily;
    VkResult res =
        mFns->vkCreateCommandPool(VkDevice(mDevice), &poolInfo, nullptr, reinterpret_cast<VkCommandPool*>(&mCmdPool));
    if (res != VK_SUCCESS)
    {
        qCritical() << "VulkanDirectBackend: vkCreateCommandPool:" << vkResultName(res);
        return false;
    }

    VkFenceCreateInfo fenceInfo{};
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    res = mFns->vkCreateFence(VkDevice(mDevice), &fenceInfo, nullptr, reinterpret_cast<VkFence*>(&mFence));
    if (res != VK_SUCCESS)
    {
        qCritical() << "VulkanDirectBackend: vkCreateFence:" << vkResultName(res);
        return false;
    }

    qInfo().noquote() << "VulkanDirectBackend: sharing Ogre's VkDevice" << mDevice << "queue family" << mQueueFamily
                      << "index" << mQueueIndex;

    // Nothing is current in Vulkan; the caller only needs the handles to be valid.
    return true;
}

QQuickRenderTarget VulkanDirectBackend::resize(int, int)
{
    qWarning() << "VulkanDirectBackend: the render target is the Ogre texture; the caller"
               << "has to recreate it and call renderTargetForOgreTexture() again";
    return QQuickRenderTarget();
}

QQuickGraphicsDevice VulkanDirectBackend::graphicsDevice() const
{
    if (!mDevice)
        return QQuickGraphicsDevice();

    // The scene graph uses Ogre's device and Ogre's graphics queue instead of making a
    // new one; QRhiVulkan then treats the device as imported and leaves its features and
    // extensions as Ogre configured them.
    return QQuickGraphicsDevice::fromDeviceObjects(VkPhysicalDevice(mPhysDevice), VkDevice(mDevice), int(mQueueFamily),
                                                   int(mQueueIndex));
}

QQuickRenderTarget VulkanDirectBackend::renderTarget() const
{
    return mTarget;
}

QQuickRenderTarget VulkanDirectBackend::renderTargetForOgreTexture(Ogre::Texture* tex, int w, int h)
{
    mTarget = QQuickRenderTarget();
    mImage = nullptr;

    if (!mDevice)
    {
        qWarning() << "VulkanDirectBackend: renderTargetForOgreTexture before create()";
        return mTarget;
    }
    if (!tex)
    {
        qWarning() << "VulkanDirectBackend: no Ogre texture to share";
        return mTarget;
    }

    // Safe because the render system was checked in resolveOgreDevice(): a manual 2D
    // texture of that texture manager is always a VulkanTextureGpu. dynamic_cast is not
    // an option - it would need the plugin's typeinfo, and the plugin is not linked.
    auto* vkTex = static_cast<Ogre::VulkanTextureGpu*>(tex);

    const VkImage img = vkTex->getFinalTextureName();
    if (!img)
    {
        qWarning() << "VulkanDirectBackend: texture" << tex->getName() << "has no VkImage to share";
        return mTarget;
    }

    const VkFormat fmt = vkFormatFor(tex->getFormat(), tex->isHardwareGammaEnabled());
    if (fmt == VK_FORMAT_UNDEFINED)
    {
        qWarning() << "VulkanDirectBackend: pixel format" << tex->getFormat()
                   << "cannot be shared with the scene graph";
        return mTarget;
    }

    // Direct mode has no UV sub-region trick: the texture has to be exactly the window,
    // so the scene graph's render area and what the panel samples are the same pixels.
    if (w != int(tex->getWidth()) || h != int(tex->getHeight()))
    {
        qWarning() << "VulkanDirectBackend: texture" << tex->getWidth() << "x" << tex->getHeight()
                   << "does not match the window's" << w << "x" << h;
        return mTarget;
    }

    mImage = reinterpret_cast<void*>(img);
    mWidth = w;
    mHeight = h;

    // COLOR_ATTACHMENT_OPTIMAL is both what we tell the scene graph the image is in and
    // the layout its render pass leaves it in; finalizeDirectFrame() then moves it to the
    // SHADER_READ_ONLY_OPTIMAL that Ogre's sampler binds it in.
    mTarget = QQuickRenderTarget::fromVulkanImage(img, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, fmt, QSize(w, h));
    if (mTarget.isNull())
        qWarning() << "VulkanDirectBackend: QQuickRenderTarget::fromVulkanImage failed";

    return mTarget;
}

void VulkanDirectBackend::finalizeDirectFrame()
{
    if (!mFns || !mImage)
        return;

    const VkDevice dev = VkDevice(mDevice);

    // The command buffer of the previous frame has to be finished before it is recorded
    // again. Waiting here costs nothing: the barrier runs at the head of the queue, right
    // behind the frame the scene graph just submitted.
    // The fence is only signaled by the submit at the end of this function, so the
    // first frame has nothing to wait for - waiting unconditionally deadlocks there.
    if (mFence && mBarrierPending)
    {
        const VkFence fence = VkFence(mFence);
        if (mFns->vkWaitForFences(dev, 1, &fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS)
        {
            qWarning() << "VulkanDirectBackend: waiting for the layout barrier failed";
            return;
        }
        mFns->vkResetFences(dev, 1, &fence);
    }

    mFns->vkResetCommandPool(dev, VkCommandPool(mCmdPool), 0);

    VkCommandBufferAllocateInfo cmdInfo{};
    cmdInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cmdInfo.commandPool = VkCommandPool(mCmdPool);
    cmdInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cmdInfo.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    if (mFns->vkAllocateCommandBuffers(dev, &cmdInfo, &cmd) != VK_SUCCESS)
    {
        qWarning() << "VulkanDirectBackend: vkAllocateCommandBuffers failed";
        return;
    }
    mCmdBuffer = cmd;

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (mFns->vkBeginCommandBuffer(cmd, &beginInfo) != VK_SUCCESS)
    {
        qWarning() << "VulkanDirectBackend: vkBeginCommandBuffer failed";
        return;
    }

    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    barrier.dstAccessMask = 0; // the read is ordered by the stage mask, nothing to flush
    barrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = VkImage(mImage);
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

    mFns->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);

    if (mFns->vkEndCommandBuffer(cmd) != VK_SUCCESS)
    {
        qWarning() << "VulkanDirectBackend: vkEndCommandBuffer failed";
        return;
    }

    // Same queue as Ogre's graphics queue, which is also where the scene graph submitted
    // the frame: queue order alone puts this barrier after Qt's draws and before Ogre's,
    // so no semaphore has to cross the two APIs.
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    if (mFns->vkQueueSubmit(VkQueue(mQueue), 1, &submit, VkFence(mFence)) != VK_SUCCESS)
        qWarning() << "VulkanDirectBackend: vkQueueSubmit of the layout barrier failed";
    else
        mBarrierPending = true;
}

void VulkanDirectBackend::waitForPendingFrames()
{
    if (mFns && mQueue)
        mFns->vkQueueWaitIdle(VkQueue(mQueue));
    mBarrierPending = false;
}

QImage VulkanDirectBackend::readback()
{
    qWarning() << "VulkanDirectBackend: a direct backend never reads frames back";
    return QImage();
}
