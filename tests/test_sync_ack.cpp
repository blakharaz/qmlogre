// The _NET_WM_SYNC_REQUEST counter layout (issue #3): the exact-value rule that
// PLAN.md §14 measured - KWin's alarm only fires for the value it sent, and the
// first fix attempt polluted the counter with the timestamp.
#include <QtTest>

#include <array>

#include "XcbSyncAck.h"

class TestSyncAckParse : public QObject
{
    Q_OBJECT

private slots:
    void counterIsData32TwoAndThree() const
    {
        // QXcbWindow reads m_syncValue.lo = data32[2] - same layout here.
        const std::array<uint32_t, 4> data32{0x167u /*_NET_WM_SYNC_REQUEST*/, 0xdeadbeefu /*timestamp*/, 0x12345678u,
                                             0x00000000u};
        const XcbSyncCounterValue value = syncCounterFromData32(data32.data());
        QCOMPARE(value.lo, 0x12345678);
        QCOMPARE(value.hi, 0);
    }

    void counterKeepsBothHalvesOfThe64BitValue() const
    {
        const std::array<uint32_t, 4> data32{0x167u, 0xdeadbeefu, 0xffffffffu, 0x00000002u};
        const XcbSyncCounterValue value = syncCounterFromData32(data32.data());
        // XSyncValue is two signed halves: 0xffffffff must arrive as lo = -1
        // (an unsigned-int -> int conversion, never a sign-extended mess).
        QCOMPARE(value.lo, -1);
        QCOMPARE(value.hi, 2);
        const qint64 whole = (qint64(quint32(value.hi)) << 32) | quint32(value.lo);
        QCOMPARE(whole, qint64(0x2ffffffffll));
    }

    void timestampNeverLeaksIntoTheCounter() const
    {
        // The §14 bug: acking with a value that mixed in data32[1] fired the
        // alarm but was rejected, stalling commits for 10 s. Two requests with
        // different timestamps but one counter must parse identically.
        const std::array<uint32_t, 4> first{0x167u, 0x00000001u, 0x00000000u, 0x00000000u};
        const std::array<uint32_t, 4> second{0x167u, 0x00000002u, 0x00000000u, 0x00000000u};
        const std::array<uint32_t, 4> third{0x167u, 0xffffffffu, 0x00000000u, 0x00000000u};
        const XcbSyncCounterValue a = syncCounterFromData32(first.data());
        const XcbSyncCounterValue b = syncCounterFromData32(second.data());
        const XcbSyncCounterValue c = syncCounterFromData32(third.data());
        QCOMPARE(a.lo, b.lo);
        QCOMPARE(a.hi, b.hi);
        QCOMPARE(a.lo, c.lo);
        QCOMPARE(a.hi, c.hi);
    }
};

QTEST_APPLESS_MAIN(TestSyncAckParse)
#include "test_sync_ack.moc"
