#include "InputModeControls.h"

InputModeControls::InputModeControls(QObject* parent) : QObject(parent)
{
}

void InputModeControls::setMouseChanger(ModeSetter setter)
{
    mSetSceneMouse = std::move(setter);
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

void InputModeControls::toggleSceneMouse()
{
    setSceneMouse(!mSceneMouse);
}

void InputModeControls::registerSceneClick()
{
    ++mSceneClicks;
    emit sceneClicksChanged();
}
