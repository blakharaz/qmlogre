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
};

QTEST_APPLESS_MAIN(TestHiDpiScaling)
#include "test_hidpi_scaling.moc"
