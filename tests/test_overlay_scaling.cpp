// The overlay's scaling math, headless (issue #3): the UV sub-region the QML
// panel samples (QmlPanelMaterial.cpp) and the grow-only Ogre texture rule
// (QmlRenderTarget.cpp). A deliberate regression in either helper must fail
// these tests - that is issue #3's acceptance condition.
#include <QtTest>

#include "OverlayScaling.h"

class TestOverlayScaling : public QObject
{
    Q_OBJECT

private slots:
    void uvCoversWholeTextureWhenWindowMatchesAllocation() const
    {
        const QmlPanelUvRect uv = qmlPanelUvRect(1024, 768, 1024, 768);
        QVERIFY2(qFuzzyCompare(uv.left, 0.0f) && qFuzzyCompare(uv.top, 0.0f) && qFuzzyCompare(uv.right, 1.0f) &&
                     qFuzzyCompare(uv.bottom, 1.0f),
                 "whole-allocation UV must be (0,0,1,1)");
    }

    void uvSamplesTheWindowRectNotTheWholeAllocation() const
    {
        // The 800x600 image was blitted into the top-left of a 1024x768
        // allocation; sampling the full allocation would stretch the image and
        // break the pixel-exact text the fixed-allocation design exists for.
        const QmlPanelUvRect uv = qmlPanelUvRect(800, 600, 1024, 768);
        QVERIFY2(qFuzzyCompare(uv.right, float(800) / float(1024)) && qFuzzyCompare(uv.bottom, float(600) / float(768)),
                 "UV corner must be the window's fraction of the allocation");
        QVERIFY(uv.right < 1.0f);
        QVERIFY(uv.bottom < 1.0f);
    }

    void uvIsRelativeAndNeverFlipped() const
    {
        const QmlPanelUvRect uv = qmlPanelUvRect(512, 384, 1024, 768);
        QVERIFY2(qFuzzyCompare(uv.left, 0.0f) && qFuzzyCompare(uv.top, 0.0f) && qFuzzyCompare(uv.right, 0.5f) &&
                     qFuzzyCompare(uv.bottom, 0.5f),
                 "half-window UV must be (0,0,0.5,0.5)");
        QVERIFY(uv.right > 0.0f); // no window/texture swap: right/bottom are fractions
    }

    void flippedUvSwapsTheRegionSVerticalEdges() const
    {
        // The fused readback (issues #17-#19) keeps GL's bottom-up rows: the panel
        // samples the same texel rect with inverted V, so the panel's top edge
        // (v1) lands on the region's *last* row and the bottom edge (v2) on row 0.
        const QmlPanelUvRect uv = qmlPanelUvRect(800, 600, 1024, 768, true);
        QVERIFY(uv.top > uv.bottom); // inverted, not equal or clamped
        QVERIFY2(qFuzzyCompare(uv.top, float(600) / float(768)) && qFuzzyCompare(uv.bottom, 0.0f),
                 "flipV must map (0,0,u2,v2) to (0,v2,u2,0)");
        QVERIFY(qFuzzyCompare(uv.left, 0.0f) && qFuzzyCompare(uv.right, float(800) / float(1024)));
    }

    void flippedAndUnflippedCoverTheSameRegion() const
    {
        // Flipping changes only the direction of V across the same sub-region -
        // a flipped sample must never leave the allocated rect.
        const QmlPanelUvRect normal = qmlPanelUvRect(800, 600, 1024, 768, false);
        const QmlPanelUvRect flipped = qmlPanelUvRect(800, 600, 1024, 768, true);
        QVERIFY(qFuzzyCompare(normal.top, flipped.bottom));
        QVERIFY(qFuzzyCompare(normal.bottom, flipped.top));
        QVERIFY(qFuzzyCompare(normal.left, flipped.left));
        QVERIFY(qFuzzyCompare(normal.right, flipped.right));
    }

    void textureAllocationStartsAtTheFirstWindowSize() const
    {
        const TextureGrowPlan plan = planTextureGrow(0, 0, 800, 600);
        QVERIFY(plan.recreate);
        QCOMPARE(plan.width, 800);
        QCOMPARE(plan.height, 600);
    }

    void textureAllocationIsReusedWhenWindowFits() const
    {
        // The same GPU object must survive ordinary resizes - recreating it
        // would churn the material's sampler on every drag step.
        TextureGrowPlan same = planTextureGrow(1024, 768, 1024, 768);
        QVERIFY(!same.recreate);
        TextureGrowPlan shrink = planTextureGrow(1024, 768, 800, 600);
        QVERIFY(!shrink.recreate);
    }

    void textureAllocationGrowsKeepingTheOldExtent() const
    {
        // Width-only growth keeps the old height: the blit copies the old
        // image region, so the allocation must cover both.
        const TextureGrowPlan widthOnly = planTextureGrow(1024, 768, 1280, 600);
        QVERIFY(widthOnly.recreate);
        QCOMPARE(widthOnly.width, 1280);
        QCOMPARE(widthOnly.height, 768);

        const TextureGrowPlan both = planTextureGrow(1024, 768, 1280, 900);
        QVERIFY(both.recreate);
        QCOMPARE(both.width, 1280);
        QCOMPARE(both.height, 900);
    }

    void scaleModeAcceptsTheKnownModesCaseInsensitively() const
    {
        bool unknown = false;
        QCOMPARE(normalizeUiScaleMode(QStringLiteral("area"), unknown), QStringLiteral("area"));
        QVERIFY(!unknown);
        QCOMPARE(normalizeUiScaleMode(QStringLiteral(" AREA "), unknown), QStringLiteral("area"));
        QVERIFY(!unknown);
        QCOMPARE(normalizeUiScaleMode(QStringLiteral("Width"), unknown), QStringLiteral("width"));
        QVERIFY(!unknown);
        QCOMPARE(normalizeUiScaleMode(QStringLiteral("height"), unknown), QStringLiteral("height"));
        QVERIFY(!unknown);
    }

    void emptyScaleModeIsTheSilentDefault() const
    {
        bool unknown = false;
        QCOMPARE(normalizeUiScaleMode(QStringLiteral("  "), unknown), QStringLiteral("none"));
        QVERIFY(!unknown); // unset is not a mistake: no warning logged
    }

    void unknownScaleModeFallsBackAndIsReported() const
    {
        bool unknown = false;
        QCOMPARE(normalizeUiScaleMode(QStringLiteral("diagonal"), unknown), QStringLiteral("none"));
        QVERIFY(unknown); // the caller logs "unknown uiScaleMode ... using 'none'"
    }
};

QTEST_APPLESS_MAIN(TestOverlayScaling)
#include "test_overlay_scaling.moc"
