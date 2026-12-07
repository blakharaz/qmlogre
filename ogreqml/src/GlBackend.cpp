#include "GlBackend.h"

#include <OgreException.h>
#include <OgreRenderWindow.h>

#include <QDebug>

bool GlBackend::setWindowContextCurrent(Ogre::RenderWindow* win)
{
    void* ogreCtx = nullptr;
    try
    {
        win->getCustomAttribute("GLCONTEXT", &ogreCtx);
    }
    catch (const Ogre::Exception&)
    {
        return false;
    }
    if (!ogreCtx)
        return false;

    setCurrentContext(ogreCtx);
    return true;
}

bool GlBackend::activateOgreContext()
{
    if (!ogreWindow())
        return false;

    void* ogreCtx = nullptr;
    try
    {
        ogreWindow()->getCustomAttribute("GLCONTEXT", &ogreCtx);
    }
    catch (const Ogre::Exception&)
    {
        // Only a GL render system puts a GLContext on its window; a render system
        // picked through BackendFallback::Gl does not, and throwing through the frame
        // loop would end the application (measured: an uncaught
        // InvalidParametersException aborts). Report it once instead.
        if (!mMissingContextReported)
        {
            mMissingContextReported = true;
            qWarning() << "GlBackend: the Ogre window exposes no GLCONTEXT, the overlay"
                       << "cannot be updated - the render system does not match the backend";
        }
        return false;
    }

    if (!ogreCtx)
        return false;
    setCurrentContext(ogreCtx);
    return true;
}
