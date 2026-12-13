// The WASD velocity model behind the demo's keyboard-owned camera movement
// (issue #63): how held keys combine into a velocity, how the glide accelerates
// and decays, how frame time is clamped, and how stopping drops both the held
// keys and the glide. Pure rules from SceneInputRules.h, so they run headless;
// moving the real camera is checked by running the demo.
#include <QtTest>

#include "SceneInputRules.h"

class TestCameraMoveRules : public QObject
{
    Q_OBJECT

    /// Motion comparisons go through here: the integration divides by a length,
    /// so exact double equality would test the arithmetic rather than the rule.
    static bool nearlyEqual(const CameraMotion& actual, const CameraMotion& expected)
    {
        return std::abs(actual.forward - expected.forward) < 1e-9 && std::abs(actual.strafe - expected.strafe) < 1e-9;
    }

private slots:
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
};

QTEST_APPLESS_MAIN(TestCameraMoveRules)
#include "test_camera_move_rules.moc"
