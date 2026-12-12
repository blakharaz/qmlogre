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
    /// Clicks that struck the head (the picking demo's counter). A click into
    /// empty space is deliberately not counted: nothing acted, so the panel
    /// should not move.
    Q_PROPERTY(int scenePicks READ scenePicks NOTIFY scenePicksChanged)
    /// Shots fired while the scene owns the mouse.
    Q_PROPERTY(int shots READ shots NOTIFY shotsChanged)
    /// Particles alive right now - proof that a burst was emitted and has died.
    Q_PROPERTY(int liveParticles READ liveParticles NOTIFY liveParticlesChanged)
    /// Whether the host window should hide the pointer and drive it from relative
    /// motion. Derived from the mode switch, so the pointer state and the mode can
    /// never disagree.
    Q_PROPERTY(bool pointerHidden READ pointerHidden NOTIFY sceneMouseChanged)
    /// Camera pitch from mouse-look (the look demo's readout).
    Q_PROPERTY(int cameraPitch READ cameraPitch NOTIFY cameraPitchChanged)

public:
    using ModeSetter = std::function<void(bool sceneOwnsMouse)>;

    explicit InputModeControls(QObject* parent = nullptr);

    /// The app installs this: it wires the mode to the component's switch.
    void setMouseChanger(ModeSetter setter);

    bool sceneMouse() const
    {
        return mSceneMouse;
    }
    int scenePicks() const
    {
        return mScenePicks;
    }
    int shots() const
    {
        return mShots;
    }
    int liveParticles() const
    {
        return mLiveParticles;
    }
    bool pointerHidden() const
    {
        return mSceneMouse;
    }
    int cameraPitch() const
    {
        return mCameraPitch;
    }

    void setSceneMouse(bool sceneOwnsMouse);

    /// Shared by the HUD button and the F2 shortcut.
    Q_INVOKABLE void toggleSceneMouse();

    /// One click struck the head - the hud counter.
    void registerScenePick();

    /// One burst was fired into the scene.
    void registerShot();

    /// Current particle count of the shot system, published for the hud.
    void setLiveParticles(int count);

    /// Camera pitch from mouse-look, in degrees; the hud shows whole degrees.
    void setCameraPitch(double degrees);

signals:
    void sceneMouseChanged();
    void scenePicksChanged();
    void shotsChanged();
    void liveParticlesChanged();
    void cameraPitchChanged();

private:
    ModeSetter mSetSceneMouse;
    bool mSceneMouse = false;
    int mScenePicks = 0;
    int mShots = 0;
    int mLiveParticles = 0;
    int mCameraPitch = 0;
};
