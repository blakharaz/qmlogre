#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

/// Which side of a handover slot currently owns it.
///
/// The threaded overlay path (issue #33, measured in PLAN.md §7d; landing as #94) moves
/// the render control, its context and the readback onto one dedicated thread, and frames
/// cross to the scene thread through rotating slots - CPU buffers, and on the GL side the
/// pair of FBOs the producer rotates between. A slot has exactly one owner at a time; this
/// is that record, free of GL/thread types so the rules can be tested headless. The probe
/// this models failed twice from bookkeeping, not from the GPU: resetting a "last produced"
/// counter desynced the flow control and stalled at frame 59 of 60, and a stale slot index
/// made the consumer sample frame 7 while asking for frame 5.
enum class SlotPhase
{
    Free,      ///< nobody owns it; a producer may take it
    Producing, ///< the overlay thread is writing it; invisible to the consumer
    Published, ///< written, sequence stamped; waiting to be claimed
    Consuming, ///< the scene thread holds it (upload / attach in flight); producer must not touch
};

/// One slot's state, for diagnostics and tests.
struct SlotRecord
{
    int index{};
    std::uint64_t sequence{}; ///< the last sequence published into this slot (0 = never used)
    SlotPhase phase{SlotPhase::Free};
    std::uint64_t stamp{}; ///< stamp of the latest producer acquisition (0 = never)
};

/// A producer's claim on one slot, as handed out by acquireForWriting().
///
/// The index alone is not an identity: across a setSlotCount() rebuild, or after the slot
/// completed and was acquired again, the same index belongs to a different acquisition -
/// and a stale token could then abort or publish a buffer a newer producer is writing
/// (PR #95 review, third measured bug class of this shape). The stamp comes from a
/// program-wide counter, so it never repeats - not for a later acquisition of this
/// machine, not after rebuilding it by assignment, and never across two
/// ThreadedHandover instances whose tokens could otherwise collide.
struct AcquireToken
{
    int slot{};
    std::uint64_t stamp{};
};

/// A slot plus the frame it carries, as handed to the consumer.
///
/// Like the producer's token, the pair (slot, sequence) is not an identity on its own:
/// two fresh machines both hand out (0, 1), so a frame carried from one to the other -
/// or across a rebuild of the same one - could complete a claim it has nothing to do
/// with (PR #95 review, round 4). The stamp pins the frame to the acquisition that
/// published it, drawn from the same program-wide counter as the tokens.
struct HandoverFrame
{
    int slot{};
    std::uint64_t sequence{};
    std::uint64_t stamp{}; ///< the producer acquisition this frame was published by
};

/// Rotation + flow control for handover slots.
///
/// Rules, each learned from a measured failure mode:
/// - sequences are monotonic for the object's lifetime, including across a resize that
///   rebuilds the buffers (`setSlotCount` never rewinds the counter);
/// - a slot the consumer still holds (`Consuming`) or has not yet claimed (`Published`) is
///   not available to the producer, so "frames in flight" is the count of non-free slots,
///   not a pair of counters that can drift apart;
/// - every side of the handover acts with an identity it was handed: the producer with an
///   `AcquireToken` (stale tokens cannot publish or abort a slot re-acquired after a
///   rebuild or a completion), the consumer with the `HandoverFrame` from `claimNewest()`
///   (stale completions cannot free a newer claim). Both identities carry an acquisition
///   stamp from a program-wide atomic counter, so they cannot collide with another
///   machine's either; the machine itself is movable but not copyable - a copy would
///   duplicate live tokens.
/// The consumer takes the newest published frame and releases the older ones: with an
/// overlay, skipping ahead is correct, but a skipped slot must return to the free pool or
/// the producer starves after slotCount skips.
/// All slot-state access is synchronized by an internal mutex (issue #101): the lock makes
/// acquire/publish/abort and claim/complete safe concurrently, while the program-wide atomic
/// stamp counter only keeps identities unique across machines. The backend still calls this
/// from two threads (the GL worker and the scene thread), so the records themselves are
/// shared state, not just the stamps.
class ThreadedHandover
{
private:
    struct MoveState
    {
        std::vector<SlotRecord> records;
        std::uint64_t lastSequence;
        int dropped;
    };

    static MoveState takeMoveState(ThreadedHandover& other)
    {
        std::scoped_lock lock(other.mutex_);
        return MoveState{std::move(other.slots_), other.lastSequence_, other.dropped_};
    }

    explicit ThreadedHandover(MoveState state)
        : slots_(std::move(state.records)), lastSequence_(state.lastSequence), dropped_(state.dropped)
    {
    }

public:
    explicit ThreadedHandover(int slotCount = 2) : slots_(std::size_t(clampCount(slotCount)))
    {
        refreshIndexes();
    }

    /// The slot records and the mutex are RAII-managed, so there is no resource to
    /// release here; the body still participates in resource management by taking the
    /// slot mutex, so member destruction starts only after any critical section that
    /// was in flight at teardown time has finished (cpp:S3624, issue #101).
    ~ThreadedHandover()
    {
        std::scoped_lock lock(mutex_);
    }

    /// Not copyable: a copy would duplicate the `Producing` records - stamps included -
    /// and then accept the original's tokens. Moving relocates the machine instead, under
    /// both mutexes so a concurrent access on either side cannot observe a half-move.
    ThreadedHandover(const ThreadedHandover&) = delete;
    ThreadedHandover& operator=(const ThreadedHandover&) = delete;
    ThreadedHandover(ThreadedHandover&& other) noexcept : ThreadedHandover(takeMoveState(other))
    {
    }
    ThreadedHandover& operator=(ThreadedHandover&& other) noexcept
    {
        if (this == &other)
            return *this;
        std::scoped_lock lock(mutex_, other.mutex_);
        slots_ = std::move(other.slots_);
        lastSequence_ = other.lastSequence_;
        dropped_ = other.dropped_;
        return *this;
    }

    int slotCount() const
    {
        std::scoped_lock lock(mutex_);
        return int(slots_.size());
    }

    /// Rebuilds the rotation (a resize reallocates the buffers). Phases reset - the old
    /// buffers are gone - but the sequence counter deliberately does not: a consumer that
    /// compares sequences across the resize must not see a rewind. Call it while nothing is
    /// `Consuming` (or after discarding that slot's completion fence): a held slot simply
    /// disappears, and its later complete() is then a rejected no-op - as are any held
    /// AcquireTokens, whose stamps never repeat.
    void setSlotCount(int count)
    {
        std::scoped_lock lock(mutex_);
        slots_.assign(std::size_t(clampCount(count)), SlotRecord{});
        refreshIndexes();
    }

    SlotRecord slot(int index) const
    {
        std::scoped_lock lock(mutex_);
        if (index < 0 || std::size_t(index) >= slots_.size())
            return SlotRecord{index, 0, SlotPhase::Free};
        return slots_[std::size_t(index)];
    }

    std::uint64_t lastPublishedSequence() const
    {
        std::scoped_lock lock(mutex_);
        return lastSequence_;
    }

    /// Slots owned by somebody (`Published` + `Consuming`): the flow-control headroom is
    /// `slotCount() - inFlight()`.
    int inFlight() const
    {
        std::scoped_lock lock(mutex_);
        int busy = 0;
        for (const SlotRecord& s : slots_)
        {
            if (s.phase != SlotPhase::Free)
                ++busy;
        }
        return busy;
    }

    /// Published frames the consumer skipped over (never claimed). A diagnostic, not a
    /// correctness signal: skipping is the intended "newest wins" behaviour.
    int droppedFrames() const
    {
        std::scoped_lock lock(mutex_);
        return dropped_;
    }

    /// Take a slot to write into, or nullopt when every slot is busy - the producer then
    /// skips the frame rather than overwriting one still in flight. The token is the only
    /// way back: publish()/abort() accept nothing else for this slot.
    std::optional<AcquireToken> acquireForWriting()
    {
        std::scoped_lock lock(mutex_);
        for (SlotRecord& s : slots_)
        {
            if (s.phase == SlotPhase::Free)
            {
                s.phase = SlotPhase::Producing;
                s.stamp = nextStamp();
                return AcquireToken{s.index, s.stamp};
            }
        }
        return std::nullopt;
    }

    /// The write failed or became pointless (e.g. the window is hidden): give the slot back
    /// without publishing, so the sequence counter stays honest. Only the acquisition this
    /// token was handed out for can return it.
    bool abort(const AcquireToken& token)
    {
        std::scoped_lock lock(mutex_);
        if (token.slot < 0 || std::size_t(token.slot) >= slots_.size())
            return false;
        SlotRecord& s = slots_[std::size_t(token.slot)];
        if (s.phase != SlotPhase::Producing || s.stamp != token.stamp)
            return false;
        s.phase = SlotPhase::Free;
        return true;
    }

    /// Hand the written slot to the consumer with the next sequence. Only this exact
    /// acquisition can publish - a spent or foreign token (the stale-index bug class, on
    /// either side of a rebuild) is rejected and moves no counters.
    bool publish(const AcquireToken& token)
    {
        std::scoped_lock lock(mutex_);
        if (token.slot < 0 || std::size_t(token.slot) >= slots_.size())
            return false;
        SlotRecord& s = slots_[std::size_t(token.slot)];
        if (s.phase != SlotPhase::Producing || s.stamp != token.stamp)
            return false;
        s.sequence = ++lastSequence_;
        s.phase = SlotPhase::Published;
        return true;
    }

    /// Claim the newest published frame for the scene thread. Older published frames are
    /// released back to the free pool (and counted) - nobody will read them. The returned
    /// frame is the identity the consumer must hand back to complete().
    std::optional<HandoverFrame> claimNewest()
    {
        std::scoped_lock lock(mutex_);
        using enum SlotPhase;
        std::optional<SlotRecord*> newest;
        for (SlotRecord& s : slots_)
        {
            if (s.phase != Published)
                continue;
            if (!newest.has_value() || s.sequence > (*newest)->sequence)
                newest = &s;
        }
        if (!newest.has_value())
            return std::nullopt;
        for (SlotRecord& s : slots_)
        {
            if (s.phase == Published && &s != *newest)
            {
                s.phase = Free;
                ++dropped_;
            }
        }
        (*newest)->phase = Consuming;
        return HandoverFrame{(*newest)->index, (*newest)->sequence, (*newest)->stamp};
    }

    /// The consumer's GPU work for this frame is done (fence signalled / upload returned):
    /// the slot may be written again. Identity is the frame a claim handed out - slot,
    /// sequence and the acquisition stamp it was published under - so a late completion
    /// from an earlier generation of the same slot, one held across a setSlotCount()
    /// rebuild, or one carried in from another machine must not free the current holder;
    /// and a doubled notification is a no-op, not a state change.
    bool complete(const HandoverFrame& frame)
    {
        std::scoped_lock lock(mutex_);
        if (frame.slot < 0 || std::size_t(frame.slot) >= slots_.size())
            return false;
        SlotRecord& s = slots_[std::size_t(frame.slot)];
        if (s.phase != SlotPhase::Consuming || s.sequence != frame.sequence || s.stamp != frame.stamp)
            return false;
        s.phase = SlotPhase::Free;
        return true;
    }

private:
    static int clampCount(int count)
    {
        return count < 1 ? 1 : count;
    }

    /// Stamps are program-wide, not per-machine: tokens of one flow can never be mistaken
    /// for another's, and rebuilding a machine (assignment) cannot rewind the stamp space.
    /// The counter itself is shared across machines - acquisitions on separate machines
    /// from separate threads touch it - so it is atomic; the per-machine slot records are
    /// protected separately by `mutex_`.
    static std::uint64_t nextStamp()
    {
        static std::atomic<std::uint64_t> counter{0};
        return counter.fetch_add(1) + 1;
    }

    void refreshIndexes()
    {
        for (std::size_t i = 0; i < slots_.size(); ++i)
            slots_[i].index = int(i);
    }

    mutable std::mutex mutex_;
    std::vector<SlotRecord> slots_;
    std::uint64_t lastSequence_ = 0;
    int dropped_ = 0;
};
