#include "InputModeControls.h"

#include <cmath>

InputModeControls::InputModeControls(QObject* parent) : QObject(parent)
{
}

void InputModeControls::setMouseChanger(ModeSetter setter)
{
    mSetSceneMouse = std::move(setter);
}

void InputModeControls::setKeyChanger(ModeSetter setter)
{
    mSetSceneKeys = std::move(setter);
}

void InputModeControls::setSceneMouse(bool sceneOwnsMouse)
{
    if (sceneOwnsMouse == mSceneMouse)
        return;

    mSceneMouse = sceneOwnsMouse;
    // The component's switch is the inverse: it says whether the *overlay* owns
    // the device. One write per change, so the two can never drift apart.
    if (mSetSceneMouse)
        mSetSceneMouse(sceneOwnsMouse);
    emit sceneMouseChanged();
}

void InputModeControls::setSceneKeys(bool sceneOwnsKeys)
{
    if (sceneOwnsKeys == mSceneKeys)
        return;

    mSceneKeys = sceneOwnsKeys;
    if (mSetSceneKeys)
        mSetSceneKeys(sceneOwnsKeys);
    emit sceneKeysChanged();
}

void InputModeControls::toggleSceneMouse()
{
    setSceneMouse(!mSceneMouse);
}

void InputModeControls::toggleSceneKeys()
{
    setSceneKeys(!mSceneKeys);
}

void InputModeControls::registerScenePick()
{
    ++mScenePicks;
    emit scenePicksChanged();
}

void InputModeControls::registerShot()
{
    ++mShots;
    emit shotsChanged();
}

void InputModeControls::setLiveParticles(int count)
{
    if (count == mLiveParticles)
        return;
    mLiveParticles = count;
    emit liveParticlesChanged();
}

void InputModeControls::setCameraPitch(double degrees)
{
    const auto whole = int(std::lround(degrees));
    if (whole == mCameraPitch)
        return;
    mCameraPitch = whole;
    emit cameraPitchChanged();
}

void InputModeControls::addCameraTravel(double units)
{
    mTravelUnits += units;
    const auto whole = int(mTravelUnits);
    if (whole == mCameraTravel)
        return;
    mCameraTravel = whole;
    emit cameraTravelChanged();
}
