// Failure-path rules of the overlay render target (issue #97 findings 4/5):
// direct-mode texture retirement, headless (no Ogre, no GPU).
#include <QtTest>

#include <string>
#include <vector>

#include "RenderTargetRules.h"

class TestRenderTargetRules : public QObject
{
    Q_OBJECT

private slots:
    void supersededTextureStaysPendingUntilAFrameIsHandedOver() const
    {
        std::vector<std::string> pending;
        retireSupersededTexture(pending, "");
        QVERIFY(pending.empty());
        retireSupersededTexture(pending, "QmlOverlay_1");

        // A failed frame must not let the old texture be freed: the scene graph
        // may still hold a render target built on its image.
        QVERIFY(releasableTexturesAfterFrame(pending, false).empty());
        QCOMPARE(pending.size(), std::size_t(1));

        // Once a frame rendered through the replacement was handed over, the old
        // texture is safe to release.
        const std::vector<std::string> released = releasableTexturesAfterFrame(pending, true);
        QCOMPARE(released, (std::vector<std::string>{"QmlOverlay_1"}));
        QVERIFY(pending.empty());
    }

    void repeatedFailedResizesKeepEveryOldTexturePending() const
    {
        std::vector<std::string> pending;
        retireSupersededTexture(pending, "oldA");
        QVERIFY(releasableTexturesAfterFrame(pending, false).empty());
        retireSupersededTexture(pending, "oldB");

        // A later successful frame retires both images the scene graph may have
        // seen, in the order they were superseded.
        QCOMPARE(releasableTexturesAfterFrame(pending, true), (std::vector<std::string>{"oldA", "oldB"}));
        QVERIFY(pending.empty());
    }

    void pumpRetryOnlyDrainsRetiredTexturesOnASuccessfulDirectFrame() const
    {
        QVERIFY(pumpRetryReleasesRetiredTextures(true, true, true));
        // A failed draw/handover keeps the retired textures pending.
        QVERIFY(!pumpRetryReleasesRetiredTextures(true, false, true));
        // Nothing to drain is not a reason to wait on the device.
        QVERIFY(!pumpRetryReleasesRetiredTextures(true, true, false));
        // Only direct mode retires textures.
        QVERIFY(!pumpRetryReleasesRetiredTextures(false, true, true));
    }

    void frameIsProducedOnlyWhenDrawnAndHandedOver() const
    {
        QVERIFY(overlayFrameProduced(true, true));
        QVERIFY(!overlayFrameProduced(false, true));
        QVERIFY(!overlayFrameProduced(true, false));
        QVERIFY(!overlayFrameProduced(false, false));
    }

    void teardownDrainsWhateverIsStillPending() const
    {
        std::vector<std::string> pending;
        retireSupersededTexture(pending, "oldA");
        QCOMPARE(takePendingTextures(pending), (std::vector<std::string>{"oldA"}));
        QVERIFY(pending.empty());
        QVERIFY(takePendingTextures(pending).empty());
    }
};

QTEST_APPLESS_MAIN(TestRenderTargetRules)
#include "test_render_target_rules.moc"
