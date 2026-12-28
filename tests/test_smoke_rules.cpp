// The frame-budget rule behind the headless smoke run (issue #4): `--frames N`
// makes the app composite N render-loop frames and then end, and the run passes
// only if the QML overlay pump produced at least one frame. §7c's whole point is
// that pump, so "N composited but zero overlay frames" is the failure the CI job
// exists to catch. Pure arithmetic over counters - no Ogre, no display, no GPU.
#include <QtTest>

#include "SmokeRules.h"

class TestSmokeRules : public QObject
{
    Q_OBJECT

private slots:
    void disabledWhenNoFrameBudget() const
    {
        // framesRequested 0 == the flag was not given: the run is never ended by
        // the budget and no exit code is decided.
        QCOMPARE(SmokeRules::evaluate(0, 0, 0), SmokeRules::Decision::NotRequested);
        QCOMPARE(SmokeRules::evaluate(0, 100, 40), SmokeRules::Decision::NotRequested);
        QVERIFY(!SmokeRules::armed(0));
    }

    void keepsRunningUntilTheBudget() const
    {
        QVERIFY(SmokeRules::armed(60));
        QCOMPARE(SmokeRules::evaluate(60, 0, 0), SmokeRules::Decision::Continue);
        QCOMPARE(SmokeRules::evaluate(60, 59, 30), SmokeRules::Decision::Continue);
    }

    void passesAtTheBudgetWithOverlayFrames() const
    {
        // Composited N and the pump produced frames: the overlay is live.
        QCOMPARE(SmokeRules::evaluate(60, 60, 60), SmokeRules::Decision::Pass);
        // Even one pumped frame is enough - the assertion is "the pump ran", not
        // "the pump ran at the scene rate" (the dirty flag and a separate pump
        // interval legitimately decouple the two, §7c).
        QCOMPARE(SmokeRules::evaluate(60, 60, 1), SmokeRules::Decision::Pass);
    }

    void failsAtTheBudgetWithoutOverlayFrames() const
    {
        // N render-loop frames composited but zero overlay frames: the pump is
        // dead (a broken renderIfDirty, an uninitialized overlay). Red.
        QCOMPARE(SmokeRules::evaluate(60, 60, 0), SmokeRules::Decision::Fail);
        // Past the budget the verdict is already fixed.
        QCOMPARE(SmokeRules::evaluate(60, 120, 0), SmokeRules::Decision::Fail);
    }

    void budgetOfOneDecidesImmediately() const
    {
        QCOMPARE(SmokeRules::evaluate(1, 1, 1), SmokeRules::Decision::Pass);
        QCOMPARE(SmokeRules::evaluate(1, 1, 0), SmokeRules::Decision::Fail);
    }

    void startupGraceWaitsForTheFirstThreadedUpload() const
    {
        // A dedicated-thread overlay publishes its first frame a couple of ticks
        // after the budget starts (measured on GL3+: --frames=1 and =2 failed
        // with 0 overlay frames, =3 passed). With a bounded grace the budget is
        // not turned into a permanent failure before that upload can arrive.
        QCOMPARE(SmokeRules::evaluate(1, 1, 0, 4), SmokeRules::Decision::Continue);
        QCOMPARE(SmokeRules::evaluate(1, 4, 0, 4), SmokeRules::Decision::Continue);
        // A frame that arrives during the grace still passes once it is there.
        QCOMPARE(SmokeRules::evaluate(1, 2, 1, 4), SmokeRules::Decision::Pass);
        // Past the grace it is still a failure: a stalled pump cannot hang the run.
        QCOMPARE(SmokeRules::evaluate(1, 5, 0, 4), SmokeRules::Decision::Fail);
        // Grace 0 is the synchronous behaviour, unchanged.
        QCOMPARE(SmokeRules::evaluate(1, 1, 0, 0), SmokeRules::Decision::Fail);
        // The shipped constant is a real bound, not unbounded waiting.
        QVERIFY(SmokeRules::threadedUploadGraceFrames > 0);
        QCOMPARE(SmokeRules::evaluate(60, 60 + SmokeRules::threadedUploadGraceFrames, 0,
                                      SmokeRules::threadedUploadGraceFrames),
                 SmokeRules::Decision::Fail);
    }

    void budgetParserAcceptsOnlyAPositiveCount() const
    {
        // `--frames` and OGREQML_FRAMES share one parser, so a typo cannot silently
        // turn a smoke run into an endless one: an empty value means "not given",
        // anything that is not a positive integer is an error.
        bool ok = false;
        QCOMPARE(SmokeRules::parseFrameBudget(QString(), ok), 0);
        QVERIFY(ok);

        ok = false;
        QCOMPARE(SmokeRules::parseFrameBudget(QStringLiteral("60"), ok), 60);
        QVERIFY(ok);

        const QStringList rejected{QStringLiteral("abc"), QStringLiteral("0"), QStringLiteral("-5"),
                                   QStringLiteral("60x"), QStringLiteral("1e3")};
        for (const QString& text : rejected)
        {
            ok = true;
            QCOMPARE(SmokeRules::parseFrameBudget(text, ok), 0);
            QVERIFY2(!ok, qPrintable(QStringLiteral("<<%1>> must be rejected").arg(text)));
        }
    }

    void emptyCliBudgetIsAnErrorButEmptyEnvIsNot() const
    {
        // QCommandLineParser accepts `--frames=` as a set option with an empty value
        // (measured with Qt 6.12.1: isSet=1 value=). The CLI path must reject that
        // instead of silently running without a budget; the environment path keeps
        // empty as "not given" so an unset variable is not an error.
        bool ok = true;
        QCOMPARE(SmokeRules::parseFrameBudget(QString(), ok, /*emptyMeansUnset=*/false), 0);
        QVERIFY(!ok);

        ok = false;
        QCOMPARE(SmokeRules::parseFrameBudget(QStringLiteral("60"), ok, /*emptyMeansUnset=*/false), 60);
        QVERIFY(ok);

        ok = false;
        QCOMPARE(SmokeRules::parseFrameBudget(QString(), ok), 0);
        QVERIFY(ok);
    }

    void onlyPassExitsZero() const
    {
        // The smoke job's exit status is a direct function of the decision: a Pass
        // exits 0, everything else is a non-zero CI failure.
        QCOMPARE(SmokeRules::exitCode(SmokeRules::Decision::Pass), 0);
        QCOMPARE(SmokeRules::exitCode(SmokeRules::Decision::Fail), 1);
    }
};

QTEST_APPLESS_MAIN(TestSmokeRules)
#include "test_smoke_rules.moc"
