// Slot bookkeeping for the threaded overlay handover (spike #33 -> #94).
//
// When the render control, its context and the readback move to one dedicated thread, the
// frame crosses to the scene thread through rotating slots - CPU buffers, and on the GL
// side the two rotating FBOs the producer draws into. The probe that measured this shape
// stalled at frame 59 of 60 and once sampled frame 7 while asking for frame 5, because its
// "in flight" counters were reset instead of monotonic and a slot could be taken while the
// consumer still owned it. This class is those two rules made explicit; the GL objects
// themselves are not testable without a GPU, so the rotation is.
#include <QtTest>

#include <optional>

#include "ThreadedHandover.h"

class TestThreadedHandover : public QObject
{
    Q_OBJECT

private slots:
    void startsAllFree()
    {
        ThreadedHandover flow(2);
        QCOMPARE(flow.slotCount(), 2);
        for (int i = 0; i < flow.slotCount(); ++i)
            QCOMPARE(int(flow.slot(i).phase), int(SlotPhase::Free));
        QCOMPARE(flow.lastPublishedSequence(), std::uint64_t(0));
        QCOMPARE(flow.inFlight(), 0);
        QVERIFY(!flow.claimNewest().has_value());
    }

    void acquireSkipsBusySlots()
    {
        ThreadedHandover flow(2);
        const auto first = flow.acquireForWriting();
        QVERIFY(first.has_value());
        QCOMPARE(int(flow.slot(*first).phase), int(SlotPhase::Producing));
        // The other slot is still free, so a second producer (the FBO rotation has the same
        // shape) gets a different index.
        QVERIFY(flow.acquireForWriting().value() != *first);
        // Both busy: nothing left to write into.
        QVERIFY(!flow.acquireForWriting().has_value());
    }

    void publishingIsMonotonic()
    {
        ThreadedHandover flow(2);
        const auto s = flow.acquireForWriting();
        QVERIFY(flow.publish(*s));
        QCOMPARE(flow.lastPublishedSequence(), std::uint64_t(1));
        const auto again = flow.acquireForWriting();
        QVERIFY(again.has_value());
        QVERIFY(flow.publish(*again));
        QCOMPARE(flow.lastPublishedSequence(), std::uint64_t(2));
        // Re-publishing an idle slot must not move the counter: the probe's stall came from
        // exactly this kind of bookkeeping desync.
        QVERIFY(!flow.publish(*s));
        QCOMPARE(flow.lastPublishedSequence(), std::uint64_t(2));
    }

    void claimTakesTheNewest()
    {
        ThreadedHandover flow(3);
        const int a = *flow.acquireForWriting();
        flow.publish(a);
        const int b = *flow.acquireForWriting();
        flow.publish(b);
        const auto claimed = flow.claimNewest();
        QVERIFY(claimed.has_value());
        QCOMPARE(claimed->slot, b);
        QCOMPARE(claimed->sequence, std::uint64_t(2));
        QCOMPARE(int(flow.slot(b).phase), int(SlotPhase::Consuming));
        // The skipped frame is released, not stranded: a Published slot nobody claims must
        // come back to the free pool, or the producer stalls after slotCount skips.
        QCOMPARE(int(flow.slot(a).phase), int(SlotPhase::Free));
        QCOMPARE(flow.droppedFrames(), 1);
    }

    void inflightBlocksTheProducer()
    {
        ThreadedHandover flow(2);
        const int a = *flow.acquireForWriting();
        flow.publish(a);
        const int b = *flow.acquireForWriting();
        flow.publish(b);
        // Both published, nobody consumed: flow control holds the producer.
        QVERIFY(!flow.acquireForWriting().has_value());
        QCOMPARE(flow.inFlight(), 2);
        const auto claimed = flow.claimNewest();
        QVERIFY(claimed.has_value());
        flow.complete(claimed->slot);
        QCOMPARE(int(flow.slot(claimed->slot).phase), int(SlotPhase::Free));
        // The other slot was dropped by that claim, so both are available again.
        QVERIFY(flow.acquireForWriting().has_value());
    }

    void completingNeedsAConsumingSlot()
    {
        ThreadedHandover flow(2);
        const int a = *flow.acquireForWriting();
        // Not published, not claimed: the consumer's completion must not touch it.
        QVERIFY(!flow.complete(a));
        flow.publish(a);
        QVERIFY(!flow.complete(a));
        const auto claimed = flow.claimNewest();
        QVERIFY(claimed.has_value());
        QVERIFY(flow.complete(a));
        // A repeated completion (the fence callback firing twice) is not a state change.
        QVERIFY(!flow.complete(a));
        QCOMPARE(int(flow.slot(a).phase), int(SlotPhase::Free));
    }

    void abortReturnsTheSlotUnused()
    {
        ThreadedHandover flow(2);
        const int a = *flow.acquireForWriting();
        QVERIFY(flow.abort(a));
        QCOMPARE(int(flow.slot(a).phase), int(SlotPhase::Free));
        // Nothing was published, so the sequence did not move and the slot is reusable.
        QCOMPARE(flow.lastPublishedSequence(), std::uint64_t(0));
        QVERIFY((*flow.acquireForWriting()) == a);
    }

    void resizeKeepsSequencesMonotonic()
    {
        ThreadedHandover flow(2);
        flow.publish(*flow.acquireForWriting());
        QCOMPARE(flow.lastPublishedSequence(), std::uint64_t(1));
        // A resize rebuilds the buffers mid-stream. Counters must not restart (the probe's
        // -1 reset is the bug this prevents) and no slot may stay busy.
        flow.setSlotCount(3);
        QCOMPARE(flow.slotCount(), 3);
        QCOMPARE(flow.lastPublishedSequence(), std::uint64_t(1));
        QCOMPARE(flow.inFlight(), 0);
        const int a = *flow.acquireForWriting();
        flow.publish(a);
        QCOMPARE(flow.lastPublishedSequence(), std::uint64_t(2));
    }

    void unknownSlotsAreRejected()
    {
        ThreadedHandover flow(2);
        QVERIFY(!flow.publish(-1));
        QVERIFY(!flow.publish(2));
        QVERIFY(!flow.complete(7));
        QVERIFY(!flow.abort(999));
        QCOMPARE(flow.lastPublishedSequence(), std::uint64_t(0));
    }

    void oneSlotStillWorks()
    {
        // Degenerate rotation (latency-first configurations): publish and consume the same
        // single slot, one frame at a time.
        ThreadedHandover flow(1);
        const int a = *flow.acquireForWriting();
        QVERIFY(!flow.acquireForWriting().has_value());
        flow.publish(a);
        QVERIFY(!flow.acquireForWriting().has_value());
        const auto claimed = flow.claimNewest();
        QVERIFY(claimed.has_value());
        QVERIFY(flow.complete(a));
        QVERIFY((*flow.acquireForWriting()) == a);
    }
};

QTEST_APPLESS_MAIN(TestThreadedHandover)
#include "test_threaded_handover.moc"
