// Headless Qt Quick test for the focus release behind setUiKeysEnabled(false)
// (issue #61, CodeRabbit review). It needs a real QQuickWindow, so it is the
// one test that links Qt Quick - but the window is never shown: no scene
// graph, no GL context, no display (the test forces QPA `offscreen`).
// Everything here runs under ctest on a headless CI runner.
#include <QGuiApplication>
#include <QMouseEvent>
#include <QQuickItem>
#include <QQuickWindow>
#include <QtTest>

#include "InputFocus.h"

/// A grab is only granted while Quick is delivering an event, so establish it
/// the way a MouseArea does - inside a press handler.
class GrabOnPressItem : public QQuickItem
{
public:
    explicit GrabOnPressItem(QQuickItem* parent) : QQuickItem(parent)
    {
    }

protected:
    void mousePressEvent(QMouseEvent*) override
    {
        grabMouse();
    }
};

/// A TapHandler-style passive grab: the grab belongs to the event being
/// delivered, not to the item's exclusive mouse grab, so ungrabMouse() alone
/// cannot reach it.
class PassiveGrabOnPressItem : public QQuickItem
{
public:
    explicit PassiveGrabOnPressItem(QQuickItem* parent) : QQuickItem(parent)
    {
    }

protected:
    void mousePressEvent(QMouseEvent* event) override
    {
        event->addPassiveGrabber(event->point(0), this);
    }
};

class TestInputFocus : public QObject
{
    Q_OBJECT

private slots:
    void focusedChildInsideFocusScopeIsReleased() const
    {
        // The shape that bites: a Controls `TextField` wraps its `TextInput`
        // in a focus scope, so the focused item is never alone. Qt hands the
        // active focus to the enclosing scope when only the child is cleared -
        // a `Keys` handler on that scope would then keep eating forwarded
        // keys while the scene is supposed to own the keyboard.
        QQuickWindow window;
        auto* scope = new QQuickItem(window.contentItem());
        scope->setFlag(QQuickItem::ItemIsFocusScope);
        scope->setFocus(true);
        auto* textInput = new QQuickItem(scope);
        textInput->setFocus(true);
        textInput->forceActiveFocus();
        QCOMPARE(window.activeFocusItem(), textInput);

        releaseOverlayFocus(window);

        QVERIFY2(window.activeFocusItem() == nullptr, "focus still inside the overlay");
        QVERIFY(!scope->hasActiveFocus());
        QVERIFY(!textInput->hasActiveFocus());
    }

    void plainFocusedItemIsReleased() const
    {
        // Even without an explicit scope: clearing the focused child alone
        // leaves the window with an active focus item (the root scope).
        QQuickWindow window;
        auto* item = new QQuickItem(window.contentItem());
        item->setFocus(true);
        item->forceActiveFocus();
        QCOMPARE(window.activeFocusItem(), item);

        releaseOverlayFocus(window);

        QVERIFY2(window.activeFocusItem() == nullptr, "root scope kept the focus");
    }

    void anItemDetachingWhileLosingFocusDoesNotStrandTheScope() const
    {
        QQuickWindow window;
        auto* scope = new QQuickItem(window.contentItem());
        scope->setFlag(QQuickItem::ItemIsFocusScope);
        scope->setFocus(true);
        auto* leaf = new QQuickItem(scope);
        leaf->setFocus(true);
        leaf->forceActiveFocus();
        QCOMPARE(window.activeFocusItem(), leaf);

        int detaches = 0;
        QObject::connect(leaf, &QQuickItem::activeFocusChanged,
                         [leaf, &detaches]()
                         {
                             if (!leaf->hasActiveFocus() && detaches == 0)
                             {
                                 ++detaches;
                                 // A Loader deactivated in onActiveFocusChanged detaches its
                                 // loaded item synchronously, mid-walk.
                                 leaf->setParentItem(nullptr);
                             }
                         });

        releaseOverlayFocus(window);

        QCOMPARE(detaches, 1);
        QVERIFY2(window.activeFocusItem() == nullptr, "the scope kept active focus after the chain changed");
    }

    void cancellingMouseOwnershipReleasesTheQuickGrab() const
    {
        QQuickWindow window;
        auto* item = new GrabOnPressItem(window.contentItem());
        item->setAcceptedMouseButtons(Qt::LeftButton);
        // Quick only grants a grab while an event is being delivered, so the
        // same path the component uses (a press delivered to the window) has to
        // set it up - a direct grabMouse() is refused offscreen.
        item->setPosition(QPointF(0, 0));
        item->setSize(QSizeF(100, 100));
        QMouseEvent press(QEvent::MouseButtonPress, QPointF(5, 5), QPointF(5, 5), Qt::LeftButton, Qt::LeftButton,
                          Qt::NoModifier);
        QCoreApplication::sendEvent(&window, &press);
        QCOMPARE(window.mouseGrabberItem(), item);

        // Clearing our own button mask leaves MouseArea's pressed state and hold
        // timer alive; the grab is what Quick uses to cancel the interaction.
        cancelQuickMouseGrab(window);
        QVERIFY(window.mouseGrabberItem() == nullptr);
    }

    void cancellingMouseOwnershipCancelsPassiveHandlerGrabs() const
    {
        QQuickWindow window;
        auto* item = new PassiveGrabOnPressItem(window.contentItem());
        item->setAcceptedMouseButtons(Qt::LeftButton);
        item->setPosition(QPointF(0, 0));
        item->setSize(QSizeF(100, 100));
        QMouseEvent press(QEvent::MouseButtonPress, QPointF(5, 5), QPointF(5, 5), Qt::LeftButton, Qt::LeftButton,
                          Qt::NoModifier);
        QCoreApplication::sendEvent(&window, &press);
        QCOMPARE(press.passiveGrabbers(press.point(0)).size(), 1);

        // The event that delivered the press is what Quick keeps the handlers'
        // passive grabs on; the helper must clear those as well as any
        // exclusive item grab, without sending a release that could tap.
        cancelQuickMouseGrab(window, &press);
        QVERIFY(press.passiveGrabbers(press.point(0)).isEmpty());
    }

    void nestedScopesAreReleased() const
    {
        QQuickWindow window;
        auto* outer = new QQuickItem(window.contentItem());
        outer->setFlag(QQuickItem::ItemIsFocusScope);
        outer->setFocus(true);
        auto* inner = new QQuickItem(outer);
        inner->setFlag(QQuickItem::ItemIsFocusScope);
        inner->setFocus(true);
        auto* leaf = new QQuickItem(inner);
        leaf->setFocus(true);
        leaf->forceActiveFocus();
        QCOMPARE(window.activeFocusItem(), leaf);

        releaseOverlayFocus(window);

        QVERIFY2(window.activeFocusItem() == nullptr, "a nested scope kept the focus");
    }

    void theOverlayCanTakeFocusAgainAfterwards() const
    {
        // Releasing must not permanently disable the chain: after switching
        // the keys back to the overlay, focusing the item has to work again.
        QQuickWindow window;
        auto* scope = new QQuickItem(window.contentItem());
        scope->setFlag(QQuickItem::ItemIsFocusScope);
        scope->setFocus(true);
        auto* textInput = new QQuickItem(scope);
        textInput->setFocus(true);
        textInput->forceActiveFocus();

        releaseOverlayFocus(window);
        QVERIFY(window.activeFocusItem() == nullptr);

        textInput->setFocus(true);
        textInput->forceActiveFocus();
        QCOMPARE(window.activeFocusItem(), textInput);
    }

    void withoutFocusItIsANoOp() const
    {
        QQuickWindow window;
        releaseOverlayFocus(window);
        QVERIFY(window.activeFocusItem() == nullptr);
    }
};

int main(int argc, char* argv[])
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    TestInputFocus tc;
    return QTest::qExec(&tc, argc, argv);
}

#include "test_input_focus.moc"
