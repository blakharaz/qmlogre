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

    void fractionalQtPositionsRecoverTheirExactPhysicalPixel() const
    {
        // The measured decoding (PLAN.md §19): physical x1201 arrives through Qt as the raw
        // logical position 1201 / 1.5 = 800.666..., which scales back to 1201.
        // Bites' rounded int (801) would instead multiply to 1201.5 and pick
        // pixel 1202. The last valid pixel of a 1022-pixel drawable (1021) maps
        // from 680.666..., whereas the rounded int 681 maps to 1022 and is
        // rejected as outside the viewport.
        const QPointF interior = windowPointToPixel(1201.0 / 1.5, 600.0 / 1.5, 1.5);
        QCOMPARE(qRound(interior.x()), 1201);
        QCOMPARE(qRound(interior.y()), 600);
        QCOMPARE(qRound(windowPointToPixel(801.0, 400.0, 1.5).x()), 1202);

        const QPointF edge = windowPointToPixel(1021.0 / 1.5, 0.0, 1.5);
        QCOMPARE(qRound(edge.x()), 1021);
        QVERIFY(qRound(edge.x()) < 1022);
        QCOMPARE(qRound(windowPointToPixel(681.0, 0.0, 1.5).x()), 1022);
    }

    void ratioOnlyChangeUpdatesTheInstalledTargetRatio() const
    {
        // A 1x1 window at ratio 1.25 still rounds to 1x1 pixels: there is no
        // extent change to trigger a backend resize, but the installed
        // QQuickRenderTarget must still get the new ratio.
        QCOMPARE(overlayResizeAction(1, 1, 1.25, {1, 1, 1, 1, 1.0, true}), OverlayResizeAction::UpdateTargetRatio);
        QCOMPARE(overlayResizeAction(1, 1, 1.25, {1, 1, 1, 1, 1.25, true}), OverlayResizeAction::None);

        // Once the installed target carries the ratio and the extent matches,
        // repeating the same request is a no-op.
        QCOMPARE(overlayResizeAction(1024, 768, 2.0, {1024, 768, 2048, 1536, 2.0, true}), OverlayResizeAction::None);

        // A failed resize stored the new ratio but kept the old physical extent
        // (1024x768 from ratio 1): the same request must still resize.
        QCOMPARE(overlayResizeAction(1024, 768, 2.0, {1024, 768, 1024, 768, 1.0, true}), OverlayResizeAction::Resize);
    }

    void missingWorkingTextureIsRecoveredEvenWhenGeometryMatches() const
    {
        // A lost texture with dimensions and ratio already matching must not hit
        // the no-op branch: the resize path has to run to create it again.
        QCOMPARE(overlayResizeAction(1024, 768, 1.5, {1024, 768, 1536, 1152, 1.5, false}), OverlayResizeAction::Resize);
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

    void hostCachesNormalizedRequestUntilTargetIsLive() const
    {
        // Before a live target exists the host is the only owner of the ratio.
        QCOMPARE(hostDprAfterRatioRequest(false, 0.0, 1.0), 1.0);
        QCOMPARE(hostDprAfterRatioRequest(false, 1.5, 1.0), 1.5);
        // With a live target the ratio the target actually kept is mirrored.
        QCOMPARE(hostDprAfterRatioRequest(true, 2.0, 1.5), 1.5);
        QCOMPARE(hostDprAfterRatioRequest(true, 0.0, 1.0), 1.0);
    }

    void sizeOnlyResizeKeepsPendingRatio() const
    {
        // The host caches the applied ratio, but an explicit ratio request still
        // pending as a deferred direct resize has to win over the stale applied
        // one when a size-only resize arrives before it replays.
        QCOMPARE(sizeOnlyResizeDpr(false, 2.0, 1.0), 1.0);
        QCOMPARE(sizeOnlyResizeDpr(true, 2.0, 1.0), 2.0);
        QCOMPARE(sizeOnlyResizeDpr(true, 2.0, 0.0), 2.0);
        QCOMPARE(sizeOnlyResizeDpr(false, 2.0, 0.0), 1.0);
    }

    void hostResizeNeverCommitsAnInvalidSizeRatio() const
    {
        // A non-positive size must not change the cached ratio, live or not.
        QCOMPARE(hostDprAfterResize(false, 0, 600, 2.0, 1.0, 1.0), 1.0);
        QCOMPARE(hostDprAfterResize(true, 800, 0, 2.0, 1.0, 1.5), 1.5);
        // Without a live target a valid resize caches the normalized request.
        QCOMPARE(hostDprAfterResize(false, 800, 600, 0.0, 1.0, 1.0), 1.0);
        QCOMPARE(hostDprAfterResize(false, 800, 600, 1.5, 1.0, 1.0), 1.5);
        // With a live target the ratio the target kept is mirrored (a rejected
        // resize leaves it at the old ratio).
        QCOMPARE(hostDprAfterResize(true, 800, 600, 2.0, 1.5, 1.0), 1.5);
    }

    void ogreWindowNeedsResizeOnlyWhenThePixelExtentMoves() const
    {
        // The drawable size is qRound(logical * dpr): 1024x681 at 1.5 -> 1536x1022.
        QVERIFY(!needsOgreWindowResize(1536, 1022, 1024, 681, 1.5));
        QVERIFY(needsOgreWindowResize(1536, 1023, 1024, 681, 1.5));
        QVERIFY(needsOgreWindowResize(1535, 1022, 1024, 681, 1.5));
        QVERIFY(needsOgreWindowResize(1024, 681, 1024, 681, 1.5));
        // Logical size unchanged but ratio changed and alters the extents.
        QVERIFY(needsOgreWindowResize(1024, 768, 1024, 768, 2.0));
        QVERIFY(!needsOgreWindowResize(2048, 1536, 1024, 768, 2.0));
        // A non-positive ratio is guarded to 1, matching an explicit 1.0.
        QVERIFY(!needsOgreWindowResize(800, 600, 800, 600, 0.0));
        QVERIFY(!needsOgreWindowResize(800, 600, 800, 600, 1.0));
    }
};

QTEST_APPLESS_MAIN(TestHiDpiScaling)
#include "test_hidpi_scaling.moc"
