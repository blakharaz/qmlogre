#pragma once

#include <QAbstractNativeEventFilter>
#include <QByteArray>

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

/// The raw XCB response code for a ClientMessage (XCB_CLIENT_MESSAGE).
inline constexpr uint8_t xcbClientMessageResponseType = 33;

/// True when a Qt native event is an XCB ClientMessage. The high bit marks an
/// extended event and is masked off before the comparison (the documented XCB
/// idiom). Kept free of xcb types so the filter decision is unit tested headless.
inline bool isXcbClientMessageEvent(const QByteArray& eventType, uint8_t responseType)
{
    // NOSONAR: response_type is a raw X protocol byte; masking the extended-event
    // bit is the documented XCB idiom.
    return eventType == "xcb_generic_event_t" && (responseType & 0x7f) == xcbClientMessageResponseType;
}

/// A ClientMessage carrying WM_PROTOCOLS for this window with a 32-bit data
/// payload. A missing WM_PROTOCOLS atom (0) rejects every message.
inline bool isWmProtocolsClientMessage(uint32_t window, uint32_t targetWindow, uint32_t type, uint32_t wmProtocolsAtom,
                                       uint8_t format)
{
    return wmProtocolsAtom != 0 && window == targetWindow && type == wmProtocolsAtom && format == 32;
}

/// True when the message's first data word names `_NET_WM_SYNC_REQUEST`. A
/// missing atom (0) rejects even data32[0] == 0.
inline bool isSyncRequestAtomMessage(uint32_t firstDataWord, uint32_t syncRequestAtom)
{
    return syncRequestAtom != 0 && firstDataWord == syncRequestAtom;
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
