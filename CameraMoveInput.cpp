#include "CameraMoveInput.h"

CameraMoveInput::CameraMoveInput(const Scene& scene)
{
    if (scene.camera)
    {
        mNode = scene.camera->getParentNode();
        if (mNode)
            mHome = mNode->getPosition();
    }
}

void CameraMoveInput::setEnabled(std::function<bool()> enabled)
{
    mEnabled = std::move(enabled);
}

void CameraMoveInput::setTravelHandler(std::function<void(double units)> handler)
{
    mOnTravel = std::move(handler);
}

void CameraMoveInput::resetPose()
{
    mMove.stop();
    if (mNode)
        mNode->setPosition(mHome);
}

void CameraMoveInput::stopMovement()
{
    mMove.stop();
}

bool CameraMoveInput::keyPressed(const OgreBites::KeyboardEvent& evt)
{
    if (!mNode)
        return false;
    // Keys on the UI: 'w' is a letter the user is typing, not a movement key.
    if (mEnabled && !mEnabled())
        return false;

    // Autorepeat fires this again and again for one held key: the state records
    // the first press only, and a repeat after a stop must not re-arm the key.
    // The event still belongs to the scene, so no other listener starts acting
    // on 'w'.
    mMove.press(evt.keysym.sym, evt.repeat);
    return cameraMotionForSym(evt.keysym.sym) != CameraMotion{};
}

bool CameraMoveInput::keyReleased(const OgreBites::KeyboardEvent& evt)
{
    // Erased even when the scene does not own the keys: a key typed into the
    // field must never leave a movement key marked as held.
    return mMove.release(evt.keysym.sym);
}

void CameraMoveInput::frameRendered(const Ogre::FrameEvent& evt)
{
    if (!mNode)
        return;

    if (mEnabled && !mEnabled())
    {
        // Safeguard for the mode being off for a whole stretch of frames; the
        // hand-back itself is answered where it happens (stopMovement), because a
        // scene -> overlay -> scene round trip can complete inside one frame gap
        // and this check would never see it.
        mMove.stop();
        return;
    }

    const CameraMotion step = mMove.advance(double(evt.timeSinceLastFrame));
    if (speed(step) == 0.0)
        return;

    // Local axes, so the controls stay relative to where the camera looks: the
    // camera faces -Z, hence forward is -Z and strafe right is +X.
    mNode->translate(0.0f, 0.0f, -float(step.forward), Ogre::Node::TS_LOCAL);
    mNode->translate(float(step.strafe), 0.0f, 0.0f, Ogre::Node::TS_LOCAL);
    if (mOnTravel)
        mOnTravel(speed(step));
}
