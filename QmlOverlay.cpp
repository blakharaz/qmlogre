#include "QmlOverlay.h"

#include <RenderSystems/GL3Plus/OgreGLContext.h>

#include <QQuickItem>
#include <QQuickGraphicsDevice>
#include <QQmlContext>
#include <QFile>
#include <QUrl>
#include <QDebug>
#include <QCoreApplication>
#include <QMouseEvent>
#include <QGuiApplication>
#include <QScreen>
#include <algorithm>

QmlOverlay::QmlOverlay(Ogre::RenderWindow* win)
    : mWindow(win)
{
}

QmlOverlay::~QmlOverlay()
{
    // The scene graph still owns GL handles, so tear it down with our context current.
    if (mQmlCtx && mSurface)
        mQmlCtx->makeCurrent(mSurface);

    delete mRootObject;          // child of the window's content item
    mRootObject = nullptr;
    delete mQmlComponent;
    delete mQmlEngine;
    delete mQuickWindow;         // releases its references to the FBO texture
    delete mRenderControl;

    if (mQmlCtx)
        mQmlCtx->doneCurrent();
    delete mFbo;
    delete mSurface;
    delete mQmlCtx;

    destroyOgreTexture();
}

void QmlOverlay::destroyOgreTexture()
{
    if (mTexture && Ogre::TextureManager::getSingletonPtr() && !mTexName.empty())
        Ogre::TextureManager::getSingleton().remove(mTexName);
    mTexName.clear();
    mTexture.reset();
}

bool QmlOverlay::createGlResources()
{
    QSurfaceFormat format;
    format.setDepthBufferSize(24);
    format.setStencilBufferSize(8);

    mQmlCtx = new QOpenGLContext;
    mQmlCtx->setFormat(format);

    if (!mQmlCtx->create()) {
        qCritical() << "Failed to create QOpenGLContext for QML";
        return false;
    }

    mSurface = new QOffscreenSurface;
    // Use the format the context actually got, not the requested one.
    mSurface->setFormat(mQmlCtx->format());
    mSurface->create();
    if (!mSurface->isValid()) {
        qCritical() << "Failed to create offscreen surface for QML";
        return false;
    }

    if (!mQmlCtx->makeCurrent(mSurface)) {
        qCritical() << "Failed to make QML context current";
        return false;
    }

    mRenderControl = new QQuickRenderControl;
    mQuickWindow = new QQuickWindow(mRenderControl);
    mQuickWindow->setColor(Qt::transparent);
    mQuickWindow->setGeometry(0, 0, mWidth, mHeight);

    // The application drives the render loop, so all Qt can tell us is when a
    // frame would be worth drawing: renderRequested after an update() (hover,
    // press states, animations, transitions) and sceneChanged after the item
    // tree changed. Reacting to them directly would render several times per
    // event, so they only set the flag that renderIfDirty() consumes.
    connect(mRenderControl, &QQuickRenderControl::renderRequested, this, &QmlOverlay::markDirty);
    connect(mRenderControl, &QQuickRenderControl::sceneChanged, this, &QmlOverlay::markDirty);

    // Make the scene graph render with our own GL context instead of letting
    // QRhi create a private one. Required for QQuickRenderTarget::fromOpenGLTexture.
    mQuickWindow->setGraphicsDevice(QQuickGraphicsDevice::fromOpenGLContext(mQmlCtx));

    mFbo = new QOpenGLFramebufferObject(
        mWidth, mHeight,
        QOpenGLFramebufferObject::CombinedDepthStencil);

    if (!mFbo->isValid()) {
        qCritical() << "Failed to create FBO for QML";
        mQmlCtx->doneCurrent();
        return false;
    }

    if (!mRenderControl->initialize()) {
        qCritical() << "Failed to initialize QQuickRenderControl";
        mQmlCtx->doneCurrent();
        return false;
    }

    mQuickWindow->setRenderTarget(QQuickRenderTarget::fromOpenGLTexture(
        mFbo->texture(), QSize(mWidth, mHeight)));

    mQmlCtx->doneCurrent();
    return true;
}

bool QmlOverlay::createOgreTexture(int w, int h)
{
    destroyOgreTexture();

    mTexW = w;
    mTexH = h;
    mTexName = Ogre::String("QmlOverlay") + "_" + std::to_string(++mTexCounter);
    mTexture = Ogre::TextureManager::getSingleton().createManual(
        mTexName,
        "General",
        Ogre::TEX_TYPE_2D,
        mTexW, mTexH, 1, 0,
        Ogre::PF_A8R8G8B8,
        Ogre::TU_DYNAMIC_WRITE_ONLY);

    if (!mTexture) {
        qCritical() << "Failed to create Ogre texture for QML overlay";
        return false;
    }
    // Force the GL texture to exist now, so a later material rebind samples this
    // object instead of a stale, not-yet-allocated one.
    {
        static Ogre::uint32 blank = 0;
        Ogre::PixelBox box(1, 1, 1, Ogre::PF_A8R8G8B8, &blank);
        mTexture->getBuffer()->blitFromMemory(box);
    }

    return true;
}

void QmlOverlay::ensureOgreTexture(int w, int h)
{
    // Fixed/grow-only texture: a smaller or equal window needs no new texture, so
    // the panel keeps sampling the same GPU object. Only grow when needed.
    if (mTexture && w <= mTexW && h <= mTexH)
        return;

    activateOgreContext();
    createOgreTexture(std::max(w, mTexW), std::max(h, mTexH));
}

QString QmlOverlay::normalizedScaleMode() const
{
    static const QStringList valid = {"none", "area", "width", "height"};

    const QString mode = mUiScaleMode.trimmed().toLower();
    if (valid.contains(mode))
        return mode;

    if (!mode.isEmpty())
        qWarning() << "QmlOverlay: unknown uiScaleMode" << mUiScaleMode << "- using 'none'";
    return QStringLiteral("none");
}

/// Turns the "where is the QML file" argument into a URL.
///
/// Accepted forms, in the order they are tried:
///  * a URL with a scheme already - "qrc:/ui/overlay.qml", "file:///..." - used as given;
///  * a bare Qt resource path - ":/overlay.qml" (the "qrc" scheme is implied, and
///    prefixing it is what QUrl needs; treating it as a file name was the bug);
///  * a bare name that resolves inside the resource system (our overlay.qml is
///    compiled in with qt_add_resources);
///  * a local path, relative to the working directory, then relative to the binary.
static QUrl qmlUrlFor(const QString& qmlFile)
{
    const QUrl asUrl(qmlFile);
    if (!asUrl.scheme().isEmpty() && asUrl.isValid())
        return asUrl;

    if (qmlFile.startsWith(QLatin1Char(':')))
        return QUrl(QStringLiteral("qrc") + qmlFile);

    if (QFile::exists(QStringLiteral(":/") + qmlFile))
        return QUrl(QStringLiteral("qrc:/") + qmlFile);

    if (QFile::exists(qmlFile))
        return QUrl::fromLocalFile(qmlFile);

    return QUrl::fromLocalFile(QCoreApplication::applicationDirPath() + QLatin1Char('/') + qmlFile);
}

bool QmlOverlay::initialize(const QString& qmlFile)
{
    if (mInitialized) return true;

    mWidth = mWindow->getWidth();
    mHeight = mWindow->getHeight();

    if (!createGlResources())
        return false;

    if (!mQmlCtx->makeCurrent(mSurface)) {
        qCritical() << "Failed to make QML context current";
        return false;
    }

    mQmlEngine = new QQmlEngine;
    if (!mQmlEngine->incubationController())
        mQmlEngine->setIncubationController(mQuickWindow->incubationController());
    mQmlEngine->rootContext()->setContextProperty("overlayConfig", QVariantMap{
        {"uiScaleMode", normalizedScaleMode()},
        {"designWidth", kDesignWidth},
        {"designHeight", kDesignHeight},
    });
    for (auto it = mContextObjects.cbegin(); it != mContextObjects.cend(); ++it)
        mQmlEngine->rootContext()->setContextProperty(it.key(), it.value());
    mQmlComponent = new QQmlComponent(mQmlEngine);

    QUrl url = qmlUrlFor(qmlFile);

    mQmlComponent->loadUrl(url);

    if (mQmlComponent->isError()) {
        qCritical() << "QML error:" << mQmlComponent->errorString();
        mQmlCtx->doneCurrent();
        return false;
    }

    if (!mQmlComponent->isReady()) {
        qCritical() << "QML component never became ready";
        mQmlCtx->doneCurrent();
        return false;
    }

    mRootObject = mQmlComponent->create();
    if (!mRootObject) {
        qCritical() << "Failed to create QML root object";
        mQmlCtx->doneCurrent();
        return false;
    }

    QQuickItem* item = qobject_cast<QQuickItem*>(mRootObject);
    if (item) {
        item->setParentItem(mQuickWindow->contentItem());
        item->setSize(QSizeF(mWidth, mHeight));
        item->forceActiveFocus();
    }

    mQmlCtx->doneCurrent();

    // createManual() allocates the GL texture immediately, so Ogre's context
    // must be current here.
    activateOgreContext();

    // Allocate the blit target once, big enough for any window on this screen.
    // The panel's sampler only ever binds this one texture; a runtime rebind to a
    // recreated manual texture does not take on this GL/RTSS path, so we must not
    // change the texture object. Resizes then only update its UV sub-region and
    // its pixels, never the texture identity.
    QSize screenSize = mWindow && QGuiApplication::primaryScreen()
                           ? QGuiApplication::primaryScreen()->size()
                           : QSize(mWidth, mHeight);
    if (!createOgreTexture(qMax(mWidth, screenSize.width()), qMax(mHeight, screenSize.height())))
        return false;

    mInitialized = true;
    return true;
}

void QmlOverlay::renderIfDirty()
{
    if (!mInitialized || !mDirty)
        return;

    // Clear before drawing: an event or animation that marks the scene dirty
    // *during* this frame is then picked up by the next one instead of being
    // lost - and an idle UI costs neither a scene-graph render nor a readback.
    mDirty = false;

    render();
    updateOgreTexture();
}

void QmlOverlay::render()
{
    if (!mInitialized) return;

    if (!mQmlCtx->makeCurrent(mSurface)) {
        qWarning() << "QmlOverlay: failed to make QML context current for render";
        return;
    }

    mRenderControl->beginFrame();
    mRenderControl->polishItems();
    if (!mRenderControl->sync())
        qWarning() << "QmlOverlay: scene graph sync failed";
    mRenderControl->render();
    mRenderControl->endFrame();
}

void QmlOverlay::updateOgreTexture()
{
    if (!mInitialized || !mFbo) return;

    if (!mQmlCtx->makeCurrent(mSurface)) {
        qWarning() << "QmlOverlay: failed to make QML context current for readback";
        return;
    }

    QImage img = mFbo->toImage();
    if (img.isNull()) {
        qWarning() << "QmlOverlay: FBO readback failed";
        return;
    }

    if (img.format() != QImage::Format_ARGB32)
        img = img.convertToFormat(QImage::Format_ARGB32);

    // blitFromMemory() touches Ogre's GL texture, so Ogre's context must be
    // current. The QML context is not shared with it.
    activateOgreContext();
    uploadToOgre(img);
}

void QmlOverlay::uploadToOgre(const QImage& img)
{
    if (!mTexture) return;

    Ogre::HardwarePixelBufferSharedPtr buf = mTexture->getBuffer();
    // The texture may be larger than the readback (fixed-size allocation), so blit
    // the image 1:1 into the top-left and never let blitFromMemory stretch it to
    // fill the whole texture. The panel UV maps this sub-region to the viewport.
    const int w = qMin(img.width(), int(buf->getWidth()));
    const int h = qMin(img.height(), int(buf->getHeight()));
    const Ogre::PixelBox srcBox(Ogre::Box(0, 0, w, h),
                                Ogre::PF_A8R8G8B8,
                                (void*)img.constBits());

    buf->blitFromMemory(srcBox, Ogre::Box(0, 0, w, h));
}

void QmlOverlay::resize(int w, int h)
{
    if (w <= 0 || h <= 0)
        return;
    if (w == mWidth && h == mHeight)
        return;

    mWidth = w;
    mHeight = h;
    // The FBO is about to be recreated (and the QML layout re-laid out), so the
    // next frame must be drawn no matter what the scene graph requested.
    mDirty = true;

    if (!mInitialized)
        return;

    // QML side: the FBO the scene graph draws into has to match the new size.
    if (!mQmlCtx->makeCurrent(mSurface)) {
        qWarning() << "QmlOverlay: resize failed, QML context not current";
        return;
    }

    delete mFbo;
    mFbo = new QOpenGLFramebufferObject(
        w, h, QOpenGLFramebufferObject::CombinedDepthStencil);
    if (!mFbo->isValid())
        qWarning() << "QmlOverlay: resize produced an invalid FBO";

    // The old render target pointed at the FBO we just deleted.
    mQuickWindow->setRenderTarget(QQuickRenderTarget::fromOpenGLTexture(
        mFbo->texture(), QSize(w, h)));

    mQuickWindow->setWidth(w);
    mQuickWindow->setHeight(h);

    if (QQuickItem* item = qobject_cast<QQuickItem*>(mRootObject))
        item->setSize(QSizeF(w, h));

    mQmlCtx->doneCurrent();

    // Ogre side: a manual texture has no public resize. Grow the persistent
    // texture only if the window is bigger than what is allocated; the panel UV
    // is updated by the caller (see resizeQmlOverlay).
    activateOgreContext();
    ensureOgreTexture(w, h);
}

void QmlOverlay::activateOgreContext()
{
    Ogre::GLContext* ogreCtx = nullptr;
    mWindow->getCustomAttribute("GLCONTEXT", &ogreCtx);
    if (ogreCtx)
        ogreCtx->setCurrent();
}

static Qt::MouseButton ogreButtonToQt(int button)
{
    switch (button)
    {
    case OgreBites::BUTTON_LEFT:
        return Qt::LeftButton;
    case OgreBites::BUTTON_RIGHT:
        return Qt::RightButton;
    case OgreBites::BUTTON_MIDDLE:
    case Qt::MiddleButton:
        // Ogre's Qt bridge only remaps the right button, so a middle click
        // arrives with Qt's raw value (4). Wheel moves arrive as MOUSEWHEEL
        // events instead, so this cannot collide with BUTTON_WHEEL_UP.
        return Qt::MiddleButton;
    default:
        return Qt::NoButton;
    }
}

static bool itemWantsMouse(QQuickItem* item, const QPointF& point)
{
    const QList<QQuickItem*> children = item->childItems();
    for (auto it = children.crbegin(); it != children.crend(); ++it) {
        QQuickItem* child = *it;
        if (!child->isVisible())
            continue;

        QPointF local = child->mapFromItem(item, point);
        if (local.x() < 0 || local.y() < 0 ||
            local.x() > child->width() || local.y() > child->height())
            continue;

        // Only items that actually take mouse buttons count as "the UI wants
        // this click"; plain layout items and background Rectangles do not.
        if (child->acceptedMouseButtons() != Qt::NoButton)
            return true;

        if (itemWantsMouse(child, local))
            return true;
    }
    return false;
}

bool QmlOverlay::wantsMouse(float x, float y) const
{
    if (!mInitialized || !mQuickWindow)
        return false;

    QQuickItem* root = mQuickWindow->contentItem();
    if (!root)
        return false;

    return itemWantsMouse(root, QPointF(x, y));
}

static QQuickItem* findItemByName(QQuickItem* item, const QString& objectName)
{
    if (item->objectName() == objectName)
        return item;

    for (QQuickItem* child : item->childItems())
        if (QQuickItem* found = findItemByName(child, objectName))
            return found;

    return nullptr;
}

QQuickItem* QmlOverlay::itemByName(const QString& objectName) const
{
    if (!mQuickWindow || !mQuickWindow->contentItem())
        return nullptr;
    return findItemByName(mQuickWindow->contentItem(), objectName);
}

bool QmlOverlay::mousePressed(const OgreBites::MouseButtonEvent& evt)
{
    if (!mInitialized || !mQuickWindow) return false;

    Qt::MouseButton btn = ogreButtonToQt(evt.button);
    if (btn == Qt::NoButton) return false;

    mButtons |= btn;

    QMouseEvent* qEvt = new QMouseEvent(QEvent::MouseButtonPress,
                                        QPointF(evt.x, evt.y), QPointF(evt.x, evt.y),
                                        btn, mButtons, Qt::NoModifier);
    deliverToQuick(qEvt);
    return true;
}

bool QmlOverlay::mouseReleased(const OgreBites::MouseButtonEvent& evt)
{
    if (!mInitialized || !mQuickWindow) return false;

    Qt::MouseButton btn = ogreButtonToQt(evt.button);
    if (btn == Qt::NoButton) return false;

    mButtons &= ~btn;

    QMouseEvent* qEvt = new QMouseEvent(QEvent::MouseButtonRelease,
                                        QPointF(evt.x, evt.y), QPointF(evt.x, evt.y),
                                        btn, mButtons, Qt::NoModifier);
    deliverToQuick(qEvt);
    return true;
}

bool QmlOverlay::mouseMoved(const OgreBites::MouseMotionEvent& evt)
{
    if (!mInitialized || !mQuickWindow) return false;

    // Carrying mButtons is what makes drags (slider handles etc.) work;
    // Qt Quick treats a move with no buttons as plain hover.
    QMouseEvent* qEvt = new QMouseEvent(QEvent::MouseMove,
                                        QPointF(evt.x, evt.y), QPointF(evt.x, evt.y),
                                        Qt::NoButton, mButtons, Qt::NoModifier);
    deliverToQuick(qEvt);
    return true;
}

// Deliver an input event to the Quick window.
//
// Posted (async) delivery is what exposed the click bug: Qt also dispatches the
// physical event to the Ogre render window in the same call stack, and when
// that delivery finishes, the shared pointing device's point record - which
// holds our exclusive grab - is reset. A posted release therefore arrives at
// the Quick window with no grabber, is treated as "no item owns this point",
// and never reaches the button (which reports canceled() instead of clicked()).
//
// Sending synchronously keeps press and release inside the same point
// lifetime: the button handles the release, fires clicked() and drops its own
// grab before the platform's bookkeeping can interfere.
void QmlOverlay::deliverToQuick(QMouseEvent* evt)
{
    QCoreApplication::sendEvent(mQuickWindow, evt);
    delete evt;
}
