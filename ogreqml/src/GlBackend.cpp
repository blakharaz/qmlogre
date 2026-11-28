#include "GlBackend.h"

#include <OgreException.h>
#include <OgreRenderWindow.h>

#include <QDebug>

// Ogre's GL3Plus context wrapper, for the getCustomAttribute("GLCONTEXT") bridge.
// A legacy-GL render system would need its own header/variant (PLAN.md §10).
#include <RenderSystems/GL3Plus/OgreGLContext.h>

void GlBackend::activateOgreContext()
{
    if (!mWin)
        return;

    Ogre::GLContext* ogreCtx = nullptr;
    try {
        mWin->getCustomAttribute("GLCONTEXT", &ogreCtx);
    } catch (const Ogre::Exception& e) {
        // Only a GL render system puts a GLContext on its window; a render system
        // picked through BackendFallback::Gl does not, and throwing through the frame
        // loop would end the application (measured: an uncaught
        // InvalidParametersException aborts). Report it once instead.
        if (!mMissingContextReported) {
            mMissingContextReported = true;
            qWarning() << "GlBackend: the Ogre window exposes no GLCONTEXT, the overlay"
                       << "cannot be updated - the render system does not match the backend";
        }
        return;
    }

    if (ogreCtx)
        ogreCtx->setCurrent();
}
