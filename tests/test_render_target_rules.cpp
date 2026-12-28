// Failure-path rules of the overlay render target (issue #97 findings 4/5):
// direct-mode texture retirement, headless (no Ogre, no GPU).
#include <QtTest>

#include <optional>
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
        QVERIFY(releasableTexturesAfterFrame(pending, false, true).empty());
        QCOMPARE(pending.size(), std::size_t(1));

        // Once a frame rendered through the replacement was handed over and the
        // queue drained, the old texture is safe to release.
        const std::vector<std::string> released = releasableTexturesAfterFrame(pending, true, true);
        QCOMPARE(released, (std::vector<std::string>{"QmlOverlay_1"}));
        QVERIFY(pending.empty());
    }

    void failedQueueDrainKeepsRetiredTexturesPending() const
    {
        std::vector<std::string> pending;
        retireSupersededTexture(pending, "oldA");

        // A handed-over frame alone is not enough: if the queue could not be
        // drained, the retirement stays pending for a later attempt.
        QVERIFY(releasableTexturesAfterFrame(pending, true, false).empty());
        QCOMPARE(pending, (std::vector<std::string>{"oldA"}));

        // A later successful drain releases it.
        QCOMPARE(releasableTexturesAfterFrame(pending, true, true), (std::vector<std::string>{"oldA"}));
        QVERIFY(pending.empty());
    }

    void repeatedFailedResizesKeepEveryOldTexturePending() const
    {
        std::vector<std::string> pending;
        retireSupersededTexture(pending, "oldA");
        QVERIFY(releasableTexturesAfterFrame(pending, false, true).empty());
        retireSupersededTexture(pending, "oldB");

        // A later successful frame retires both images the scene graph may have
        // seen, in the order they were superseded.
        QCOMPARE(releasableTexturesAfterFrame(pending, true, true), (std::vector<std::string>{"oldA", "oldB"}));
        QVERIFY(pending.empty());
    }

    void directResizeIsBlockedWhileThePreviousHandoverIsPending() const
    {
        QVERIFY(directResizeMayAllocate(true, false));
        // A pending retirement means the previous replacement never handed over a
        // frame: another allocation would only grow the shared device's usage.
        QVERIFY(!directResizeMayAllocate(true, true));
        // Readback resizes do not retire textures this way.
        QVERIFY(directResizeMayAllocate(false, true));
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

    void failedDrainKeepsTheTargetDirtyForTheNextPumpTick() const
    {
        // A drain that ran but left retired textures pending has to be retried by
        // the frame loop; an idle UI never marks the target dirty by itself.
        QVERIFY(retryRetiredTextureDrain(true, true));
        QVERIFY(!retryRetiredTextureDrain(true, false));
        QVERIFY(!retryRetiredTextureDrain(false, true));
    }

    void blockedResizeKeepsTheLatestRequestedGeometryForReplay() const
    {
        struct TestGeometry
        {
            int width = 0;
            int height = 0;
            double dpr = 1.0;
        };

        std::optional<TestGeometry> pending;
        QVERIFY(!pendingResizeReadyToReplay(pending.has_value(), true, false));

        // A second blocked resize supersedes the first: only the latest requested
        // dimensions and ratio are replayed.
        rememberBlockedResize(pending, TestGeometry{800, 600, 1.0});
        rememberBlockedResize(pending, TestGeometry{900, 640, 1.5});
        QCOMPARE(pending->width, 900);
        QCOMPARE(pending->height, 640);
        QCOMPARE(pending->dpr, 1.5);

        // Still blocked while the previous texture awaits retirement.
        QVERIFY(!pendingResizeReadyToReplay(pending.has_value(), true, true));
        QVERIFY(!pendingResizeReadyToReplay(pending.has_value(), false, false));

        // Once the retirement clears, the latest request is replayed.
        QVERIFY(pendingResizeReadyToReplay(pending.has_value(), true, false));
        QCOMPARE(pending->width, 900);
        QCOMPARE(pending->height, 640);
        QCOMPARE(pending->dpr, 1.5);
    }

    void deferredResizeReplayAttemptsAreBounded() const
    {
        // A recoverable failure (queue drain, context, allocation) is retried on
        // the next pump tick a few times; after that the request stays pending but
        // stops retrying until the host sends another geometry request.
        QVERIFY(deferredResizeMayRetry(0));
        QVERIFY(deferredResizeMayRetry(1));
        QVERIFY(deferredResizeMayRetry(2));
        QVERIFY(!deferredResizeMayRetry(3));
        QVERIFY(!deferredResizeMayRetry(4));

        // The frame loop must also stop treating an exhausted request as a replay
        // in progress, otherwise it would keep skipping normal frames forever.
        QVERIFY(pendingResizeMayReplay(true, true, false, 0));
        QVERIFY(pendingResizeMayReplay(true, true, false, 2));
        QVERIFY(!pendingResizeMayReplay(true, true, false, 3));
        QVERIFY(!pendingResizeMayReplay(true, true, true, 0));
        QVERIFY(!pendingResizeMayReplay(true, false, false, 0));
        QVERIFY(!pendingResizeMayReplay(false, true, false, 0));
    }

    void frameIsProducedOnlyWhenDrawnAndHandedOver() const
    {
        QVERIFY(overlayFrameProduced(true, true));
        QVERIFY(!overlayFrameProduced(false, true));
        QVERIFY(!overlayFrameProduced(true, false));
        QVERIFY(!overlayFrameProduced(false, false));
    }

    void overlayTextureNamesAreUniqueAcrossTargets() const
    {
        // Textures left registered after a failed teardown drain keep their names;
        // a later target in the same process must not ask for the same name.
        const std::string first = nextOverlayTextureName();
        const std::string second = nextOverlayTextureName();
        QVERIFY(first.starts_with("QmlOverlay_"));
        QVERIFY(second.starts_with("QmlOverlay_"));
        QVERIFY(first != second);
    }

    void teardownDrainsWhateverIsStillPending() const
    {
        std::vector<std::string> pending;
        retireSupersededTexture(pending, "oldA");
        QCOMPARE(takePendingTextures(pending), (std::vector<std::string>{"oldA"}));
        QVERIFY(pending.empty());
        QVERIFY(takePendingTextures(pending).empty());
    }

    void threadedHandoverFailureRequestsRetryOnlyWhenNoFrameWasProduced() const
    {
        // A successful frame needs no retry; an empty drain or an intentional
        // full-slot skip is normal flow control and must not spin the renderer.
        QVERIFY(!threadedHandoverNeedsRetry(true, false));
        QVERIFY(!threadedHandoverNeedsRetry(false, false));
        // A detected readback/upload failure leaves the previous frame on screen,
        // so the next pump tick has to retry instead of waiting for a new QML event.
        QVERIFY(threadedHandoverNeedsRetry(false, true));
        QVERIFY(!threadedHandoverNeedsRetry(true, true));
    }

    void teardownReleasesTexturesOnlyWithDrainAndContext() const
    {
        QVERIFY(teardownMayReleaseTextures(true, true));
        QVERIFY(!teardownMayReleaseTextures(false, true));
        QVERIFY(!teardownMayReleaseTextures(true, false));
        QVERIFY(!teardownMayReleaseTextures(false, false));
    }
};

QTEST_APPLESS_MAIN(TestRenderTargetRules)
#include "test_render_target_rules.moc"
