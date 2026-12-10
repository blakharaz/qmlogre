#pragma once

#include <QMouseEvent>
#include <Qt>

#include <memory>
#include <unordered_map>
#include <vector>

/// The press events whose Quick grabs are still live, one per held mouse
/// button. The forwarding path in `QmlRenderTarget` keeps them so that losing
/// mouse ownership can tell Quick to cancel every interaction still in flight,
/// without synthesizing a release that would fire `clicked`/`tap` (CodeRabbit
/// review of PR #80).
///
/// Two details from that review matter here:
///   - a second button going down must not replace the first button's event:
///     its handler grabs live on *that* event, and the first button may still
///     be held;
///   - `takeAll()` moves the events into the caller's ownership before any
///     cancellation runs. `ungrabMouse()` emits `canceled` synchronously, and a
///     callback can re-enter the ownership setter; the outer cancellation must
///     still have valid events when that callback returns.
class HeldPressEvents
{
public:
    /// Records the event that delivered a press of `button`.
    void press(Qt::MouseButton button, std::unique_ptr<QMouseEvent> event)
    {
        mEvents[button] = std::move(event);
    }

    /// Forgets one released button and hands its event back. Other buttons'
    /// events stay held - a mask going to NoButton is not the same as one
    /// button going up.
    std::unique_ptr<QMouseEvent> release(Qt::MouseButton button)
    {
        const auto it = mEvents.find(button);
        if (it == mEvents.end())
            return nullptr;
        std::unique_ptr<QMouseEvent> event = std::move(it->second);
        mEvents.erase(it);
        return event;
    }

    /// Moves every held event out, leaving this empty. Safe to call from a
    /// callback that itself changes ownership while cancellation is in flight.
    std::vector<std::unique_ptr<QMouseEvent>> takeAll()
    {
        std::vector<std::unique_ptr<QMouseEvent>> all;
        all.reserve(mEvents.size());
        while (!mEvents.empty())
        {
            const auto it = mEvents.begin();
            all.push_back(std::move(it->second));
            mEvents.erase(it);
        }
        return all;
    }

    bool empty() const
    {
        return mEvents.empty();
    }

    size_t count() const
    {
        return mEvents.size();
    }

private:
    std::unordered_map<Qt::MouseButton, std::unique_ptr<QMouseEvent>> mEvents;
};
