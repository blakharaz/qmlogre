#include "GlBackend.h"

#include <OgreRenderWindow.h>

// Ogre's GL3Plus context wrapper, for the getCustomAttribute("GLCONTEXT") bridge.
// A legacy-GL render system would need its own header/variant (PLAN.md §10).
#include <RenderSystems/GL3Plus/OgreGLContext.h>

#include <QDebug>

GlBackend::~GlBackend()
{
    // The FBO holds GL handles of our context, so destroy it while that context
    // is still around and current.
    if (mCtx && mSurface)
        mCtx->makeCurrent(mSurface.get());

    mFbo.reset();
    if (mCtx)
        mCtx->doneCurrent();
    mSurface.reset();
    mCtx.reset();
}

bool GlBackend::create(Ogre::RenderWindow* win, int w, int h)
{
    mWin = win;

    QSurfaceFormat format;
    format.setDepthBufferSize(24);
    format.setStencilBufferSize(8);

    mCtx = std::make_unique<QOpenGLContext>();
    mCtx->setFormat(format);
    if (!mCtx->create())
    {
        qCritical() << "GlBackend: failed to create QOpenGLContext for QML";
        return false;
    }

    mSurface = std::make_unique<QOffscreenSurface>();
    // Use the format the context actually got, not the requested one.
    mSurface->setFormat(mCtx->format());
    mSurface->create();
    if (!mSurface->isValid())
    {
        qCritical() << "GlBackend: failed to create offscreen surface for QML";
        return false;
    }

    if (!mCtx->makeCurrent(mSurface.get()))
    {
        qCritical() << "GlBackend: failed to make the QML context current";
        return false;
    }

    if (!createFbo(w, h))
    {
        mCtx->doneCurrent();
        return false;
    }

    // Intentionally left current: QmlOverlay creates the render control and sets
    // the graphics device next, which needs it (see OverlayBackend::create()).
    return true;
}

bool GlBackend::createFbo(int w, int h)
{
    mFbo = std::make_unique<QOpenGLFramebufferObject>(w, h, QOpenGLFramebufferObject::CombinedDepthStencil);

    // Kept (and deleted by the destructor) even when invalid: it is created with
    // our context current, so only the context can release it safely.
    if (!mFbo->isValid())
    {
        qCritical() << "GlBackend: FBO" << w << "x" << h << "is not valid";
        return false;
    }

    mWidth = w;
    mHeight = h;
    return true;
}

QQuickRenderTarget GlBackend::resize(int w, int h)
{
    if (!mCtx || !mSurface)
    {
        qWarning() << "GlBackend: resize before create()";
        return QQuickRenderTarget();
    }

    if (!mCtx->makeCurrent(mSurface.get()))
    {
        qWarning() << "GlBackend: resize failed, QML context not current";
        return QQuickRenderTarget();
    }

    if (!createFbo(w, h))
    {
        mCtx->doneCurrent();
        return QQuickRenderTarget();
    }

    // Left current: the caller sets the new render target on the Quick window
    // before releasing the context.
    return renderTarget();
}

QQuickGraphicsDevice GlBackend::graphicsDevice() const
{
    // Hand our context to the scene graph instead of letting QRhi create a private
    // one. Required for QQuickRenderTarget::fromOpenGLTexture.
    return QQuickGraphicsDevice::fromOpenGLContext(mCtx.get());
}

QQuickRenderTarget GlBackend::renderTarget() const
{
    if (!mFbo)
        return QQuickRenderTarget();

    return QQuickRenderTarget::fromOpenGLTexture(mFbo->texture(), QSize(mWidth, mHeight));
}

bool GlBackend::makeCurrent()
{
    if (!mCtx || !mSurface)
        return false;
    return mCtx->makeCurrent(mSurface.get());
}

void GlBackend::doneCurrent()
{
    if (mCtx)
        mCtx->doneCurrent();
}

QImage GlBackend::readback()
{
    if (!mFbo)
        return QImage();

    QImage img = mFbo->toImage();
    if (img.isNull())
    {
        qWarning() << "GlBackend: FBO readback failed";
        return img;
    }

    if (img.format() != QImage::Format_ARGB32)
        img = img.convertToFormat(QImage::Format_ARGB32);

    return img;
}

void GlBackend::activateOgreContext()
{
    if (!mWin)
        return;

    Ogre::GLContext* ogreCtx = nullptr;
    mWin->getCustomAttribute("GLCONTEXT", &ogreCtx);
    if (ogreCtx)
        ogreCtx->setCurrent();
}
