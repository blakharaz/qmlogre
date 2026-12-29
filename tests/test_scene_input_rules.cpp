// The pure rules behind the demo's scene-input modes (issues #62 and #63): what
// counts as a click, how window pixels become the viewport fractions a ray query
// needs, and how a shortcut matches both key encodings. The WASD velocity model
// is its own suite, test_camera_move_rules.cpp.
// Kept free of Ogre types so they can run headless (the ray query itself needs
// a scene and is checked by running the demo).
#include <QtTest>

#include "SceneInputRules.h"

class TestSceneInputRules : public QObject
{
    Q_OBJECT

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

    void aDefaultLookStepHasNoPendingWarp() const
    {
        // Value-initializing a LookStep must not leave warpPending indeterminate
        // (clang-tidy cppcoreguidelines-pro-type-member-init, issue #102).
        const LookStep step{};
        QCOMPARE(step.motion, QPointF(0.0, 0.0));
        QCOMPARE(step.reference, QPointF(0.0, 0.0));
        QVERIFY(!step.warpPending);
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
