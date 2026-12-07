#include "GlBackend.h"

// RenderSystem_GL3Plus's own context header - the component's only coupling to that
// plugin's class layout, pinned to the install this build compiled against. The
// pointer comes from getCustomAttribute("GLCONTEXT") on the plugin's render window.
#include <RenderSystems/GL3Plus/OgreGLContext.h>

void Gl3PlusBackend::setCurrentContext(void* ogreGlContext) // NOSONAR - opaque plugin context pointer, see GlBackend.h
{
    static_cast<Ogre::GLContext*>(ogreGlContext)->setCurrent();
}
