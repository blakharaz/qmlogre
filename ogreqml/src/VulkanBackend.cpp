#include "VulkanBackend.h"

bool VulkanBackend::activateOgreContext()
{
    // There is nothing to activate: Vulkan has no per-thread context, and the upload
    // the caller is about to do (HardwarePixelBuffer::blitFromMemory) is served by
    // Ogre's device through its own staging buffers, not by a GL context. Releasing
    // ours keeps our GL state out of the way while Ogre records and submits.
    doneCurrent();
    return true;
}
