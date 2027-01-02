// Slot bookkeeping for the threaded overlay handover (spike #33 -> #94).
//
// When the render control, its context and the readback move to one dedicated thread, the
// frame crosses to the scene thread through rotating slots - CPU buffers, and on the GL
// side the two rotating FBOs the producer draws into. The probe that measured this shape
// stalled at frame 59 of 60 and once sampled frame 7 while asking for frame 5, because its
// "in flight" counters were reset instead of monotonic and a slot could be taken while the
// consumer still owned it. This class is those rules made explicit: identity on every side
// of the handover (an acquisition token for the producer, a (slot, sequence) frame for the
// completion), and sequences that never rewind. The GL objects themselves are not testable
// without a GPU, so the rotation is.
#include <QtTest>

#include <algorithm>
#include <atomic>
#include <optional>
#include <thread>
#include <type_traits>
#include <vector>

#include "ThreadedHandover.h"

namespace
{
    constexpr int kHandoverFrames = 10000;

    void produceHandoverFrames(ThreadedHandover& flow, std::atomic<bool>& producerDone, std::atomic<int>& failures,
                               std::atomic<int>& published)
    {
        for (int i = 0; i < kHandoverFrames; ++i)
        {
            std::optional<AcquireToken> token;
            while (!(token = flow.acquireForWriting()).has_value())
                std::this_thread::yield();
            if (const SlotRecord record = flow.slot(token->slot);
                record.phase != SlotPhase::Producing || record.stamp != token->stamp)
            {
                ++failures;
            }
            // Mix in aborts so the producer exercises both return paths while the
            // consumer is actively scanning the same slots.
            if (i % 64 == 0)
            {
                if (!flow.abort(*token))
                    ++failures;
            }
            else if (flow.publish(*token))
            {
                ++published;
            }
            else
            {
                ++failures;
            }
        }
        producerDone.store(true);
    }

    void consumeHandoverFrames(ThreadedHandover& flow, const std::atomic<bool>& producerDone,
                               std::atomic<int>& failures, std::atomic<int>& completed)
    {
        std::uint64_t lastSequence = 0;
        while (true)
        {
            auto frame = flow.claimNewest();
            if (!frame)
            {
                if (!producerDone.load())
                {
                    std::this_thread::yield();
                    continue;
                }
                // Re-check after observing producerDone: the last publish may have
                // landed between the first claim and the flag load.
                frame = flow.claimNewest();
                if (!frame)
                    break;
            }
            if (frame->sequence <= lastSequence)
                ++failures;
            lastSequence = frame->sequence;
            if (flow.complete(*frame))
                ++completed;
            else
                ++failures;
        }
    }
} // namespace

class TestThreadedHandover : public QObject
{
    Q_OBJECT

private slots:
    void startsAllFree() const
    {
        ThreadedHandover flow(2);
        QCOMPARE(flow.slotCount(), 2);
        for (int i = 0; i < flow.slotCount(); ++i)
            QCOMPARE(int(flow.slot(i).phase), int(SlotPhase::Free));
        QCOMPARE(flow.lastPublishedSequence(), std::uint64_t(0));
        QCOMPARE(flow.inFlight(), 0);
        QVERIFY(!flow.claimNewest().has_value());
    }

    void acquireSkipsBusySlots() const
    {
        ThreadedHandover flow(2);
        const auto first = flow.acquireForWriting();
        QVERIFY(first.has_value());
        QCOMPARE(int(flow.slot(first->slot).phase), int(SlotPhase::Producing));
        // The other slot is still free, so a second producer (the FBO rotation has the same
        // shape) gets a different index.
        QVERIFY(flow.acquireForWriting()->slot != first->slot);
        // Both busy: nothing left to write into.
        QVERIFY(!flow.acquireForWriting().has_value());
    }

    void publishingIsMonotonic() const
    {
        ThreadedHandover flow(2);
        const auto s = flow.acquireForWriting();
        QVERIFY(flow.publish(*s));
        QCOMPARE(flow.lastPublishedSequence(), std::uint64_t(1));
        const auto again = flow.acquireForWriting();
        QVERIFY(again.has_value());
        QVERIFY(flow.publish(*again));
        QCOMPARE(flow.lastPublishedSequence(), std::uint64_t(2));
        // Re-publishing with a spent token must not move the counter: the probe's stall came
        // from exactly this kind of bookkeeping desync.
        QVERIFY(!flow.publish(*s));
        QCOMPARE(flow.lastPublishedSequence(), std::uint64_t(2));
    }

    void claimTakesTheNewest() const
    {
        ThreadedHandover flow(3);
        const auto a = *flow.acquireForWriting();
        flow.publish(a);
        const auto b = *flow.acquireForWriting();
        flow.publish(b);
        const auto claimed = flow.claimNewest();
        QVERIFY(claimed.has_value());
        QCOMPARE(claimed->slot, b.slot);
        QCOMPARE(claimed->sequence, std::uint64_t(2));
        QCOMPARE(int(flow.slot(b.slot).phase), int(SlotPhase::Consuming));
        // The skipped frame is released, not stranded: a Published slot nobody claims must
        // come back to the free pool, or the producer stalls after slotCount skips.
        QCOMPARE(int(flow.slot(a.slot).phase), int(SlotPhase::Free));
        QCOMPARE(flow.droppedFrames(), 1);
    }

    void inflightBlocksTheProducer() const
    {
        ThreadedHandover flow(2);
        const auto a = *flow.acquireForWriting();
        flow.publish(a);
        const auto b = *flow.acquireForWriting();
        flow.publish(b);
        // Both published, nobody consumed: flow control holds the producer.
        QVERIFY(!flow.acquireForWriting().has_value());
        QCOMPARE(flow.inFlight(), 2);
        const auto claimed = flow.claimNewest();
        QVERIFY(claimed.has_value());
        flow.complete(*claimed);
        QCOMPARE(int(flow.slot(claimed->slot).phase), int(SlotPhase::Free));
        // The other slot was dropped by that claim, so both are available again.
        QVERIFY(flow.acquireForWriting().has_value());
    }

    void completingNeedsAConsumingSlot() const
    {
        ThreadedHandover flow(2);
        const auto a = *flow.acquireForWriting();
        // Not published, not claimed: the consumer's completion must not touch it.
        QVERIFY(!flow.complete(HandoverFrame{a.slot, 0}));
        flow.publish(a);
        // Published but never claimed, and a completion naming the wrong sequence: rejected.
        QVERIFY(!flow.complete(HandoverFrame{a.slot, 0}));
        QVERIFY(!flow.complete(HandoverFrame{a.slot, 99}));
        const auto claimed = flow.claimNewest();
        QVERIFY(claimed.has_value());
        QVERIFY(flow.complete(*claimed));
        // A repeated completion (the fence callback firing twice) is not a state change.
        QVERIFY(!flow.complete(*claimed));
        QCOMPARE(int(flow.slot(a.slot).phase), int(SlotPhase::Free));
    }

    void staleCompletionCannotFreeANewerClaim() const
    {
        // One slot, two generations: a late completion for the first claim must not free the
        // slot the second claim still holds - identity is (slot, sequence), not the slot.
        ThreadedHandover flow(1);
        const auto a = *flow.acquireForWriting();
        flow.publish(a);
        const auto first = flow.claimNewest();
        QVERIFY(first.has_value());
        QVERIFY(flow.complete(*first));
        const auto again = *flow.acquireForWriting();
        flow.publish(again);
        const auto second = flow.claimNewest();
        QVERIFY(second.has_value());
        QVERIFY(second->sequence > first->sequence);
        QVERIFY(!flow.complete(*first));
        QCOMPARE(int(flow.slot(a.slot).phase), int(SlotPhase::Consuming));
        QVERIFY(flow.complete(*second));
    }

    void staleAcquisitionCannotTouchAReusedSlot() const
    {
        // A producer's token held across a setSlotCount rebuild must not abort or publish
        // the same index once a new producer acquired it: the token is bound to one
        // acquisition, not to the index.
        ThreadedHandover flow(2);
        const auto stale = *flow.acquireForWriting();
        flow.setSlotCount(3);
        const auto fresh = *flow.acquireForWriting();
        QCOMPARE(fresh.slot, stale.slot);
        QVERIFY(!flow.abort(stale));
        QVERIFY(!flow.publish(stale));
        QCOMPARE(int(flow.slot(fresh.slot).phase), int(SlotPhase::Producing));
        QCOMPARE(flow.lastPublishedSequence(), std::uint64_t(0));
        QVERIFY(flow.publish(fresh));
    }

    void tokensCannotCrossBetweenFlows() const
    {
        // Two rotations side by side: tokens carry flow identity too, so a token from one
        // machine can never publish or abort another's slot, even where (slot, stamp)
        // would otherwise collide.
        ThreadedHandover a(2);
        ThreadedHandover b(2);
        const auto ta = *a.acquireForWriting();
        const auto tb = *b.acquireForWriting();
        QVERIFY(!b.publish(ta));
        QVERIFY(!b.abort(ta));
        QVERIFY(!a.publish(tb));
        QVERIFY(!a.abort(tb));
        QCOMPARE(int(b.slot(tb.slot).phase), int(SlotPhase::Producing));
        QCOMPARE(b.lastPublishedSequence(), std::uint64_t(0));
        QVERIFY(b.publish(tb));
    }

    void assignmentCannotReviveTokens() const
    {
        // Rebuilding the machine by assignment must not rewind the stamp space: an old
        // token may not match a fresh flow's acquisition.
        ThreadedHandover flow(1);
        const auto stale = *flow.acquireForWriting();
        flow = ThreadedHandover(1);
        const auto fresh = *flow.acquireForWriting();
        QCOMPARE(fresh.slot, stale.slot);
        QVERIFY(!flow.publish(stale));
        QVERIFY(!flow.abort(stale));
        QCOMPARE(int(flow.slot(fresh.slot).phase), int(SlotPhase::Producing));
        QVERIFY(flow.publish(fresh));
    }

    void staleAcquisitionCannotTouchAPriorSlotsReuse() const
    {
        // Same rotation, no rebuild: a token from an earlier acquisition of the slot is
        // inert once the slot was completed and acquired again.
        ThreadedHandover flow(1);
        const auto first = *flow.acquireForWriting();
        QVERIFY(flow.publish(first));
        const auto claimed = *flow.claimNewest();
        QVERIFY(flow.complete(claimed));
        const auto second = *flow.acquireForWriting();
        QCOMPARE(second.slot, first.slot);
        QVERIFY(!flow.publish(first));
        QVERIFY(!flow.abort(first));
        QCOMPARE(int(flow.slot(second.slot).phase), int(SlotPhase::Producing));
        QVERIFY(flow.publish(second));
    }

    void copiesAreForbiddenAndMovesWork() const
    {
        // A copy would duplicate the machine with its live `Producing` records - stamps
        // included - so the copy would accept the original's tokens (PR #95 review, round
        // 4). Moving relocates the machine instead of duplicating its acquisitions.
        static_assert(!std::is_copy_constructible_v<ThreadedHandover>);
        static_assert(!std::is_copy_assignable_v<ThreadedHandover>);
        static_assert(std::is_move_constructible_v<ThreadedHandover>);
        static_assert(std::is_move_assignable_v<ThreadedHandover>);
        ThreadedHandover source(2);
        const ThreadedHandover moved(std::move(source));
        QCOMPARE(moved.slotCount(), 2);
    }

    void framesCannotCrossBetweenFlows() const
    {
        // Two one-slot flows both hand out the frame (0, 1): completion identity has to
        // carry the acquisition as well, or completing A's frame on B releases B's current
        // claim (PR #95 review, round 4).
        ThreadedHandover a(1);
        ThreadedHandover b(1);
        QVERIFY(a.publish(*a.acquireForWriting()));
        const auto fromA = *a.claimNewest();
        QVERIFY(b.publish(*b.acquireForWriting()));
        const auto onB = *b.claimNewest();
        QCOMPARE(fromA.slot, onB.slot);
        QCOMPARE(fromA.sequence, onB.sequence);
        QVERIFY(!b.complete(fromA));
        QCOMPARE(int(b.slot(onB.slot).phase), int(SlotPhase::Consuming));
        QVERIFY(b.complete(onB));
    }

    void frameHeldAcrossAssignmentCannotComplete() const
    {
        // The same collision through assignment: a fresh machine re-issues (0, 1), and a
        // frame retained from before the assignment must not complete the new claim.
        ThreadedHandover flow(1);
        QVERIFY(flow.publish(*flow.acquireForWriting()));
        const auto stale = *flow.claimNewest();
        flow = ThreadedHandover(1);
        QVERIFY(flow.publish(*flow.acquireForWriting()));
        const auto fresh = *flow.claimNewest();
        QCOMPARE(stale.slot, fresh.slot);
        QCOMPARE(stale.sequence, fresh.sequence);
        QVERIFY(!flow.complete(stale));
        QCOMPARE(int(flow.slot(fresh.slot).phase), int(SlotPhase::Consuming));
        QVERIFY(flow.complete(fresh));
    }

    void stampUniquenessAcrossThreads() const
    {
        // The stamp counter is program-wide (tokens of different machines must never
        // collide), so acquisitions on separate machines from separate threads touch
        // shared state - it must be unique even under contention (PR #95 review, round 4).
        constexpr int perThread = 40000;
        const auto hammer = [](std::vector<std::uint64_t>& seen)
        {
            ThreadedHandover flow(1);
            for (int i = 0; i < perThread; ++i)
            {
                const auto token = *flow.acquireForWriting();
                seen.push_back(token.stamp);
                flow.abort(token);
            }
        };
        std::vector<std::uint64_t> first;
        std::vector<std::uint64_t> second;
        first.reserve(perThread);
        second.reserve(perThread);
        std::jthread one(hammer, std::ref(first));
        std::jthread two(hammer, std::ref(second));
        one.join();
        two.join();
        std::vector<std::uint64_t> all;
        all.reserve(first.size() + second.size());
        all.insert(all.end(), first.begin(), first.end());
        all.insert(all.end(), second.begin(), second.end());
        std::ranges::sort(all);
        QVERIFY(std::ranges::adjacent_find(all) == all.end());
    }

    void concurrentProducerConsumerKeepsSlotsExclusive() const
    {
        // The real threaded overlay hands slots from the GL worker (producer) to
        // the scene thread (consumer): acquire/publish/abort and claim/complete run
        // on different threads against one machine. The stamp counter is atomic,
        // but the slot records are shared state - TSan must see synchronization
        // around them (issue #101), and ownership must stay exclusive under the
        // interleaving.
        ThreadedHandover flow(2);
        std::atomic<bool> producerDone{false};
        std::atomic<int> failures{0};
        std::atomic<int> published{0};
        std::atomic<int> completed{0};

        std::jthread producer([&flow, &producerDone, &failures, &published]
                              { produceHandoverFrames(flow, producerDone, failures, published); });
        std::jthread consumer([&flow, &producerDone, &failures, &completed]
                              { consumeHandoverFrames(flow, producerDone, failures, completed); });
        producer.join();
        consumer.join();

        QCOMPARE(failures.load(), 0);
        QCOMPARE(flow.inFlight(), 0);
        QCOMPARE(flow.lastPublishedSequence(), std::uint64_t(published.load()));
        QCOMPARE(flow.droppedFrames(), published.load() - completed.load());
    }

    void abortReturnsTheSlotUnused() const
    {
        ThreadedHandover flow(2);
        const auto a = *flow.acquireForWriting();
        QVERIFY(flow.abort(a));
        QCOMPARE(int(flow.slot(a.slot).phase), int(SlotPhase::Free));
        // Nothing was published, so the sequence did not move and the slot is reusable.
        QCOMPARE(flow.lastPublishedSequence(), std::uint64_t(0));
        const auto again = flow.acquireForWriting();
        QVERIFY(again.has_value() && again->slot == a.slot);
    }

    void resizeKeepsSequencesMonotonic() const
    {
        ThreadedHandover flow(2);
        QVERIFY(flow.publish(*flow.acquireForWriting()));
        QCOMPARE(flow.lastPublishedSequence(), std::uint64_t(1));
        // A resize rebuilds the buffers mid-stream. Counters must not restart (the probe's
        // -1 reset is the bug this prevents) and no slot may stay busy.
        flow.setSlotCount(3);
        QCOMPARE(flow.slotCount(), 3);
        QCOMPARE(flow.lastPublishedSequence(), std::uint64_t(1));
        QCOMPARE(flow.inFlight(), 0);
        const auto a = *flow.acquireForWriting();
        QVERIFY(flow.publish(a));
        QCOMPARE(flow.lastPublishedSequence(), std::uint64_t(2));
    }

    void completionDoesNotSurviveResize() const
    {
        ThreadedHandover flow(2);
        const auto a = *flow.acquireForWriting();
        flow.publish(a);
        const auto claimed = flow.claimNewest();
        QVERIFY(claimed.has_value());
        flow.setSlotCount(3);
        QVERIFY(!flow.complete(*claimed));
        // And still inert once the rebuilt rotation hands out and publishes a slot again.
        const auto b = *flow.acquireForWriting();
        flow.publish(b);
        const auto next = flow.claimNewest();
        QVERIFY(next.has_value());
        QVERIFY(!flow.complete(*claimed));
        QCOMPARE(int(flow.slot(b.slot).phase), int(SlotPhase::Consuming));
    }

    void unknownSlotsAreRejected() const
    {
        ThreadedHandover flow(2);
        QVERIFY(!flow.publish(AcquireToken{-1, 1}));
        QVERIFY(!flow.publish(AcquireToken{2, 1}));
        QVERIFY(!flow.complete(HandoverFrame{7, 1}));
        QVERIFY(!flow.abort(AcquireToken{999, 1}));
        // A real index with a stamp nobody handed out is rejected too.
        QVERIFY(!flow.publish(AcquireToken{0, 12345}));
        QCOMPARE(flow.lastPublishedSequence(), std::uint64_t(0));
    }

    void oneSlotStillWorks() const
    {
        // Degenerate rotation (latency-first configurations): publish and consume the same
        // single slot, one frame at a time.
        ThreadedHandover flow(1);
        const auto a = *flow.acquireForWriting();
        QVERIFY(!flow.acquireForWriting().has_value());
        flow.publish(a);
        QVERIFY(!flow.acquireForWriting().has_value());
        const auto claimed = flow.claimNewest();
        QVERIFY(claimed.has_value());
        QVERIFY(flow.complete(*claimed));
        const auto again = flow.acquireForWriting();
        QVERIFY(again.has_value() && again->slot == a.slot);
    }
};

QTEST_APPLESS_MAIN(TestThreadedHandover)
#include "test_threaded_handover.moc"
