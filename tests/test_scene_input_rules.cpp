// The pure rules behind the demo's scene-input modes (issues #62 and #63): what
// counts as a click, how window pixels become the viewport fractions a ray query
// needs, how a shortcut matches both key encodings, and the WASD velocity physics.
// Kept free of Ogre types so they can run headless (the ray query itself needs
// a scene and is checked by running the demo).
#include <QtTest>

#include "SceneInputRules.h"

class TestSceneInputRules : public QObject
{
    Q_OBJECT

    /// Motion comparisons go through here: the integration divides by a length,
    /// so exact double equality would test the arithmetic rather than the rule.
    static bool nearlyEqual(const CameraMotion& actual, const CameraMotion& expected)
    {
        return std::abs(actual.forward - expected.forward) < 1e-9 && std::abs(actual.strafe - expected.strafe) < 1e-9;
    }

private slots:
    void aPressAndReleaseAtTheSamePointIsAClick() const
    {
        QVERIFY(isSceneClick(0, 0));
        QVERIFY(isSceneClick(1, -2));
    }

    void aDragIsNotAClick() const
    {
        // Orbit drags start with the same left-button press/release pair; only
        // the distance travelled separates them.
        QVERIFY(!isSceneClick(40, 0));
        QVERIFY(!isSceneClick(0, -90));
        QVERIFY(!isSceneClick(-12, 12));
    }

    void theSlopBoundaryIsInclusive() const
    {
        QVERIFY(isSceneClick(kClickSlopPx, 0));
        QVERIFY(!isSceneClick(kClickSlopPx + 1, 0));
    }

    void windowPixelsBecomeViewportFractions() const
    {
        const QPointF centre = viewportFraction(512, 384, 1024, 768);
        QCOMPARE(centre.x(), 0.5);
        QCOMPARE(centre.y(), 0.5);

        const QPointF origin = viewportFraction(0, 0, 1024, 768);
        QCOMPARE(origin.x(), 0.0);
        QCOMPARE(origin.y(), 0.0);
    }

    void invalidGeometryIsRejected() const
    {
        // A ray query with a garbage fraction picks an arbitrary point, so the
        // caller must be able to tell "no viewport" from a real coordinate.
        QVERIFY(!isInsideViewport(0, 0, 0, 0));
        QVERIFY(!isInsideViewport(512, 384, 1024, 0));
        QVERIFY(!isInsideViewport(-1, 5, 1024, 768));
        QVERIFY(!isInsideViewport(1024, 5, 1024, 768));
        QVERIFY(isInsideViewport(1023, 767, 1024, 768));
    }

    void sceneModeLooksAndFires() const
    {
        // The scene owns the whole pointer: motion turns the view, a click fires,
        // and a QML control under the cursor is irrelevant because the overlay is
        // off the mouse entirely.
        QVERIFY(mouseActionFor(MouseDevice::Motion, true, false) == MouseAction::Look);
        QVERIFY(mouseActionFor(MouseDevice::Motion, true, true) == MouseAction::Look);
        QVERIFY(mouseActionFor(MouseDevice::Press, true, false) == MouseAction::Fire);
        QVERIFY(mouseActionFor(MouseDevice::Press, true, true) == MouseAction::Fire);
    }

    void overlayModePicksOnlyOutsideItsOwnControls() const
    {
        // The overlay keeps its controls: a click landing on a panel is the
        // panel's, and pointer motion in the scene does nothing at all - the old
        // drag-to-orbit is gone by design.
        QVERIFY(mouseActionFor(MouseDevice::Motion, false, false) == MouseAction::None);
        QVERIFY(mouseActionFor(MouseDevice::Motion, false, true) == MouseAction::None);
        QVERIFY(mouseActionFor(MouseDevice::Press, false, true) == MouseAction::None);
        QVERIFY(mouseActionFor(MouseDevice::Press, false, false) == MouseAction::Pick);
    }

    void pointerMotionBecomesCameraTurn() const
    {
        // Signs are set by Ogre's convention, not by taste. Measured against
        // Ogre 14.5.2 with the scene's own setup (camera node at +Z, orientation
        // identity, so the view goes down local -Z = world -Z): a +10 deg
        // TS_PARENT yaw moves the view direction -0.174 along the old screen-right
        // axis - the view turns LEFT. Pointer right therefore has to yaw negative.
        // (Pitch: +5 deg TS_LOCAL moved the view +0.087 along world up, so the
        // pointer going up - negative dy - stays positive pitch = look up.)
        const LookTurn turn = lookTurnFor(40.0, -20.0);
        QVERIFY(turn.yawDeg < 0.0f);
        QVERIFY(turn.pitchDeg > 0.0f);
        QCOMPARE(turn.yawDeg, -40.0 * kLookDegPerPointerPx);
        QCOMPARE(turn.pitchDeg, 20.0 * kLookDegPerPointerPx);

        // A still pointer does not drift the view.
        QVERIFY((lookTurnFor(0.0, 0.0) == LookTurn{}));
        QVERIFY(lookTurnFor(-40.0, 20.0).yawDeg > 0.0f);
        QVERIFY(lookTurnFor(-40.0, 20.0).pitchDeg < 0.0f);
    }

    void theLookRateIsSlowEnoughToKeepTheHeadInView() const
    {
        // User-facing decision: pointer look is deliberately slower than the
        // original 0.25 deg/px, so a quick sweep cannot whip the head out of the
        // frame. 100 px is now a 10 deg turn, not 25 deg.
        QCOMPARE(lookTurnFor(100.0, 0.0).yawDeg, -10.0);
        QCOMPARE(lookTurnFor(0.0, -100.0).pitchDeg, 10.0);
        QCOMPARE(lookTurnFor(40.0, -20.0).yawDeg, -4.0);
    }

    void theMiddleButtonResetsTheView() const
    {
        // The reset gesture is the middle button, not the corner button: it has
        // to work while the pointer is hidden and the scene owns the mouse.
        QVERIFY(isResetViewButton(2, false));  // OgreBites::BUTTON_MIDDLE, SDL host
        QVERIFY(isResetViewButton(4, true));   // Qt::MiddleButton, Bites' Qt bridge passes it through
        QVERIFY(!isResetViewButton(4, false)); // SDL_BUTTON_X1 is also 4 - never a reset on SDL
        QVERIFY(!isResetViewButton(1, true));  // BUTTON_LEFT - a shot/pick, not a reset
        QVERIFY(!isResetViewButton(3, true));  // BUTTON_RIGHT
        QVERIFY(!isResetViewButton(0, true));  // no button
    }

    void lookStepsComeFromDeliveredPositions() const
    {
        // A 1024x768 window, centre (512,384): the middle half is a trusted
        // position, the outer quarter is where a warp is asked for.
        const QPointF center{512.0, 384.0};

        // First event of a session: Bites seeds its own delta from (0,0), so this
        // one only primes - a pointer at (600,400) must not read as a 150 deg turn.
        QVERIFY((lookStepFor({600.0, 400.0}, {0.0, 0.0}, false, center, false, 1024, 768) ==
                 (LookStep{{0.0, 0.0}, {600.0, 400.0}, false})));

        // Ordinary step: the distance from where the last event landed.
        QVERIFY((lookStepFor({610.0, 400.0}, {600.0, 400.0}, true, center, false, 1024, 768) ==
                 (LookStep{{10.0, 0.0}, {610.0, 400.0}, false})));

        // Warp pending and its own event arrives on the centre: nothing to apply.
        QVERIFY((lookStepFor(center, {984.0, 400.0}, true, center, true, 1024, 768) ==
                 (LookStep{{0.0, 0.0}, center, false})));

        // Warp pending and Qt coalesced that event away: the delivered position is
        // centre+8 while the host's delta is still the whole warp jump, and the
        // step measures from the centre - 8 px, not 250 px worth of degrees.
        QVERIFY((lookStepFor({520.0, 384.0}, {984.0, 400.0}, true, center, true, 1024, 768) ==
                 (LookStep{{8.0, 0.0}, {520.0, 384.0}, false})));

        // An event queued before the warp still reports the old near-edge spot:
        // measuring it from the centre would turn the camera by the warp distance,
        // so it is dropped and the centre stays the reference.
        QVERIFY((lookStepFor({990.0, 400.0}, center, true, center, true, 1024, 768) ==
                 (LookStep{{0.0, 0.0}, center, true})));
    }

    void theBurstSpreadIsDeterministicAndInsideItsCone() const
    {
        unsigned rng = 0x2f6e2b1fu;
        double smallest = kShotSpreadDeg;
        double largest = 0.0;
        int distinctPolar = 0;
        double previousPolar = -1.0;
        for (int i = 0; i < 200; ++i)
        {
            const ShotCone shot = shotConeFor(kShotSpreadDeg, rng);
            QVERIFY(shot.polarDeg >= 0.0);
            QVERIFY(shot.polarDeg <= kShotSpreadDeg);
            QVERIFY(shot.azimuthRad >= 0.0);
            QVERIFY(shot.azimuthRad < kTwoPi);
            smallest = std::min(smallest, shot.polarDeg);
            largest = std::max(largest, shot.polarDeg);
            if (shot.polarDeg != previousPolar)
                ++distinctPolar;
            previousPolar = shot.polarDeg;
        }
        // A spread that never leaves the axis would draw one dot, and one that
        // ignores the cone angle would be a sphere: both are wrong pictures.
        QVERIFY(largest > smallest);
        QVERIFY(distinctPolar > 20);

        // Same seed, same sequence: what makes the live particle count and the
        // picture comparable across runs.
        unsigned a = 12345u;
        unsigned b = 12345u;
        for (int i = 0; i < 5; ++i)
        {
            const ShotCone fromA = shotConeFor(kShotSpreadDeg, a);
            const ShotCone fromB = shotConeFor(kShotSpreadDeg, b);
            QCOMPARE(fromA.polarDeg, fromB.polarDeg);
            QCOMPARE(fromA.azimuthRad, fromB.azimuthRad);
        }
    }

    void theSpreadBasisAvoidsADegenerateReferenceAxis() const
    {
        // The cone basis starts from forward x reference-up, which is a zero
        // vector when the view is (nearly) vertical - there the code has to fall
        // back to another axis.
        QVERIFY(spreadBasisUsesWorldUp(0.0));
        QVERIFY(spreadBasisUsesWorldUp(0.5));
        QVERIFY(spreadBasisUsesWorldUp(-0.5));
        QVERIFY(!spreadBasisUsesWorldUp(1.0));
        QVERIFY(!spreadBasisUsesWorldUp(-1.0));
        QVERIFY(!spreadBasisUsesWorldUp(0.95));
    }

    void cameraPitchStaysUpright() const
    {
        // Yaw is free, pitch is not: the camera must never end up upside down,
        // and at the limit further pointer motion must rotate nothing.
        QCOMPARE(clampedLookPitch(0.0f, 30.0f), 30.0f);
        QCOMPARE(clampedLookPitch(-10.0f, -20.0f), -30.0f);
        QCOMPARE(clampedLookPitch(80.0f, 30.0f), kMaxLookPitchDeg);
        QCOMPARE(clampedLookPitch(-80.0f, -30.0f), -kMaxLookPitchDeg);
        QCOMPARE(clampedLookPitch(kMaxLookPitchDeg, 45.0f), kMaxLookPitchDeg);
        QVERIFY(kMaxLookPitchDeg < 90.0f);
        QVERIFY(kMaxLookPitchDeg > 45.0f);
    }

    void aShotOutlivesItsFlightAcrossTheScene() const
    {
        // A burst has to be able to cross the scene before its particles die: the
        // camera starts 100 units out and the far clip is 500.
        QVERIFY(kShotSpeedUnitsPerSecond * kShotLifetimeSeconds > 100.0f);
        QVERIFY(kShotSpeedUnitsPerSecond * kShotLifetimeSeconds < 500.0f);
        // And one system can hold more than a burst, so two quick clicks do not
        // drop particles.
        QVERIFY(kShotQuotaParticles >= 2 * kBurstParticlesPerShot);
        QVERIFY(kBurstParticlesPerShot > 1);
    }

    void thePointerIsPulledBackNearTheEdge() const
    {
        // In a 1024x768 window the middle half is free to roam; the outer quarter
        // on either side is where the look code takes the pointer back to centre.
        QVERIFY(!pointerNeedsRecenter(512, 384, 1024, 768));
        QVERIFY(!pointerNeedsRecenter(256, 192, 1024, 768));
        QVERIFY(pointerNeedsRecenter(255, 384, 1024, 768));
        QVERIFY(pointerNeedsRecenter(769, 384, 1024, 768));
        QVERIFY(pointerNeedsRecenter(512, 700, 1024, 768));
        // No window, no geometry to recenter against.
        QVERIFY(!pointerNeedsRecenter(0, 0, 0, 0));
    }

    void shortcutsMatchBothKeyEncodings() const
    {
        // Raw Qt::Key values arrive from Bites' Qt host, SDL codes from its SDL
        // host; both have to toggle the same mode.
        QVERIFY(keySymMatches(int(Qt::Key_F2), Qt::Key_F2, kSdlF2));
        QVERIFY(keySymMatches(kSdlF2, Qt::Key_F2, kSdlF2));
        QVERIFY(keySymMatches(kSdlF3, Qt::Key_F3, kSdlF3));
        QVERIFY(!keySymMatches(int(Qt::Key_F2), Qt::Key_F3, kSdlF3));
        QVERIFY(!keySymMatches(int('a'), Qt::Key_F3, kSdlF3));
    }

    void wasdBecomesCameraMotion() const
    {
        // The Qt bridge lowercases every key, so the printable codes arrive as
        // 'w'/'a'/'s'/'d'; the SDL host uses the same ASCII values for printable
        // keys. Both have to move the camera the same way.
        QVERIFY((cameraMotionForSym('w') == CameraMotion{1.0, 0.0}));
        QVERIFY((cameraMotionForSym('s') == CameraMotion{-1.0, 0.0}));
        QVERIFY((cameraMotionForSym('a') == CameraMotion{0.0, -1.0}));
        QVERIFY((cameraMotionForSym('d') == CameraMotion{0.0, 1.0}));
    }

    void holdingAKeyKeepsTheCameraMoving() const
    {
        // "If I stay on the key - keep moving": the velocity ramps up to the
        // cruise speed quickly (a snappy but not instant start) and then holds
        // there for as long as the key is down - no decay while held.
        CameraVelocity velocity;
        const CameraMotion forward = cameraMotionForSym('w');
        for (int frame = 0; frame < 12; ++frame)
            velocity = stepVelocity(velocity, forward, 1.0 / 60.0);
        QVERIFY(speed(velocity) > 0.9 * kCruiseUnitsPerSecond); // ~0.2 s in, at cruise
        QVERIFY(speed(velocity) <= kCruiseUnitsPerSecond + 1e-9);

        for (int frame = 0; frame < 120; ++frame)
            velocity = stepVelocity(velocity, forward, 1.0 / 60.0);
        // Two more seconds of holding: still at cruise (friction does not bite
        // while the key is down) and never past it.
        QVERIFY(speed(velocity) > 0.99 * kCruiseUnitsPerSecond);
        QVERIFY(speed(velocity) <= kCruiseUnitsPerSecond + 1e-9);
        QVERIFY(std::abs(velocity.strafe) < 1e-9); // no drift on the unused axis
    }

    void releasingTheKeyStopsSmoothly() const
    {
        // "If I lift it, stop smoothly": the glide decays frame by frame - it is
        // never a hard cut, it never reverses, and it does reach a real stop.
        CameraVelocity velocity{kCruiseUnitsPerSecond, 0.0};
        const double firstFrame = speed(stepVelocity(velocity, {}, 1.0 / 60.0));
        QVERIFY(firstFrame < kCruiseUnitsPerSecond);
        QVERIFY(firstFrame > 0.5 * kCruiseUnitsPerSecond); // not an instant halt

        double previous = speed(velocity);
        int frames = 0;
        while (speed(velocity) > 0.0 && frames < 600)
        {
            velocity = stepVelocity(velocity, {}, 1.0 / 60.0);
            const double now = speed(velocity);
            QVERIFY(now <= previous + 1e-9);
            QVERIFY(velocity.forward >= 0.0); // same direction until it stops
            previous = now;
            ++frames;
        }
        QCOMPARE(speed(velocity), 0.0);
        // A stop inside about a second of frames is what "stopped smoothly" feels
        // like; hundreds of frames would mean the friction never bit.
        QVERIFY(frames < 90);
    }

    void aSingleTapCoversABoundedNudge() const
    {
        // One tap: a short press and release. The camera gets a shove and the
        // friction eats it - a nudge, not a journey across the scene.
        CameraVelocity velocity;
        double travelled = 0.0;
        for (int frame = 0; frame < 6; ++frame)
        {
            velocity = stepVelocity(velocity, cameraMotionForSym('w'), 1.0 / 60.0);
            travelled += speed(frameDisplacement(velocity, 1.0 / 60.0));
        }
        for (int frame = 0; frame < 600; ++frame)
        {
            velocity = stepVelocity(velocity, {}, 1.0 / 60.0);
            travelled += speed(frameDisplacement(velocity, 1.0 / 60.0));
        }
        QVERIFY(travelled > 1.0);
        QVERIFY(travelled < 20.0);
    }

    void stepAndDisplacementRespectTheFrameClamp() const
    {
        // A stall, a debugger pause or a focus loss hands over a huge frame time;
        // one frame may never integrate more than the clamp.
        const CameraVelocity clamped = stepVelocity({}, cameraMotionForSym('w'), 10.0);
        const CameraVelocity halves = stepVelocity(stepVelocity({}, cameraMotionForSym('w'), kMaxFrameSeconds / 2.0),
                                                   cameraMotionForSym('w'), kMaxFrameSeconds / 2.0);
        QVERIFY(std::abs(speed(clamped) - speed(halves)) < 1e-9);

        QVERIFY((frameDisplacement(CameraVelocity{kCruiseUnitsPerSecond, 0.0}, 10.0) ==
                 CameraMotion{kCruiseUnitsPerSecond * kMaxFrameSeconds, 0.0}));
    }

    void heldKeysCombineButDoNotSpeedUp() const
    {
        // W and D together steer a diagonal; it must not be faster than a single
        // key, which is what raw summation would give.
        const CameraMotion both = normalizedMotion(combineMotion(cameraMotionForSym('w'), cameraMotionForSym('d')));
        QVERIFY(both.forward > 0.0);
        QVERIFY(both.strafe > 0.0);
        QVERIFY(std::abs(speed(both) - 1.0) < 1e-6);

        // A single key is already unit length, so normalizing changes nothing.
        QVERIFY((normalizedMotion(cameraMotionForSym('w')) == CameraMotion{1.0, 0.0}));
        QVERIFY((normalizedMotion(CameraMotion{}) == CameraMotion{}));
    }

    void heldKeysAreOneEntryPerPhysicalKey() const
    {
        // Bites repeats keyPressed() for a held key; a repeat is not a second key.
        // And a release can arrive for a key the scene never saw pressed (it was
        // typed into the overlay), which is not an error either.
        CameraMovementState move;
        QVERIFY(move.pressed().isEmpty());

        QVERIFY(move.press('w'));
        QVERIFY(!move.press('w')); // auto-repeat
        QCOMPARE(move.pressed().size(), 1);
        QVERIFY((move.motion() == CameraMotion{1.0, 0.0}));

        // Two keys steer instead of doubling the speed (advance normalizes), and
        // a second key shows up in the order it went down.
        QVERIFY(move.press('a'));
        QVERIFY((move.motion() == CameraMotion{1.0, -1.0}));

        QVERIFY(move.release('w'));
        QVERIFY(!move.release('w')); // release with nothing held
        QVERIFY((move.motion() == CameraMotion{0.0, -1.0}));

        // A key that does not move the camera is not tracked at all: the scene may
        // own the keyboard, but 'x' is still just a key.
        QVERIFY(!move.press('x'));
        QCOMPARE(move.pressed().size(), 1);
        QVERIFY(move.pressed() == (QList<int>{'a'}));
    }

    void stoppingForgetsTheKeysAndTheGlide() const
    {
        // What the review found: the scene can lose the keyboard - handed back to
        // the overlay, or the window loses focus and the release never arrives -
        // and whatever it was holding must not keep driving a camera the scene no
        // longer steers. Not even when the whole round trip happens between two
        // frames, where a per-frame guard would never see the mode change.
        CameraMovementState move;
        QVERIFY(move.press('w'));
        QVERIFY(speed(move.advance(0.05)) > 0.0);
        QVERIFY(speed(move.velocity()) > 0.0);

        move.stop();
        QVERIFY(move.pressed().isEmpty());
        QCOMPARE(speed(move.velocity()), 0.0);
        QVERIFY((move.advance(0.05) == CameraMotion{}));
        QVERIFY(move.idle());

        // A W the user is still physically holding counts as nothing: the key has
        // to come back up and down again before the camera moves.
        QVERIFY((move.advance(0.05) == CameraMotion{}));
    }

    void anAutorepeatDoesNotRestartAStoppedKey() const
    {
        // The scene can drop a held key at an ownership edge or on focus loss.
        // Bites keeps forwarding repeats for that physical key, and a repeat is
        // not a new keydown: answering it would make the camera move again
        // without the user pressing W a second time.
        CameraMovementState move;
        QVERIFY(move.press('w', 0));
        QVERIFY(!move.press('w', 1)); // repeat while held
        move.stop();

        QVERIFY(!move.press('w', 1)); // repeat after the stop: still no key
        QVERIFY(move.pressed().empty());
        QVERIFY((move.advance(0.05) == CameraMotion{}));

        QVERIFY(move.press('w', 0)); // a fresh physical press does re-arm
        QVERIFY(speed(move.advance(0.05)) > 0.0);
    }

    void takingTheKeyboardBackDoesNotRestartAnOldGlide() const
    {
        // The scene -> overlay -> scene round trip completed inside one frame gap:
        // stop() ran, the user never touched a key again, so the next frame must
        // be a standing start, not the old cruise speed.
        CameraMovementState move;
        move.press('d');
        for (int i = 0; i < 20; ++i)
            move.advance(0.016);
        QVERIFY(speed(move.velocity()) > 10.0);

        move.stop();
        const CameraMotion first = move.advance(0.016);
        QVERIFY((first == CameraMotion{}));
    }

    void frameTimeIsClamped() const
    {
        // A held key across a stall or an unfocused window must not launch the
        // camera, so one frame never integrates more than the clamp.
        QCOMPARE(clampedFrameSeconds(1.0 / 60.0), 1.0 / 60.0);
        QCOMPARE(clampedFrameSeconds(5.0), kMaxFrameSeconds);
        QCOMPARE(clampedFrameSeconds(-1.0), 0.0);
    }

    void displacementScalesWithVelocityAndFrameTime() const
    {
        // Position moves by velocity x frame time, so one cruise speed covers the
        // same distance per second whatever the frame rate is. (The frame time has
        // to be a plausible one: the clamp caps anything over kMaxFrameSeconds.)
        const CameraVelocity cruise = cruiseVelocityFor(cameraMotionForSym('w'));
        const double oneFrame = 1.0 / 60.0;
        QVERIFY((frameDisplacement(cruise, oneFrame) == CameraMotion{kCruiseUnitsPerSecond * oneFrame, 0.0}));
        QVERIFY((frameDisplacement(CameraVelocity{}, oneFrame) == CameraMotion{}));

        // A diagonal at cruise covers 1/sqrt(2) of the straight-line distance on
        // each axis, because the held direction is normalized before it scales.
        const double straight = kCruiseUnitsPerSecond * 0.05;
        const CameraVelocity diagonal =
            cruiseVelocityFor(combineMotion(cameraMotionForSym('w'), cameraMotionForSym('d')));
        QVERIFY(nearlyEqual(frameDisplacement(diagonal, 0.05),
                            CameraMotion{straight / std::sqrt(2.0), straight / std::sqrt(2.0)}));
    }

    void motionIgnoresOtherKeysAndCaseVariantsAreAccepted() const
    {
        // Qt's own uppercase codes are accepted too, so a host that does not
        // lowercase still drives the camera.
        QVERIFY((cameraMotionForSym(int(Qt::Key_W)) == CameraMotion{1.0, 0.0}));
        QVERIFY((cameraMotionForSym(int(Qt::Key_D)) == CameraMotion{0.0, 1.0}));

        // Everything else, F3 included, leaves the camera alone: the keys belong
        // to the scene, but that does not make every key a movement key.
        QVERIFY((cameraMotionForSym(' ') == CameraMotion{}));
        QVERIFY((cameraMotionForSym(kSdlF3) == CameraMotion{}));
        QVERIFY((cameraMotionForSym(int(Qt::Key_F3)) == CameraMotion{}));
    }

    void aHeldShortcutTogglesOnce() const
    {
        // Bites forwards auto-repeat as further key-press events (repeat set). A
        // toggle answering each one would land on whoever the key was held longest.
        QVERIFY(isShortcutPress(kSdlF2, Qt::Key_F2, kSdlF2, 0));
        QVERIFY(isShortcutPress(int(Qt::Key_F2), Qt::Key_F2, kSdlF2, 0));
        QVERIFY(!isShortcutPress(kSdlF2, Qt::Key_F2, kSdlF2, 1));
        QVERIFY(!isShortcutPress(int(Qt::Key_F2), Qt::Key_F2, kSdlF2, 1));
        QVERIFY(!isShortcutPress(int(Qt::Key_F3), Qt::Key_F2, kSdlF2, 0));

        // Same for F3, in both encodings: holding it must not leave the keyboard
        // with whoever the key happened to be held longest.
        QVERIFY(isShortcutPress(kSdlF3, Qt::Key_F3, kSdlF3, 0));
        QVERIFY(isShortcutPress(int(Qt::Key_F3), Qt::Key_F3, kSdlF3, 0));
        QVERIFY(!isShortcutPress(kSdlF3, Qt::Key_F3, kSdlF3, 1));
        QVERIFY(!isShortcutPress(int(Qt::Key_F3), Qt::Key_F3, kSdlF3, 1));
        QVERIFY(!isShortcutPress(int(Qt::Key_F3), Qt::Key_F3, kSdlF3, 2));
    }
};

QTEST_APPLESS_MAIN(TestSceneInputRules)
#include "test_scene_input_rules.moc"
