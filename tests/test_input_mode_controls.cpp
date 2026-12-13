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
};

QTEST_APPLESS_MAIN(TestInputModeControls)
#include "test_input_mode_controls.moc"
