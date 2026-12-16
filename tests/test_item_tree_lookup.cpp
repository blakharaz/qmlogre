// Headless Qt Quick test for the item-tree lookups behind QmlRenderTarget
// (issues #3, #87): the mouse hit test walks children back-to-front, skips
// invisible items and items outside the point, and counts only items that
// accept mouse buttons; itemByName searches depth-first by objectName.
// The window is never shown, QPA is forced offscreen, so no display/GPU.
#include <QGuiApplication>
#include <QQuickItem>
#include <QQuickWindow>
#include <QtTest>

#include "ItemTreeLookup.h"

class TestItemTreeLookup : public QObject
{
    Q_OBJECT

private slots:
    void noChildrenMeansNoMouseTarget() const
    {
        QQuickWindow window;
        const QQuickItem* root = window.contentItem();
        QVERIFY(!itemWantsMouse(root, QPointF(10, 10)));
    }

    void interactiveChildInsideItsBoundsWantsMouse() const
    {
        QQuickWindow window;
        QQuickItem* root = window.contentItem();
        auto* button = new QQuickItem(root);
        button->setPosition(QPointF(10, 20));
        button->setSize(QSizeF(50, 40));
        button->setAcceptedMouseButtons(Qt::LeftButton);

        QVERIFY(itemWantsMouse(root, QPointF(15, 25)));
        QVERIFY(!itemWantsMouse(root, QPointF(5, 5)));
        // Bounds are inclusive on the far edge, matching the forwarded hit test.
        QVERIFY(itemWantsMouse(root, QPointF(60, 60)));
        QVERIFY(!itemWantsMouse(root, QPointF(60.5, 25)));
        QVERIFY(!itemWantsMouse(root, QPointF(15, 60.5)));
    }

    void plainAndInvisibleChildrenDoNotWantMouse() const
    {
        QQuickWindow window;
        QQuickItem* root = window.contentItem();
        auto* plain = new QQuickItem(root);
        plain->setPosition(QPointF(0, 0));
        plain->setSize(QSizeF(100, 100));
        plain->setAcceptedMouseButtons(Qt::NoButton);
        QVERIFY(!itemWantsMouse(root, QPointF(10, 10)));

        auto* hidden = new QQuickItem(root);
        hidden->setPosition(QPointF(0, 0));
        hidden->setSize(QSizeF(100, 100));
        hidden->setAcceptedMouseButtons(Qt::LeftButton);
        hidden->setVisible(false);
        QVERIFY(!itemWantsMouse(root, QPointF(10, 10)));
    }

    void nestedInteractiveChildIsFoundThroughLayoutParents() const
    {
        QQuickWindow window;
        QQuickItem* root = window.contentItem();
        auto* layout = new QQuickItem(root);
        layout->setPosition(QPointF(20, 20));
        layout->setSize(QSizeF(100, 100));
        layout->setAcceptedMouseButtons(Qt::NoButton);

        auto* nested = new QQuickItem(layout);
        nested->setPosition(QPointF(5, 6));
        nested->setSize(QSizeF(10, 10));
        nested->setAcceptedMouseButtons(Qt::LeftButton);

        QVERIFY(itemWantsMouse(root, QPointF(27, 29)));  // local (2,3) inside nested
        QVERIFY(!itemWantsMouse(root, QPointF(40, 40))); // inside layout, outside nested
    }

    void topmostNonInteractiveChildDoesNotHideLowerInteractiveOne() const
    {
        QQuickWindow window;
        QQuickItem* root = window.contentItem();
        auto* lower = new QQuickItem(root);
        lower->setPosition(QPointF(0, 0));
        lower->setSize(QSizeF(100, 100));
        lower->setAcceptedMouseButtons(Qt::LeftButton);

        // Added last -> topmost in the list, still no mouse buttons; the walk
        // must keep going below it.
        auto* overlay = new QQuickItem(root);
        overlay->setPosition(QPointF(0, 0));
        overlay->setSize(QSizeF(100, 100));
        overlay->setAcceptedMouseButtons(Qt::NoButton);

        QVERIFY(itemWantsMouse(root, QPointF(10, 10)));
    }

    void findItemByNameSearchesSelfThenChildrenDepthFirst() const
    {
        QQuickWindow window;
        QQuickItem* root = window.contentItem();
        root->setObjectName("root");
        auto* first = new QQuickItem(root);
        first->setObjectName("first");
        auto* nested = new QQuickItem(first);
        nested->setObjectName("target");
        auto* second = new QQuickItem(root);
        second->setObjectName("target");

        QCOMPARE(findItemByName(root, "root"), root);
        QCOMPARE(findItemByName(root, "target"), nested);
        QCOMPARE(findItemByName(root, "first"), first);
        QVERIFY(findItemByName(root, "missing") == nullptr);
    }
};

int main(int argc, char* argv[])
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    TestItemTreeLookup tc;
    return QTest::qExec(&tc, argc, argv);
}

#include "test_item_tree_lookup.moc"
