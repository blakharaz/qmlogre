// The HiDPI coordinate math of the overlay, headless (issue #64): the physical
// size the render target and the Ogre texture work at (a `devicePixelRatio`
// multiple of the window size the QML layout and the input coordinates stay in),
// and the window-logical -> window-pixel point mapping the scene-side hit
// tests need once the window is described in physical pixels. The numbers below
// are the coordinate spaces measured in PLAN.md §19 (Qt host under XWayland at
// DPR 1.5, XTEST-warped pointer): a warp to window-relative physical pixels
// (1200,600) arrives from Bites as (800,400), and the WM-shrunk window of 681
// logical pixels sits on a 1022-pixel X11 drawable.
#include <QtTest>

#include "HiDpiScaling.h"

class TestHiDpiScaling : public QObject
{
    Q_OBJECT

private slots:
    void ratioOneKeepsBothSpacesIdentical() const
    {
        const OverlayGeometry g = overlayGeometry(1024, 768, 1.0);
        QCOMPARE(g.layoutW, 1024);
        QCOMPARE(g.layoutH, 768);
        QCOMPARE(g.pixelW, 1024);
        QCOMPARE(g.pixelH, 768);
    }

    void integerRatioDoublesBothExtents() const
    {
        const OverlayGeometry g = overlayGeometry(1024, 768, 2.0);
        QCOMPARE(g.pixelW, 2048);
        QCOMPARE(g.pixelH, 1536);
    }

    void fractionalRatioRoundsToTheRealDrawable() const
    {
        // Measured: at DPR 1.5 the 681-logical-pixel window the WM left us sits
        // on a 1022-pixel X11 drawable - qRound(681 * 1.5) = 1022, so the render
        // target covers the framebuffer exactly, not 1021 (floor) or 1023 (ceil).
        const OverlayGeometry g = overlayGeometry(1024, 681, 1.5);
        QCOMPARE(g.pixelW, 1536);
        QCOMPARE(g.pixelH, 1022);

        const OverlayGeometry quarter = overlayGeometry(1024, 768, 1.25);
        QCOMPARE(quarter.pixelW, 1280);
        QCOMPARE(quarter.pixelH, 960);
    }

    void unsetRatioFallsBackToOne() const
    {
        // A zero or negative ratio must not shrink the render path to nothing.
        QCOMPARE(overlayGeometry(800, 600, 0.0).pixelW, 800);
        QCOMPARE(overlayGeometry(800, 600, -2.0).pixelH, 600);
        QCOMPARE(normalizeDpr(0.0), 1.0);
        QCOMPARE(normalizeDpr(1.5), 1.5);
    }

    void windowPointsMapIntoPixelSpaceByTheRatio() const
    {
        // The measured pair: an XTEST warp to window-relative physical pixels
        // (1200, 600) arrives through Bites as the logical point (800, 400);
        // scene-side viewport math needs the physical one back.
        const QPointF p = windowPointToPixel(800.0, 400.0, 1.5);
        QVERIFY2(qFuzzyCompare(p.x(), 1200.0) && qFuzzyCompare(p.y(), 600.0),
                 "the logical point must land exactly on the warped pixel");
    }

    void mappingIsIdentityAtRatioOne() const
    {
        const QPointF p = windowPointToPixel(123.0, 45.0, 1.0);
        QVERIFY(qFuzzyCompare(p.x(), 123.0) && qFuzzyCompare(p.y(), 45.0));
    }

    void repeatedRatioRetriesAfterFailedResize() const
    {
        // A failed resize stored the new ratio but kept the old physical extent
        // (1024x768 from ratio 1). Repeating the same setter must report "not
        // applied" so the resize runs again; once the extent matches, the same
        // call is a no-op.
        QVERIFY(!overlayRatioApplied(1024, 768, 2.0, 2.0, 1024, 768));
        QVERIFY(overlayRatioApplied(1024, 768, 2.0, 2.0, 2048, 1536));

        // A different ratio is never applied even if the pixel extents happen
        // to coincide (1x1 rounded at 1.4 is still 1x1).
        QVERIFY(!overlayRatioApplied(1, 1, 1.4, 1.0, 1, 1));

        // Deferred resize before initialize(): 0x0 window, no pixels yet.
        QVERIFY(overlayRatioApplied(0, 0, 2.0, 2.0, 0, 0));
    }

    void lookScaleCarriesRatioAndReprimesOnChange() const
    {
        const LookScale initial = lookScaleFor(1.5, 1.0);
        QCOMPARE(initial.ratio, 1.5);
        QVERIFY(initial.reprime);

        const LookScale steady = lookScaleFor(1.5, 1.5);
        QCOMPARE(steady.ratio, 1.5);
        QVERIFY(!steady.reprime);

        // A bad ratio falls back to 1 and counts as a change when the window was
        // previously at a scaled one.
        const LookScale guarded = lookScaleFor(0.0, 1.5);
        QCOMPARE(guarded.ratio, 1.0);
        QVERIFY(guarded.reprime);

        // SDL stays at 1 from the start: no re-prime on the first event.
        QVERIFY(!lookScaleFor(1.0, 1.0).reprime);
    }

    void aGestureMustStayInOneScale() const
    {
        QVERIFY(samePointerScale(1.5, 1.5));
        QVERIFY(!samePointerScale(1.5, 2.0));
        // An unset ratio is guarded to 1, so it matches an explicit 1.0.
        QVERIFY(samePointerScale(0.0, 1.0));
    }
};

QTEST_APPLESS_MAIN(TestHiDpiScaling)
#include "test_hidpi_scaling.moc"
