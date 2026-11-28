#include "XcbSyncAck.h"

#include <QDebug>

#include <cstring>

// X11 last: Xlib leaks macros (FocusIn, None, Bool, Status, ...) that break
// everything else. Keep them confined to this file.
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/extensions/sync.h>
#include <xcb/xcb.h>
#include <xcb/xproto.h>

/// Shared Xlib connection for the ack helper (opened once, never closed; only
/// touched from the GUI thread inside the native event filter).
static Display* x11Display()
{
    static Display* dpy = XOpenDisplay(nullptr);
    return dpy;
}

/// Read the window's _NET_WM_SYNC_REQUEST_COUNTER property (the XID of the
/// XSync counter Qt created for it). 0 when absent.
static unsigned long long readSyncCounterXid(Display* dpy, unsigned winId)
{
    const auto prop = XInternAtom(dpy, "_NET_WM_SYNC_REQUEST_COUNTER", False);
    // Pure out-param of XGetWindowProperty; 0 (XA_NONE) as the seed because
    // XA_CARDINAL is a plain int macro and the variable must stay an Atom.
    Atom actualType = 0;
    int format = 0;
    unsigned long nitems = 0;
    unsigned long bytesAfter = 0;
    unsigned char* data = nullptr;
    if (const int err = XGetWindowProperty(dpy, winId, prop, 0, 2, False, XA_CARDINAL, &actualType, &format, &nitems,
                                           &bytesAfter, &data);
        err != Success || !data || nitems < 1)
    {
        if (data)
            XFree(data);
        return 0;
    }
    // Xlib hands format-32 results back as host-long-aligned words, so reading
    // element [0] as unsigned long is the canonical (and required) way to get
    // the property's value.
    const unsigned long long xid = reinterpret_cast<const unsigned long*>(data)[0]; // NOSONAR
    XFree(data);
    return xid;
}

XcbSyncAck::XcbSyncAck(unsigned winId) : mWinId(winId)
{
}

// message is an xcb_generic_event_t* by contract; the signature is fixed by
// Qt's QAbstractNativeEventFilter, so the void* there is not ours to type.
bool XcbSyncAck::nativeEventFilter(const QByteArray& eventType, void* message, qintptr*) // NOSONAR
{
    if (eventType != "xcb_generic_event_t")
        return false;

    auto* ev = static_cast<xcb_generic_event_t*>(message);
    if ((ev->response_type & 0x7f) != XCB_CLIENT_MESSAGE) // NOSONAR: response_type is a raw X protocol byte; masking
                                                          // the extended-event bit is the documented XCB idiom
        return false;

    // xcb_generic_event_t -> concrete event struct: required by the XCB API,
    // the response_type check above is what makes it safe.
    const auto* cm = reinterpret_cast<xcb_client_message_event_t*>(ev); // NOSONAR
    if (static const xcb_atom_t wmProtocolsAtom =
            []
        {
            Display* dpy = x11Display();
            return dpy ? static_cast<xcb_atom_t>(XInternAtom(dpy, "WM_PROTOCOLS", False)) : 0;
        }();
        cm->window != mWinId || cm->type != wmProtocolsAtom || cm->format != 32)
        return false;

    // _NET_WM_SYNC_REQUEST: data32[0] = _NET_WM_SYNC_REQUEST atom,
    // data32[1] = timestamp, data32[2..3] = requested counter value (lo, hi) -
    // the same layout QXcbWindow reads (`m_syncValue.lo = data32[2]`).
    // The value must be written *exactly*: KWin's SyncAlarmX11Filter acks only if
    // the alarm's counter_value equals what it sent, so a value polluted by the
    // timestamp fires the alarm but is rejected, and commits stay blocked until
    // KWin's 10 s timeout disables sync for the window (the "first drag stalls,
    // second works" bug).
    if (static const xcb_atom_t syncReqAtom =
            []
        {
            Display* dpy = x11Display();
            return dpy ? static_cast<xcb_atom_t>(XInternAtom(dpy, "_NET_WM_SYNC_REQUEST", False)) : 0;
        }();
        !syncReqAtom || cm->data.data32[0] != static_cast<uint32_t>(syncReqAtom))
        return false;

    // Set once by Qt when the window is created (QXcbWindow::create) and never
    // changed afterwards, so reading it on the first request is enough.
    if (!mCounter)
        mCounter = readSyncCounterXid(x11Display(), mWinId);
    if (!mCounter)
    {
        qWarning() << "XcbSyncAck: _NET_WM_SYNC_REQUEST without a counter property";
        return false;
    }

    Display* dpy = x11Display();
    XSyncValue val;
    val.lo = static_cast<int>(static_cast<unsigned int>(cm->data.data32[2]));
    val.hi = static_cast<int>(static_cast<unsigned int>(cm->data.data32[3]));
    XSyncSetCounter(dpy, static_cast<XSyncCounter>(mCounter), val);
    XFlush(dpy);

    return false; // not our event to consume: Qt still has to see it
}
