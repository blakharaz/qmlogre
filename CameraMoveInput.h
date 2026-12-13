#pragma once

#include <functional>

#include <Ogre.h>
#include <OgreInput.h>

#include "OgreApp.h"
#include "SceneInputRules.h"

/// WASD camera dolly/strafe for the demo's scene-keyboard mode (issue #63).
///
/// Like the mouse side, the listener is registered unconditionally and gates on
/// the mode: Bites fans keys out to every listener whatever the component's
/// switch says, so "the keys belong to the UI" means this listener must not act
/// on them - the same split the component's README describes.
///
/// Keys set up a velocity, frames integrate it - see the rules in
/// SceneInputRules.h for the shape of the motion:
///
///   hold a key   - the velocity ramps to cruise within a few frames and stays
///                  there while the key is down, so the camera keeps moving;
///   lift it      - friction eats the glide over about a second, so the camera
///                  eases to a stop instead of sliding on forever;
///   two keys     - combine into one normalized direction, so a diagonal is not
///                  faster than a straight line.
///
/// Bites' autorepeat repeats keyPressed() for a held key, which is harmless here
/// (the key is only recorded once) and the final keyReleased() is what stops the
/// glide. The travel reported to the hud freezes the moment the key is released,
/// which is how that hand-off is checked without judging the render.
class CameraMoveInput : public OgreBites::InputListener
{
public:
    explicit CameraMoveInput(const Scene& scene);

    /// The demo reacts only while the scene owns the keyboard.
    void setEnabled(std::function<bool()> enabled);

    /// Called with the distance covered each frame the camera actually moved -
    /// the hud readout, so "the scene got the key, and it stopped when the key
    /// came up" is readable on screen.
    void setTravelHandler(std::function<void(double units)> handler);

    /// Back to the pose setupScene() created; wired to the reset button through
    /// SceneControls so one press resets head and camera together. Also drops the
    /// glide, so a reset is not followed by a drift back into the scene.
    void resetPose();

    /// Drops the held keys and the glide without touching the camera. Called when
    /// the scene stops steering the camera - the keyboard went back to the overlay
    /// (`InputModeControls::sceneKeysChanged`) or the window lost the user - where
    /// waiting for the next frame is not enough: the hand-back can complete inside
    /// one frame gap, and a deactivated window never delivers the release of a key
    /// the user is still holding.
    void stopMovement();

    bool keyPressed(const OgreBites::KeyboardEvent& evt) override;
    bool keyReleased(const OgreBites::KeyboardEvent& evt) override;
    void frameRendered(const Ogre::FrameEvent& evt) override;

private:
    /// The camera's own node (Bites' scene attaches the camera to one): the main
    /// light hangs under it, so moving the node keeps the head lit.
    Ogre::Node* mNode = nullptr;
    Ogre::Vector3 mHome;
    std::function<bool()> mEnabled;
    std::function<void(double)> mOnTravel;
    /// What is held and how fast the camera is going - one state, one stop (see
    /// CameraMovementState).
    CameraMovementState mMove;
};
