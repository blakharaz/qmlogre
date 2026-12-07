#include "QtGlBackend.h"

#include <QDebug>

QtGlBackend::~QtGlBackend()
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

bool QtGlBackend::create(Ogre::RenderWindow* win, int w, int h)
{
    mWin = win;

    QSurfaceFormat format;
    format.setDepthBufferSize(24);
    format.setStencilBufferSize(8);

    mCtx = std::make_unique<QOpenGLContext>();
    mCtx->setFormat(format);
    if (!mCtx->create())
    {
        qCritical() << "QtGlBackend: failed to create QOpenGLContext for QML";
        return false;
    }

    mSurface = std::make_unique<QOffscreenSurface>();
    // Use the format the context actually got, not the requested one.
    mSurface->setFormat(mCtx->format());
    mSurface->create();
    if (!mSurface->isValid())
    {
        qCritical() << "QtGlBackend: failed to create offscreen surface for QML";
        return false;
    }

    if (!mCtx->makeCurrent(mSurface.get()))
    {
        qCritical() << "QtGlBackend: failed to make the QML context current";
        return false;
    }

    if (!createFbo(w, h))
    {
        mCtx->doneCurrent();
        return false;
    }

    // Intentionally left current: QmlRenderTarget creates the render control and sets
    // the graphics device next, which needs it (see OverlayBackend::create()).
    return true;
}

bool QtGlBackend::createFbo(int w, int h)
{
    // Transactional: the old, working FBO stays alive until the replacement is
    // valid, so a failed resize leaves both the resource and the dimensions the
    // caller reports in step. Both objects are (de)allocated with our context
    // current, which is the precondition for calling this method.
    auto fbo = std::make_unique<QOpenGLFramebufferObject>(w, h, QOpenGLFramebufferObject::CombinedDepthStencil);
    if (!fbo->isValid())
    {
        qCritical() << "QtGlBackend: FBO" << w << "x" << h << "is not valid";
        return false;
    }

    mFbo = std::move(fbo);
    mWidth = w;
    mHeight = h;
    return true;
}

QQuickRenderTarget QtGlBackend::resize(int w, int h)
{
    if (!mCtx || !mSurface)
    {
        qWarning() << "QtGlBackend: resize before create()";
        return QQuickRenderTarget();
    }

    if (!mCtx->makeCurrent(mSurface.get()))
    {
        qWarning() << "QtGlBackend: resize failed, QML context not current";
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

QQuickGraphicsDevice QtGlBackend::graphicsDevice() const
{
    // Hand our context to the scene graph instead of letting QRhi create a private
    // one. Required for QQuickRenderTarget::fromOpenGLTexture.
    return QQuickGraphicsDevice::fromOpenGLContext(mCtx.get());
}

QQuickRenderTarget QtGlBackend::renderTarget() const
{
    if (!mFbo)
        return QQuickRenderTarget();

    return QQuickRenderTarget::fromOpenGLTexture(mFbo->texture(), QSize(mWidth, mHeight));
}

bool QtGlBackend::makeCurrent()
{
    if (!mCtx || !mSurface)
        return false;
    return mCtx->makeCurrent(mSurface.get());
}

void QtGlBackend::doneCurrent()
{
    if (mCtx)
        mCtx->doneCurrent();
}

QImage QtGlBackend::readback()
{
    if (!mFbo)
        return QImage();

    QImage img = mFbo->toImage();
    if (img.isNull())
    {
        qWarning() << "QtGlBackend: FBO readback failed";
        return img;
    }

    if (img.format() != QImage::Format_ARGB32)
        img = img.convertToFormat(QImage::Format_ARGB32);

    return img;
}
