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

#include <cstdint>

namespace
{
    /// One side of a layout transition: the layout to bind the image in, plus the access
    /// and stage that say what that side does to it. Direct mode has exactly two of these,
    /// and a handover step is always one of the two directions between them.
    struct SideState
    {
        VkImageLayout layout;
        VkAccessFlags access;
        VkPipelineStageFlags stage;
    };

    /// Where Ogre keeps a sampled texture - the layout its own texture object records,
    /// measured with VulkanTextureGpu::getCurrentLayout() - and the sampled read a barrier
    /// has to order against.
    constexpr SideState kSamplerSide{VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_SHADER_READ_BIT,
                                     VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT};

    /// Where the scene graph needs the image and leaves it: both the layout the render
    /// target was described as and the one its render pass ends in.
    constexpr SideState kSceneGraphSide{VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                                        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT};

    /// A fresh image's source: its real layout is not knowable here (see
    /// prepareDirectFrame), nothing of ours ran before the barrier, so there is no access
    /// to make visible and no stage to order against.
    constexpr SideState kUnknownSide{VK_IMAGE_LAYOUT_UNDEFINED, VK_ACCESS_NONE, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT};

    constexpr SideState sideOf(ImageHalf half)
    {
        return half == ImageHalf::Sampler ? kSamplerSide : kSceneGraphSide;
    }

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

    /// The fence/queue calls the gate makes, on this backend's handles: a thin
    /// adapter so the lifecycle decisions (DirectFenceGate.h) stay free of driver
    /// types and testable headless. Every failed call is logged with its VkResult.
    class FenceQueueSource final : public IFenceQueue
    {
    public:
        FenceQueueSource(QVulkanDeviceFunctions* fns, VkDevice device, VkFence* fence, VkQueue queue)
            : mFns(fns), mDevice(device), mFence(fence), mQueue(queue)
        {
        }

        bool waitForFence() override
        {
            const VkResult res = mFns->vkWaitForFences(mDevice, 1, mFence, VK_TRUE, UINT64_MAX);
            if (res != VK_SUCCESS)
            {
                qWarning() << "VulkanDirectBackend: vkWaitForFences failed:" << vkResultName(res);
                return false;
            }
            return true;
        }

        bool resetFence() override
        {
            // create() may have failed before the fence existed; there is
            // nothing to reset then.
            if (!mFence || !*mFence)
                return true;
            const VkResult res = mFns->vkResetFences(mDevice, 1, mFence);
            if (res != VK_SUCCESS)
            {
                qWarning() << "VulkanDirectBackend: vkResetFences failed:" << vkResultName(res);
                return false;
            }
            return true;
        }

        QueueDrain queueWaitIdle() override
        {
            const VkResult res = mFns->vkQueueWaitIdle(mQueue);
            if (res == VK_SUCCESS)
                return QueueDrain::Drained;
            if (res == VK_ERROR_DEVICE_LOST)
                return QueueDrain::DeviceLost; // no in-flight work can touch the image any more
            qWarning() << "VulkanDirectBackend: vkQueueWaitIdle failed:" << vkResultName(res);
            return QueueDrain::Failed;
        }

    private:
        QVulkanDeviceFunctions* mFns;
        VkDevice mDevice;
        VkFence* mFence; // the backend's mFence member; the driver calls take its address
        VkQueue mQueue;
    };

} // namespace

VulkanDirectBackend::~VulkanDirectBackend()
{
    // The scene graph may still be drawing into an image Ogre is about to free.
    const bool drained = waitForPendingFrames();

    if (mFns)
    {
        if (!drained)
        {
            // The queue did not drain: the barrier command buffer may still be in
            // flight, and destroying its pool - or the fence the queue may still
            // signal - while the queue works on them is undefined. Leave both
            // handles to the process exit instead of risking that (issue #103).
            qCritical() << "VulkanDirectBackend: the queue did not drain; keeping the"
                        << "fence and command pool instead of destroying them";
        }
        else
        {
            if (mFence)
                mFns->vkDestroyFence(mDevice, mFence, nullptr);
            if (mCmdPool)
                mFns->vkDestroyCommandPool(mDevice, mCmdPool, nullptr);
        }
    }

    // Does not destroy Ogre's VkInstance: QVulkanInstance only owns instances it
    // created itself (QBasicPlatformVulkanInstance's destructor checks m_ownsVkInst).
    mInst.reset();
}

bool VulkanDirectBackend::resolveOgreDevice()
{
    Ogre::Root* root = Ogre::Root::getSingletonPtr();
    const Ogre::RenderSystem* rs = root ? root->getRenderSystem() : nullptr;
    if (!rs || rs->getName() != "Vulkan Rendering Subsystem")
    {
        qCritical() << "VulkanDirectBackend: the render system is not Ogre's Vulkan one";
        return false;
    }

    // The name above is the check: createOverlayBackend() only builds this class for
    // that render system, and VulkanRenderSystem is the only implementation of it.
    const auto* vkRs = static_cast<const Ogre::VulkanRenderSystem*>(rs);

    Ogre::VulkanDevice* dev = vkRs->getVulkanDevice();
    if (!dev || !dev->mDevice || !dev->mPhysicalDevice)
    {
        qCritical() << "VulkanDirectBackend: Ogre has no Vulkan device yet";
        return false;
    }

    mVkInstance = vkRs->getVkInstance();
    mPhysDevice = dev->mPhysicalDevice;
    mDevice = dev->mDevice;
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
    mInst->setVkInstance(mVkInstance);
    if (!mInst->create())
    {
        qCritical() << "VulkanDirectBackend: QVulkanInstance::create() failed on Ogre's"
                    << "VkInstance - error code" << mInst->errorCode();
        mInst.reset();
        return false;
    }

    mFns = mInst->deviceFunctions(mDevice);
    if (!mFns)
    {
        qCritical() << "VulkanDirectBackend: no Vulkan entry points for Ogre's device";
        return false;
    }

    // vkGetDeviceQueue returns void; the handle check below is the only failure
    // signal the API gives.
    mFns->vkGetDeviceQueue(mDevice, mQueueFamily, mQueueIndex, &mQueue);
    if (!mQueue)
    {
        qCritical() << "VulkanDirectBackend: no Vulkan graphics queue";
        return false;
    }

    // Our own command buffer, used only for the layout handover. A pool of our own on
    // Ogre's queue family; nothing else is created on this device. The pool is
    // RESET_COMMAND_BUFFER_BIT because the single buffer is re-recorded every frame -
    // allocating one per frame from a reset pool is the usual pattern, but reusing one
    // keeps the handle count flat and is obviously safe once the fence proves the
    // previous submit is finished.
    VkCommandPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = mQueueFamily;
    VkResult res = mFns->vkCreateCommandPool(mDevice, &poolInfo, nullptr, &mCmdPool);
    if (res != VK_SUCCESS)
    {
        qCritical() << "VulkanDirectBackend: vkCreateCommandPool:" << vkResultName(res);
        return false;
    }

    VkCommandBufferAllocateInfo cmdInfo{};
    cmdInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cmdInfo.commandPool = mCmdPool;
    cmdInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cmdInfo.commandBufferCount = 1;
    if (mFns->vkAllocateCommandBuffers(mDevice, &cmdInfo, &mCmdBuffer) != VK_SUCCESS)
    {
        qCritical() << "VulkanDirectBackend: vkAllocateCommandBuffers failed";
        return false;
    }

    VkFenceCreateInfo fenceInfo{};
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    res = mFns->vkCreateFence(mDevice, &fenceInfo, nullptr, &mFence);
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
    return QQuickGraphicsDevice::fromDeviceObjects(mPhysDevice, mDevice, int(mQueueFamily), int(mQueueIndex));
}

QQuickRenderTarget VulkanDirectBackend::renderTarget() const
{
    return mTarget;
}

QQuickRenderTarget VulkanDirectBackend::renderTargetForOgreTexture(Ogre::Texture* tex, int w, int h)
{
    // No state is touched until a candidate has passed every check. A rejected candidate
    // leaves both the scene graph's target and the handover record as they were: the
    // caller rolls back to the old image, and re-describing it must find the record it
    // left (zero is describeImage()'s "nothing was accepted" token).
    if (!mDevice)
    {
        qWarning() << "VulkanDirectBackend: renderTargetForOgreTexture before create()";
        mHandover.describeImage(0);
        return {};
    }
    if (!tex)
    {
        qWarning() << "VulkanDirectBackend: no Ogre texture to share";
        mHandover.describeImage(0);
        return {};
    }

    // Safe because the render system was checked in resolveOgreDevice(): a manual 2D
    // texture of that texture manager is always a VulkanTextureGpu. dynamic_cast is not
    // an option - it would need the plugin's typeinfo, and the plugin is not linked.
    const auto* vkTex = static_cast<const Ogre::VulkanTextureGpu*>(tex);

    const VkImage img = vkTex->getFinalTextureName();
    if (!img)
    {
        qWarning() << "VulkanDirectBackend: texture" << tex->getName() << "has no VkImage to share";
        mHandover.describeImage(0);
        return {};
    }

    const VkFormat fmt = vkFormatFor(tex->getFormat(), tex->isHardwareGammaEnabled());
    if (fmt == VK_FORMAT_UNDEFINED)
    {
        qWarning() << "VulkanDirectBackend: pixel format" << tex->getFormat()
                   << "cannot be shared with the scene graph";
        mHandover.describeImage(0);
        return {};
    }

    // Direct mode has no UV sub-region trick: the texture has to be exactly the window,
    // so the scene graph's render area and what the panel samples are the same pixels.
    if (w != int(tex->getWidth()) || h != int(tex->getHeight()))
    {
        qWarning() << "VulkanDirectBackend: texture" << tex->getWidth() << "x" << tex->getHeight()
                   << "does not match the window's" << w << "x" << h;
        mHandover.describeImage(0);
        return {};
    }

    // COLOR_ATTACHMENT_OPTIMAL is both what we tell the scene graph the image is in and
    // the layout its render pass leaves it in; finalizeDirectFrame() then moves it to the
    // SHADER_READ_ONLY_OPTIMAL that Ogre's sampler binds it in.
    QQuickRenderTarget target =
        QQuickRenderTarget::fromVulkanImage(img, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, fmt, QSize(w, h));
    if (target.isNull())
    {
        qWarning() << "VulkanDirectBackend: QQuickRenderTarget::fromVulkanImage failed";
        mHandover.describeImage(0);
        return {};
    }

    // The identity decision lives in the tested helper: an image not seen before starts
    // from the sampled half, and re-describing the one already tracked (resize rollback
    // after a failed finalize) keeps its record, including the reverse step still owed.
    mHandover.describeImage(reinterpret_cast<std::uintptr_t>(img));
    mImage = img;
    mWidth = w;
    mHeight = h;
    mTarget = target;
    return mTarget;
}

bool VulkanDirectBackend::prepareDirectFrame()
{
    if (!mImage)
    {
        qWarning() << "VulkanDirectBackend: no shared image to hand to the scene graph";
        return false;
    }
    const auto step = mHandover.prepareStep();
    if (!step)
        return true; // already where the scene graph expects it

    // The scene graph was handed the image as COLOR_ATTACHMENT_OPTIMAL and emits its own
    // barrier with that as oldLayout, so the image has to be back there before Qt renders
    // - otherwise its barrier names a layout the image is not in.
    //
    // The first step of a fresh image starts from UNDEFINED instead of the sampled half,
    // because "fresh" is not something this side can verify: Ogre records the new
    // texture's initialization transition and updates its own record at *record* time
    // (OgreVulkanTextureGpu.cpp:260-272 on 14.5.2 - the component reads the plugin's
    // headers only and has no way to submit that command buffer), so the transition may
    // still be unsubmitted when the scene graph's first frame comes around. UNDEFINED
    // makes the barrier legal in either case, and the contents it discards are those of a
    // texture nobody has drawn into yet. What it cannot fix is the content ordering: if
    // Ogre's initialization does land after the first frame here, that frame's contents
    // can be discarded (one frame, the next one redraws) - but the layout state stays
    // right, and so do the barriers built from it.
    if (!submitStep(*step))
        return false;

    mHandover.stepDone(*step);
    return true;
}

bool VulkanDirectBackend::finalizeDirectFrame()
{
    if (!mImage)
        return false; // no shared image: nothing was handed over
    const auto step = mHandover.finalizeStep();
    if (!step)
        return true; // the scene graph never drew into it this frame

    // A failure leaves the record in the scene graph's half - which is where the image
    // really is, since the render pass put it there. The next frame therefore skips the
    // forward step and retries this one, so the retry starts from the state the image is
    // actually in.
    if (!submitStep(*step))
        return false;

    mHandover.stepDone(*step);
    return true;
}

bool VulkanDirectBackend::submitStep(const HandoverStep& step)
{
    // A barrier always orders the side the image comes from against the side it goes to:
    // the previous frame's sampled read before the scene graph's writes, those writes
    // before the next sampled read.
    const SideState from = step.fromUnknown ? kUnknownSide : sideOf(step.from);
    const SideState to = sideOf(step.to);
    return submitLayoutBarrier(from.layout, to.layout, from.access, to.access, from.stage, to.stage);
}

bool VulkanDirectBackend::submitLayoutBarrier(VkImageLayout from, VkImageLayout to, VkAccessFlags srcAccess,
                                              VkAccessFlags dstAccess, VkPipelineStageFlags srcStage,
                                              VkPipelineStageFlags dstStage)
{
    if (!mFns || !mImage)
        return false;

    // The command buffer of the previous barrier has to be finished before it is recorded
    // again. Waiting here costs nothing: the barrier runs at the head of the queue, right
    // behind the work the previous submit queued. The wait/reset and the in-flight state
    // around them are the gate's decision (DirectFenceGate.h, headless-tested): a failed
    // wait or reset keeps the previous barrier tracked, and vkQueueSubmit - inside the
    // record step below - only ever runs on an unsignaled fence.
    FenceQueueSource source{mFns, mDevice, &mFence, mQueue};
    return mFenceGate.submit(source,
                             [&]
                             {
                                 if (mFns->vkResetCommandBuffer(mCmdBuffer, 0) != VK_SUCCESS)
                                 {
                                     qWarning() << "VulkanDirectBackend: vkResetCommandBuffer failed";
                                     return false;
                                 }

                                 VkCommandBufferBeginInfo beginInfo{};
                                 beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
                                 beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
                                 if (mFns->vkBeginCommandBuffer(mCmdBuffer, &beginInfo) != VK_SUCCESS)
                                 {
                                     qWarning() << "VulkanDirectBackend: vkBeginCommandBuffer failed";
                                     return false;
                                 }

                                 VkImageMemoryBarrier barrier{};
                                 barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                                 barrier.srcAccessMask = srcAccess;
                                 // The layout transition only counts as a visibility operation for the accesses named
                                 // here: with 0 the writes are ordered before the barrier but never made visible to the
                                 // stage that reads next, i.e. Ogre may read stale pixels. Stage masks alone are
                                 // execution ordering, not visibility.
                                 barrier.dstAccessMask = dstAccess;
                                 barrier.oldLayout = from;
                                 barrier.newLayout = to;
                                 barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                                 barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                                 barrier.image = mImage;
                                 barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

                                 mFns->vkCmdPipelineBarrier(mCmdBuffer, srcStage, dstStage, 0, 0, nullptr, 0, nullptr,
                                                            1, &barrier);

                                 if (mFns->vkEndCommandBuffer(mCmdBuffer) != VK_SUCCESS)
                                 {
                                     qWarning() << "VulkanDirectBackend: vkEndCommandBuffer failed";
                                     return false;
                                 }

                                 // Same queue as Ogre's graphics queue, which is also where the scene graph submits its
                                 // frame: queue order alone puts this barrier after that frame and before Ogre's scene,
                                 // so no semaphore has to cross the two APIs.
                                 VkSubmitInfo submit{};
                                 submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                                 submit.commandBufferCount = 1;
                                 submit.pCommandBuffers = &mCmdBuffer;
                                 if (mFns->vkQueueSubmit(mQueue, 1, &submit, mFence) != VK_SUCCESS)
                                 {
                                     qWarning() << "VulkanDirectBackend: vkQueueSubmit of the layout barrier failed";
                                     return false;
                                 }
                                 return true;
                             });
}

bool VulkanDirectBackend::waitForPendingFrames()
{
    if (!mFns || !mQueue)
        return true; // create() never got a queue: nothing can be in flight

    // The drain policy is the gate's (DirectFenceGate.h): a failed vkQueueWaitIdle
    // leaves the queue state unknown and reports not-drained, so callers keep
    // retired textures pending and teardown keeps the fence and command pool
    // alive; device loss counts as drained (no in-flight work can touch the
    // image); a failed fence reset after a successful drain still reports
    // drained, but the fence stays tracked for the next submit's retry.
    FenceQueueSource source{mFns, mDevice, &mFence, mQueue};
    return mFenceGate.drain(source);
}

QImage VulkanDirectBackend::readback()
{
    qWarning() << "VulkanDirectBackend: a direct backend never reads frames back";
    return QImage();
}
