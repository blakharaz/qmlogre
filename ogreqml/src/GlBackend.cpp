#include "GlBackend.h"

#include <OgreException.h>
#include <OgreRenderSystem.h>
#include <OgreRenderWindow.h>
#include <OgreRoot.h>

#include <QDebug>

namespace
{
    /// True when `win` is still the render target registered under `name`. A
    /// saved pointer alone cannot tell a destroyed window from a live one: Bites'
    /// shutdown frees the RenderWindow while a late overlay teardown can still
    /// reach this save path, and getCustomAttribute() on the freed object is a
    /// use-after-free. Name lookup needs no dereference of the saved pointer.
    bool isLiveRenderWindow(const Ogre::RenderWindow* win, const Ogre::String& name)
    {
        Ogre::Root* root = Ogre::Root::getSingletonPtr();
        if (!root || !root->isInitialised() || !win || name.empty())
            return false;
        Ogre::RenderSystem* rs = root->getRenderSystem();
        return rs && rs->getRenderTarget(name) == win;
    }
} // namespace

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
    if (!isLiveRenderWindow(ogreWindow(), ogreWindowName()))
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
