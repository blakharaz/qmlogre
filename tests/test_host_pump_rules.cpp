// The render-host timer/pump rules (issues #3, #87): which interval a start
// uses, how a pin update re-arms (or does not), and when the separate pump runs.
#include <QtTest>

#include "HostPumpRules.h"

class TestHostPumpRules : public QObject
{
    Q_OBJECT

private slots:
    void frameIntervalPrefersExplicitThenPinnedThenSixteen() const
    {
        QCOMPARE(frameTimerIntervalMs(8, 20), 8);
        QCOMPARE(frameTimerIntervalMs(std::nullopt, 20), 20);
        QCOMPARE(frameTimerIntervalMs(std::nullopt, std::nullopt), 16);
        // An explicit value is passed through unchanged, including 0.
        QCOMPARE(frameTimerIntervalMs(0, 20), 0);
    }

    void positivePinIsStoredAndRearmsOnlyARunningLoop() const
    {
        const RenderLoopIntervalUpdate running = applyRenderLoopInterval(25, true);
        QVERIFY(running.rearm);
        QCOMPARE(running.pinnedIntervalMs, 25);

        const RenderLoopIntervalUpdate stopped = applyRenderLoopInterval(25, false);
        QVERIFY(!stopped.rearm);
        QCOMPARE(stopped.pinnedIntervalMs, 25);

        const RenderLoopIntervalUpdate replaced = applyRenderLoopInterval(33, true);
        QVERIFY(replaced.rearm);
        QCOMPARE(replaced.pinnedIntervalMs, 33);
    }

    void nonPositivePinClearsWithoutReArming() const
    {
        // A zero-delay QTimer would spin; clearing the pin keeps the current
        // rate of a running loop and lets the next start pick its own interval.
        for (int value : {0, -5})
        {
            const RenderLoopIntervalUpdate update = applyRenderLoopInterval(value, true);
            QVERIFY(!update.rearm);
            QVERIFY(!update.pinnedIntervalMs.has_value());
        }
    }

    void pumpIntervalIsNormalizedToNonNegative() const
    {
        QCOMPARE(normalizedPumpIntervalMs(-5), 0);
        QCOMPARE(normalizedPumpIntervalMs(0), 0);
        QCOMPARE(normalizedPumpIntervalMs(1), 1);
        QCOMPARE(normalizedPumpIntervalMs(33), 33);
    }

    void pumpRunsOnlyWithPositiveIntervalAndAnActiveLoop() const
    {
        QVERIFY(overlayPumpShouldRun(1, true));
        QVERIFY(overlayPumpShouldRun(33, true));
        QVERIFY(!overlayPumpShouldRun(0, true));
        QVERIFY(!overlayPumpShouldRun(1, false));
        QVERIFY(!overlayPumpShouldRun(0, false));
    }

    void sharedLoopDrawsTheQuickFrameOnlyWithNoSeparatePump() const
    {
        QVERIFY(sharedLoopRendersQuickFrame(0));
        QVERIFY(!sharedLoopRendersQuickFrame(1));
    }
};

QTEST_APPLESS_MAIN(TestHostPumpRules)
#include "test_host_pump_rules.moc"
