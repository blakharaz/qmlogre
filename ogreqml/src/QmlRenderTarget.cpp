#include "QmlRenderTarget.h"

#include "OverlayScaling.h"

#include <QCoreApplication>
#include <QDebug>
#include <QFile>
#include <QGuiApplication>
#include <QMouseEvent>
#include <QQmlContext>
#include <QQuickGraphicsDevice>
#include <QQuickItem>
#include <QScreen>
#include <QUrl>
#include <algorithm>
#include <format>

QmlRenderTarget::QmlRenderTarget(Ogre::RenderWindow* win, BackendFallback fallback) : mWindow(win)
{
    // The render system is already chosen when the overlay is constructed (after
    // ApplicationContext::initApp), so everything driver-specific is picked here.
    // RenderSystem is a global singleton owned by Ogre::Root, always alive while
    // the overlay exists.
    if (Ogre::Root* root = Ogre::Root::getSingletonPtr())
        if (const Ogre::RenderSystem* rs = root->getRenderSystem())
            mBackend = createOverlayBackend(*rs, fallback);
}

QSGRendererInterface::GraphicsApi QmlRenderTarget::graphicsApi() const
{
    return mBackend ? mBackend->graphicsApi() : QSGRendererInterface::OpenGL;
}

QmlRenderTarget::~QmlRenderTarget()
{
    // The scene graph still owns GL handles, so tear it down with its context current.
    if (mBackend)
        mBackend->makeCurrent();

    mRootObject.reset();     // child of the window's content item
    mQmlComponent = nullptr; // owned by the engine, released with it
    mQmlEngine.reset();
    mQuickWindow.reset(); // releases its references to the render target
    mRenderControl.reset();

    if (mBackend)
    {
        mBackend->doneCurrent();
        mBackend.reset(); // releases context, surface and render target
    }

    destroyOgreTexture();
}

void QmlRenderTarget::destroyOgreTexture()
{
    if (mTexture && Ogre::TextureManager::getSingletonPtr() && !mTexName.empty())
        Ogre::TextureManager::getSingleton().remove(mTexName);
    mTexName.clear();
    mTexture.reset();
}

bool QmlRenderTarget::createQuickResources()
{
    if (!mBackend)
    {
        qCritical() << "QmlRenderTarget: no graphics backend for this render system";
        return false;
    }

    // On success the backend leaves its device current, which the steps below need.
    if (!mBackend->create(mWindow, mWidth, mHeight))
        return false;

    mRenderControl = std::make_unique<QQuickRenderControl>();
    mQuickWindow = std::make_unique<QQuickWindow>(mRenderControl.get());
    mQuickWindow->setColor(Qt::transparent);
    mQuickWindow->setGeometry(0, 0, mWidth, mHeight);

    // The application drives the render loop, so all Qt can tell us is when a
    // frame would be worth drawing: renderRequested after an update() (hover,
    // press states, animations, transitions) and sceneChanged after the item
    // tree changed. Reacting to them directly would render several times per
    // event, so they only set the flag that renderIfDirty() consumes.
    connect(mRenderControl.get(), &QQuickRenderControl::renderRequested, this, &QmlRenderTarget::markDirty);
    connect(mRenderControl.get(), &QQuickRenderControl::sceneChanged, this, &QmlRenderTarget::markDirty);

    // Hand the scene graph our device instead of letting QRhi create a private one.
    mQuickWindow->setGraphicsDevice(mBackend->graphicsDevice());

    if (!mRenderControl->initialize())
    {
        qCritical() << "Failed to initialize QQuickRenderControl";
        mBackend->doneCurrent();
        return false;
    }

    mQuickWindow->setRenderTarget(mBackend->renderTarget());

    mBackend->doneCurrent();
    return true;
}

bool QmlRenderTarget::createOgreTexture(int w, int h)
{
    destroyOgreTexture();

    mTexW = w;
    mTexH = h;
    mTexName = Ogre::String(std::format("QmlOverlay_{}", ++mTexCounter));
    mTexture = Ogre::TextureManager::getSingleton().createManual(mTexName, "General", Ogre::TEX_TYPE_2D, mTexW, mTexH,
                                                                 1, 0, Ogre::PF_A8R8G8B8, Ogre::TU_DYNAMIC_WRITE_ONLY);

    if (!mTexture)
    {
        qCritical() << "Failed to create Ogre texture for QML overlay";
        return false;
    }
    // Force the GPU texture to exist now, so a later material rebind samples this
    // object instead of a stale, not-yet-allocated one. The destination box has to
    // match the 1x1 source: Vulkan's blitFromMemory rejects a scaling blit, which
    // the single-argument overload would ask for (GL silently stretched it).
    {
        static Ogre::uint32 blank = 0;
        Ogre::PixelBox box(1, 1, 1, Ogre::PF_A8R8G8B8, &blank);
        mTexture->getBuffer()->blitFromMemory(box, Ogre::Box(0, 0, 1, 1));
    }

    return true;
}

bool QmlRenderTarget::ensureOgreTexture(int w, int h)
{
    // Fixed/grow-only texture (planTextureGrow, unit tested in tests/): a
    // smaller or equal window needs no new texture, so the panel keeps
    // sampling the same GPU object. Only grow when needed.
    const TextureGrowPlan plan = planTextureGrow(mTexture ? mTexW : 0, mTexture ? mTexH : 0, w, h);
    if (!plan.recreate)
        return true;

    if (!activateOgreContext())
        return false; // no Ogre context: allocating here would write through no context
    return createOgreTexture(plan.width, plan.height);
}

QString QmlRenderTarget::normalizedScaleMode() const
{
    // The accepted values and the fallback live in normalizeUiScaleMode(), unit
    // tested in tests/.
    bool unknown = false;
    const QString mode = normalizeUiScaleMode(mUiScaleMode, unknown);
    if (unknown)
        qWarning() << "QmlRenderTarget: unknown uiScaleMode" << mUiScaleMode << "- using 'none'";
    return mode;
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
    if (const QUrl asUrl(qmlFile); !asUrl.scheme().isEmpty() && asUrl.isValid())
        return asUrl;

    if (qmlFile.startsWith(QLatin1Char(':')))
        return QUrl(QStringLiteral("qrc") + qmlFile);

    if (QFile::exists(QStringLiteral(":/") + qmlFile))
        return QUrl(QStringLiteral("qrc:/") + qmlFile);

    if (QFile::exists(qmlFile))
        return QUrl::fromLocalFile(qmlFile);

    return QUrl::fromLocalFile(QCoreApplication::applicationDirPath() + QLatin1Char('/') + qmlFile);
}

bool QmlRenderTarget::initialize(const QString& qmlFile)
{
    if (mInitialized)
        return true;

    mWidth = mWindow->getWidth();
    mHeight = mWindow->getHeight();

    if (!createQuickResources())
        return false;

    if (!mBackend->makeCurrent())
    {
        qCritical() << "Failed to make QML context current";
        return false;
    }

    mQmlEngine = std::make_unique<QQmlEngine>();
    if (!mQmlEngine->incubationController())
        mQmlEngine->setIncubationController(mQuickWindow->incubationController());
    mQmlEngine->rootContext()->setContextProperty("overlayConfig", QVariantMap{
                                                                       {"uiScaleMode", normalizedScaleMode()},
                                                                       {"designWidth", mDesignW},
                                                                       {"designHeight", mDesignH},
                                                                   });
    for (auto it = mContextObjects.cbegin(); it != mContextObjects.cend(); ++it)
        mQmlEngine->rootContext()->setContextProperty(it.key(), it.value());
    mQmlComponent = new QQmlComponent(mQmlEngine.get());

    QUrl url = qmlUrlFor(qmlFile);

    mQmlComponent->loadUrl(url);

    if (mQmlComponent->isError())
    {
        qCritical() << "QML error:" << mQmlComponent->errorString();
        mBackend->doneCurrent();
        return false;
    }

    if (!mQmlComponent->isReady())
    {
        qCritical() << "QML component never became ready";
        mBackend->doneCurrent();
        return false;
    }

    mRootObject = std::unique_ptr<QObject>(mQmlComponent->create());
    if (!mRootObject)
    {
        qCritical() << "Failed to create QML root object";
        mBackend->doneCurrent();
        return false;
    }

    if (QQuickItem* item = qobject_cast<QQuickItem*>(mRootObject.get()))
    {
        item->setParentItem(mQuickWindow->contentItem());
        item->setSize(QSizeF(mWidth, mHeight));
        item->forceActiveFocus();
    }

    mBackend->doneCurrent();

    // createManual() allocates the GL texture immediately, so Ogre's context
    // must be current here. An untested renderer accepted through the GL fallback
    // may have no GLCONTEXT at all: fail loudly instead of allocating through it.
    if (!activateOgreContext())
    {
        qCritical() << "QmlRenderTarget: no usable Ogre context for texture allocation - "
                       "the render system does not match the backend";
        mBackend->doneCurrent();
        return false;
    }

    // Allocate the blit target once, big enough for any window on this screen.
    // The panel's sampler only ever binds this one texture; a runtime rebind to a
    // recreated manual texture does not take on this GL/RTSS path, so we must not
    // change the texture object. Resizes then only update its UV sub-region and
    // its pixels, never the texture identity.
    if (const QSize screenSize = mWindow && QGuiApplication::primaryScreen() ? QGuiApplication::primaryScreen()->size()
                                                                             : QSize(mWidth, mHeight);
        !createOgreTexture(qMax(mWidth, screenSize.width()), qMax(mHeight, screenSize.height())))
        return false;

    mInitialized = true;
    return true;
}

void QmlRenderTarget::renderIfDirty()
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

void QmlRenderTarget::render()
{
    if (!mInitialized)
        return;

    if (!mBackend->makeCurrent())
    {
        qWarning() << "QmlRenderTarget: failed to make QML context current for render";
        return;
    }

    mRenderControl->beginFrame();
    mRenderControl->polishItems();
    if (!mRenderControl->sync())
        qWarning() << "QmlRenderTarget: scene graph sync failed";
    mRenderControl->render();
    mRenderControl->endFrame();
}

void QmlRenderTarget::updateOgreTexture()
{
    if (!mInitialized || !mBackend)
        return;

    if (!mBackend->makeCurrent())
    {
        qWarning() << "QmlRenderTarget: failed to make QML context current for readback";
        return;
    }

    // Backends hand back ARGB32 by contract; the conversion below is a guard
    // against a backend that does not.
    QImage img = mBackend->readback();
    if (img.isNull())
    {
        qWarning() << "QmlRenderTarget: QML frame readback failed";
        return;
    }

    if (img.format() != QImage::Format_ARGB32)
        img = img.convertToFormat(QImage::Format_ARGB32);

    // blitFromMemory() touches Ogre's GL texture, so Ogre's context must be
    // current. The QML context is not shared with it.
    if (activateOgreContext())
        uploadToOgre(img);
}

void QmlRenderTarget::uploadToOgre(const QImage& img) const
{
    if (!mTexture)
        return;

    Ogre::HardwarePixelBufferSharedPtr buf = mTexture->getBuffer();
    // The texture may be larger than the readback (fixed-size allocation), so blit
    // the image 1:1 into the top-left and never let blitFromMemory stretch it to
    // fill the whole texture. The panel UV maps this sub-region to the viewport.
    const int w = qMin(img.width(), int(buf->getWidth()));
    const int h = qMin(img.height(), int(buf->getHeight()));
    const Ogre::PixelBox srcBox(Ogre::Box(0, 0, w, h), Ogre::PF_A8R8G8B8, (void*)img.constBits());

    buf->blitFromMemory(srcBox, Ogre::Box(0, 0, w, h));
}

void QmlRenderTarget::resize(int w, int h)
{
    if (w <= 0 || h <= 0)
        return;
    if (w == mWidth && h == mHeight)
        return;

    // The render target is about to be recreated (and the QML layout re-laid out),
    // so the next frame must be drawn no matter what the scene graph requested.
    mDirty = true;

    if (!mInitialized)
    {
        // Nothing to resize yet: these are the dimensions initialize() will use.
        mWidth = w;
        mHeight = h;
        return;
    }

    // Before changing the Qt target, make sure the Ogre side can grow the
    // texture too: otherwise the new dimensions would be committed while the
    // panel still maps the old allocation (and a retry at the same size would
    // then be skipped by the early return above).
    if (!activateOgreContext())
    {
        qWarning() << "QmlRenderTarget: resize skipped, no usable Ogre context";
        return;
    }

    // Ogre side first: a manual texture has no public resize, so grow the
    // persistent texture before touching the Qt target. If that fails there is
    // nothing to roll back on the Qt side, and a retry at the same size will
    // grow the texture then. An early growth that succeeds but is followed by a
    // Qt failure is harmless - the texture is simply larger than needed.
    if (!ensureOgreTexture(w, h))
    {
        qWarning() << "QmlRenderTarget: texture growth failed, keeping the old dimensions";
        return;
    }

    // QML side: the render target the scene graph draws into has to match the new
    // size. The backend returns the new target with its device still current.
    const QQuickRenderTarget target = mBackend->resize(w, h);
    if (target.isNull())
    {
        // width()/height() must keep reporting the last *successful* size: the
        // existing FBO, Quick window and layout are all still at the old one.
        qWarning() << "QmlRenderTarget: resize produced no render target, keeping the old size";
        return;
    }

    // The window still points at the resources the backend just released.
    mQuickWindow->setRenderTarget(target);
    mQuickWindow->setWidth(w);
    mQuickWindow->setHeight(h);

    if (QQuickItem* item = qobject_cast<QQuickItem*>(mRootObject.get()))
        item->setSize(QSizeF(w, h));

    mBackend->doneCurrent();

    // Only now, after both resources are in place, report the new size.
    mWidth = w;
    mHeight = h;
}

bool QmlRenderTarget::activateOgreContext()
{
    return mBackend && mBackend->activateOgreContext();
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

static bool itemWantsMouse(const QQuickItem* item, const QPointF& point)
{
    const QList<QQuickItem*> children = item->childItems();
    for (auto it = children.crbegin(); it != children.crend(); ++it)
    {
        const QQuickItem* child = *it;
        if (!child->isVisible())
            continue;

        QPointF local = child->mapFromItem(item, point);
        if (local.x() < 0 || local.y() < 0 || local.x() > child->width() || local.y() > child->height())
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

bool QmlRenderTarget::wantsMouse(float x, float y) const
{
    if (!mInitialized || !mQuickWindow)
        return false;

    const QQuickItem* root = mQuickWindow->contentItem();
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

QQuickItem* QmlRenderTarget::itemByName(const QString& objectName) const
{
    if (!mQuickWindow || !mQuickWindow->contentItem())
        return nullptr;
    return findItemByName(mQuickWindow->contentItem(), objectName);
}

bool QmlRenderTarget::mousePressed(const OgreBites::MouseButtonEvent& evt)
{
    if (!mInitialized || !mQuickWindow)
        return false;

    Qt::MouseButton btn = ogreButtonToQt(evt.button);
    if (btn == Qt::NoButton)
        return false;

    mButtons |= btn;

    QMouseEvent qEvt(QEvent::MouseButtonPress, QPointF(evt.x, evt.y), QPointF(evt.x, evt.y), btn, mButtons,
                     Qt::NoModifier);
    deliverToQuick(qEvt);
    return true;
}

bool QmlRenderTarget::mouseReleased(const OgreBites::MouseButtonEvent& evt)
{
    if (!mInitialized || !mQuickWindow)
        return false;

    Qt::MouseButton btn = ogreButtonToQt(evt.button);
    if (btn == Qt::NoButton)
        return false;

    mButtons &= ~btn;

    QMouseEvent qEvt(QEvent::MouseButtonRelease, QPointF(evt.x, evt.y), QPointF(evt.x, evt.y), btn, mButtons,
                     Qt::NoModifier);
    deliverToQuick(qEvt);
    return true;
}

bool QmlRenderTarget::mouseMoved(const OgreBites::MouseMotionEvent& evt) const
{
    if (!mInitialized || !mQuickWindow)
        return false;

    // Carrying mButtons is what makes drags (slider handles etc.) work;
    // Qt Quick treats a move with no buttons as plain hover.
    QMouseEvent qEvt(QEvent::MouseMove, QPointF(evt.x, evt.y), QPointF(evt.x, evt.y), Qt::NoButton, mButtons,
                     Qt::NoModifier);
    deliverToQuick(qEvt);
    return true;
}

// Deliver an input event to the Quick window. The event is borrowed (stack
// object at the call site): synchronous delivery means the window is done with
// it before this call returns.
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
void QmlRenderTarget::deliverToQuick(QMouseEvent& evt) const
{
    QCoreApplication::sendEvent(mQuickWindow.get(), &evt);
}
