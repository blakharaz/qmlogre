#include "SceneControls.h"

#include "QmlRenderTarget.h"

#include <QDebug>

#include <cmath>

SceneControls::SceneControls(QObject* parent) : QObject(parent)
{
    mAnimTimer.setInterval(50);
    connect(&mAnimTimer, &QTimer::timeout, this, &SceneControls::stepAnimation);

    mFpsTimer.setInterval(1000);
    connect(&mFpsTimer, &QTimer::timeout, this, &SceneControls::fpsTick);
    mFpsTimer.start();

    // The bridge is created inside createScene(), so Root exists here.
    Ogre::Root::getSingleton().addFrameListener(this);
}

SceneControls::~SceneControls()
{
    // Skipped when Root is already gone (the QObject tree can go last); an
    // alive Root removing the last listener is the normal shutdown order.
    if (Ogre::Root* root = Ogre::Root::getSingletonPtr())
        root->removeFrameListener(this);
}

void SceneControls::setOverlayTarget(QmlRenderTarget* target)
{
    mOverlay = target;
    mLastOverlayFrames = target ? target->overlayFrames() : 0;
}

bool SceneControls::frameStarted(const Ogre::FrameEvent&)
{
    ++mAppFrames;
    return true; // never veto a frame
}

void SceneControls::fpsTick()
{
    mAppFps = int(mAppFrames);
    mAppFrames = 0;

    if (mOverlay)
    {
        const unsigned long long total = mOverlay->overlayFrames();
        mOverlayFps = int(total - mLastOverlayFrames);
        mLastOverlayFrames = total;
    }

    emit fpsChanged();
}

void SceneControls::setTarget(Ogre::SceneNode* headNode, Ogre::Entity* headEntity)
{
    mHeadNode = headNode;
    mHeadEntity = headEntity;

    // A control may already have moved the values while the scene did not exist.
    applyOrientation();
    applyWireframe();
}

qreal SceneControls::wrapTo180(qreal degrees)
{
    qreal wrapped = std::fmod(degrees + 180.0, 360.0);
    if (wrapped < 0.0)
        wrapped += 360.0;
    return wrapped - 180.0;
}

void SceneControls::setRotationX(qreal degrees)
{
    // The slider range is already [-180, 180], so clamp rather than wrap:
    // wrapping would teleport the handle from one end to the other.
    const qreal value = qBound(-180.0, degrees, 180.0);
    if (qFuzzyCompare(value, mRotationX))
        return;

    mRotationX = value;
    applyOrientation();
    emit rotationChanged();
}

void SceneControls::setRotationY(qreal degrees)
{
    const qreal value = qBound(-180.0, degrees, 180.0);
    if (qFuzzyCompare(value, mRotationY))
        return;

    mRotationY = value;
    applyOrientation();
    emit rotationChanged();
}

void SceneControls::rotateBy(qreal pitchDegrees, qreal yawDegrees)
{
    // Wrap so that spinning past an end continues into the opposite end in the
    // same direction, and both sliders keep a meaningful position.
    mRotationX = wrapTo180(mRotationX + pitchDegrees);
    mRotationY = wrapTo180(mRotationY + yawDegrees);

    applyOrientation();
    emit rotationChanged();
}

void SceneControls::resetView()
{
    // "Reset" also stops the spin: an ongoing animation would immediately
    // drive the pose away from the design pose again.
    setAnimate(false);

    const bool hadRotation = !qFuzzyIsNull(mRotationX) || !qFuzzyIsNull(mRotationY);
    const bool hadWireframe = mWireframe;

    mRotationX = 0.0;
    mRotationY = 0.0;
    mWireframe = false;

    if (hadRotation)
    {
        applyOrientation();
        emit rotationChanged();
    }
    if (hadWireframe)
    {
        applyWireframe();
        emit wireframeChanged();
    }
}

void SceneControls::setWireframe(bool on)
{
    if (on == mWireframe)
        return;

    mWireframe = on;
    applyWireframe();
    emit wireframeChanged();
}

void SceneControls::setAnimate(bool on)
{
    if (on == mAnimate)
        return;

    mAnimate = on;

    // The spin lives here rather than in a QML timer so the head keeps moving
    // while the pointer is anywhere, and the QML sliders follow it through
    // rotationChanged() like they follow a mouse orbit.
    if (on)
        mAnimTimer.start();
    else
        mAnimTimer.stop();

    emit animateChanged();
}

void SceneControls::stepAnimation()
{
    // 50 ms tick, 1.5 degrees of yaw: a visible, slow spin. Wrapping is
    // rotateBy()'s job, so the sliders keep a meaningful position throughout.
    rotateBy(0.0, 1.5);
}

void SceneControls::applyOrientation()
{
    if (!mHeadNode)
        return;

    // Absolute rather than incremental: repeated drags cannot accumulate drift,
    // and a value maps to one orientation no matter how it was reached.
    mHeadNode->resetOrientation();
    mHeadNode->yaw(Ogre::Degree(static_cast<float>(mRotationY)));
    mHeadNode->pitch(Ogre::Degree(static_cast<float>(mRotationX)));
}

void SceneControls::applyWireframe() const
{
    if (!mHeadEntity)
        return;

    const Ogre::PolygonMode mode = mWireframe ? Ogre::PM_WIREFRAME : Ogre::PM_SOLID;

    // ogrehead.mesh has several subentities, each with its own material.
    // Those materials are shared resources, but this scene contains a single
    // head, so editing their passes is contained; a scene that reuses the mesh
    // would need a cloned material per entity instead.
    for (const Ogre::SubEntity* sub : mHeadEntity->getSubEntities())
    {
        const Ogre::MaterialPtr& mat = sub->getMaterial();
        if (!mat)
            continue;

        for (size_t t = 0; t < mat->getNumTechniques(); ++t)
        {
            const Ogre::Technique* tech = mat->getTechnique(t);
            if (!tech)
                continue;
            for (size_t p = 0; p < tech->getNumPasses(); ++p)
                tech->getPass(p)->setPolygonMode(mode);
        }
    }
}
