#include "FpsCounters.h"

#include "QmlRenderTarget.h"

#include <algorithm>
#include <cmath>

FpsCounters::FpsCounters(QObject* parent) : QObject(parent)
{
    mFpsTimer.setInterval(1000);
    connect(&mFpsTimer, &QTimer::timeout, this, &FpsCounters::fpsTick);

    // The window starts with the timer: the first tick then measures the frames
    // since the bridge came up, not since some unrelated instant.
    mWindow.start();
    mFpsTimer.start();

    // The demo builds this inside createScene(), so Root exists here.
    Ogre::Root::getSingleton().addFrameListener(this);
}

FpsCounters::~FpsCounters()
{
    // Skipped when Root is already gone (the QObject tree can go last); an alive
    // Root removing the last listener is the normal shutdown order.
    if (Ogre::Root* root = Ogre::Root::getSingletonPtr())
        root->removeFrameListener(this);
}

void FpsCounters::setOverlayTarget(QmlRenderTarget* target)
{
    mOverlay = target;
    mLastOverlayFrames = target ? target->overlayFrames() : 0;

    // The overlay is the component's, not ours: drop the pointer if it ever goes
    // away before this counter does, rather than trusting the shutdown order.
    if (target)
        connect(target, &QObject::destroyed, this, [this] { mOverlay = nullptr; });
}

bool FpsCounters::frameStarted(const Ogre::FrameEvent&)
{
    ++mAppFrames;
    return true; // never veto a frame
}

void FpsCounters::fpsTick()
{
    // restart() returns the milliseconds the window actually spanned: a timer
    // that fires 1400 ms apart saw 1400 ms of frames, and dividing those by 1000
    // would invent 40 % of a frame rate.
    const qint64 elapsedMs = std::max<qint64>(mWindow.restart(), 1);
    const double perMs = 1000.0 / double(elapsedMs);

    mAppFps = int(std::llround(double(mAppFrames) * perMs));
    mAppFrames = 0;

    if (mOverlay)
    {
        const unsigned long long total = mOverlay->overlayFrames();
        mOverlayFps = int(std::llround(double(total - mLastOverlayFrames) * perMs));
        mLastOverlayFrames = total;
    }

    emit fpsChanged();
}
