#include "SceneLookInput.h"

#include "HiDpiScaling.h"

SceneLookInput::SceneLookInput(const Scene& scene, HostPointer& pointer)
    : mCamera(scene.camera), mPivot(scene.camera ? scene.camera->getParentNode() : nullptr),
      mHomeOrientation(mPivot ? mPivot->getOrientation() : Ogre::Quaternion::IDENTITY), mPointer(pointer)
{
}

void SceneLookInput::setEnabled(std::function<bool()> enabled)
{
    mEnabled = std::move(enabled);
}

void SceneLookInput::setPitchHandler(std::function<void(double)> handler)
{
    mOnPitch = std::move(handler);
}

void SceneLookInput::setDevicePixelRatio(std::function<qreal()> dpr)
{
    mDevicePixelRatio = std::move(dpr);
}

void SceneLookInput::setResetHandler(std::function<void()> handler)
{
    mOnReset = std::move(handler);
}

void SceneLookInput::resetLook()
{
    mPitchDeg = 0.0;
    mYawDeg = 0.0;
    if (mPivot)
        mPivot->setOrientation(mHomeOrientation);
    if (mOnPitch)
        mOnPitch(mPitchDeg);
}

bool SceneLookInput::mouseMoved(const OgreBites::MouseMotionEvent& evt)
{
    if (!mCamera || (mEnabled && !mEnabled()))
    {
        // Not the scene's pointer: forget where it was and whether a warp is
        // outstanding, so the next time the scene takes the mouse the first event
        // primes the reference instead of turning the camera by the distance from
        // wherever the overlay left the pointer.
        mHaveReference = false;
        mWarpPending = false;
        return false;
    }

    const LookScale scale = lookScaleFor(mDevicePixelRatio ? mDevicePixelRatio() : 1.0, mAppliedDpr);
    if (scale.reprime)
    {
        // The window's ratio changed (a move to a differently scaled screen):
        // the logical reference from the last event belongs to the old
        // coordinate space, so the next event only re-primes it instead of
        // turning the camera by the jump between the two spaces.
        mAppliedDpr = scale.ratio;
        mHaveReference = false;
        mWarpPending = false;
    }

    const QPointF delivered{double(evt.x), double(evt.y)};
    int width = 0;
    int height = 0;
    mPointer.geometry(width, height);

    QPointF motion{double(evt.xrel), double(evt.yrel)};
    if (mPointer.recenters())
    {
        // Qt: measure the step here (the header lists the three cases where the
        // host's own delta is the wrong number). SDL's relative mode has no
        // position to measure and no warp to undo, so its deltas are used as they
        // arrive.
        const LookStep step =
            lookStepFor(delivered, mReference, mHaveReference, mWarpCentre, mWarpPending, width, height);
        motion = step.motion;
        mReference = step.reference;
        mWarpPending = step.warpPending;
        mHaveReference = true;
    }

    // Bites' deltas live in logical pixels; the turn is calibrated per physical
    // on-screen pixel, so undo the ratio (issue #64; 1 on the SDL host).
    motion *= scale.ratio;

    if (const LookTurn turn = lookTurnFor(motion.x(), motion.y()); turn != LookTurn{} && mPivot)
    {
        // Yaw around the world Y, pitch around the pivot's own X - the same pair
        // Ogre's own camera framework uses, and what keeps mouse-look from adding
        // roll: the horizon stays level no matter how far the view is turned. The
        // pitch actually applied is what is left before the clamp, so at the limit
        // the pointer keeps travelling and the camera stops tipping.
        const double nextPitch = clampedLookPitch(mPitchDeg, turn.pitchDeg);
        mPivot->yaw(Ogre::Degree(Ogre::Real(turn.yawDeg)), Ogre::Node::TS_PARENT);
        mPivot->pitch(Ogre::Degree(Ogre::Real(nextPitch - mPitchDeg)), Ogre::Node::TS_LOCAL);
        mPitchDeg = nextPitch;
        mYawDeg += turn.yawDeg;

        if (mOnPitch)
            mOnPitch(mPitchDeg);
    }

    // Only the Qt host can run out of pointer; SDL's relative mode reports motion
    // without a position to run out.
    if (mPointer.recenters() && pointerNeedsRecenter(evt.x, evt.y, width, height))
    {
        if (const HostPointer::Warp warp = mPointer.recenter(); warp.warped)
        {
            // From here the step is measured from the centre the pointer was just
            // put at, and stays measured from it until a delivered position is
            // back in the middle of the window (lookStepFor).
            mWarpCentre = {double(warp.x), double(warp.y)};
            mReference = mWarpCentre;
            mWarpPending = true;
        }
    }
    return true;
}

bool SceneLookInput::mousePressed(const OgreBites::MouseButtonEvent& evt)
{
    if (!mCamera || (mEnabled && !mEnabled()) || !isResetViewButton(evt.button, mQtHost))
        return false;
    if (mOnReset)
        mOnReset();
    return true;
}
