#pragma once

#include "OverlayBackend.h"

#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFramebufferObject>

#include <memory>

namespace Ogre
{
    class RenderWindow;
}

/// OpenGL implementation of OverlayBackend, matching Ogre's GL3Plus renderer (and,
/// to be confirmed in PLAN.md §10, the legacy GL one).
///
/// QML is rendered by Qt into a QOpenGLFramebufferObject whose texture is handed to
/// the scene graph as the render target; the frame is then read back into a QImage
/// and uploaded to an Ogre manual texture. Nothing is shared with Ogre's context -
/// the two only meet through that CPU readback, which is why the Ogre context has
/// to be made current separately before `blitFromMemory` (see activateOgreContext()).
class GlBackend final : public OverlayBackend
{
public:
    GlBackend() = default;
    ~GlBackend() override;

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
    void activateOgreContext() override;

private:
    /// (Re)allocates the FBO; must be called with the GL context current.
    bool createFbo(int w, int h);

    Ogre::RenderWindow* mWin = nullptr;

    // Declared context -> surface -> fbo: the implicit member teardown then
    // destroys them in the required reverse order (FBO while the context is
    // still alive).
    std::unique_ptr<QOpenGLContext> mCtx;
    std::unique_ptr<QOffscreenSurface> mSurface;
    std::unique_ptr<QOpenGLFramebufferObject> mFbo;

    int mWidth = 0;
    int mHeight = 0;
};
