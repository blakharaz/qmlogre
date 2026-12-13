// The single source of truth for the demo's input modes (issue #62): the HUD
// button, the CLI flag and the F2 shortcut all go through this object, so a
// mode can never leave the UI showing something the component is not running.
// The changer callback is what the app wires to the component switch.
#include <QtTest>

#include "InputModeControls.h"

class TestInputModeControls : public QObject
{
    Q_OBJECT

private slots:
    void theOverlayOwnsTheMouseByDefault() const
    {
        const InputModeControls modes;
        QVERIFY(!modes.sceneMouse());
        QCOMPARE(modes.scenePicks(), 0);
    }

    void aModeChangeIsForwardedOnce() const
    {
        InputModeControls modes;
        QList<bool> applied;
        modes.setMouseChanger([&applied](bool sceneOwns) { applied.append(sceneOwns); });

        modes.setSceneMouse(true);
        const QList expected{true};
        QCOMPARE(applied, expected);
        QCOMPARE(modes.sceneMouse(), true);

        // Same value again: no second write to the component, no extra signal.
        QSignalSpy changed(&modes, &InputModeControls::sceneMouseChanged);
        modes.setSceneMouse(true);
        QCOMPARE(applied.size(), 1);
        QCOMPARE(changed.count(), 0);
    }

    void togglingFlipsBothTheStateAndTheComponent() const
    {
        InputModeControls modes;
        modes.setSceneMouse(true);
        QList<bool> applied;
        modes.setMouseChanger([&applied](bool sceneOwns) { applied.append(sceneOwns); });

        modes.toggleSceneMouse();
        QVERIFY(!modes.sceneMouse());
        const QList turnedOff{false};
        QCOMPARE(applied, turnedOff);

        modes.toggleSceneMouse();
        QVERIFY(modes.sceneMouse());
        const QList turnedOffThenOn{false, true};
        QCOMPARE(applied, turnedOffThenOn);
    }

    void onlyPicksThatHitAreCountedForTheHud() const
    {
        // The hud number is the picking demo's readout: a click that lands next
        // to the head must leave it alone, or the panel claims the scene acted
        // when nothing did. (SceneClickInput still reports every click, so the
        // caller decides what counts - and it counts hits.)
        InputModeControls modes;
        QSignalSpy picks(&modes, &InputModeControls::scenePicksChanged);
        modes.registerScenePick();
        modes.registerScenePick();
        QCOMPARE(modes.scenePicks(), 2);
        QCOMPARE(picks.count(), 2);
    }

    void shotsAreCountedForTheHud() const
    {
        // "Clicking fires" is only checkable without looking at the render if the
        // hud counts the shots, so the counter is part of the feature.
        InputModeControls modes;
        QSignalSpy shots(&modes, &InputModeControls::shotsChanged);
        modes.registerShot();
        modes.registerShot();
        modes.registerShot();
        QCOMPARE(modes.shots(), 3);
        QCOMPARE(shots.count(), 3);
    }

    void liveParticlesArePublishedOnlyWhenTheyChange() const
    {
        // The readout proves the burst exists and dies on its own; the update
        // comes from a frame callback, so it must not emit a signal per frame.
        InputModeControls modes;
        QSignalSpy changed(&modes, &InputModeControls::liveParticlesChanged);
        modes.setLiveParticles(12);
        modes.setLiveParticles(12);
        QCOMPARE(modes.liveParticles(), 12);
        QCOMPARE(changed.count(), 1);
        modes.setLiveParticles(0);
        QCOMPARE(changed.count(), 2);
    }

    void cameraPitchIsPublishedInWholeDegrees() const
    {
        // Mouse-look cannot be checked by looking at the render, so the camera's
        // pitch goes to the hud. Whole degrees only: the frame callback must not
        // emit a signal per frame.
        InputModeControls modes;
        QSignalSpy changed(&modes, &InputModeControls::cameraPitchChanged);
        modes.setCameraPitch(12.4);
        QCOMPARE(modes.cameraPitch(), 12);
        QCOMPARE(changed.count(), 1);
        modes.setCameraPitch(12.6); // 13 degrees now
        QCOMPARE(changed.count(), 2);
        modes.setCameraPitch(12.9); // still 13: the frame callback stays quiet
        QCOMPARE(changed.count(), 2);
        modes.setCameraPitch(-3.0);
        QCOMPARE(modes.cameraPitch(), -3);
        QCOMPARE(changed.count(), 3);
    }

    void thePointerHidesExactlyWhileTheSceneOwnsIt() const
    {
        // The host glue (cursor hidden / pointer warped to the centre) reads this
        // rather than keeping its own copy, so the pointer state and the mode
        // switch cannot drift apart.
        InputModeControls modes;
        QVERIFY(!modes.pointerHidden());
        modes.setSceneMouse(true);
        QVERIFY(modes.pointerHidden());
        modes.setSceneMouse(false);
        QVERIFY(!modes.pointerHidden());
    }

    void cameraTravelIsReportedInWholeUnits() const
    {
        // The WASD acceptance is "the camera glides", so the hud readout is the
        // distance travelled rather than a count of key events - and it has to
        // accumulate fractions without emitting a signal per frame.
        InputModeControls modes;
        QSignalSpy changed(&modes, &InputModeControls::cameraTravelChanged);
        modes.addCameraTravel(0.4);
        QCOMPARE(modes.cameraTravel(), 0);
        QCOMPARE(changed.count(), 0);

        modes.addCameraTravel(0.8); // 1.2 units total
        QCOMPARE(modes.cameraTravel(), 1);
        modes.addCameraTravel(0.4); // 1.6, still 1 whole unit
        QCOMPARE(modes.cameraTravel(), 1);
        modes.addCameraTravel(0.5); // 2.1
        QCOMPARE(modes.cameraTravel(), 2);
        QCOMPARE(changed.count(), 2);
    }

    void theOverlayOwnsTheKeysByDefault() const
    {
        const InputModeControls modes;
        QVERIFY(!modes.sceneKeys());
    }

    void keyOwnershipGoesThroughItsOwnChanger() const
    {
        InputModeControls modes;
        QList<bool> applied;
        modes.setKeyChanger([&applied](bool sceneOwns) { applied.append(sceneOwns); });

        modes.setSceneKeys(true);
        const QList expected{true}; // CTAD: the element type is the one being applied
        QCOMPARE(applied, expected);
        modes.setSceneKeys(true);
        QCOMPARE(applied.size(), 1); // no repeat write for the same value

        modes.toggleSceneKeys();
        QVERIFY(!modes.sceneKeys());
        const QList turnedOff{true, false};
        QCOMPARE(applied, turnedOff);
    }

    void keyOwnershipSignalFiresOnBothEdgesOnly() const
    {
        // The camera's held keys and glide are dropped from this signal, not from
        // a per-frame mode check: a scene -> overlay -> scene round trip can
        // complete between two frames, and only the edge sees it. So the signal's
        // edge-only contract is part of the fix, not just nice QML plumbing.
        InputModeControls modes;
        QSignalSpy changed(&modes, &InputModeControls::sceneKeysChanged);
        QVERIFY(changed.isValid());

        modes.setSceneKeys(true);
        QCOMPARE(changed.count(), 1);
        modes.setSceneKeys(true); // no repeat for a write of the same value
        QCOMPARE(changed.count(), 1);
        modes.setSceneKeys(false);
        QCOMPARE(changed.count(), 2);
    }

    void theTwoDevicesSwitchIndependently() const
    {
        // The component's switches are per device, and the demo's modes have to
        // stay as separate: keys to the scene with the mouse on the overlay is a
        // real combination (type nothing, drive the camera, still click panels).
        InputModeControls modes;
        QList<bool> mouse;
        QList<bool> keys;
        modes.setMouseChanger([&mouse](bool sceneOwns) { mouse.append(sceneOwns); });
        modes.setKeyChanger([&keys](bool sceneOwns) { keys.append(sceneOwns); });

        modes.setSceneKeys(true);
        QCOMPARE(mouse.size(), 0);
        QCOMPARE(keys.size(), 1);
        QVERIFY(modes.sceneKeys());
        QVERIFY(!modes.sceneMouse());

        modes.setSceneMouse(true);
        QCOMPARE(mouse.size(), 1);
        QCOMPARE(keys.size(), 1);
    }
};

QTEST_APPLESS_MAIN(TestInputModeControls)
#include "test_input_mode_controls.moc"
