// The fence/queue lifecycle policy of the direct render path (issue #103).
//
// VulkanDirectBackend submits one command buffer per layout transition and
// tracks it with a single fence: vkQueueSubmit on a signaled fence is
// undefined, and destroying the fence or command pool while the queue still
// works on them is undefined too. The decisions about when the in-flight bit
// may change - and what a failed wait, reset or drain may leave behind - live
// in DirectFenceGate.h. The Vulkan calls themselves need a GPU, so this drives
// the machine with a fake function table that scripts every outcome; that is
// the reset/wait failure-path coverage issue #103 asks for.
#include <QtTest>

#include "DirectFenceGate.h"

namespace
{
    /// Scripts the outcomes of the Vulkan calls the gate makes and counts them,
    /// so the tests can pin both the decisions and the order they run in.
    class FakeFenceQueue final : public IFenceQueue
    {
    public:
        // Scripted outcomes; the defaults are "every call succeeds".
        bool waitFenceSucceeds = true;
        bool resetFenceSucceeds = true;
        QueueDrain waitIdleOutcome = QueueDrain::Drained;

        int waitForFenceCalls = 0;
        int resetFenceCalls = 0;
        int queueWaitIdleCalls = 0;

        bool waitForFence() override
        {
            ++waitForFenceCalls;
            return waitFenceSucceeds;
        }

        bool resetFence() override
        {
            ++resetFenceCalls;
            return resetFenceSucceeds;
        }

        QueueDrain queueWaitIdle() override
        {
            ++queueWaitIdleCalls;
            return waitIdleOutcome;
        }
    };
} // namespace

class TestDirectFenceGate : public QObject
{
    Q_OBJECT

private slots:
    void theFirstSubmitNeedsNoFenceWait() const
    {
        FakeFenceQueue fake;
        DirectFenceGate gate;
        int recordCalls = 0;
        const auto record = [&recordCalls]()
        {
            ++recordCalls;
            return true;
        };

        QVERIFY(gate.submit(fake, record));
        QCOMPARE(recordCalls, 1);
        QCOMPARE(gate.inFlight(), true);
        // A fence that was never submitted is unsignaled: no wait, no reset.
        QCOMPARE(fake.waitForFenceCalls, 0);
        QCOMPARE(fake.resetFenceCalls, 0);
    }

    void aFailedWaitKeepsThePreviousBarrierTracked() const
    {
        FakeFenceQueue fake;
        DirectFenceGate gate;
        int recordCalls = 0;
        const auto record = [&recordCalls]()
        {
            ++recordCalls;
            return true;
        };
        QVERIFY(gate.submit(fake, record)); // one barrier is in flight

        fake.waitFenceSucceeds = false;
        QVERIFY(!gate.submit(fake, record));

        // The previous barrier may still be running: keeping the fence tracked
        // is what makes the next submit wait for it instead of submitting on a
        // fence that may still be signaled.
        QCOMPARE(gate.inFlight(), true);
        QCOMPARE(fake.waitForFenceCalls, 1); // the failed submit retried the wait
        QCOMPARE(recordCalls, 1);            // nothing new was recorded or submitted
    }

    void aFailedResetKeepsThePreviousBarrierTracked() const
    {
        FakeFenceQueue fake;
        DirectFenceGate gate;
        int recordCalls = 0;
        const auto record = [&recordCalls]()
        {
            ++recordCalls;
            return true;
        };
        QVERIFY(gate.submit(fake, record));

        fake.resetFenceSucceeds = false;
        QVERIFY(!gate.submit(fake, record));

        // The wait proved the previous barrier finished, but the fence may still
        // be signaled until the reset lands: keep tracking it and do not record.
        QCOMPARE(gate.inFlight(), true);
        QCOMPARE(fake.waitForFenceCalls, 1);
        QCOMPARE(fake.resetFenceCalls, 1);
        QCOMPARE(recordCalls, 1);
    }

    void theFenceIsUntrackedBeforeTheRecordRuns() const
    {
        FakeFenceQueue fake;
        DirectFenceGate gate;
        int recordCalls = 0;
        const auto record = [&recordCalls]()
        {
            ++recordCalls;
            return true;
        };
        QVERIFY(gate.submit(fake, record)); // one barrier is in flight

        // The successful wait+reset unsignaled the fence before the record runs,
        // so a failing record cannot strand a tracked-but-unsignaled fence: the
        // next submit must not wait on a fence nobody will signal.
        bool sawInFlight = true;
        const auto failingRecord = [&sawInFlight, &gate]()
        {
            sawInFlight = gate.inFlight();
            return false;
        };
        QVERIFY(!gate.submit(fake, failingRecord));
        QCOMPARE(sawInFlight, false);
        QCOMPARE(gate.inFlight(), false);
    }

    void aFailedRecordLeavesTheFenceUntrackedAndRetryable() const
    {
        FakeFenceQueue fake;
        DirectFenceGate gate;
        int recordCalls = 0;
        bool recordSucceeds = false;
        const auto record = [&recordCalls, &recordSucceeds]()
        {
            ++recordCalls;
            return recordSucceeds;
        };

        QVERIFY(!gate.submit(fake, record)); // fresh gate: nothing was in flight
        QCOMPARE(gate.inFlight(), false);
        QCOMPARE(fake.waitForFenceCalls, 0);

        // The retry starts from the same clear state: the failed record submitted
        // nothing, so the fence is still unsignaled and untracked.
        recordSucceeds = true;
        QVERIFY(gate.submit(fake, record));
        QCOMPARE(gate.inFlight(), true);
        QCOMPARE(recordCalls, 2);
        QCOMPARE(fake.waitForFenceCalls, 0);
    }

    void aDrainedQueueReleasesTheFence() const
    {
        FakeFenceQueue fake;
        DirectFenceGate gate;
        int recordCalls = 0;
        const auto record = [&recordCalls]()
        {
            ++recordCalls;
            return true;
        };
        QVERIFY(gate.submit(fake, record));

        QVERIFY(gate.drain(fake));
        QCOMPARE(gate.inFlight(), false);
        QCOMPARE(fake.queueWaitIdleCalls, 1);
        QCOMPARE(fake.resetFenceCalls, 1); // QueueWaitIdle leaves the fence signaled
    }

    void deviceLossReleasesWithoutTouchingTheFence() const
    {
        FakeFenceQueue fake;
        DirectFenceGate gate;
        int recordCalls = 0;
        const auto record = [&recordCalls]()
        {
            ++recordCalls;
            return true;
        };
        QVERIFY(gate.submit(fake, record));

        fake.waitIdleOutcome = QueueDrain::DeviceLost;
        // Device loss means no in-flight work can touch the image any more, so
        // the release is as safe as after a successful drain.
        QVERIFY(gate.drain(fake));
        QCOMPARE(gate.inFlight(), false);
        QCOMPARE(fake.resetFenceCalls, 0); // the queue work is gone: nothing to reset
    }

    void aFailedDrainKeepsTheFenceTrackedAndBlocksRelease() const
    {
        FakeFenceQueue fake;
        DirectFenceGate gate;
        int recordCalls = 0;
        const auto record = [&recordCalls]()
        {
            ++recordCalls;
            return true;
        };
        QVERIFY(gate.submit(fake, record));

        fake.waitIdleOutcome = QueueDrain::Failed;
        // The queue state is unknown: the release (texture frees, teardown) stays
        // blocked and the fence stays tracked.
        QVERIFY(!gate.drain(fake));
        QCOMPARE(gate.inFlight(), true);
        QCOMPARE(fake.resetFenceCalls, 0); // no drain, no reset
    }

    void aFailedResetAfterDrainReleasesButKeepsTheFenceTrackedForRetry() const
    {
        FakeFenceQueue fake;
        DirectFenceGate gate;
        int recordCalls = 0;
        const auto record = [&recordCalls]()
        {
            ++recordCalls;
            return true;
        };
        QVERIFY(gate.submit(fake, record));

        fake.resetFenceSucceeds = false;
        // The queue itself drained, so releasing is safe - but the reset failed,
        // so the fence may still be signaled and stays tracked.
        QVERIFY(gate.drain(fake));
        QCOMPARE(gate.inFlight(), true);

        // The next submit waits and retries the reset instead of submitting on it.
        fake.resetFenceSucceeds = true;
        QVERIFY(gate.submit(fake, record));
        QCOMPARE(gate.inFlight(), true);
        QCOMPARE(fake.waitForFenceCalls, 1);
        QCOMPARE(fake.resetFenceCalls, 2);
        QCOMPARE(recordCalls, 2);
    }

    void drainingWithNothingInFlightStillPollsTheQueueAndStaysClear() const
    {
        FakeFenceQueue fake;
        DirectFenceGate gate;

        // Teardown before any frame: the queue is polled anyway (a scene graph
        // submit may have landed between the last frame and the drain), and the
        // fence reset of an unsignaled fence is a legal no-op.
        QVERIFY(gate.drain(fake));
        QCOMPARE(gate.inFlight(), false);
        QCOMPARE(fake.queueWaitIdleCalls, 1);
        QCOMPARE(fake.resetFenceCalls, 1);
    }

    void aFailedDrainDoesNotLoseTheFenceForTheNextSubmit() const
    {
        FakeFenceQueue fake;
        DirectFenceGate gate;
        int recordCalls = 0;
        const auto record = [&recordCalls]()
        {
            ++recordCalls;
            return true;
        };
        QVERIFY(gate.submit(fake, record));

        fake.waitIdleOutcome = QueueDrain::Failed;
        QVERIFY(!gate.drain(fake));

        // The failed drain left the fence tracked; the next submit still waits
        // for the previous barrier instead of submitting on a signaled fence.
        fake.waitIdleOutcome = QueueDrain::Drained;
        QVERIFY(gate.submit(fake, record));
        QCOMPARE(fake.waitForFenceCalls, 1);
        QCOMPARE(gate.inFlight(), true);
        QCOMPARE(recordCalls, 2);
    }
};

QTEST_GUILESS_MAIN(TestDirectFenceGate)
#include "test_direct_fence_gate.moc"