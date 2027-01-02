// The transactional fused GL readback upload (issue #104).
//
// QtGlBackend::readbackInto() used to read the FBO straight into the locked
// Ogre texture buffer and unlock() it unconditionally: a driver-rejected ES
// read published a mixture of new and stale rows, and a failed Ogre context
// activation still ran the unlock - the texture upload then happened without a
// usable context. HardwarePixelBuffer offers no way to cancel a publish, so the
// frame now lands in temporary CPU storage first, and the destination is
// locked, written and unlocked only after both the read and the activation
// succeeded (FusedReadback.h holds the ordering policy).
//
// Actual GL driver failure behaviour was not reproduced; this suite drives the
// policy with a fake destination that records every operation and keeps
// sentinel-filled "texture" memory, so "nothing partial got published" is
// observable rather than asserted on faith. The backend adapter itself
// (Ogre::HardwarePixelBuffer) needs a real render system and is covered by the
// smoke runs.
#include <QtTest>

#include "FusedReadback.h"

#include <QByteArray>

#include <algorithm>
#include <cstring>
#include <span>
#include <string>
#include <vector>

namespace
{
    constexpr int kWidth = 8;
    constexpr int kHeight = 4;
    constexpr unsigned char kSentinel = 0xA5;

    /// Writable view over a QByteArray, for the span-based helpers.
    std::span<unsigned char> mutableSpan(QByteArray& bytes)
    {
        return {reinterpret_cast<unsigned char*>(bytes.data()), std::size_t(bytes.size())};
    }

    /// Read-only view over a QByteArray, for the span-based helpers.
    std::span<const unsigned char> constSpan(const QByteArray& bytes)
    {
        return {reinterpret_cast<const unsigned char*>(bytes.constData()), std::size_t(bytes.size())};
    }

    /// Operation names recorded in order, so a failing assertion shows the whole
    /// sequence instead of a bare false.
    using Ops = std::vector<std::string>;

    /// Deterministic premultiplied-opaque frame: every pixel distinct, so a
    /// partial copy or a mixed-up row is detectable in the published bytes.
    QByteArray makeFrame(int width, int height)
    {
        QByteArray frame(size_t(width) * 4 * height, '\0');
        auto* bytes = reinterpret_cast<unsigned char*>(frame.data());
        for (int row = 0; row < height; ++row)
        {
            for (int col = 0; col < width; ++col)
            {
                unsigned char* px = bytes + (size_t(row) * width + col) * 4;
                px[0] = static_cast<unsigned char>(row);            // B
                px[1] = static_cast<unsigned char>(col * 8);        // G
                px[2] = static_cast<unsigned char>(row * 16 + col); // R
                px[3] = 0xFF;                                       // A, premultiplied opaque
            }
        }
        return frame;
    }

    /// A "texture" that is entirely sentinel, for the untouched-destination checks.
    QByteArray sentinelMemory(int bytes)
    {
        return QByteArray(size_t(bytes), kSentinel);
    }

    /// Fake IFusedDestination: records lock/write/unlock in `opsLog` and keeps
    /// the "texture" memory sentinel-filled, so anything published before the
    /// write stage - or written at all on a failed attempt - is visible in
    /// `memory`.
    class FakeDestination : public IFusedDestination
    {
    public:
        FakeDestination(int dstRowBytes, int height, Ops& ops)
            : memory(size_t(dstRowBytes) * height, kSentinel), opsLog(ops), rowBytes(dstRowBytes)
        {
        }

        bool lockFrame(int width, int height) override
        {
            opsLog.emplace_back("lock");
            ++lockCalls;
            lockedWidth = width;
            lockedHeight = height;
            return !lockFails;
        }

        bool writeFrame(std::span<const unsigned char> staging, int width, int height) override
        {
            opsLog.emplace_back("write");
            ++writeCalls;
            if (writeFails)
                return false;
            // The backend adapter copies through copyFrameRows(); the fake does
            // the same, so the published bytes are checkable.
            return copyFrameRows(mutableSpan(memory), size_t(rowBytes), staging, width, height);
        }

        void unlockFrame() override
        {
            opsLog.emplace_back("unlock");
            ++unlockCalls;
        }

        int lockCalls = 0;
        int writeCalls = 0;
        int unlockCalls = 0;
        int lockedWidth = 0;
        int lockedHeight = 0;
        bool lockFails = false;
        bool writeFails = false;
        QByteArray memory;
        Ops& opsLog;
        int rowBytes = 0;
    };

    /// The read/activate pair every attempt runs with: the read copies `frame`
    /// into the temporary storage and reports `*readOk`; the activation reports
    /// `*activateOk`. Both log into `ops`. A failing read writes one leading row
    /// of garbage first - the shape a rejected per-row ES read leaves behind.
    struct StageScript
    {
        const QByteArray* frame;
        Ops* ops;
        bool* readOk;
        bool* activateOk;

        auto read() const
        {
            return [this](std::span<unsigned char> dst)
            {
                ops->emplace_back("read");
                if (!*readOk)
                {
                    std::memset(dst.data(), 0x11, size_t(kWidth) * 4); // one row of garbage
                    return false;
                }
                std::memcpy(dst.data(), frame->constData(), size_t(frame->size()));
                return true;
            };
        }

        auto activate() const
        {
            return [this]
            {
                ops->emplace_back("activate");
                return *activateOk;
            };
        }
    };
} // namespace

class TestFusedReadback : public QObject
{
    Q_OBJECT

private slots:
    void successPublishesTheCompleteFrameAfterReadAndActivation() const
    {
        Ops ops;
        FakeDestination dest(kWidth * 4, kHeight, ops);
        QByteArray staging(size_t(kWidth) * 4 * kHeight, '\0');
        const QByteArray frame = makeFrame(kWidth, kHeight);
        bool readOk = true;
        bool activateOk = true;
        const StageScript script{&frame, &ops, &readOk, &activateOk};

        const FusedReadbackResult result =
            runFusedReadback(dest, mutableSpan(staging), kWidth, kHeight, script.read(), script.activate());

        QCOMPARE(result, FusedReadbackResult::Published);
        // The publish is last, and nothing touches the destination before both
        // the read and the activation succeeded.
        QCOMPARE(ops, (Ops{"read", "activate", "lock", "write", "unlock"}));
        QCOMPARE(dest.lockCalls, 1);
        QCOMPARE(dest.writeCalls, 1);
        QCOMPARE(dest.unlockCalls, 1);
        QCOMPARE(dest.lockedWidth, kWidth);
        QCOMPARE(dest.lockedHeight, kHeight);
        // The complete frame reached the "texture": every byte, sentinel gone.
        QCOMPARE(dest.memory, frame);
    }

    void aFailedReadPublishesNothingAndLeavesTheDestinationUntouched() const
    {
        Ops ops;
        FakeDestination dest(kWidth * 4, kHeight, ops);
        QByteArray staging(size_t(kWidth) * 4 * kHeight, kSentinel);
        const QByteArray frame = makeFrame(kWidth, kHeight);
        bool readOk = false; // the driver rejects the read
        bool activateOk = true;
        const StageScript script{&frame, &ops, &readOk, &activateOk};

        const FusedReadbackResult result =
            runFusedReadback(dest, mutableSpan(staging), kWidth, kHeight, script.read(), script.activate());

        QCOMPARE(result, FusedReadbackResult::ReadFailed);
        // The transaction stopped at the read: no activation, no destination op.
        QCOMPARE(ops, (Ops{"read"}));
        QCOMPARE(dest.lockCalls, 0);
        QCOMPARE(dest.writeCalls, 0);
        QCOMPARE(dest.unlockCalls, 0);
        // The "texture" still holds only the sentinel: no partial publish, even
        // though the temporary storage now carries one row of garbage.
        QCOMPARE(dest.memory, sentinelMemory(int(dest.memory.size())));
    }

    void aFailedActivationNeverTouchesOrUnlocksTheDestination() const
    {
        Ops ops;
        FakeDestination dest(kWidth * 4, kHeight, ops);
        QByteArray staging(size_t(kWidth) * 4 * kHeight, '\0');
        const QByteArray frame = makeFrame(kWidth, kHeight);
        bool readOk = true;
        bool activateOk = false; // no usable Ogre context
        const StageScript script{&frame, &ops, &readOk, &activateOk};

        const FusedReadbackResult result =
            runFusedReadback(dest, mutableSpan(staging), kWidth, kHeight, script.read(), script.activate());

        QCOMPARE(result, FusedReadbackResult::ActivateFailed);
        // The regression this issue is about: the old code ran unlock() anyway,
        // publishing (or attempting the upload) without a usable context.
        QCOMPARE(ops, (Ops{"read", "activate"}));
        QCOMPARE(dest.lockCalls, 0);
        QCOMPARE(dest.writeCalls, 0);
        QCOMPARE(dest.unlockCalls, 0);
        QCOMPARE(dest.memory, sentinelMemory(int(dest.memory.size())));
    }

    void aFailedLockUnlocksAgainButWritesNothing() const
    {
        Ops ops;
        FakeDestination dest(kWidth * 4, kHeight, ops);
        dest.lockFails = true;
        QByteArray staging(size_t(kWidth) * 4 * kHeight, '\0');
        const QByteArray frame = makeFrame(kWidth, kHeight);
        bool readOk = true;
        bool activateOk = true;
        const StageScript script{&frame, &ops, &readOk, &activateOk};

        const FusedReadbackResult result =
            runFusedReadback(dest, mutableSpan(staging), kWidth, kHeight, script.read(), script.activate());

        QCOMPARE(result, FusedReadbackResult::LockFailed);
        // The lock failure keeps the pre-existing backend behaviour: unlock()
        // runs to balance Ogre's lock accounting, but nothing is written and
        // the destination memory - and so the texture - stays untouched.
        QCOMPARE(ops, (Ops{"read", "activate", "lock", "unlock"}));
        QCOMPARE(dest.writeCalls, 0);
        QCOMPARE(dest.unlockCalls, 1);
        QCOMPARE(dest.memory, sentinelMemory(int(dest.memory.size())));
    }

    void aFailedReadIsRetryable() const
    {
        Ops ops;
        FakeDestination dest(kWidth * 4, kHeight, ops);
        QByteArray staging(size_t(kWidth) * 4 * kHeight, '\0');
        const QByteArray frame = makeFrame(kWidth, kHeight);
        bool readOk = false;
        bool activateOk = true;
        const StageScript script{&frame, &ops, &readOk, &activateOk};

        // Attempt 1: the read is rejected - nothing published, no lock opened.
        QCOMPARE(runFusedReadback(dest, mutableSpan(staging), kWidth, kHeight, script.read(), script.activate()),
                 FusedReadbackResult::ReadFailed);
        QCOMPARE(dest.writeCalls, 0);
        QCOMPARE(dest.unlockCalls, 0);

        // Attempt 2: the same transaction runs again from the read and publishes
        // the complete frame - the failure left no state behind.
        readOk = true;
        ops.clear();
        QCOMPARE(runFusedReadback(dest, mutableSpan(staging), kWidth, kHeight, script.read(), script.activate()),
                 FusedReadbackResult::Published);
        QCOMPARE(ops, (Ops{"read", "activate", "lock", "write", "unlock"}));
        QCOMPARE(dest.writeCalls, 1);
        QCOMPARE(dest.unlockCalls, 1);
        QCOMPARE(dest.memory, frame);
    }

    void aFailedActivationIsRetryable() const
    {
        Ops ops;
        FakeDestination dest(kWidth * 4, kHeight, ops);
        QByteArray staging(size_t(kWidth) * 4 * kHeight, '\0');
        const QByteArray frame = makeFrame(kWidth, kHeight);
        bool readOk = true;
        bool activateOk = false;
        const StageScript script{&frame, &ops, &readOk, &activateOk};

        // Attempt 1: no usable Ogre context - the destination stays untouched.
        QCOMPARE(runFusedReadback(dest, mutableSpan(staging), kWidth, kHeight, script.read(), script.activate()),
                 FusedReadbackResult::ActivateFailed);
        QCOMPARE(dest.lockCalls, 0);
        QCOMPARE(dest.writeCalls, 0);
        QCOMPARE(dest.unlockCalls, 0);

        // Attempt 2: the context is usable again; the frame publishes in full.
        activateOk = true;
        ops.clear();
        QCOMPARE(runFusedReadback(dest, mutableSpan(staging), kWidth, kHeight, script.read(), script.activate()),
                 FusedReadbackResult::Published);
        QCOMPARE(dest.writeCalls, 1);
        QCOMPARE(dest.unlockCalls, 1);
        QCOMPARE(dest.memory, frame);
    }

    void aFailedLockIsRetryable() const
    {
        Ops ops;
        FakeDestination dest(kWidth * 4, kHeight, ops);
        dest.lockFails = true;
        QByteArray staging(size_t(kWidth) * 4 * kHeight, '\0');
        const QByteArray frame = makeFrame(kWidth, kHeight);
        bool readOk = true;
        bool activateOk = true;
        const StageScript script{&frame, &ops, &readOk, &activateOk};

        // Attempt 1: the lock is refused; the balancing unlock published nothing.
        QCOMPARE(runFusedReadback(dest, mutableSpan(staging), kWidth, kHeight, script.read(), script.activate()),
                 FusedReadbackResult::LockFailed);
        QCOMPARE(dest.writeCalls, 0);

        // Attempt 2: the lock works; the frame publishes in full.
        dest.lockFails = false;
        ops.clear();
        QCOMPARE(runFusedReadback(dest, mutableSpan(staging), kWidth, kHeight, script.read(), script.activate()),
                 FusedReadbackResult::Published);
        QCOMPARE(dest.writeCalls, 1);
        QCOMPARE(dest.memory, frame);
    }

    void aFailedWriteUnlocksAgainButPublishesNothing() const
    {
        Ops ops;
        FakeDestination dest(kWidth * 4, kHeight, ops);
        dest.writeFails = true; // the destination rejects the frame before copying
        QByteArray staging(size_t(kWidth) * 4 * kHeight, '\0');
        const QByteArray frame = makeFrame(kWidth, kHeight);
        bool readOk = true;
        bool activateOk = true;
        const StageScript script{&frame, &ops, &readOk, &activateOk};

        const FusedReadbackResult result =
            runFusedReadback(dest, mutableSpan(staging), kWidth, kHeight, script.read(), script.activate());

        QCOMPARE(result, FusedReadbackResult::WriteFailed);
        // The refused write keeps the lock accounting balanced: unlock() runs,
        // nothing was copied and the "texture" stays sentinel-only.
        QCOMPARE(ops, (Ops{"read", "activate", "lock", "write", "unlock"}));
        QCOMPARE(dest.writeCalls, 1);
        QCOMPARE(dest.unlockCalls, 1);
        QCOMPARE(dest.memory, sentinelMemory(int(dest.memory.size())));
    }

    void copyFrameRowsStopsAtTheFrameWidthOnAWiderDestination() const
    {
        // The grow-only texture can be wider than the frame: every destination
        // row is dstRowBytes wide, the frame only width * 4 of it. The tail
        // bytes of each row must keep their content and no row may bleed into
        // the next - the pure copy helper, driven directly (the backend adapter
        // itself needs Ogre).
        const int dstRowBytes = (kWidth + 3) * 4;
        QByteArray dst(size_t(dstRowBytes) * kHeight, kSentinel);
        const QByteArray frame = makeFrame(kWidth, kHeight);

        QVERIFY(copyFrameRows(mutableSpan(dst), size_t(dstRowBytes), constSpan(frame), kWidth, kHeight));

        const auto* rows = reinterpret_cast<const unsigned char*>(dst.constData());
        const auto* frameRows = reinterpret_cast<const unsigned char*>(frame.constData());
        for (int row = 0; row < kHeight; ++row)
        {
            const unsigned char* dstRow = rows + size_t(row) * dstRowBytes;
            const unsigned char* srcRow = frameRows + size_t(row) * kWidth * 4;
            // The frame part matches byte for byte...
            QVERIFY(std::equal(srcRow, srcRow + size_t(kWidth) * 4, dstRow));
            // ...and the tail beyond the frame width is untouched.
            for (int b = kWidth * 4; b < dstRowBytes; ++b)
                QCOMPARE(dstRow[b], kSentinel);
        }
    }

    void copyFrameRowsRejectsRegionsThatDoNotFit() const
    {
        const QByteArray frame = makeFrame(kWidth, kHeight);
        const QByteArray before = sentinelMemory(int(size_t(kWidth) * 4 * kHeight));

        // Destination too small for the pitched frame: rejected, nothing written.
        QByteArray dst(kWidth * 4 * kHeight - 1, kSentinel);
        QVERIFY(!copyFrameRows(mutableSpan(dst), size_t(kWidth) * 4, constSpan(frame), kWidth, kHeight));
        QCOMPARE(dst, sentinelMemory(int(dst.size())));

        // Staging smaller than the tight frame: rejected, nothing written.
        QByteArray smallDst(size_t(kWidth) * 4 * kHeight, kSentinel);
        QByteArray smallStaging(size_t(kWidth) * 4 * kHeight - 1, '\0');
        QVERIFY(!copyFrameRows(mutableSpan(smallDst), size_t(kWidth) * 4, constSpan(smallStaging), kWidth, kHeight));
        QCOMPARE(smallDst, sentinelMemory(int(smallDst.size())));

        // Pitch narrower than one frame row would overlap rows.
        QByteArray pitched(size_t(kWidth) * 4 * kHeight, kSentinel);
        QVERIFY(!copyFrameRows(mutableSpan(pitched), size_t(kWidth) * 4 - 1, constSpan(frame), kWidth, kHeight));
        QCOMPARE(pitched, sentinelMemory(int(pitched.size())));

        // Negative dimensions are rejected, not wrapped.
        QVERIFY(!copyFrameRows(mutableSpan(pitched), size_t(kWidth) * 4, constSpan(frame), -1, kHeight));
        QVERIFY(!copyFrameRows(mutableSpan(pitched), size_t(kWidth) * 4, constSpan(frame), kWidth, -1));
        QCOMPARE(pitched, before);
    }
};

QTEST_GUILESS_MAIN(TestFusedReadback)
#include "test_fused_readback.moc"
