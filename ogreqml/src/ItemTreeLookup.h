#pragma once

#include <QList>
#include <QPointF>
#include <QQuickItem>
#include <QString>

/// The QQuickItem tree lookups behind QmlRenderTarget's mouse hit test and
/// itemByName() (issues #3/#87), kept in one place so they can be tested headless
/// against a real offscreen QQuickWindow (tests/test_item_tree_lookup.cpp).

/// True when the item at `point` (in `item`'s coordinate space) wants mouse
/// buttons: walks visible children back-to-front, skips children outside the
/// point, and counts only items that actually take mouse buttons - plain layout
/// items and background Rectangles do not.
inline bool itemWantsMouse(const QQuickItem* item, const QPointF& point)
{
    const QList<QQuickItem*> children = item->childItems();
    for (auto it = children.crbegin(); it != children.crend(); ++it)
    {
        const QQuickItem* child = *it;
        if (!child->isVisible())
            continue;

        const QPointF local = child->mapFromItem(item, point);
        if (local.x() < 0 || local.y() < 0 || local.x() > child->width() || local.y() > child->height())
            continue;

        if (child->acceptedMouseButtons() != Qt::NoButton)
            return true;

        if (itemWantsMouse(child, local))
            return true;
    }
    return false;
}

/// Depth-first search by objectName, checking the item itself before its children.
inline QQuickItem* findItemByName(QQuickItem* item, const QString& objectName)
{
    if (item->objectName() == objectName)
        return item;

    for (QQuickItem* child : item->childItems())
        if (QQuickItem* found = findItemByName(child, objectName))
            return found;

    return nullptr;
}
