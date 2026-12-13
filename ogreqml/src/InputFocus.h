#pragma once

#include <QList>
#include <QMouseEvent>
#include <QPointer>
#include <QQuickItem>
#include <QQuickWindow>

/// Releases the Quick window's input state when a device moves to the scene
/// (issue #61 and review round on PR #80): no focus or mouse grab may be left
/// behind for keys and moves the user can no longer send to the overlay.
///
/// Clearing only the focused child is not enough (measured headless in
/// tests/test_input_focus.cpp): Qt Quick hands the active focus to the
/// enclosing focus scope, and an overlay always has one - Controls' `TextField`
/// wraps its `TextInput` in a scope, and the window's `contentItem` is the
/// root scope. A `Keys` handler on the still-active scope would keep receiving
/// forwarded keys while the scene is supposed to own the keyboard.
inline void releaseOverlayFocus(const QQuickWindow& window)
{
    // Capture the chain first. Clearing an item's focus runs handlers
    // synchronously, and a handler can change the chain: a Loader deactivated
    // from onActiveFocusChanged detaches its loaded item immediately. Walking
    // parentItem() while clearing would then stop at the detached item and
    // leave the original scope active (measured in test_input_focus.cpp).
    // QPointer also keeps an entry safe if a handler destroys an item.
    QList<QPointer<QQuickItem>> chain;
    for (QQuickItem* item = window.activeFocusItem(); item; item = item->parentItem())
        chain.append(item);

    for (const QPointer<QQuickItem>& item : chain)
        if (item) // a synchronous handler may have destroyed it
            item->setFocus(false);
}

/// Cancels a Quick mouse interaction when the mouse goes back to the scene
/// (review round on PR #80). Clearing our own button mask is not enough: a
/// `MouseArea` keeps its pressed state and press-and-hold timer, and a later
/// move with Qt::NoButton does not reset them - it could still emit
/// `pressAndHold` after the physical release. Ungrabbing is how Quick tells
/// the item its interaction was cancelled; no synthetic release is sent, so
/// this cannot trigger `clicked`.
inline void cancelQuickMouseGrab(const QQuickWindow& window, QMouseEvent* press = nullptr)
{
    if (QQuickItem* grabber = window.mouseGrabberItem())
        grabber->ungrabMouse();

    // Pointer handlers (TapHandler's long-press timer, for one) do not take an
    // exclusive item grab: they hold a passive grab on the event that delivered
    // the press, which ungrabMouse() cannot reach. Clearing it makes Quick tell
    // those handlers their grab was cancelled, so their interaction state goes
    // away without a release event - no tap/click is synthesized (review round
    // on PR #80, second follow-up).
    if (press)
        for (const QEventPoint& point : press->points())
            press->clearPassiveGrabbers(point);
}
