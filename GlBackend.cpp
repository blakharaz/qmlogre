#include "GlBackend.h"

#include <OgreRenderWindow.h>

// Ogre's GL3Plus context wrapper, for the getCustomAttribute("GLCONTEXT") bridge.
// A legacy-GL render system would need its own header/variant (PLAN.md §10).
#include <RenderSystems/GL3Plus/OgreGLContext.h>

void GlBackend::activateOgreContext()
{
    if (!mWin)
        return;

    Ogre::GLContext* ogreCtx = nullptr;
    mWin->getCustomAttribute("GLCONTEXT", &ogreCtx);
    if (ogreCtx)
        ogreCtx->setCurrent();
}
