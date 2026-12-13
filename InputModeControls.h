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
    /// True while the Ogre scene owns the keyboard: QML never sees a key press,
    /// so WASD can drive the camera while no input field can be typed in.
    Q_PROPERTY(bool sceneKeys READ sceneKeys WRITE setSceneKeys NOTIFY sceneKeysChanged)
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
    /// Distance the camera has travelled under WASD control, in whole scene
    /// units (the movement demo's readout - a frozen number means the glide
    /// stopped, which is how the friction is checked without judging the render).
    Q_PROPERTY(int cameraTravel READ cameraTravel NOTIFY cameraTravelChanged)

public:
    /// One mode write: true = the scene owns the device this setter was installed for.
    using ModeSetter = std::function<void(bool sceneOwnsDevice)>;

    explicit InputModeControls(QObject* parent = nullptr);

    /// The app installs these: they wire the modes to the component's switches.
    void setMouseChanger(ModeSetter setter);
    void setKeyChanger(ModeSetter setter);

    bool sceneMouse() const
    {
        return mSceneMouse;
    }
    bool sceneKeys() const
    {
        return mSceneKeys;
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
    int cameraTravel() const
    {
        return mCameraTravel;
    }

    void setSceneMouse(bool sceneOwnsMouse);
    void setSceneKeys(bool sceneOwnsKeys);

    /// Shared by the HUD buttons and the F2/F3 shortcuts.
    Q_INVOKABLE void toggleSceneMouse();
    Q_INVOKABLE void toggleSceneKeys();

    /// One click struck the head - the hud counter.
    void registerScenePick();

    /// One burst was fired into the scene.
    void registerShot();

    /// Current particle count of the shot system, published for the hud.
    void setLiveParticles(int count);

    /// Camera pitch from mouse-look, in degrees; the hud shows whole degrees.
    void setCameraPitch(double degrees);
    /// Accumulates camera movement; the property only moves - and only notifies -
    /// when a whole unit has been covered, so a glide does not emit per frame.
    void addCameraTravel(double units);

signals:
    void sceneMouseChanged();
    void sceneKeysChanged();
    void scenePicksChanged();
    void shotsChanged();
    void liveParticlesChanged();
    void cameraPitchChanged();
    void cameraTravelChanged();

private:
    ModeSetter mSetSceneMouse;
    ModeSetter mSetSceneKeys;
    bool mSceneMouse = false;
    bool mSceneKeys = false;
    int mScenePicks = 0;
    int mShots = 0;
    int mLiveParticles = 0;
    int mCameraPitch = 0;
    double mTravelUnits = 0.0;
    int mCameraTravel = 0;
};
