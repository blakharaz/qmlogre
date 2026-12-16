// Headless test for the press events whose Quick grabs are still live: the
// forwarding path keeps one per held button, and losing mouse ownership hands
// them all to the cancellation code in one move (CodeRabbit review of #80).
// QtGui only - no Ogre, no Quick window, no display.
#include <QGuiApplication>
#include <QMouseEvent>
#include <QtTest>

#include "HeldPressEvents.h"

namespace
{
    std::unique_ptr<QMouseEvent> makePress(Qt::MouseButton button)
    {
        return std::make_unique<QMouseEvent>(QEvent::MouseButtonPress, QPointF(5, 5), QPointF(5, 5), button, button,
                                             Qt::NoModifier);
    }
} // namespace

class TestHeldPressEvents : public QObject
{
    Q_OBJECT

private slots:
    void aNewPressDoesNotReplaceAnotherHeldButtonsEvent() const
    {
        // A left press followed by a right press: both buttons are down, so the
        // event carrying the left button's handler grabs must survive.
        HeldPressEvents held;
        held.press(Qt::LeftButton, makePress(Qt::LeftButton));
        held.press(Qt::RightButton, makePress(Qt::RightButton));
        QCOMPARE(held.count(), 2);
    }

    void releasingOneButtonKeepsTheOthersEvent() const
    {
        HeldPressEvents held;
        held.press(Qt::LeftButton, makePress(Qt::LeftButton));
        held.press(Qt::RightButton, makePress(Qt::RightButton));

        auto right = held.release(Qt::RightButton);
        QVERIFY(right);
        QCOMPARE(right->button(), Qt::RightButton);
        QCOMPARE(held.count(), 1);

        // Releasing the other button clears the rest; an unknown release is a
        // no-op, as it is for the button mask in UiInputOwnership.
        QVERIFY(held.release(Qt::MiddleButton) == nullptr);
        QVERIFY(held.release(Qt::LeftButton) != nullptr);
        QVERIFY(held.empty());
    }

    void takeAllMovesEveryEventIntoLocalOwnership() const
    {
        // The cancellation callbacks run synchronously and can re-enter the
        // ownership setter. Moving the events out first means those callbacks
        // cannot free an event the outer cancellation is still reading.
        HeldPressEvents held;
        held.press(Qt::LeftButton, makePress(Qt::LeftButton));
        held.press(Qt::RightButton, makePress(Qt::RightButton));

        auto events = held.takeAll();
        QCOMPARE(events.size(), 2);
        QVERIFY(held.empty());
        QCOMPARE(held.count(), 0);
        for (const auto& event : events)
            QVERIFY(event != nullptr);
    }

    void takingFromAnEmptySetYieldsNoEvents() const
    {
        HeldPressEvents held;
        QVERIFY(held.empty());
        QCOMPARE(held.count(), 0);
        QVERIFY(held.takeAll().empty());
        QVERIFY(held.takeAll().empty());
    }

    void repeatedTakeAllStaysEmptyAndReleaseFindsNothing() const
    {
        HeldPressEvents held;
        held.press(Qt::LeftButton, makePress(Qt::LeftButton));
        auto first = held.takeAll();
        QCOMPARE(first.size(), 1);
        QVERIFY(first.front() != nullptr);
        QVERIFY(held.takeAll().empty());
        QVERIFY(held.release(Qt::LeftButton) == nullptr);

        // The set is reusable after it was drained.
        held.press(Qt::RightButton, makePress(Qt::RightButton));
        QCOMPARE(held.count(), 1);
        auto right = held.release(Qt::RightButton);
        QVERIFY(right);
        QCOMPARE(right->button(), Qt::RightButton);
        QVERIFY(held.empty());
    }
};

int main(int argc, char* argv[])
{
    // Same as test_input_focus: the CI runners have no display, and this test
    // needs a QGuiApplication to construct QMouseEvent's pointing device.
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    TestHeldPressEvents tc;
    return QTest::qExec(&tc, argc, argv);
}

#include "test_held_press_events.moc"
