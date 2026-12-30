#pragma once

#include <algorithm>
#include <cmath>

#include <QList>
#include <QPointF>
#include <Qt>

/// The pure rules behind the demo's scene-input modes (issues #62 and #63), free
/// of Ogre types so they can be unit tested headless: who acts on a pointer
/// event, how pointer motion becomes a camera turn and a look reference, how a
/// burst spreads, and how held keys become a camera velocity. The listeners apply
/// them; the ray query that follows a click and the node transform that follows a
/// velocity need a scene and are verified by running the demo.

/// How far a press/release pair may travel and still count as a click. An
/// orbit drag starts with the same left-button pair, so travel distance is the
/// only thing that separates the two; 4 px is far inside a deliberate drag and
/// far outside the jitter of a real click.
constexpr int kClickSlopPx = 4;

/// SDL's F2/F3 codes (OgreInput.h's compat enum numbers F1 at (1<<30)|0x3A).
/// Bites' Qt host sends the raw Qt::Key values for these keys instead, so a
/// shortcut has to accept both encodings.
constexpr int kSdlF2 = (1 << 30) | 0x3B;
constexpr int kSdlF3 = (1 << 30) | 0x3C;

/// True when the release landed close enough to the press to be a click.
constexpr bool isSceneClick(int dx, int dy)
{
    return dx * dx + dy * dy <= kClickSlopPx * kClickSlopPx;
}

/// True when window pixel coordinates fall inside a viewport that exists.
constexpr bool isInsideViewport(int x, int y, int width, int height)
{
    return width > 0 && height > 0 && x >= 0 && y >= 0 && x < width && y < height;
}

/// Window pixels to the (0..1, 0..1) fractions a camera ray query expects.
/// (-1, -1) when there is no viewport: the caller has to check
/// isInsideViewport() first, since a garbage fraction would pick a point.
constexpr QPointF viewportFraction(int x, int y, int width, int height)
{
    if (width <= 0 || height <= 0)
        return {-1.0, -1.0};
    return {double(x) / double(width), double(y) / double(height)};
}

/// What the pointer did (or is about to do) in one event.
enum class MouseDevice
{
    Motion, ///< the pointer moved
    Press,  ///< the left button went down
};

/// What the demo should do with a pointer event, given who owns the mouse and
/// whether a QML control sits under the pointer. This is the whole ownership
/// policy in one table - the listeners below only execute the answer:
///
///   scene owns it   - motion turns the camera, a click fires a burst. A panel
///                     under the cursor is irrelevant: the overlay gets nothing.
///   overlay owns it - the panels work as usual; inside the viewport a click
///                     picks (and empty space does nothing), while motion is
///                     ignored - the old drag-to-orbit is deliberately gone.
enum class MouseAction
{
    None,
    Pick,
    Look,
    Fire,
};

constexpr MouseAction mouseActionFor(MouseDevice device, bool sceneOwnsMouse, bool controlUnderCursor)
{
    using enum MouseAction;
    if (sceneOwnsMouse)
        return device == MouseDevice::Motion ? Look : Fire;
    if (controlUnderCursor)
        return None;
    return device == MouseDevice::Press ? Pick : None;
}

/// The scene-side view-reset gesture: the middle button, so it works while the
/// pointer is hidden and no corner of the QML panel has to be hit. The hosts
/// encode it differently: OgreBites::BUTTON_MIDDLE = 2 on SDL, Qt::MiddleButton
/// = 4 on the Qt host, where Bites copies `mouse->button()` through and only
/// normalizes the right button (`OgreApplicationContextQt.cpp:71-74`). The host
/// has to be passed in: 4 is SDL_BUTTON_X1 on SDL, which must not reset the view.
constexpr bool isResetViewButton(int button, bool qtHost)
{
    return button == 2 || (qtHost && button == 4);
}

/// Fraction of the window, measured from each edge, inside which the pointer may
/// wander before the look code pulls it back to the centre. The middle half of
/// the window: warping only near the edges keeps the deltas the host reports
/// honest most of the time and costs one synthetic motion event per sweep.
constexpr double kRecenterMarginFraction = 0.25;

/// True when the pointer has come so close to an edge that the next look step
/// could run out of window - the centre is where it has to go back to.
constexpr bool pointerNeedsRecenter(int x, int y, int width, int height)
{
    if (width <= 0 || height <= 0)
        return false;
    const double marginX = width * kRecenterMarginFraction;
    const double marginY = height * kRecenterMarginFraction;
    return x < marginX || y < marginY || x > width - marginX || y > height - marginY;
}

/// How far one pointer step turns the camera, in degrees.
/// Pointer look speed, in degrees per pixel. Slower than the original 0.25:
/// at 0.10 a quick 100 px sweep turns 10 degrees instead of 25, so the head is
/// far less likely to leave the frame (user-facing decision in PLAN.md 16).
constexpr double kLookDegPerPointerPx = 0.10;

/// Pitch limit: far enough to look almost straight up or down, short of the
/// gimbal flip that would turn the horizon upside down.
constexpr double kMaxLookPitchDeg = 85.0;

struct LookTurn
{
    double yawDeg = 0.0;
    double pitchDeg = 0.0;

    friend bool operator==(const LookTurn&, const LookTurn&) = default;
};

/// Pointer motion (window pixels) to camera turn.
///
/// The signs come from Ogre's own convention, measured against 14.5.2 with this
/// scene's setup (camera node at +Z, orientation identity, and Ogre's camera
/// looking down local -Z - `OgreCamera.cpp:222`):
///   - `yaw(+10 deg, TS_PARENT)` moved the view direction -0.174 along the old
///     screen-right axis, i.e. the view turned LEFT. So a pointer moving right
///     (positive dx) has to yaw negative - the same reason Bites' CameraMan
///     freelook uses `-evt.xrel` (`OgreCameraMan.cpp:206-209`).
///   - `pitch(+5 deg, TS_LOCAL)` moved the view +0.087 along world up, and window
///     y grows downwards, so a pointer moving up (negative dy) is +pitch = look up.
constexpr LookTurn lookTurnFor(double dxPx, double dyPx)
{
    return {-dxPx * kLookDegPerPointerPx, -dyPx * kLookDegPerPointerPx};
}

/// One Qt mouse-look step: the motion to apply and what the next event is
/// measured against. Measuring from delivered positions rather than from the
/// delta the host reports, because that delta is wrong in three places:
///   - the first event of a session: Bites seeds it from (0,0) (`lastMousePos` in
///     `OgreApplicationContextQt.cpp:86-90`), so a pointer at (600,400) would read
///     as a 150 deg jump the user never made. Such an event only primes.
///   - right after the look code warps the pointer: Qt's xcb plugin can coalesce
///     the warp's own motion event away, leaving a delta that still contains the
///     whole warp jump. While the warp is pending the step is measured from the
///     warp centre instead, so that jump cannot appear at all.
///   - events queued *before* the warp: they arrive after it and still report the
///     old near-edge position. Measuring one of those from the centre would read
///     the warp distance as user motion, so an event still outside the middle of
///     the window is dropped and the centre stays the reference. The motion this
///     discards is bounded by the recenter margin, and the next such event warps
///     again anyway.
struct LookStep
{
    QPointF motion;           ///< px to turn the camera by
    QPointF reference;        ///< where the next event is measured from
    bool warpPending = false; ///< still waiting for a position delivered after the warp

    friend bool operator==(const LookStep&, const LookStep&) = default;
};

constexpr LookStep lookStepFor(QPointF delivered, QPointF reference, bool haveReference, QPointF warpCentre,
                               bool warpPending, int width, int height)
{
    if (!haveReference)
        return {{0.0, 0.0}, delivered, warpPending};

    if (warpPending)
    {
        if (const bool trusted = !pointerNeedsRecenter(int(delivered.x()), int(delivered.y()), width, height); trusted)
            return {delivered - warpCentre, delivered, false};
        return {{0.0, 0.0}, warpCentre, true};
    }

    return {delivered - reference, delivered, false};
}

/// Pitch after a turn, held inside +/-kMaxLookPitchDeg. The caller applies
/// (result - current) to the camera node, so at the limit the pointer keeps
/// moving and the camera does not.
constexpr double clampedLookPitch(double currentDeg, double deltaDeg)
{
    const double wanted = currentDeg + deltaDeg;
    if (wanted > kMaxLookPitchDeg)
        return kMaxLookPitchDeg;
    if (wanted < -kMaxLookPitchDeg)
        return -kMaxLookPitchDeg;
    return wanted;
}

/// One shot's particles, and how long they live. The burst is emitted from the
/// camera along its view direction, so the flight distance is what decides
/// whether a shot can cross the scene before it dies.
constexpr int kBurstParticlesPerShot = 40;
constexpr double kShotSpeedUnitsPerSecond = 300.0;
constexpr double kShotLifetimeSeconds = 1.2;
/// Half-angle of the cone the burst spreads into, in degrees - tight enough to
/// read as a shot, loose enough for the particles not to overlap into one dot.
constexpr double kShotSpreadDeg = 2.0;
/// Particle quota of the single reusable system the demo keeps alive: enough for
/// several clicks at once rather than one per shot.
constexpr int kShotQuotaParticles = 4 * kBurstParticlesPerShot;

/// Size of one particle, in world units (the head is ~20 units across, so these
/// read as small marks rather than sheets), and how far in front of the camera
/// they appear - past the 0.1 near clip, so a shot is never clipped away.
constexpr double kShotMarkUnits = 1.2;
constexpr double kShotMuzzleUnits = 2.0;

constexpr double kTwoPi = 6.283185307179586;

/// One step of the burst's pseudo-random sequence, in [0, 1). Fixed seed and fixed
/// arithmetic on purpose: same click pattern, same picture, which is what makes
/// the live count comparable across runs.
constexpr double nextSpreadUnit(unsigned& state)
{
    state = state * 1664525u + 1013904223u;
    return double(state >> 8) / double(1u << 24);
}

/// Where one particle of the burst points: the polar angle inside the shot cone
/// and the azimuth around the view axis. Pure numbers - `SceneFireInput` turns
/// them into a vector in the camera's own basis.
struct ShotCone
{
    double polarDeg = 0.0;
    double azimuthRad = 0.0;
};

constexpr ShotCone shotConeFor(double halfAngleDeg, unsigned& rng)
{
    return {halfAngleDeg * nextSpreadUnit(rng), nextSpreadUnit(rng) * kTwoPi};
}

/// The cone basis starts from `forward x referenceUp`, which vanishes when the
/// view is (nearly) vertical - the caller has to pick another reference axis
/// there. The argument is the forward vector's normalised y.
constexpr bool spreadBasisUsesWorldUp(double normalisedForwardY)
{
    return normalisedForwardY > -0.9 && normalisedForwardY < 0.9;
}

/// Shortcut sym test that accepts both encodings the hosts deliver.
constexpr bool keySymMatches(int sym, Qt::Key qtKey, int sdlKey)
{
    return sym == int(qtKey) || sym == sdlKey;
}

/// A shortcut belongs to the press, not to the auto-repeat a held key produces:
/// Bites forwards every repeat as another key-press event with `repeat` set
/// (`OgreApplicationContextQt.cpp:44`), so a toggle that answered them all would
/// end up with whoever the key happened to be held longest.
constexpr bool isShortcutPress(int sym, Qt::Key qtKey, int sdlKey, unsigned char repeat)
{
    return repeat == 0 && keySymMatches(sym, qtKey, sdlKey);
}

/// Camera movement one key asks for: +forward is dolly along the camera's view
/// axis, +strafe its right axis. Zero in both means "this key does not move".
struct CameraMotion
{
    double forward = 0.0;
    double strafe = 0.0;

    friend bool operator==(const CameraMotion&, const CameraMotion&) = default;
};

/// Camera speed once a movement key has been held long enough, in scene units
/// per second. The camera starts 100 units out, so a bit over two seconds at
/// cruise crosses the frame.
constexpr double kCruiseUnitsPerSecond = 45.0;

/// How fast the camera reaches cruise while a key is held, as a time constant in
/// seconds: ~0.08 s gets it to 90% in about five frames, which reads as a snappy
/// start without being a jump.
constexpr double kStartSeconds = 0.08;

/// How fast the glide dies after the key comes up, as a time constant in seconds.
/// 0.2 s leaves the camera crawling for the last half second and stopped after
/// roughly 0.9 s, and the coast after a release at cruise is cruise * 0.2 = 9
/// units - short enough to read as "stopped", long enough not to look cut off.
constexpr double kStopSeconds = 0.2;

/// Below this speed the glide is snapped to zero. Exponential decay only
/// approaches rest, so without a floor the camera would keep drifting by less
/// than a hair forever and the travel counter would never settle.
constexpr double kStopEpsilonUnitsPerSecond = 0.5;

/// Upper bound on the frame time a single integration may use: a key held across
/// a stall, a debugger pause or an unfocused window must not launch the camera.
constexpr double kMaxFrameSeconds = 0.1;

/// Motion and velocity share one shape: a forward/strafe pair in the camera's
/// local axes. A motion is a direction request (components in -1..1), a velocity
/// is that same pair measured in scene units per second. The `CameraMotion`
/// equality operator above covers both.
using CameraVelocity = CameraMotion;

/// Magnitude of a motion or velocity.
inline double speed(const CameraMotion& motion)
{
    return std::sqrt(motion.forward * motion.forward + motion.strafe * motion.strafe);
}

/// Sum of two motions - what a pair of held keys asks for.
constexpr CameraMotion combineMotion(CameraMotion a, CameraMotion b)
{
    return {a.forward + b.forward, a.strafe + b.strafe};
}

/// Scale a motion to unit length so a diagonal is not faster than a straight
/// line. The zero motion stays zero (there is nothing to normalize).
inline CameraMotion normalizedMotion(const CameraMotion& motion)
{
    const double length = speed(motion);
    if (length == 0.0)
        return {};
    return {motion.forward / length, motion.strafe / length};
}

/// The velocity a set of held keys drives toward: cruise speed along the combined
/// direction, which is why two keys steer instead of doubling the speed.
inline CameraVelocity cruiseVelocityFor(const CameraMotion& motion)
{
    const CameraMotion unit = normalizedMotion(motion);
    return {unit.forward * kCruiseUnitsPerSecond, unit.strafe * kCruiseUnitsPerSecond};
}

/// A frame's elapsed time, bounded by kMaxFrameSeconds and never negative.
constexpr double clampedFrameSeconds(double seconds)
{
    if (seconds < 0.0)
        return 0.0;
    return seconds > kMaxFrameSeconds ? kMaxFrameSeconds : seconds;
}

/// One physics step. `motion` is what the keys held at this instant ask for
/// (empty when none are down):
///
///   held    - the velocity is pulled toward cruise along that direction, so the
///             camera keeps moving for as long as the key stays down;
///   released- - exponential decay, so the glide eases out instead of cutting.
///
/// Exponential rather than a fixed acceleration: it is frame-rate independent
/// (two half-length steps give exactly one full step) and needs no "is the key
/// still down this frame" bookkeeping here - the caller supplies the state.
inline CameraVelocity stepVelocity(const CameraVelocity& current, const CameraMotion& motion, double seconds)
{
    const double time = clampedFrameSeconds(seconds);
    const CameraMotion wanted = normalizedMotion(motion);
    if (wanted == CameraMotion{})
    {
        const double decay = std::exp(-time / kStopSeconds);
        const CameraVelocity gliding{current.forward * decay, current.strafe * decay};
        return speed(gliding) < kStopEpsilonUnitsPerSecond ? CameraVelocity{} : gliding;
    }

    const CameraVelocity cruise = cruiseVelocityFor(wanted);
    const double approach = 1.0 - std::exp(-time / kStartSeconds);
    return {current.forward + (cruise.forward - current.forward) * approach,
            current.strafe + (cruise.strafe - current.strafe) * approach};
}

/// How far one frame moves the camera at its current velocity.
inline CameraMotion frameDisplacement(const CameraVelocity& velocity, double seconds)
{
    const double time = clampedFrameSeconds(seconds);
    return {velocity.forward * time, velocity.strafe * time};
}

/// WASD to camera motion, accepting both key encodings: the Qt bridge lowercases
/// every key (so 'w' arrives as 119) and Bites' SDL host uses the same ASCII
/// value for printable keys, while Qt's own uppercase codes are accepted as well
/// in case a host stops folding the case.
constexpr CameraMotion cameraMotionForSym(int sym)
{
    if (sym == 'w' || sym == int(Qt::Key_W))
        return {1.0, 0.0};
    if (sym == 's' || sym == int(Qt::Key_S))
        return {-1.0, 0.0};
    if (sym == 'a' || sym == int(Qt::Key_A))
        return {0.0, -1.0};
    if (sym == 'd' || sym == int(Qt::Key_D))
        return {0.0, 1.0};
    return {};
}

/// Everything the WASD camera carries from one frame to the next: which movement
/// keys are down and the velocity they have built up. The listener turns events
/// into calls here and moves the node by what `advance` returns; the state itself
/// is this far from Ogre so it can be tested headless.
///
/// One class for both halves because the scene has to be able to give all of it
/// up in a single step (`stop`). Two paths end with a key the user is holding and
/// no release on the way: the keyboard goes back to the overlay, and the window
/// loses focus (Qt does not synthesize a release, and neither does Bites' bridge).
/// Left alone, either one keeps driving a camera the scene no longer steers -
/// including when the whole hand-back happens between two frames, where a
/// per-frame mode check never sees it.
class CameraMovementState
{
public:
    /// Records a keydown. False when the key does not move the camera ('x' while
    /// the scene owns the keyboard is still just a key) or when it was already
    /// down - Bites repeats presses for a held key, and a repeat is not a second
    /// key.
    bool press(int sym, unsigned char repeat = 0)
    {
        if (cameraMotionForSym(sym) == CameraMotion{})
            return false;
        // A repeated press is not a new keydown. Bites forwards every repeat of
        // a held movement key (evt.repeat), so answering one after the state was
        // stopped would re-arm a key the user never pressed again.
        if (repeat != 0)
            return false;
        if (std::ranges::find(mHeld, sym) != mHeld.end())
            return false;
        mHeld.append(sym);
        return true;
    }

    /// Forgets a keydown. False if it was not down: releases also arrive for keys
    /// pressed while the overlay owned the keyboard, and those are no-ops.
    bool release(int sym)
    {
        const auto it = std::ranges::find(mHeld, sym);
        if (it == mHeld.end())
            return false;
        mHeld.erase(it);
        return true;
    }

    /// Gives the whole state up: no keys down, no glide left. Position is not
    /// touched here - that is what the demo's reset button is for.
    void stop()
    {
        mHeld.clear();
        mVelocity = {};
    }

    /// One frame: the velocity follows what the keys ask for (see stepVelocity)
    /// and the answer is the displacement to move the camera by, in scene units.
    CameraMotion advance(double seconds)
    {
        mVelocity = stepVelocity(mVelocity, motion(), seconds);
        return frameDisplacement(mVelocity, seconds);
    }

    /// What the keys down right now ask for together: opposing keys cancel, and
    /// `stepVelocity` normalizes the result, so a diagonal does not go faster.
    CameraMotion motion() const
    {
        CameraMotion combined;
        for (const int sym : mHeld)
            combined = combineMotion(combined, cameraMotionForSym(sym));
        return combined;
    }

    CameraVelocity velocity() const
    {
        return mVelocity;
    }

    /// Standing still: nothing down and no glide left.
    bool idle() const
    {
        return mHeld.isEmpty() && mVelocity == CameraVelocity{};
    }

    /// The keys down, in the order they went down - the hud and the probes read
    /// this to tell "no key was held" apart from "the keys were forgotten".
    const QList<int>& pressed() const
    {
        return mHeld;
    }

private:
    QList<int> mHeld;
    CameraVelocity mVelocity;
};
