#pragma once

#include "OverlayBackend.h"

#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFramebufferObject>

namespace Ogre { class RenderWindow; }

/// The Qt Quick side of OverlayBackend, shared by every render system that keeps
/// QML on OpenGL: our own GL context + offscreen surface, a w x h FBO handed to the
/// scene graph as render target, and the CPU readback of that FBO.
///
/// Nothing here knows about Ogre - the two render systems meet only through the
/// QImage from readback(), which the caller uploads to an Ogre texture. What differs
/// per render system is how (or whether) Ogre's own context has to be activated, so
/// `activateOgreContext()` is left to the subclasses: GlBackend (GL3+/legacy GL) and
/// VulkanBackend.
class QtGlBackend : public OverlayBackend
{
public:
    QtGlBackend() = default;
    ~QtGlBackend() override;

    QSGRendererInterface::GraphicsApi graphicsApi() const override
    {
        return QSGRendererInterface::OpenGL;
    }

    bool create(Ogre::RenderWindow* win, int w, int h) override;
    QQuickRenderTarget resize(int w, int h) override;

    QQuickGraphicsDevice graphicsDevice() const override;
    QQuickRenderTarget renderTarget() const override;

    bool makeCurrent() override;
    void doneCurrent() override;

    QImage readback() override;

protected:
    /// (Re)allocates the FBO; must be called with the GL context current.
    bool createFbo(int w, int h);

    /// The Ogre window the overlay is drawn into, kept for activateOgreContext().
    Ogre::RenderWindow* mWin = nullptr;

    QOpenGLContext* mCtx = nullptr;
    QOffscreenSurface* mSurface = nullptr;
    QOpenGLFramebufferObject* mFbo = nullptr;

    int mWidth = 0;
    int mHeight = 0;
};
