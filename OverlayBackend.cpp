#include "OverlayBackend.h"
#include "GlBackend.h"

#include <OgreRenderSystem.h>

#include <QDebug>
#include <memory>

std::unique_ptr<OverlayBackend> createOverlayBackend(const Ogre::RenderSystem& renderSystem)
{
    const Ogre::String name = renderSystem.getName();

    // Both OpenGL subsystems give us an OpenGL context to share with; whether the
    // fixed pipeline is in play (legacy GL) only concerns what Ogre draws, not the
    // Qt Quick side. What §10 still has to confirm is that the GL3Plus context
    // attribute used by GlBackend::activateOgreContext() exists there too.
    if (name != "OpenGL 3+ Rendering Subsystem"
        && name != "OpenGL Rendering Subsystem") {
        qWarning() << "QmlOverlay: no backend known for render system"
                   << QString::fromStdString(name) << "- assuming OpenGL";
    }

    return std::make_unique<GlBackend>();
}
