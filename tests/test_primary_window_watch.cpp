// The primary-window application event filter (issues #3, #87): ratio changes
// ask the host to re-apply geometry, mouse presses/releases/moves carry the raw
// floating-point pointer position before Bites rounds it, and events for other
// windows pass through untouched.
#include <QGuiApplication>
#include <QMouseEvent>
#include <QWindow>
#include <QtTest>

#include "PrimaryWindowWatch.h"

class TestPrimaryWindowWatch : public QObject
{
    Q_OBJECT

private slots:
    void ratioChangeTriggersGeometryCallback() const
    {
        QWindow primary;
        int changed = 0;
        QtPrimaryWindowWatch watch(&primary, [&changed] { ++changed; }, {});
        QEvent event(QEvent::DevicePixelRatioChange);
        QVERIFY(!watch.eventFilter(&primary, &event));
        QCOMPARE(changed, 1);
    }

    void pointerEventsForwardTheRawPosition() const
    {
        QWindow primary;
        QPointF received;
        int positionCalls = 0;
        QtPrimaryWindowWatch watch(&primary, {},
                                   [&received, &positionCalls](const QPointF& p)
                                   {
                                       received = p;
                                       ++positionCalls;
                                   });

        const QPointF position(120.5, 34.25);
        QMouseEvent press(QEvent::MouseButtonPress, position, position, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QVERIFY(!watch.eventFilter(&primary, &press));
        QCOMPARE(positionCalls, 1);
        QCOMPARE(received, position);

        const QPointF movePosition(121.75, 35.5);
        QMouseEvent move(QEvent::MouseMove, movePosition, movePosition, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QVERIFY(!watch.eventFilter(&primary, &move));
        QCOMPARE(positionCalls, 2);
        QCOMPARE(received, movePosition);

        const QPointF releasePosition(122.0, 36.0);
        QMouseEvent release(QEvent::MouseButtonRelease, releasePosition, releasePosition, Qt::LeftButton, Qt::NoButton,
                            Qt::NoModifier);
        QVERIFY(!watch.eventFilter(&primary, &release));
        QCOMPARE(positionCalls, 3);
        QCOMPARE(received, releasePosition);
    }

    void unrelatedEventsAreIgnored() const
    {
        QWindow primary;
        int callbacks = 0;
        QtPrimaryWindowWatch watch(
            &primary, [&callbacks] { ++callbacks; }, [&callbacks](const QPointF&) { ++callbacks; });

        QEvent resize(QEvent::Resize);
        QVERIFY(!watch.eventFilter(&primary, &resize));
        QEvent key(QEvent::KeyPress);
        QVERIFY(!watch.eventFilter(&primary, &key));
        QCOMPARE(callbacks, 0);
    }

    void eventsForAnotherWindowAreNotTouched() const
    {
        QWindow primary;
        QWindow other;
        int callbacks = 0;
        QtPrimaryWindowWatch watch(
            &primary, [&callbacks] { ++callbacks; }, [&callbacks](const QPointF&) { ++callbacks; });

        QEvent ratio(QEvent::DevicePixelRatioChange);
        QVERIFY(!watch.eventFilter(&other, &ratio));
        QMouseEvent press(QEvent::MouseButtonPress, QPointF(1, 2), QPointF(1, 2), Qt::LeftButton, Qt::LeftButton,
                          Qt::NoModifier);
        QVERIFY(!watch.eventFilter(&other, &press));
        QCOMPARE(callbacks, 0);
    }

    void emptyCallbacksAreSafe() const
    {
        QWindow primary;
        QtPrimaryWindowWatch watch(&primary, {}, {});
        QEvent ratio(QEvent::DevicePixelRatioChange);
        QVERIFY(!watch.eventFilter(&primary, &ratio));
        QMouseEvent move(QEvent::MouseMove, QPointF(3, 4), QPointF(3, 4), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QVERIFY(!watch.eventFilter(&primary, &move));
    }
};

int main(int argc, char* argv[])
{
    // QWindow needs a QGuiApplication; offscreen keeps the suite headless.
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    TestPrimaryWindowWatch tc;
    return QTest::qExec(&tc, argc, argv);
}

#include "test_primary_window_watch.moc"
