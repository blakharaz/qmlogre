#include "QmlOverlayHost.h"
#include "HiDpiScaling.h"
#include "HostPumpRules.h"

#include <OgreOverlaySystem.h>
#include <OgreRoot.h>

#include <QDebug>
#include <QQuickWindow>

#include <algorithm>
#include <utility>

namespace
{
    /// True when Ogre's Root still owns `smgr`. A standalone host user (or
    /// Root::shutdown()) can destroy a scene manager before the host's shutdown();
    /// a pointer Ogre no longer owns is dangling and must not be dereferenced.
    bool isLiveSceneManager(const Ogre::SceneManager* smgr)
    {
        const Ogre::Root* root = Ogre::Root::getSingletonPtr();
        // isInitialised() is the lifetime signal that does not touch the registry:
        // Root::shutdown() (Ogre 14.5.2) resets mSceneManagerEnum before clearing
        // mIsInitialised, and getSceneManagers() dereferences that reset pointer.
        if (!root || !root->isInitialised())
            return false;
        const Ogre::SceneManagerInstanceMap& managers = root->getSceneManagers();
        return std::ranges::any_of(managers, [smgr](const auto& entry) { return entry.second == smgr; });
    }
} // namespace

/// Feeds the window's mouse and key events to the QML scene graph.
///
/// Kept private to the component: the host outlives the render target it forwards
/// to, so shutdown() clears the target and the listener turns inert instead of
/// dangling. The host's own listener list is unhooked by the host itself.
/// Device ownership is decided in the target, not here: scene listeners are
/// always called by Bites, return values are ignored there.
class QmlInputForwarder : public OgreBites::InputListener
{
public:
    void setTarget(QmlRenderTarget* target)
    {
        mTarget = target;
    }

    bool mousePressed(const OgreBites::MouseButtonEvent& evt) override
    {
        return mTarget && mTarget->mousePressed(evt);
    }

    bool mouseReleased(const OgreBites::MouseButtonEvent& evt) override
    {
        return mTarget && mTarget->mouseReleased(evt);
    }

    bool mouseMoved(const OgreBites::MouseMotionEvent& evt) override
    {
        return mTarget && mTarget->mouseMoved(evt);
    }

    bool keyPressed(const OgreBites::KeyboardEvent& evt) override
    {
        return mTarget && mTarget->keyPressed(evt);
    }

    bool keyReleased(const OgreBites::KeyboardEvent& evt) override
    {
        return mTarget && mTarget->keyReleased(evt);
    }

private:
    QmlRenderTarget* mTarget = nullptr;
};

QmlOverlayHost::QmlOverlayHost() = default;

QmlOverlayHost::~QmlOverlayHost()
{
    shutdown();
}

OgreBites::InputListener* QmlOverlayHost::inputForwarder() const
{
    return mForwarder.get();
}

void QmlOverlayHost::setUiMouseEnabled(bool on)
{
    mUiMouseEnabled = on;
    if (mTarget)
        mTarget->setUiMouseEnabled(on);
}

void QmlOverlayHost::setUiKeysEnabled(bool on)
{
    mUiKeysEnabled = on;
    if (mTarget)
        mTarget->setUiKeysEnabled(on);
}

void QmlOverlayHost::setDevicePixelRatio(qreal dpr)
{
    if (!mTarget)
    {
        mDpr = hostDprAfterRatioRequest(false, dpr, dpr);
        return;
    }
    mTarget->setDevicePixelRatio(dpr);
    const bool live = mTarget->isInitialized();
    // The target owns the applied ratio once it is live: a failed resize or a
    // normalized request means the host must mirror what the target kept. A
    // partial readback resize can also leave a new Ogre texture installed without
    // a geometry commit, so map the target's current texture even when the
    // geometryApplied() signal did not fire.
    mDpr = hostDprAfterRatioRequest(live, dpr, mTarget->devicePixelRatio());
    syncGeometryFromTarget();
}

void QmlOverlayHost::setPointerPositionProvider(std::function<QPointF()> position)
{
    if (mTarget)
        mTarget->setPointerPositionProvider(std::move(position));
}

bool QmlOverlayHost::initialize(Ogre::RenderWindow* win, const AddInputListener& addInputListener, int winW, int winH)
{
    if (mTarget)
    {
        // Replacing a live target would leave the registered forwarder pointing
        // at freed memory on both the success and the failure path.
        qWarning() << "QmlOverlayHost: already initialized - shutdown() first";
        return false;
    }
    if (!win)
    {
        qWarning() << "QmlOverlayHost: no render window, cannot create the overlay";
        return false;
    }

    mTarget = std::make_unique<QmlRenderTarget>(win, mBackendFallback, mRenderPath);

    // The Qt Quick scene graph has to speak the same graphics API as the render
    // system Ogre ended up with, because that is the context the overlay's backend
    // shares with it. This is a global setting and it has to be applied before any
    // QQuickWindow exists - which is the moment we are at here.
    QQuickWindow::setGraphicsApi(mTarget->graphicsApi());

    mTarget->setUiScaleMode(mUiScaleMode);
    mTarget->setDesignSize(mDesign.width(), mDesign.height());
    mTarget->setDevicePixelRatio(mDpr);
    // Cached switches also have to apply when they were set before initialize():
    // the keyboard one decides whether the QML root gets active focus at all.
    mTarget->setUiMouseEnabled(mUiMouseEnabled);
    mTarget->setUiKeysEnabled(mUiKeysEnabled);
    for (auto it = mContextObjects.cbegin(); it != mContextObjects.cend(); ++it)
        mTarget->setContextObject(it.key(), it.value());

    if (!mTarget->initialize(mQmlSource, winW, winH))
    {
        qWarning() << "QmlOverlayHost: failed to initialize the QML overlay, continuing without it";
        mTarget.reset();
        return false;
    }

    // The panel samples the physical-pixel region of the texture (issue #64):
    // at DPR > 1 that is larger than the window Bites reports, and it matches
    // the frame the render target produced.
    mPanel.show(mTarget->getOgreTexture(), mTarget->pixelWidth(), mTarget->pixelHeight(), mTarget->textureIsBottomUp());

    // Any applied geometry change (including a deferred direct resize replayed
    // once a texture retirement clears) has to reach the panel's sampler/UVs
    // and the cached ratio, even when the pump initiated it.
    QObject::connect(mTarget.get(), &QmlRenderTarget::geometryApplied, mTarget.get(),
                     [this] { syncGeometryFromTarget(); });

    qInfo().noquote() << "Overlay path:"
                      << (mTarget->isDirect() ? "direct (Qt Quick draws into the Ogre texture)"
                                              : "readback (frame copied through memory)");

    mForwarder = std::make_unique<QmlInputForwarder>();
    mForwarder->setTarget(mTarget.get());
    if (addInputListener)
        addInputListener(mForwarder.get());

    return true;
}

void QmlOverlayHost::attachSceneManager(Ogre::SceneManager* smgr, Ogre::OverlaySystem* overlaySystem)
{
    if (!smgr || !overlaySystem)
    {
        qWarning() << "QmlOverlayHost: attachSceneManager called without a scene manager";
        return;
    }

    for (const SceneManagerLink& link : mSceneManagers)
        if (link.smgr == smgr)
            return;

    smgr->addRenderQueueListener(overlaySystem);
    mSceneManagers.push_back({smgr, overlaySystem});
}

void QmlOverlayHost::detachSceneManager(Ogre::SceneManager* smgr)
{
    if (!smgr)
        return;
    const auto it =
        std::ranges::find_if(mSceneManagers, [smgr](const SceneManagerLink& link) { return link.smgr == smgr; });
    if (it == mSceneManagers.end())
        return;
    if (isLiveSceneManager(smgr))
        smgr->removeRenderQueueListener(it->system);
    mSceneManagers.erase(it);
}

void QmlOverlayHost::resize(int w, int h)
{
    if (!mTarget || !mTarget->isInitialized())
    {
        resize(w, h, mDpr);
        return;
    }
    // Delegate a size-only event to the target's matching overload so a ratio
    // request still pending as a deferred direct resize keeps its ratio instead
    // of being replaced by the host's cached applied ratio.
    if (w > 0 && h > 0)
        mTarget->resize(w, h);
    mDpr = hostDprAfterResize(true, w, h, mDpr, mTarget->devicePixelRatio(), mDpr);
    if (w <= 0 || h <= 0)
        return;
    syncGeometryFromTarget();
}

void QmlOverlayHost::resize(int w, int h, qreal dpr)
{
    if (const bool live = mTarget && mTarget->isInitialized(); !live)
    {
        // No live target yet: only the requested ratio can be cached, and an
        // invalid size does not commit it. initialize() applies the cached one.
        mDpr = hostDprAfterResize(false, w, h, dpr, mDpr, mDpr);
        return;
    }

    // One geometry update for both: a simultaneous size + ratio change must not
    // first allocate the old logical size at the new ratio and then resize.
    if (w > 0 && h > 0)
        mTarget->resize(w, h, dpr);
    // Mirror the dimensions/ratio the target actually kept: a failed or deferred
    // resize leaves the old FBO/texture in place and pixelWidth()/pixelHeight()
    // report that state. A partial readback resize can have installed a new Ogre
    // texture without a geometry commit, so map the current texture even when
    // geometryApplied() did not fire.
    mDpr = hostDprAfterResize(true, w, h, dpr, mTarget->devicePixelRatio(), mDpr);
    if (w <= 0 || h <= 0)
        return;
    syncGeometryFromTarget();
}

void QmlOverlayHost::renderFrame(Ogre::Root* root)
{
    if (!root)
        return;

    // A quit request that Bites understands (SDL_QUIT, Qt's QEvent::Quit, its
    // config dialog buttons) ends up as Root::queueEndRendering(). The frames are
    // driven from this host's timer instead of Root::startRendering(), so nothing
    // else looks at that flag - stop the loop and end the Qt event loop.
    if (root->endRenderingQueued())
    {
        qInfo() << "Render loop ended by a quit request, quitting";
        stopRenderLoop();
        QCoreApplication::quit();
        return;
    }

    if (mTarget && sharedLoopRendersQuickFrame(mOverlayPumpInterval))
    {
        // Shared loop: the QML frame goes into this same frame. With a separate
        // pump rate the pump timer did it on its own tick instead, and this
        // renderOneFrame() just draws the latest texture.
        mTarget->renderIfDirty();
    }

    // A dedicated GL worker may have published since the last pump tick. Drain
    // it on the scene thread even when the QML pump itself has a separate rate;
    // uploadPendingFrame() is a no-op for synchronous and direct backends.
    if (mTarget && mTarget->isThreaded())
        mTarget->uploadPendingFrame();

    // In either pump mode, Ogre's context must be current at the frame
    // boundary: a resize can leave the Qt context active after the pump tick,
    // and frame listeners (including the demo's heavy scene) rely on it.
    if (mTarget)
        mTarget->activateOgreContext();

    if (!root->renderOneFrame())
    {
        // Ogre says the render system is gone (window destroyed, context lost,
        // ...). Calling it again would only walk a half-dead engine, so end the
        // loop instead of spinning on it.
        qWarning() << "Ogre render system shut down, quitting";
        QCoreApplication::quit();
    }
}

void QmlOverlayHost::startRenderLoop(Ogre::Root* root, std::function<void()> pollHostEvents,
                                     std::optional<int> intervalMs)
{
    if (mSceneManagers.empty())
    {
        qWarning() << "QmlOverlayHost: no scene manager attached - the overlay would never be "
                      "drawn. Call attachSceneManager() for every scene manager that shows it.";
    }

    mPollHostEvents = std::move(pollHostEvents);

    // One connection only: a restart (or a second start without stop) must not
    // add another per-tick callback on top of the previous one.
    QObject::disconnect(mFrameConnection);
    mFrameConnection = QObject::connect(&mTimer, &QTimer::timeout, &mTimer,
                                        [this, root]
                                        {
                                            if (mPollHostEvents)
                                                mPollHostEvents();
                                            renderFrame(root);
                                        });
    mTimer.start(frameTimerIntervalMs(intervalMs, mPinnedIntervalMs));
    applyPumpTimer();
}

void QmlOverlayHost::setRenderLoopInterval(int intervalMs)
{
    const RenderLoopIntervalUpdate update = applyRenderLoopInterval(intervalMs, mTimer.isActive());
    mPinnedIntervalMs = update.pinnedIntervalMs;
    if (update.rearm)
        mTimer.start(intervalMs);
}

void QmlOverlayHost::stopRenderLoop()
{
    mTimer.stop();
    applyPumpTimer();
    QObject::disconnect(mFrameConnection);
    mFrameConnection = {};
    mPollHostEvents = nullptr;
}

void QmlOverlayHost::setOverlayPumpInterval(int ms)
{
    mOverlayPumpInterval = normalizedPumpIntervalMs(ms);
    applyPumpTimer();
}

void QmlOverlayHost::applyPumpTimer()
{
    // The pump only runs while the frame loop runs (quit handling and the host
    // event poll stay on the frame timer) and only for a non-zero interval.
    if (!overlayPumpShouldRun(mOverlayPumpInterval, mTimer.isActive()))
    {
        mPumpTimer.stop();
        QObject::disconnect(mPumpConnection);
        mPumpConnection = {};
        return;
    }

    if (!mPumpConnection)
    {
        mPumpConnection = QObject::connect(&mPumpTimer, &QTimer::timeout, &mPumpTimer,
                                           [this]
                                           {
                                               if (!mTarget)
                                                   return;
                                               mTarget->renderIfDirty();
                                               // The pump decouples rates. For a threaded GL backend the render and
                                               // readback are queued on the worker; renderIfDirty() drains/uploads
                                               // published slots on this pump tick too, and the scene-frame boundary
                                               // drains them as well.
                                               mTarget->activateOgreContext();
                                           });
    }
    mPumpTimer.start(mOverlayPumpInterval);
}

void QmlOverlayHost::syncGeometryFromTarget()
{
    if (!mTarget || !mTarget->isInitialized())
        return;
    mDpr = normalizeDpr(mTarget->devicePixelRatio());
    mPanel.resize(mTarget->getOgreTexture(), mTarget->pixelWidth(), mTarget->pixelHeight(),
                  mTarget->textureIsBottomUp());
}

bool QmlOverlayHost::wantsMouse(float x, float y) const
{
    return mUiMouseEnabled && mTarget && mTarget->wantsMouse(x, y);
}

void QmlOverlayHost::shutdown()
{
    stopRenderLoop();

    for (const SceneManagerLink& link : mSceneManagers)
        if (isLiveSceneManager(link.smgr))
            link.smgr->removeRenderQueueListener(link.system);
    mSceneManagers.clear();

    // The panel's material holds the texture, and OverlayManager names are global:
    // take the panel down before the texture it samples disappears.
    mPanel.hide();

    if (mForwarder)
        mForwarder->setTarget(nullptr);

    mTarget.reset();
}
