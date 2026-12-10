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
        const QList<bool> expected{true};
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
        const QList<bool> turnedOff{false};
        QCOMPARE(applied, turnedOff);

        modes.toggleSceneMouse();
        QVERIFY(modes.sceneMouse());
        const QList<bool> turnedOffThenOn{false, true};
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
};

QTEST_APPLESS_MAIN(TestInputModeControls)
#include "test_input_mode_controls.moc"
