#pragma once

#include <QEvent>
#include <QMouseEvent>
#include <QObject>
#include <QPointF>
#include <QWindow>

#include <functional>
#include <utility>

/// Application-level filter for the primary QWindow (issues #3/#87).
///
/// It has to sit on the application object, not the window: Bites installs its own
/// filter there when it creates the first window, and Qt runs application filters
/// in reverse installation order followed by the window's own filters. Being
/// installed afterwards means this one sees every mouse event before Bites rounds
/// QMouseEvent::x()/y() to int and dispatches it to InputListeners.
class QtPrimaryWindowWatch final : public QObject
{
public:
    QtPrimaryWindowWatch(QWindow* primary, std::function<void()> onGeometryChanged,
                         std::function<void(const QPointF&)> onPointerPosition)
        : mPrimary(primary), mOnGeometryChanged(std::move(onGeometryChanged)),
          mOnPointerPosition(std::move(onPointerPosition))
    {
    }

    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched != mPrimary)
            return false;

        switch (event->type())
        {
        case QEvent::DevicePixelRatioChange:
            if (mOnGeometryChanged)
                mOnGeometryChanged();
            break;
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonRelease:
        case QEvent::MouseMove:
            if (mOnPointerPosition)
                mOnPointerPosition(static_cast<const QMouseEvent*>(event)->position());
            break;
        default:
            break;
        }
        return false;
    }

private:
    QWindow* mPrimary = nullptr;
    std::function<void()> mOnGeometryChanged;
    std::function<void(const QPointF&)> mOnPointerPosition;
};
