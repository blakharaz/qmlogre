#include "OverlayBackend.h"
#include "BackendSelection.h"
#include "GlBackend.h"
#include "VulkanBackend.h"

// The direct (zero-copy) path exists only when the build could see Ogre's Vulkan
// plugin headers; see OGREQML_VULKAN_DIRECT in CMakeLists.txt.
#if OGREQML_HAS_VULKAN_DIRECT
#include "VulkanDirectBackend.h"
#endif

#include <OgreHardwarePixelBuffer.h>
#include <OgreRenderSystem.h>

#include <QDebug>
#include <QStringList>
#include <memory>

bool OverlayBackend::readbackInto(Ogre::HardwarePixelBuffer& buf)
{
    // The portable baseline kept as the fallback for backends without a fused
    // path: the QImage from readback() (a view on the backend's own buffer) and
    // one blitFromMemory into the top-left of a possibly larger texture.
    QImage img = readback();
    if (img.isNull())
    {
        qWarning() << "OverlayBackend: QML frame readback failed";
        return false;
    }

    // The bool result promises a complete frame reached the destination. A
    // directly supplied buffer smaller than the frame would silently clip in
    // the qMin() below, so refuse it instead of reporting success.
    if (int(buf.getWidth()) < img.width() || int(buf.getHeight()) < img.height())
    {
        if (static bool warned = false; !warned)
        {
            qWarning() << "OverlayBackend: destination buffer is smaller than the QML frame -"
                          " the portable handover needs a full-size buffer";
            warned = true;
        }
        return false;
    }

    // The upload convention is premultiplied (the panel material blends with
    // ONE/ONE_MINUS_SRC_ALPHA). A backend that honors the ARGB32_Premultiplied
    // contract passes through untouched; a straight-alpha one is converted here
    // so the fallback can never darkening/halo the blend.
    if (img.format() != QImage::Format_ARGB32_Premultiplied)
        img = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);

    const int w = qMin(img.width(), int(buf.getWidth()));
    const int h = qMin(img.height(), int(buf.getHeight()));
    // PixelBox takes a writable uchar* by design (the same type serves blit
    // destinations), and QImage::bits() hands one out without casting const away.
    // On an image that views foreign memory (GL backends' readback) bits()
    // detaches into a private copy - acceptable here precisely because this is
    // the fallback: backends with a fused path override readbackInto().
    const Ogre::PixelBox src(Ogre::Box(0, 0, w, h), Ogre::PF_A8R8G8B8, img.bits());

    // blitFromMemory touches the Ogre texture's GPU side (a GL context on the GL
    // render systems), which the caller can only get right by knowing the backend -
    // so it lives here, same as the fused path activating before its unlock().
    if (!activateOgreContext())
        return false;
    buf.blitFromMemory(src, Ogre::Box(0, 0, w, h));
    return true;
}

QStringList knownOverlayBackends()
{
    return knownOverlayBackendNames();
}

std::unique_ptr<OverlayBackend> createOverlayBackend(const Ogre::RenderSystem& renderSystem, BackendFallback fallback,
                                                     OverlayRenderPath path)
{
    const Ogre::String name = renderSystem.getName();
#if OGREQML_HAS_VULKAN_DIRECT
    constexpr bool hasVulkanDirect = true;
#else
    constexpr bool hasVulkanDirect = false;
#endif

    // The render system name is the factory key: a new renderer means a new backend
    // class here, never a branch inside an existing one (PLAN.md §8/§13). The pure
    // decision matrix lives in BackendSelection.h (unit tested in tests/).
    const OverlayBackendDecision decision =
        selectOverlayBackend(name, path == OverlayRenderPath::Direct, fallback == BackendFallback::Gl, hasVulkanDirect);

    if (decision.directMissingFromBuild)
        qWarning() << "QmlRenderTarget: this build has no direct overlay path (it needs"
                   << "Ogre's Vulkan plugin headers) - using the readback path";

    if (decision.directUnsupported)
        qWarning() << "QmlRenderTarget: the direct overlay path needs a render system that can"
                   << "share one device with Qt; here the frame still goes through memory"
                   << "(PLAN.md §7)";

    if (decision.unknownFellBackToGl)
        qWarning() << "QmlRenderTarget: no backend known for render system" << QString::fromStdString(name)
                   << "- assuming OpenGL 3+";

    if (decision.unknownStayedOff)
        qWarning() << "QmlRenderTarget: no backend known for render system" << QString::fromStdString(name)
                   << "- the overlay stays off. Backends exist for"
                   << knownOverlayBackends().join(QStringLiteral(", "));

    switch (decision.choice)
    {
    case OverlayBackendChoice::VulkanDirect:
#if OGREQML_HAS_VULKAN_DIRECT
        return std::make_unique<VulkanDirectBackend>();
#else
        break;
#endif
    case OverlayBackendChoice::VulkanReadback:
        return std::make_unique<VulkanBackend>();
    case OverlayBackendChoice::Gl3Plus:
        return std::make_unique<Gl3PlusBackend>();
    case OverlayBackendChoice::GlLegacy:
        return std::make_unique<GlLegacyBackend>();
    case OverlayBackendChoice::None:
        break;
    }
    return nullptr;
}

QString overlayUnsupportedReason(const Ogre::RenderSystem& renderSystem)
{
    return overlayUnsupportedReasonFor(renderSystem.getName());
}
