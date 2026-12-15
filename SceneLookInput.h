#pragma once

#include <functional>

#include <Ogre.h>
#include <OgreInput.h>

#include "HostPointer.h"
#include "OgreApp.h"
#include "SceneInputRules.h"

/// Mouse-look for the scene-mouse mode (issue #62): pointer motion turns the
/// camera, no button held, cursor hidden by HostPointer.
///
/// Two things make this more than "add the deltas":
///
///   - the pointer is a finite object. Hidden or not, it stops producing motion
///     when it hits the window edge, so near an edge the demo puts it back in the
///     middle (SceneInputRules.h: pointerNeedsRecenter);
///   - the step is therefore measured from delivered positions rather than from
///     the delta the host reports (`lookStepFor`): Bites seeds its delta from
///     (0,0), a warp's jump can survive in the next delta when Qt coalesces the
///     warp's own event, and events queued before a warp still report the old
///     position. SDL's relative mode has no position to measure and nothing to
///     warp, which is why recenter() reports "not warped" there.
///
/// Pitch is clamped (clampedLookPitch): the camera must not end up upside down.
class SceneLookInput : public OgreBites::InputListener
{
public:
    SceneLookInput(const Scene& scene, HostPointer& pointer);
    /// Turns only while the scene owns the mouse; the overlay owns it otherwise
    /// and pointer motion in the scene does nothing at all.
    void setEnabled(std::function<bool()> enabled);

    /// Reports the live pitch in degrees - the hud's proof that look is running.
    void setPitchHandler(std::function<void(double)> handler);

    /// Called for a middle-button press while the scene owns the pointer: the
    /// same reset as the corner button, without moving the pointer to a panel.
    void setResetHandler(std::function<void()> handler);

    /// Which host delivered the button: 4 is Qt's middle button but SDL's X1.
    void setQtHost(bool qtHost)
    {
        mQtHost = qtHost;
    }

    /// Reads the window's current device pixel ratio (issue #64). Bites' deltas
    /// are logical, so at ratio > 1 a sweep across the screen reports `1/ratio`
    /// of the pointer's physical travel; multiplying the turn's input by the
    /// ratio keeps "kLookDegPerPointerPx per on-screen pixel" true at any scale.
    /// The SDL host is always 1 - its deltas are physical already. Read per
    /// event; a ratio change also re-primes the look reference so the next
    /// event cannot turn by the coordinate jump between the two spaces.
    void setDevicePixelRatio(std::function<qreal()> dpr);

    /// Back to the orientation setupScene() created, next to the reset button that
    /// also restores the head pose and the camera position.
    void resetLook();

    bool mouseMoved(const OgreBites::MouseMotionEvent& evt) override;
    bool mousePressed(const OgreBites::MouseButtonEvent& evt) override;

    double pitchDeg() const
    {
        return mPitchDeg;
    }
    double yawDeg() const
    {
        return mYawDeg;
    }

private:
    Ogre::Camera* mCamera;
    /// What actually turns. Ogre 14 puts the camera's orientation on the node it is
    /// attached to (`camNode`), the camera's own yaw/pitch being deprecated away.
    Ogre::Node* mPivot;
    Ogre::Quaternion mHomeOrientation;
    HostPointer& mPointer;
    std::function<bool()> mEnabled;
    std::function<void(double)> mOnPitch;
    std::function<void()> mOnReset;
    bool mQtHost = false;
    /// Pointer-space ratio source for the look turn, see setDevicePixelRatio().
    std::function<qreal()> mDevicePixelRatio;
    /// The ratio the stored reference and last turn were measured in.
    qreal mAppliedDpr = 1.0;
    /// Accumulated look, in degrees: pitch is what the clamp needs, yaw is only
    /// published so the hud can show the view state.
    double mPitchDeg = 0.0;
    double mYawDeg = 0.0;
    /// Qt look bookkeeping (see `lookStepFor`): where the last event landed or the
    /// centre a warp moved the pointer to, the centre of the outstanding warp, and
    /// whether either exists yet - `mHaveReference` is false until the first event
    /// after the scene took the mouse, `mWarpPending` until a position delivered
    /// after the warp shows up.
    QPointF mReference;
    QPointF mWarpCentre;
    bool mHaveReference = false;
    bool mWarpPending = false;
};
