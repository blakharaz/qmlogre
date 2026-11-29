#include "OverlayBackend.h"
#include "GlBackend.h"

#include <OgreException.h>
#include <OgreRenderWindow.h>
#include <OgreRenderSystem.h>
#include <OgreRoot.h>

#include <QGuiApplication>
#include <QOffscreenSurface>
#include <QOpenGLContext>

#include <memory>

QString checkGlIntegration(Ogre::RenderWindow* win)
{
    if (!qobject_cast<QGuiApplication*>(QCoreApplication::instance()))
        return QStringLiteral("checkGlIntegration() must be called after a QGuiApplication exists");

    // The pairing this probes for (Qt GLX vs Ogre EGL) is an xcb thing; any other
    // platform has different requirements the component cannot check from here.
    if (QGuiApplication::platformName() != QLatin1String("xcb"))
        return {};

    QOffscreenSurface surface;
    surface.create();
    QOpenGLContext qtCtx;
    if (!surface.isValid() || !qtCtx.create())
        return QStringLiteral("Qt cannot create an OpenGL context for the overlay on this "
                              "platform - check QT_QPA_PLATFORM and QT_XCB_GL_INTEGRATION "
                              "(the run.sh exports in PLAN.md / the component README)");

    if (!win)
        return {};

    // Only the render systems the component has a GL backend for can be probed: the
    // backend class is what knows the plugin's context layout (PLAN.md §10).
    Ogre::Root* root = Ogre::Root::getSingletonPtr();
    if (!root || !root->getRenderSystem())
        return {}; // no engine yet: the Qt half was all there was to check

    const Ogre::String name = root->getRenderSystem()->getName();
    std::unique_ptr<GlBackend> bridge;
    if (name == "OpenGL 3+ Rendering Subsystem")
        bridge = std::make_unique<Gl3PlusBackend>();
    else if (name == "OpenGL Rendering Subsystem")
        bridge = std::make_unique<GlLegacyBackend>();
    else
        return {}; // Vulkan etc.: no Ogre-side GL context to pair with

    if (!bridge->setWindowContextCurrent(win))
        return QStringLiteral("the render system is \"%1\" but its window exposes no GLCONTEXT - "
                              "window and render system do not match")
            .arg(QString::fromStdString(name));

    // The exact sequence the frame loop uses - Ogre's context current, then Qt's.
    // This is what fails when Qt stays on GLX (measured before run.sh existed).
    if (!qtCtx.makeCurrent(&surface))
        return QStringLiteral("Qt could not make its OpenGL context current while the Ogre "
                              "window's context was current - the two use different GL "
                              "integrations; on X11 set QT_XCB_GL_INTEGRATION=xcb_egl "
                              "(and EGL_PLATFORM=x11), see run.sh");

    qtCtx.doneCurrent();
    return {};
}
