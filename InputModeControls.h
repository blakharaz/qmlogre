#pragma once

#include <QObject>

#include <functional>

/// The demo's input-ownership state (issue #62), exposed to QML as the
/// "inputModes" context property. Kept out of the component: the component only
/// knows "the overlay owns this device or not", while the demo speaks the other
/// way round ("the scene owns it") and shows it in the hud.
///
/// One source of truth for the HUD button, the --scene-mouse flag and the F2
/// shortcut, so none of them can leave the UI showing a mode the component is
/// not running - the same pattern as LoopControls.
class InputModeControls : public QObject
{
    Q_OBJECT

    /// True while the Ogre scene owns the mouse: the overlay keeps drawing but
    /// takes no clicks anywhere on the window.
    Q_PROPERTY(bool sceneMouse READ sceneMouse WRITE setSceneMouse NOTIFY sceneMouseChanged)
    /// Clicks delivered into the scene since startup (the picking demo's counter).
    Q_PROPERTY(int sceneClicks READ sceneClicks NOTIFY sceneClicksChanged)

public:
    using ModeSetter = std::function<void(bool sceneOwnsMouse)>;

    explicit InputModeControls(QObject* parent = nullptr);

    /// The app installs this: it wires the mode to the component's switch.
    void setMouseChanger(ModeSetter setter);

    bool sceneMouse() const
    {
        return mSceneMouse;
    }
    int sceneClicks() const
    {
        return mSceneClicks;
    }

    void setSceneMouse(bool sceneOwnsMouse);

    /// Shared by the HUD button and the F2 shortcut.
    Q_INVOKABLE void toggleSceneMouse();

    /// One click landed in the scene (hit or not) - the hud counter.
    void registerSceneClick();

signals:
    void sceneMouseChanged();
    void sceneClicksChanged();

private:
    ModeSetter mSetSceneMouse;
    bool mSceneMouse = false;
    int mSceneClicks = 0;
};
