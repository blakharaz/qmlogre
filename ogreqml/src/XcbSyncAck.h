#pragma once

#include <QAbstractNativeEventFilter>

#include <cstdint>

/// The counter value a `_NET_WM_SYNC_REQUEST` ClientMessage asks for:
/// `data32[2..3]` = low, high half - the same layout QXcbWindow reads. The value
/// must be rebuilt *exactly*: KWin's SyncAlarmX11Filter acks only if the alarm's
/// counter equals what it sent, so a value polluted by `data32[1]` (the
/// timestamp) fires the alarm but is rejected (PLAN.md §14). Kept free of X11
/// types so the layout is unit tested headless (issue #3).
struct XcbSyncCounterValue
{
    int lo;
    int hi;
};

inline XcbSyncCounterValue syncCounterFromData32(const uint32_t data32[4])
{
    return {static_cast<int>(static_cast<unsigned int>(data32[2])),
            static_cast<int>(static_cast<unsigned int>(data32[3]))};
}

/// Answers the window manager's `_NET_WM_SYNC_REQUEST` during an interactive
/// resize.
///
/// Qt only advances a window's `_NET_WM_SYNC_REQUEST_COUNTER` from the QWidget
/// paint path, which a bare `QWindow` (what Bites creates) does not have. KWin
/// sends one sync request, applies one configure, and then stalls the rest of
/// the drag until that counter reaches the requested quantum. We set it
/// ourselves: on XWayland the surface is swapped atomically by the compositor,
/// so there is no tearing to wait for.
///
/// Status: implemented, but the first drag still stalls on this KWin version —
/// the counter is not what (or not all that) the WM waits for. Kept because it
/// is harmless and the follow-up investigation starts here (PLAN.md §14).
class XcbSyncAck : public QAbstractNativeEventFilter
{
public:
    explicit XcbSyncAck(unsigned winId);

    bool nativeEventFilter(const QByteArray& eventType, void* message, qintptr* result) override;

private:
    unsigned mWinId;
    unsigned long long mCounter = 0; // XID of the window's XSyncCounter, cached
};
