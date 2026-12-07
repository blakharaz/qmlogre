// The input button mapping behind mouse forwarding (issue #14): the two button
// enums disagree, and Ogre's Qt input bridge only normalises the right button,
// so a middle click reaches the component with Qt's raw value (4) - the same
// number as OgreBites::BUTTON_WHEEL_UP. A regression in ogreButtonToQt() must
// fail this test (issue #3's acceptance condition).
#include <QtTest>

#include "InputTranslation.h"

class TestInputTranslation : public QObject
{
    Q_OBJECT

private slots:
    void ogreButtonsMapToQtButtons() const
    {
        QCOMPARE(ogreButtonToQt(1), Qt::LeftButton);   // OgreBites::BUTTON_LEFT
        QCOMPARE(ogreButtonToQt(3), Qt::RightButton);  // OgreBites::BUTTON_RIGHT
        QCOMPARE(ogreButtonToQt(2), Qt::MiddleButton); // OgreBites::BUTTON_MIDDLE
    }

    void enumCollisionIsDocumented() const
    {
        // The mapping's whole difficulty: Ogre and Qt number the buttons
        // differently, and the Qt bridge's raw middle value collides with
        // BUTTON_WHEEL_UP. If an upgrade changes these values, the raw-id
        // mapping below is what must be revisited.
        QCOMPARE(int(Qt::LeftButton), 1);
        QCOMPARE(int(Qt::RightButton), 2);
        QCOMPARE(int(Qt::MiddleButton), 4);
    }

    void middleClickFromTheQtBridgeMapsToMiddle() const
    {
        // The regression this guards: before the fix, the raw Qt middle value
        // was not recognised, so middle-drag camera pan (and middle-click
        // links in QML) never worked through the Ogre Qt bridge.
        QCOMPARE(ogreButtonToQt(int(Qt::MiddleButton)), Qt::MiddleButton);
    }

    void nonButtonsAreRejected() const
    {
        // Ids that are neither a Qt-remapped button nor the documented raw
        // middle value: the caller returns false and the event falls through
        // to the scene. BUTTON_WHEEL_UP (4) is deliberately absent - that is
        // the raw middle value handled above; wheel motion arrives as
        // MOUSEWHEEL events, never as button events with these ids.
        QCOMPARE(ogreButtonToQt(0), Qt::NoButton);
        QCOMPARE(ogreButtonToQt(5), Qt::NoButton); // BUTTON_WHEEL_DOWN
        QCOMPARE(ogreButtonToQt(42), Qt::NoButton);
    }
};

QTEST_APPLESS_MAIN(TestInputTranslation)
#include "test_input_translation.moc"
