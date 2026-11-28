#pragma once

#include <QAbstractNativeEventFilter>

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
