#include "QmlRenderTarget.h"

#include "HeldPressEvents.h"
#include "HiDpiScaling.h"
#include "InputFocus.h"
#include "InputOwnership.h"
#include "InputTranslation.h"
#include "ItemTreeLookup.h"
#include "OverlayScaling.h"
#include "QmlSourceResolution.h"
#include "RenderTargetRules.h"
#include "ThreadedFramePump.h"

#include <QCoreApplication>
#include <QDebug>
#include <QFile>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMetaObject>
#include <QMouseEvent>
#include <QQmlContext>
#include <QQuickGraphicsConfiguration>
#include <QQuickGraphicsDevice>
#include <QQuickItem>
#include <QScreen>
#include <QUrl>
#include <algorithm>

QmlRenderTarget::QmlRenderTarget(Ogre::RenderWindow* win, BackendFallback fallback, OverlayRenderPath path)
    : mWindow(win), mPressedEvents(std::make_unique<HeldPressEvents>())
{
    // The render system is already chosen when the overlay is constructed (after
    // ApplicationContext::initApp), so everything driver-specific is picked here.
    // RenderSystem is a global singleton owned by Ogre::Root, always alive while
    // the overlay exists.
    if (Ogre::Root* root = Ogre::Root::getSingletonPtr())
        if (const Ogre::RenderSystem* rs = root->getRenderSystem())
            mBackend = createOverlayBackend(*rs, fallback, path);
}

QSGRendererInterface::GraphicsApi QmlRenderTarget::graphicsApi() const
{
    return mBackend ? mBackend->graphicsApi() : QSGRendererInterface::OpenGL;
}

bool QmlRenderTarget::runOnRenderThread(const std::function<void()>& fn) const
{
    return mBackend && mBackend->runOnDedicatedThread(fn);
}

bool QmlRenderTarget::postToRenderThread(const std::function<void()>& fn) const
{
    return mBackend && mBackend->postToDedicatedThread(fn);
}

QmlRenderTarget::~QmlRenderTarget()
{
    bool drained = true;
    if (isThreaded())
    {
        // Qt's supported split (QQuickRenderControl::prepareThread): the scene
        // graph's resources are released on the render thread with its context
        // current, while the QQuickWindow/QML engine/item tree stay on the GUI
        // thread and are destroyed here on the host.
        if (mRenderControl && mBackend->startDedicatedThread())
        {
            mBackend->runOnDedicatedThread(
                [this]
                {
                    if (!mRenderControl)
                        return;
                    const bool current = mBackend->makeCurrent();
                    mRenderControl->invalidate();
                    if (current)
                        mBackend->doneCurrent();
                });
        }

        mRootObject.reset(); // child of the window's content item
        mQmlComponent.reset();
        if (mQuickWindow)
        {
            mQuickWindow->setGraphicsDevice({});
            mQuickWindow->setRenderTarget({});
        }
        mQmlEngine.reset();
        // Qt's reference order destroys the render control before its window;
        // the render control's destructor clears the window's back-pointer.
        mRenderControl.reset();
        mQuickWindow.reset(); // releases its references to the render target

        if (mBackend)
        {
            mBackend->runOnDedicatedThread([this] { mBackend->releaseResources(); });
            mBackend->stopDedicatedThread();
            // Destroy the Ogre textures with Ogre's context current: GL texture
            // release calls glDeleteTextures on whichever context is the caller's,
            // and the QML context is not shared with Ogre's. The worker has
            // stopped and moved the context back; drain/activate on the host.
            drained = mBackend->waitForPendingFrames();
            const bool contextActive = mBackend->activateOgreContext();
            drained = teardownMayReleaseTextures(drained, contextActive);
        }
    }
    else
    {
        // The scene graph still owns GL handles, so tear it down with its context current.
        if (mBackend)
            mBackend->makeCurrent();

        mRootObject.reset(); // child of the window's content item
        mQmlComponent.reset();
        mQmlEngine.reset();
        mQuickWindow.reset(); // releases its references to the render target
        mRenderControl.reset();

        if (mBackend)
        {
            mBackend->doneCurrent();
            // Destroy the Ogre textures with Ogre's context current: GL texture
            // release calls glDeleteTextures on whichever context is the caller's,
            // and the QML context is not shared with Ogre's. The backend can still
            // provide Ogre's context here, so drain in-flight direct frames and
            // activate it before releasing the textures; the backend is freed after.
            drained = mBackend->waitForPendingFrames();
            const bool contextActive = mBackend->activateOgreContext();
            drained = teardownMayReleaseTextures(drained, contextActive);
        }
    }

    if (drained)
    {
        destroyOgreTexture();
        releasePendingTextures();
    }
    else
        // The queue state is unknown: freeing the images now could race in-flight
        // work. Keep them registered in Ogre's TextureManager instead of releasing
        // them here; Ogre owns their eventual release.
        qWarning() << "QmlRenderTarget: teardown could not drain frames or activate an Ogre context;"
                      " leaving the overlay textures registered";

    mFrameInFlight.store(false);
    if (mBackend)
        mBackend.reset(); // releases context, surface and render target
}

void QmlRenderTarget::destroyOgreTexture()
{
    if (mTexture && Ogre::TextureManager::getSingletonPtr() && !mTexName.empty())
        Ogre::TextureManager::getSingleton().remove(mTexName);
    mTexName.clear();
    mTexture.reset();
}

void QmlRenderTarget::releasePendingTextures()
{
    if (Ogre::TextureManager* textures = Ogre::TextureManager::getSingletonPtr())
        for (const Ogre::String& name : takePendingTextures(mRetiredTextures))
            textures->remove(name);
}

void QmlRenderTarget::releaseRetiredTextures(bool handedOver, bool queueDrained)
{
    const std::vector<Ogre::String> releasable =
        releasableTexturesAfterFrame(mRetiredTextures, handedOver, queueDrained);
    if (Ogre::TextureManager* textures = Ogre::TextureManager::getSingletonPtr())
        for (const Ogre::String& name : releasable)
            textures->remove(name);
}

bool QmlRenderTarget::createQuickResources()
{
    if (!mBackend)
    {
        qCritical() << "QmlRenderTarget: no graphics backend for this render system";
        return false;
    }

    if (isThreaded() && !mBackend->startDedicatedThread())
    {
        qCritical() << "QmlRenderTarget: could not start the QML render thread";
        return false;
    }

    // QQuickWindow, QQmlEngine and the item tree stay on the GUI thread; only
    // the render control's internals, context, QRhi and rendering move. The
    // offscreen surface was likewise created on this (the GUI) thread by the
    // backend before its worker started.
    mRenderControl = std::make_unique<QQuickRenderControl>();
    mQuickWindow = std::make_unique<QQuickWindow>(mRenderControl.get());
    mQuickWindow->setColor(Qt::transparent);
    // The window stays in logical pixels (the QML layout and the forwarded input
    // space); the ratio rides on the render target, which is sized in physical
    // pixels - Qt's supported HiDPI route for an offscreen (render-control)
    // window, whose own devicePixelRatio stays 1 (issue #64).
    mQuickWindow->setGeometry(0, 0, mWidth, mHeight);

    // The application drives the render loop, so all Qt can tell us is when a
    // frame would be worth drawing: renderRequested after an update() (hover,
    // press states, animations, transitions) and sceneChanged after the item
    // tree changed. Reacting to them directly would render several times per
    // event, so they only set the flag that renderIfDirty() consumes. With a
    // render thread the emission can come from there; AutoConnection then
    // queues it onto this (the host) thread, where mDirty lives.
    connect(mRenderControl.get(), &QQuickRenderControl::renderRequested, this, &QmlRenderTarget::markDirty);
    connect(mRenderControl.get(), &QQuickRenderControl::sceneChanged, this, &QmlRenderTarget::markDirty);

    // The synchronous path creates its device here, before anything reads it
    // (vulkanInstance() and graphicsDevice() only become valid with create()).
    // The threaded path creates the context/QRhi on its worker inside
    // initializeSceneGraphOnThread().
    if (!isThreaded())
    {
        if (!mBackend->create(mWindow, mPixelW, mPixelH))
            return false;
        // Hand the scene graph our device instead of letting QRhi create a private one.
        mQuickWindow->setGraphicsDevice(mBackend->graphicsDevice());
    }

    // Sharing Ogre's device also means sharing Ogre's VkInstance: device and image
    // only have meaning inside the instance they came from. QQuickRenderControl never
    // creates an instance by itself, so the backend's wrapper has to be given here.
    if (QVulkanInstance* inst = mBackend->vulkanInstance())
        mQuickWindow->setVulkanInstance(inst);

    if (mBackend->isDirect())
    {
        // Same depth/stencil the GL path's FBO asks for; Qt allocates it itself, on
        // Ogre's device.
        QQuickGraphicsConfiguration config;
        config.setDepthBufferFor2D(true);
        mQuickWindow->setGraphicsConfiguration(config);
    }

    bool initialized = false;
    if (isThreaded())
    {
        // The render-control internals (its render context and animation
        // controller) must move to the thread that will run sync/render.
        mRenderControl->prepareThread(mBackend->dedicatedThread());
        if (!runOnRenderThread([this, &initialized] { initialized = initializeSceneGraphOnThread(); }))
            return false;
    }
    else
    {
        // create() left the device current, which initialize() needs.
        if (!mRenderControl->initialize())
        {
            qCritical() << "Failed to initialize QQuickRenderControl";
            mBackend->doneCurrent();
            return false;
        }
        initialized = true;
    }
    if (!initialized)
        return false;

    // Direct mode: the target is the Ogre texture's own storage, which the caller has
    // to have created before this (see initialize()). Readback: a target of the
    // backend's own, whose pixels are copied out afterwards.
    QQuickRenderTarget target = mBackend->isDirect()
                                    ? mBackend->renderTargetForOgreTexture(mTexture.get(), mPixelW, mPixelH)
                                    : mBackend->renderTarget();
    if (target.isNull())
    {
        qCritical() << "QmlRenderTarget: the backend produced no render target";
        if (!isThreaded())
            mBackend->doneCurrent();
        return false;
    }

    // The target is sized in physical pixels; telling it the ratio makes the
    // scene graph lay out and rasterize the QML at that scale (crisp text at
    // ratio 2), while the window keeps its logical size (issue #64).
    target.setDevicePixelRatio(mDpr);
    mQuickWindow->setRenderTarget(target);

    if (!isThreaded())
        mBackend->doneCurrent();
    return true;
}

bool QmlRenderTarget::initializeSceneGraphOnThread()
{
    // On success the backend leaves its device current, which initialize() needs.
    if (!mBackend->create(mWindow, mPixelW, mPixelH))
        return false;

    // QRhi was created on this thread inside create() (with the GUI-thread
    // QOffscreenSurface as fallbackSurface); hand that exact instance to Qt.
    mQuickWindow->setGraphicsDevice(mBackend->graphicsDevice());

    if (!mRenderControl->initialize())
    {
        qCritical() << "Failed to initialize QQuickRenderControl";
        mBackend->doneCurrent();
        return false;
    }
    mBackend->doneCurrent();
    return true;
}

bool QmlRenderTarget::createOgreTexture(int w, int h)
{
    // Transactional: build the replacement under a fresh name and only publish it
    // (and drop the previous reference) once creation succeeded, so a failed
    // allocation never leaves mTexture empty with stale dimensions.
    const auto name = Ogre::String(nextOverlayTextureName());

    // Direct mode shares this texture's storage with the scene graph, so the image has
    // to be drawable: TU_RENDERTARGET is what gives a Vulkan image COLOR_ATTACHMENT
    // usage. It also has to be exactly the window - there is no readback into a corner
    // of a larger texture, so no UV sub-region either.
    const int usage =
        isDirect() ? static_cast<int>(Ogre::TU_RENDERTARGET) : static_cast<int>(Ogre::TU_DYNAMIC_WRITE_ONLY);
    auto texture = Ogre::TextureManager::getSingleton().createManual(name, "General", Ogre::TEX_TYPE_2D, w, h, 1, 0,
                                                                     Ogre::PF_A8R8G8B8, usage);

    if (!texture)
    {
        qCritical() << "Failed to create Ogre texture for QML overlay";
        return false;
    }
    if (!isDirect())
    {
        // Force the GPU texture to exist now, so a later material rebind samples this
        // object instead of a stale, not-yet-allocated one. The destination box has to
        // match the 1x1 source: Vulkan's blitFromMemory rejects a scaling blit, which
        // the single-argument overload would ask for (GL silently stretched it).
        static Ogre::uint32 blank = 0;
        Ogre::PixelBox box(1, 1, 1, Ogre::PF_A8R8G8B8, &blank);
        texture->getBuffer()->blitFromMemory(box, Ogre::Box(0, 0, 1, 1));
    }

    mTexture = texture;
    mTexName = name;
    mTexW = w;
    mTexH = h;
    return true;
}

bool QmlRenderTarget::ensureOgreTexture(int w, int h)
{
    // Direct mode has no grow-only texture: the Ogre texture *is* the render target,
    // so a new size is a new texture (see resizeDirect()).
    if (isDirect())
        return true;

    // Fixed/grow-only texture (planTextureGrow, unit tested in tests/): a
    // smaller or equal window needs no new texture, so the panel keeps
    // sampling the same GPU object. Only grow when needed.
    const TextureGrowPlan plan = planTextureGrow(mTexture ? mTexW : 0, mTexture ? mTexH : 0, w, h);
    if (!plan.recreate)
        return true;

    if (!activateOgreContext())
        return false; // no Ogre context: allocating here would write through no context
    // Keep the working texture alive until its replacement exists: a failed
    // allocation leaves the old texture and dimensions usable instead of
    // dropping the upload target. Only then release the old name (the new one
    // has a fresh name, so the two never collide).
    const Ogre::String oldName = mTexName;
    if (!createOgreTexture(plan.width, plan.height))
        return false;
    if (!oldName.empty() && Ogre::TextureManager::getSingletonPtr())
        Ogre::TextureManager::getSingleton().remove(oldName);
    return true;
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

void QmlRenderTarget::setDevicePixelRatio(qreal dpr)
{
    // Ratio change at the current logical size; a blocked direct resize may be
    // waiting for a different size, so keep that latest requested size and only
    // replace its ratio.
    if (mPendingResize)
        applyGeometry(mPendingResize->width, mPendingResize->height, dpr);
    else
        applyGeometry(mWidth, mHeight, dpr);
}

bool QmlRenderTarget::allocateDirectTexture()
{
    // The scene graph is pointed at this texture's own storage, so it has to exist
    // before createQuickResources() describes it as the render target. Direct mode
    // has no grow-only allocation either: the texture is exactly the window - in
    // physical pixels, which is where the framebuffer lives.
    if (!activateOgreContext())
    {
        qCritical() << "QmlRenderTarget: no usable Ogre context for texture allocation - "
                       "the render system does not match the backend";
        return false;
    }
    return createOgreTexture(mPixelW, mPixelH);
}

bool QmlRenderTarget::allocateReadbackTexture()
{
    // createManual() allocates the GL texture immediately, so Ogre's context
    // must be current here. An untested renderer accepted through the GL fallback
    // may have no GLCONTEXT at all: fail loudly instead of allocating through it.
    if (!activateOgreContext())
    {
        qCritical() << "QmlRenderTarget: no usable Ogre context for texture allocation - "
                       "the render system does not match the backend";
        if (!isThreaded())
            mBackend->doneCurrent();
        return false;
    }

    // Allocate the blit target once, big enough for any window on this screen.
    // The panel's sampler only ever binds this one texture; a runtime rebind to a
    // recreated manual texture does not take on this GL/RTSS path, so we must not
    // change the texture object. Resizes then only update its UV sub-region and
    // its pixels, never the texture identity. The allocation and the UV region are
    // both in physical pixels (HiDpiScaling.h): QGuiApplication::primaryScreen()
    // reports the logical screen, so the ratio is applied here too.
    const QSize screenLogical =
        mWindow && QGuiApplication::primaryScreen() ? QGuiApplication::primaryScreen()->size() : QSize(mWidth, mHeight);
    const OverlayGeometry screenGeom = overlayGeometry(screenLogical.width(), screenLogical.height(), mDpr);
    return createOgreTexture(qMax(mPixelW, screenGeom.pixelW), qMax(mPixelH, screenGeom.pixelH));
}

bool QmlRenderTarget::initialize(const QString& qmlFile, int winW, int winH)
{
    if (mInitialized)
        return true;

    // Fail fast on a programming error instead of dereferencing a null window
    // below (the size fallback reads it) or handing a null window/backend to
    // createQuickResources(): the constructor contract is a live render window
    // with a chosen render system, and the host always supplies one.
    if (!mWindow)
    {
        qCritical() << "QmlRenderTarget: cannot initialize without a render window";
        return false;
    }
    if (!mBackend)
    {
        qCritical() << "QmlRenderTarget: no graphics backend for this render system";
        return false;
    }

    // The logical window size: the caller's when it knows one (the Qt host and
    // the Vulkan RS describe their window in physical pixels at DPR > 1), the
    // render window's own extent otherwise.
    mWidth = winW > 0 ? winW : static_cast<int>(mWindow->getWidth());
    mHeight = winH > 0 ? winH : static_cast<int>(mWindow->getHeight());
    const OverlayGeometry geom = overlayGeometry(mWidth, mHeight, mDpr);
    mPixelW = geom.pixelW;
    mPixelH = geom.pixelH;

    // The measurement line for a HiDPI pass (issue #64): the window size Bites
    // reports, the ratio the host supplies, and the physical size target,
    // texture and viewport end up at.
    qInfo().noquote() << "Overlay geometry:" << mWidth << "x" << mHeight << "at DPR" << mDpr << "-> render target"
                      << mPixelW << "x" << mPixelH;

    if (isDirect() && !allocateDirectTexture())
        return false;

    if (!createQuickResources())
        return false;

    // QML loading happens on the GUI thread. The Qt GL context is owned by the
    // render thread in the threaded path, so it is neither needed nor legal to
    // bind it here; instantiation does not issue GL calls.
    const bool contextCurrent = !isThreaded() && mBackend->makeCurrent();
    if (!isThreaded() && !contextCurrent)
    {
        qCritical() << "Failed to make QML context current";
        return false;
    }

    const bool qmlCreated = createQmlRootObject(qmlFile);
    if (contextCurrent)
        mBackend->doneCurrent();
    if (!qmlCreated)
        return false;

    if (!isDirect() && !allocateReadbackTexture())
        return false;

    mInitialized = true;
    return true;
}

bool QmlRenderTarget::createQmlRootObject(const QString& qmlFile)
{
    // A retry after a failed initialize() replaces the engine; release its
    // component first so the old component never outlives its engine.
    mQmlComponent.reset();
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
    // Owned explicitly: QQmlComponent(QQmlEngine*) does not parent the component
    // to the engine, so leaving it to the engine leaked it at teardown (measured
    // under ASan/LSan, issue #100).
    mQmlComponent = std::make_unique<QQmlComponent>(mQmlEngine.get());

    QUrl url = qmlUrlFor(
        qmlFile, [](const QString& path) { return QFile::exists(path); }, QCoreApplication::applicationDirPath());

    mQmlComponent->loadUrl(url);

    if (mQmlComponent->isError())
    {
        qCritical() << "QML error:" << mQmlComponent->errorString();
        return false;
    }

    if (!mQmlComponent->isReady())
    {
        qCritical() << "QML component never became ready";
        return false;
    }

    mRootObject = std::unique_ptr<QObject>(mQmlComponent->create());
    if (!mRootObject)
    {
        qCritical() << "Failed to create QML root object";
        return false;
    }

    if (QQuickItem* item = qobject_cast<QQuickItem*>(mRootObject.get()))
    {
        item->setParentItem(mQuickWindow->contentItem());
        item->setSize(QSizeF(mWidth, mHeight));
        if (UiInputOwnership{mUiMouseEnabled, mUiKeysEnabled}.acceptsKeys())
            item->forceActiveFocus();
    }
    return true;
}

void QmlRenderTarget::renderIfDirty()
{
    if (!mInitialized)
        return;

    // A blocked direct resize is replayed as soon as the retirement cleared;
    // resizeDirect() renders the first frame on the replacement itself and
    // leaves mDirty set for the next tick (see its comment).
    if (pendingResizeMayReplay(mPendingResize.has_value(), isDirect(), !mRetiredTextures.empty(),
                               mPendingResizeFailures))
    {
        replayPendingResize();
        return;
    }

    if (isThreaded() && !isDirect())
    {
        // The render thread owns the GL context/QRhi/readback. Rendering is
        // asynchronous: start a frame only when the previous one has finished
        // its sync/render/readback, so the GUI thread's blocking sync never
        // waits behind an earlier readback; the host uploads published CPU
        // slots on every pump tick.
        if (mDirty && !mFrameInFlight.exchange(true))
        {
            // mDirty is cleared before starting so a change made while the
            // frame is in flight (or during sync) is kept for the next frame;
            // a failed start restores it so the frame is not lost.
            mDirty = false;
            if (!renderThreadedFrame())
                mDirty = true;
        }
        uploadPendingFrame();
        return;
    }

    if (!mDirty)
        return;

    // Clear before drawing: an event or animation that marks the scene dirty
    // *during* this frame is then picked up by the next one instead of being
    // lost - and an idle UI costs neither a scene-graph render nor a readback.
    mDirty = false;

    // Only a frame that both drew and was handed over counts: a failed context
    // switch or a refused readback leaves the previous frame on screen, and
    // overlayFrames() is the rate the hud reports. Detection is per backend
    // (see OverlayBackend::readbackInto()); a device-level failure on desktop
    // GL ends the render loop instead of reaching this counter.
    const bool drew = render();

    // Direct mode: the scene graph drew into the Ogre texture and render() already
    // handed the image over to the layout Ogre samples it in - no readback, no upload.
    const bool handedOver = isDirect() ? drew : updateOgreTexture();
    if (overlayFrameProduced(drew, handedOver))
    {
        ++mOverlayFrames;
        // A pump retry that handed over the frame also finishes the retirement a
        // failed direct resize started; drain the queue before freeing the old
        // image (same ordering as resizeDirect()). A failed drain keeps them
        // pending for a later successful frame.
        if (pumpRetryReleasesRetiredTextures(isDirect(), true, !mRetiredTextures.empty()))
        {
            releaseRetiredTextures(true, mBackend->waitForPendingFrames());
            // A failed drain leaves the retirement pending, and a successful one
            // may unblock a deferred direct resize: keep the target dirty so the
            // next pump tick retries/replays instead of waiting for an idle UI.
            if (retryRetiredTextureDrain(true, !mRetiredTextures.empty()) ||
                pendingResizeMayReplay(mPendingResize.has_value(), isDirect(), !mRetiredTextures.empty(),
                                       mPendingResizeFailures))
                mDirty = true;
        }
    }
    else
        // A failed frame leaves the previous frame on screen and the backend keeps
        // its handover state so the next frame retries. With mDirty already cleared
        // an idle UI would never call renderIfDirty() again, so re-flag it and let
        // the next pump tick retry.
        mDirty = true;
}

void QmlRenderTarget::uploadPendingFrame()
{
    if (!mInitialized || !isThreaded() || isDirect())
        return;
    const bool uploaded = updateOgreTexture();
    if (uploaded)
        ++mOverlayFrames;
    else if (threadedHandoverNeedsRetry(uploaded, mBackend->frameHandoverFailed(FrameHandoverStage::Upload)))
        // The worker reported no usable frame and the scene-side upload failed;
        // an idle UI would otherwise stay stale until the next QML event.
        mDirty = true;
}

bool QmlRenderTarget::renderThreadedFrame()
{
    if (!mInitialized || !mRenderControl || !mBackend)
    {
        mFrameInFlight.store(false);
        return false;
    }

    const ThreadedFramePump pump;
    const bool started =
        pump.run([this] { mRenderControl->polishItems(); },
                 [this]
                 {
                     if (!mBackend->makeCurrent())
                     {
                         qWarning() << "QmlRenderTarget: failed to make QML context current for render";
                         return false;
                     }
                     mRenderControl->beginFrame();
                     if (!mRenderControl->sync())
                         qWarning() << "QmlRenderTarget: scene graph sync failed";
                     // The context stays current on the render thread across the whole
                     // beginFrame/sync/render/endFrame sequence (matching Qt's threaded
                     // render-control reference); the finish half releases it.
                     return true;
                 },
                 [this]
                 {
                     // Runs later on the render thread, after the GUI thread was released
                     // from sync(). The UI/scene render can overlap with Ogre's frame.
                     mRenderControl->render();
                     mRenderControl->endFrame();
                     // ThreadedGlBackend::readback() reads the FBO into a flow-controlled
                     // CPU slot; readbackInto() uploads it later on the scene thread. A
                     // full slot pool is expected backpressure (the worker skips this
                     // frame), so no per-frame warning here. A detected readback
                     // failure is different: notify the GUI thread and re-arm mDirty
                     // there rather than writing host state from this worker.
                     // readback() runs unconditionally (it publishes the CPU
                     // slot); the init-statement only narrows the frame's scope.
                     if (const QImage frame = mBackend->readback(); threadedHandoverNeedsRetry(
                             !frame.isNull(), mBackend->frameHandoverFailed(FrameHandoverStage::Readback)))
                         // The post can only fail while this object is already being
                         // destroyed (Qt then drops the pending event), and a dying
                         // target has nothing left to retry.
                         (void)QMetaObject::invokeMethod(this, [this] { mDirty = true; }, Qt::QueuedConnection);
                     mBackend->doneCurrent();
                     mFrameInFlight.store(false);
                 },
                 [this]
                 {
                     // finish could not be queued after beginFrame+sync:
                     // close the begun frame on the worker where the context is still
                     // current so the next frame can begin cleanly.
                     mRenderControl->endFrame();
                     mBackend->doneCurrent();
                     mFrameInFlight.store(false);
                 },
                 [this](const std::function<void()>& fn) { return runOnRenderThread(fn); },
                 [this](const std::function<void()>& fn) { return postToRenderThread(fn); });

    if (!started)
        mFrameInFlight.store(false);
    return started;
}

bool QmlRenderTarget::render()
{
    if (!mInitialized)
        return false;

    if (!mBackend->makeCurrent())
    {
        qWarning() << "QmlRenderTarget: failed to make QML context current for render";
        return false;
    }

    // Both halves of the layout handover bracket the scene graph's frame: the image is
    // in the render target's layout while Qt may use it and in Ogre's sampled layout
    // while Ogre may read it (see OverlayBackend::prepareDirectFrame).
    const bool direct = mBackend->isDirect();
    if (direct && !mBackend->prepareDirectFrame())
    {
        // The shared image is not in the layout the render target was described as, so
        // letting the scene graph draw into it would make this side's and Qt's layout
        // barriers both start from a wrong assumption. Drop the frame instead.
        qWarning() << "QmlRenderTarget: the shared image could not be made drawable;"
                      " overlay frame skipped";
        mBackend->doneCurrent();
        return false;
    }

    mRenderControl->beginFrame();
    mRenderControl->polishItems();
    if (!mRenderControl->sync())
        qWarning() << "QmlRenderTarget: scene graph sync failed";
    mRenderControl->render();
    mRenderControl->endFrame();

    // The scene graph's render pass leaves the shared image in a drawable layout;
    // Ogre's sampler binds it as a shader read-only texture. The handover is a barrier
    // on the queue both sides submit to, so it cannot run before Qt's draws nor after
    // Ogre's. A failed handover means Ogre would sample the frame in the wrong layout,
    // so it is reported instead of counted.
    if (!direct)
        return true;

    if (!mBackend->finalizeDirectFrame())
    {
        qWarning() << "QmlRenderTarget: the shared image was not handed to Ogre's sampler";
        // Release the context the same way the prepareDirectFrame() failure
        // above does: render() made it current, and a future direct backend
        // with per-thread context state must not leak it on this exit either.
        // (Vulkan's doneCurrent() is a no-op, so this changes nothing there.)
        mBackend->doneCurrent();
        return false;
    }
    return true;
}

bool QmlRenderTarget::updateOgreTexture()
{
    if (!mInitialized || !mBackend || !mTexture)
        return false;

    // The threaded backend uploads from a CPU slot claimed on this (scene)
    // thread and never touches the render thread's Qt GL context. The
    // synchronous path binds its context here as before.
    if (!isThreaded() && !mBackend->makeCurrent())
    {
        qWarning() << "QmlRenderTarget: failed to make QML context current for readback";
        return false;
    }

    // Synchronous backends fuse readback and upload in readbackInto(); a
    // dedicated-thread backend has already published a CPU slot through
    // readback() on its worker, so this call only uploads that slot on the scene
    // thread. The result says whether a complete frame reached the texture: an
    // empty drain, refusal or failed read must not be counted as a produced
    // frame by renderIfDirty()/uploadPendingFrame().
    return mBackend->readbackInto(*mTexture->getBuffer());
}

void QmlRenderTarget::resize(int w, int h)
{
    // Keep the latest requested ratio when a deferred direct resize still has
    // one pending; the applied ratio is stale until that replay commits.
    const qreal pendingDpr = mPendingResize ? mPendingResize->dpr : mDpr;
    applyGeometry(w, h, sizeOnlyResizeDpr(mPendingResize.has_value(), pendingDpr, mDpr));
}

void QmlRenderTarget::resize(int w, int h, qreal dpr)
{
    applyGeometry(w, h, dpr);
}

QQuickRenderTarget QmlRenderTarget::resizeBackendTarget(int w, int h)
{
    // FBO recreation belongs on the render thread, ordered behind any frame
    // already in flight there; the value-typed target comes back to the GUI
    // thread, which owns the QQuickWindow.
    if (!isThreaded())
        return mBackend->resize(w, h);

    QQuickRenderTarget target;
    if (!runOnRenderThread([this, &target, w, h] { target = mBackend->resize(w, h); }))
    {
        qWarning() << "QmlRenderTarget: could not dispatch the threaded resize";
        return {};
    }
    return target;
}

void QmlRenderTarget::applyGeometry(int w, int h, qreal dpr, bool deferredReplay)
{
    const qreal normalized = normalizeDpr(dpr);
    if (w <= 0 || h <= 0)
    {
        // Deferred path before initialize(): only the ratio is known. An
        // invalid size on a live target is ignored (as resize() always did).
        if (!mInitialized)
            mDpr = normalized;
        return;
    }

    const OverlayGeometry geom = overlayGeometry(w, h, normalized);
    if (!mInitialized)
    {
        mDpr = normalized;
        // Nothing to resize yet: these are the dimensions initialize() will use.
        if (w == mWidth && h == mHeight && geom.pixelW == mPixelW && geom.pixelH == mPixelH)
            return;
        mDirty = true;
        mWidth = w;
        mHeight = h;
        mPixelW = geom.pixelW;
        mPixelH = geom.pixelH;
        return;
    }

    const QQuickRenderTarget installed = mQuickWindow ? mQuickWindow->renderTarget() : QQuickRenderTarget();
    const qreal installedRatio = installed.isNull() ? mDpr : normalizeDpr(installed.devicePixelRatio());
    const OverlayAppliedState applied{mWidth, mHeight, mPixelW, mPixelH, installedRatio, mTexture.get() != nullptr};
    OverlayResizeAction action = overlayResizeAction(w, h, normalized, applied);
    // A live target always has one installed; if it is missing, rebuild it
    // rather than trying a ratio-only update on a null QQuickRenderTarget.
    if (installed.isNull())
        action = OverlayResizeAction::Resize;
    if (action == OverlayResizeAction::None)
    {
        mDpr = normalized;
        // The latest request matches the applied state and supersedes any older
        // blocked geometry still waiting to replay.
        clearPendingResize();
        return;
    }

    if (action == OverlayResizeAction::UpdateTargetRatio)
    {
        // Same physical extent (e.g. a 1x1 window where 1.25 still rounds to
        // 1x1), so no backend resize is needed - only the installed target's
        // ratio and a redraw. On the threaded path wait for an in-flight frame
        // to finish before touching the window's target on this thread.
        if (isThreaded() && !runOnRenderThread([] { /* barrier: wait for queued worker work */ }))
        {
            qWarning() << "QmlRenderTarget: could not wait for the render thread, keeping the old ratio";
            return;
        }
        mDpr = normalized;
        mDirty = true;
        clearPendingResize();
        QQuickRenderTarget target = installed;
        target.setDevicePixelRatio(normalized);
        mQuickWindow->setRenderTarget(target);
        emit geometryApplied();
        return;
    }

    // The render target is about to be recreated (and the QML layout re-laid out),
    // so the next frame must be drawn no matter what the scene graph requested.
    // The ratio is committed only by whichever successful path below installs the
    // new target: every early return leaves devicePixelRatio() reporting the state
    // that is still in effect.
    mDirty = true;

    if (isDirect())
    {
        resizeDirect(w, h, normalized, deferredReplay);
        return;
    }
    clearPendingResize();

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
    // The frame travels and is sampled in physical pixels.
    if (!ensureOgreTexture(geom.pixelW, geom.pixelH))
    {
        qWarning() << "QmlRenderTarget: texture growth failed, keeping the old dimensions";
        return;
    }

    // QML side: the render target the scene graph draws into has to match the new
    // size. The synchronous backend returns the new target with its device still
    // current (released below); the dedicated-thread backend releases the
    // worker's context before returning the value-typed target.
    QQuickRenderTarget target = resizeBackendTarget(geom.pixelW, geom.pixelH);
    if (target.isNull())
    {
        // width()/height() must keep reporting the last *successful* size: the
        // existing FBO, Quick window and layout are all still at the old one.
        qWarning() << "QmlRenderTarget: resize produced no render target, keeping the old size";
        return;
    }

    // The window still points at the resources the backend just released.
    target.setDevicePixelRatio(normalized); // see createQuickResources(): the ratio rides on the target
    mQuickWindow->setRenderTarget(target);
    mQuickWindow->setWidth(w);
    mQuickWindow->setHeight(h);

    if (QQuickItem* item = qobject_cast<QQuickItem*>(mRootObject.get()))
        item->setSize(QSizeF(w, h));

    if (!isThreaded())
        mBackend->doneCurrent();

    // Only now, after both resources are in place, report the new size and ratio.
    mWidth = w;
    mHeight = h;
    mPixelW = geom.pixelW;
    mPixelH = geom.pixelH;
    mDpr = normalized;
    emit geometryApplied();
}

/// The direct mode counterpart of resize().
///
/// Here the render target *is* an Ogre texture, so a new size is a new VkImage - and
/// the old one may not be freed while the scene graph still has a render target built
/// on it. Hence: allocate the new one next to the old one, retarget, run one frame so
/// the scene graph lets go of the old target, wait for the queue, and only then free
/// it. The caller rebinds the panel's sampler through `mapQmlPanelTexture()`.
void QmlRenderTarget::resizeDirect(int w, int h, qreal dpr, bool deferredReplay)
{
    // A pending retirement means the previous replacement never handed over a
    // frame (or its queue drain failed). Allocating another replacement now would
    // keep accumulating images on Ogre's shared device while the failure lasts;
    // the latest requested geometry is kept and replayed once the pump retry
    // releases the pending set.
    if (!directResizeMayAllocate(isDirect(), !mRetiredTextures.empty()))
    {
        rememberBlockedResize(mPendingResize, PendingResize{w, h, dpr});
        if (!deferredReplay)
            mPendingResizeFailures = 0;
        if (!mDirectResizeBlocked)
        {
            qWarning() << "QmlRenderTarget: direct resize to" << w << "x" << h
                       << "deferred while the previous overlay texture is still awaiting handover";
            mDirectResizeBlocked = true;
        }
        return;
    }
    mDirectResizeBlocked = false;
    // Keep the request until the new geometry is committed: a recoverable failure
    // (queue drain, context activation, texture allocation) leaves it pending so
    // the pump retries it. An explicit request supersedes an older pending one
    // and starts a fresh retry budget; a replay keeps counting its attempts.
    rememberBlockedResize(mPendingResize, PendingResize{w, h, dpr});
    if (!deferredReplay)
        mPendingResizeFailures = 0;

    const Ogre::String oldName = mTexName;
    const Ogre::TexturePtr oldTex = mTexture;
    const int oldTexW = mTexW;
    const int oldTexH = mTexH;

    const OverlayGeometry geom = overlayGeometry(w, h, dpr);

    if (!mBackend->waitForPendingFrames())
    {
        qWarning() << "QmlRenderTarget: direct resize skipped, pending frames could not be drained";
        return;
    }

    if (!activateOgreContext())
    {
        qWarning() << "QmlRenderTarget: resize skipped, no usable Ogre context";
        return;
    }
    if (!createOgreTexture(geom.pixelW, geom.pixelH))
    {
        qCritical() << "QmlRenderTarget: could not allocate the" << geom.pixelW << "x" << geom.pixelH
                    << "overlay texture; keeping the previous one";
        mTexName = oldName;
        mTexture = oldTex;
        mTexW = oldTexW;
        mTexH = oldTexH;
        return;
    }

    QQuickRenderTarget target = mBackend->renderTargetForOgreTexture(mTexture.get(), geom.pixelW, geom.pixelH);
    if (target.isNull())
    {
        qWarning() << "QmlRenderTarget: the new overlay texture cannot be shared with the scene"
                   << "graph; staying at" << oldTexW << "x" << oldTexH;
        destroyOgreTexture(); // drop the unshared new texture
        mTexName = oldName;
        mTexture = oldTex;
        mTexW = oldTexW;
        mTexH = oldTexH;
        // Put the scene graph's target back on the old image. A rejected
        // rollback leaves the backend's record untouched (DirectHandover:
        // describeImage(0) keeps the accepted state), so the texture state
        // restored above stays consistent - but the scene graph would still
        // point at the just-destroyed new image, which nothing can fix here;
        // report it instead of silently keeping a dead target.
        if (mBackend->renderTargetForOgreTexture(oldTex.get(), oldTexW, oldTexH).isNull())
            qWarning() << "QmlRenderTarget: the old overlay texture could not be re-described"
                       << "after the resize rollback; the scene graph still points at the"
                       << "rejected replacement";
        return;
    }

    target.setDevicePixelRatio(dpr); // see createQuickResources(): the ratio rides on the target
    mQuickWindow->setRenderTarget(target);
    mQuickWindow->setWidth(w);
    mQuickWindow->setHeight(h);

    if (QQuickItem* item = qobject_cast<QQuickItem*>(mRootObject.get()))
        item->setSize(QSizeF(w, h));

    // Only now, after both sides hold the new texture, report the new size and ratio.
    mWidth = w;
    mHeight = h;
    mPixelW = geom.pixelW;
    mPixelH = geom.pixelH;
    mDpr = dpr;
    clearPendingResize();
    emit geometryApplied();

    // One frame through the new target so the scene graph releases its reference to
    // the old one, then drain the queue: the old image may not be freed while the
    // scene graph is still drawing into it.
    //
    // That frame is the first one into a fresh image, and it is the one place the two
    // sides cannot be ordered: Ogre records the new texture's initialization transition
    // without submitting it (OgreVulkanTextureGpu.cpp:260-272 on 14.5.2) and this
    // component cannot submit Ogre's command buffer - it reads the plugin's headers only,
    // and driving the scene from here would invert the layering. The backend's first
    // handover of an image therefore starts from VK_IMAGE_LAYOUT_UNDEFINED, which is legal
    // whatever Ogre has recorded, and a later initialization transition can only discard
    // this frame's contents - not corrupt the layout. The next frame (~one pump tick later,
    // after a scene frame) redraws them.
    //
    // A failed render means the scene graph never got the chance to let go, and a
    // failed drain leaves the queue state unknown: the old texture stays registered
    // as pending (retired below) and is only freed by a later successful frame and
    // drain, or at destruction. While it is pending resizeDirect() refuses further
    // allocations so repeated failed resizes cannot accumulate GPU memory.
    const bool handedOver = render();
    if (!handedOver)
        qWarning() << "QmlRenderTarget: the first frame on the resized overlay texture was not handed over";
    const bool drained = mBackend->waitForPendingFrames();

    retireSupersededTexture(mRetiredTextures, oldName);
    releaseRetiredTextures(handedOver, drained);
}

void QmlRenderTarget::replayPendingResize()
{
    if (!mPendingResize.has_value())
        return;
    if (!pendingResizeMayReplay(true, isDirect(), !mRetiredTextures.empty(), mPendingResizeFailures))
        return;

    const PendingResize replay = *mPendingResize;
    applyGeometry(replay.width, replay.height, replay.dpr, /*deferredReplay=*/true);
    // A recoverable failure leaves the request pending (resizeDirect() only clears
    // it on commit); count the attempt so a persistent failure stops retrying.
    if (mPendingResize)
    {
        ++mPendingResizeFailures;
        if (!deferredResizeMayRetry(mPendingResizeFailures))
            qWarning() << "QmlRenderTarget: pending direct resize to" << mPendingResize->width << "x"
                       << mPendingResize->height << "could not be applied after" << mPendingResizeFailures
                       << "attempts; waiting for the next geometry request";
    }
}

void QmlRenderTarget::clearPendingResize()
{
    mPendingResize.reset();
    mPendingResizeFailures = 0;
}

bool QmlRenderTarget::activateOgreContext()
{
    return mBackend && mBackend->activateOgreContext();
}

// The mapping itself lives in InputTranslation.h (unit tested in tests/); these
// asserts tie its raw button ids to the OgreBites/Qt enums, so a helper that
// drifts from the real values fails the component build, not just the tests.
static_assert(ogreButtonToQt(OgreBites::BUTTON_LEFT) == Qt::LeftButton);
static_assert(ogreButtonToQt(OgreBites::BUTTON_RIGHT) == Qt::RightButton);
static_assert(ogreButtonToQt(OgreBites::BUTTON_MIDDLE) == Qt::MiddleButton);
static_assert(ogreButtonToQt(int(Qt::MiddleButton)) == Qt::MiddleButton);

void QmlRenderTarget::setUiMouseEnabled(bool on)
{
    if (on == mUiMouseEnabled)
        return;
    mUiMouseEnabled = on;
    if (!on)
    {
        // A switch mid-drag must not leave held buttons behind: the next
        // forwarded move would be interpreted as a drag after switching back.
        // The Quick grab also has to go: MouseArea's own press-and-hold timer
        // survives our button mask and would fire after the user let go. The
        // ungrab cancels the interaction without synthesizing a release, so
        // no clicked() fires on the way out (review round on PR #80).
        if (mQuickWindow && !mPressedEvents->empty())
        {
            // Move the events out before cancelling: ungrabMouse() emits
            // canceled synchronously, and a callback can re-enter this setter.
            // The outer cancellation must still own valid events afterwards.
            const auto presses = mPressedEvents->takeAll();
            for (const auto& press : presses)
                cancelQuickMouseGrab(*mQuickWindow, press.get());
        }
        mButtons = UiInputOwnership::buttonsAfterMouseOff(mButtons);
    }
    qInfo() << "QmlRenderTarget: mouse belongs to" << (on ? "the QML overlay" : "the scene");
}

void QmlRenderTarget::setUiKeysEnabled(bool on)
{
    if (on == mUiKeysEnabled)
        return;
    mUiKeysEnabled = on;
    if (!on && mQuickWindow)
    {
        // Nothing in the scene graph should keep a keyboard focus the user can
        // no longer type into. Qt Quick has no public clearFocus on the window;
        // clearing only the focused child used to be believed enough, but a
        // headless test shows the enclosing focus scope (every Controls
        // TextField has one) keeps the active focus - hence the full chain
        // release in InputFocus.h.
        releaseOverlayFocus(*mQuickWindow);
    }
    qInfo() << "QmlRenderTarget: keyboard belongs to" << (on ? "the QML overlay" : "the scene");
}
bool QmlRenderTarget::wantsMouse(float x, float y) const
{
    const UiInputOwnership ownership{mUiMouseEnabled, mUiKeysEnabled};
    if (!ownership.acceptsMouse() || !mInitialized || !mQuickWindow)
        return false;

    const QQuickItem* root = mQuickWindow->contentItem();
    if (!root)
        return false;

    return ownership.wantsMouse(itemWantsMouse(root, QPointF(x, y)));
}

QQuickItem* QmlRenderTarget::itemByName(const QString& objectName) const
{
    if (!mQuickWindow || !mQuickWindow->contentItem())
        return nullptr;
    return findItemByName(mQuickWindow->contentItem(), objectName);
}

QPointF QmlRenderTarget::eventPosition(int x, int y) const
{
    return mPointerPosition ? mPointerPosition() : QPointF(x, y);
}

bool QmlRenderTarget::mousePressed(const OgreBites::MouseButtonEvent& evt)
{
    if (!UiInputOwnership{mUiMouseEnabled, mUiKeysEnabled}.acceptsMouse() || !mInitialized || !mQuickWindow)
        return false;

    Qt::MouseButton btn = ogreButtonToQt(evt.button);
    if (btn == Qt::NoButton)
        return false;

    mButtons |= btn;

    const QPointF position = eventPosition(evt.x, evt.y);
    auto qEvt =
        std::make_unique<QMouseEvent>(QEvent::MouseButtonPress, position, position, btn, mButtons, Qt::NoModifier);
    deliverToQuick(*qEvt);
    if (!mUiMouseEnabled)
    {
        // A QML onPressed handler can switch ownership off during delivery.
        // The first cancellation then ran before Quick installed the implicit
        // grab and the handler's passive grab, so repeat it now that the whole
        // event has been delivered (review follow-up on PR #80).
        cancelQuickMouseGrab(*mQuickWindow, qEvt.get());
    }
    else
    {
        // PointerHandler grabs live on this event; keep it until the release so
        // an ownership switch between events can cancel them too.
        mPressedEvents->press(btn, std::move(qEvt));
    }
    return true;
}

bool QmlRenderTarget::mouseReleased(const OgreBites::MouseButtonEvent& evt)
{
    if (!UiInputOwnership{mUiMouseEnabled, mUiKeysEnabled}.acceptsMouse() || !mInitialized || !mQuickWindow)
        return false;

    Qt::MouseButton btn = ogreButtonToQt(evt.button);
    if (btn == Qt::NoButton)
        return false;

    mButtons &= ~btn;

    const QPointF position = eventPosition(evt.x, evt.y);
    QMouseEvent qEvt(QEvent::MouseButtonRelease, position, position, btn, mButtons, Qt::NoModifier);
    deliverToQuick(qEvt);
    mPressedEvents->release(btn);
    return true;
}

bool QmlRenderTarget::mouseMoved(const OgreBites::MouseMotionEvent& evt) const
{
    if (!UiInputOwnership{mUiMouseEnabled, mUiKeysEnabled}.acceptsMouse() || !mInitialized || !mQuickWindow)
        return false;

    // Carrying mButtons is what makes drags (slider handles etc.) work;
    // Qt Quick treats a move with no buttons as plain hover.
    const QPointF position = eventPosition(evt.x, evt.y);
    QMouseEvent qEvt(QEvent::MouseMove, position, position, Qt::NoButton, mButtons, Qt::NoModifier);
    deliverToQuick(qEvt);
    return true;
}

bool QmlRenderTarget::keyPressed(const OgreBites::KeyboardEvent& evt) const
{
    return deliverKeyEvent(evt, QEvent::KeyPress);
}

bool QmlRenderTarget::keyReleased(const OgreBites::KeyboardEvent& evt) const
{
    return deliverKeyEvent(evt, QEvent::KeyRelease);
}

bool QmlRenderTarget::deliverKeyEvent(const OgreBites::KeyboardEvent& evt, QEvent::Type type) const
{
    if (const UiInputOwnership ownership{mUiMouseEnabled, mUiKeysEnabled};
        !ownership.acceptsKeys() || !mInitialized || !mQuickWindow)
        return false;

    const KeyTranslation translated = ogreKeySymToQt(evt.keysym.sym);
    if (!translated.isValid())
        return false;

    // No modifiers cross the Bites bridge (keysym.mod is commented out there),
    // and auto-repeat is the only bit the KeyboardEvent carries - pass it on so
    // held-key behaviour in QML matches the SDL convention.
    QKeyEvent qEvt(type, int(translated.key), Qt::NoModifier, translated.text, evt.repeat != 0);
    deliverToQuick(qEvt);
    return true;
}

// Deliver a mouse or key event to the Quick window. The event is borrowed (stack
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
//
// Key events ride the same path. Bites' _fireInputEvent filters by winId, so
// what we deliver to the offscreen QQuickWindow never comes back around into
// the scene listeners (measured for the mouse in §14, and counted per physical
// key for the keyboard: one scene dispatch and one QML dispatch per key).
void QmlRenderTarget::deliverToQuick(QEvent& evt) const
{
    QCoreApplication::sendEvent(mQuickWindow.get(), &evt);
}
