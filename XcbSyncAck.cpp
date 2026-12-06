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
    Atom prop = XInternAtom(dpy, "_NET_WM_SYNC_REQUEST_COUNTER", False);
    Atom actualType = XA_CARDINAL;
    int format = 0;
    unsigned long nitems = 0, bytesAfter = 0;
    unsigned char* data = nullptr;
    const int err = XGetWindowProperty(dpy, winId, prop, 0, 2, False, XA_CARDINAL, &actualType, &format, &nitems,
                                       &bytesAfter, &data);
    if (err != Success || !data || nitems < 1)
    {
        if (data)
            XFree(data);
        return 0;
    }
    const unsigned long long xid = reinterpret_cast<const unsigned long*>(data)[0];
    XFree(data);
    return xid;
}

XcbSyncAck::XcbSyncAck(unsigned winId) : mWinId(winId)
{
}

bool XcbSyncAck::nativeEventFilter(const QByteArray& eventType, void* message, qintptr*)
{
    if (eventType != "xcb_generic_event_t")
        return false;

    auto* ev = static_cast<xcb_generic_event_t*>(message);
    if ((ev->response_type & 0x7f) != XCB_CLIENT_MESSAGE)
        return false;

    auto* cm = reinterpret_cast<xcb_client_message_event_t*>(ev);
    static const xcb_atom_t wmProtocolsAtom = []
    {
        Display* dpy = x11Display();
        return dpy ? static_cast<xcb_atom_t>(XInternAtom(dpy, "WM_PROTOCOLS", False)) : 0;
    }();
    if (cm->window != mWinId || cm->type != wmProtocolsAtom || cm->format != 32)
        return false;

    // _NET_WM_SYNC_REQUEST: data32[0] = _NET_WM_SYNC_REQUEST atom,
    // data32[1..2] = requested counter value (64-bit, big-endian halves).
    static const xcb_atom_t syncReqAtom = []
    {
        Display* dpy = x11Display();
        return dpy ? static_cast<xcb_atom_t>(XInternAtom(dpy, "_NET_WM_SYNC_REQUEST", False)) : 0;
    }();
    if (!syncReqAtom || cm->data.data32[0] != static_cast<uint32_t>(syncReqAtom))
        return false;

    if (!mCounter)
        mCounter = readSyncCounterXid(x11Display(), mWinId);
    if (!mCounter)
    {
        qWarning() << "XcbSyncAck: _NET_WM_SYNC_REQUEST without a counter property";
        return false;
    }

    const long long quantum = (static_cast<long long>(static_cast<unsigned int>(cm->data.data32[1])) << 32) |
                              static_cast<unsigned int>(cm->data.data32[2]);

    Display* dpy = x11Display();
    XSyncValue val;
    val.hi = static_cast<int>(static_cast<unsigned int>(quantum >> 32));
    val.lo = static_cast<unsigned int>(quantum & 0xffffffffu);
    XSyncSetCounter(dpy, static_cast<XSyncCounter>(mCounter), val);
    XFlush(dpy);

    return false; // not our event to consume: Qt still has to see it
}
