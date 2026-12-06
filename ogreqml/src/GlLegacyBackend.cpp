#include "GlBackend.h"

// RenderSystem_GL's (legacy GL) own context header - deliberately *this* plugin's,
// not the structurally identical GL3Plus one: each render system's backend is
// compiled against the layout its plugin actually installs (PLAN.md §10).
#include <RenderSystems/GL/OgreGLContext.h>

void GlLegacyBackend::setCurrentContext(void* ogreGlContext) // NOSONAR - opaque plugin context pointer, see GlBackend.h
{
    static_cast<Ogre::GLContext*>(ogreGlContext)->setCurrent();
}
