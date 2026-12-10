// Per-device input ownership (issue #60): the mouse and keyboard switches are
// state, not wiring, so their effect on hit-testing and held-button hygiene is
// tested headless. The delivery itself needs a Quick window and is measured in
// the smoke runs; these are the rules the forwarding path applies.
#include <QtTest>

#include "InputOwnership.h"

class TestInputOwnership : public QObject
{
    Q_OBJECT

private slots:
    void overlayOwnsBothDevicesByDefault() const
    {
        const UiInputOwnership ownership;
        QVERIFY(ownership.acceptsMouse());
        QVERIFY(ownership.acceptsKeys());
        QVERIFY(ownership.wantsMouse(true));
    }

    void mouseOffVetoesHitTestEverywhere() const
    {
        UiInputOwnership ownership;
        ownership.setMouseEnabled(false);
        QVERIFY(!ownership.acceptsMouse());
        QVERIFY(!ownership.wantsMouse(true));
        QVERIFY(!ownership.wantsMouse(false));
        // The keyboard switch is independent.
        QVERIFY(ownership.acceptsKeys());
    }

    void keysOffDoesNotTouchTheMouse() const
    {
        UiInputOwnership ownership;
        ownership.setKeysEnabled(false);
        QVERIFY(!ownership.acceptsKeys());
        QVERIFY(ownership.acceptsMouse());
        QVERIFY(ownership.wantsMouse(true));
    }

    void switchesCanBeFlippedBack() const
    {
        UiInputOwnership ownership;
        ownership.setMouseEnabled(false);
        ownership.setKeysEnabled(false);
        ownership.setMouseEnabled(true);
        ownership.setKeysEnabled(true);
        QVERIFY(ownership.acceptsMouse());
        QVERIFY(ownership.acceptsKeys());
    }

    void turningMouseOffDropsHeldButtons() const
    {
        // A switch mid-drag must not leak the old pressed-button state into a
        // later move; the forwarding path applies this before delivering again.
        QCOMPARE(UiInputOwnership::buttonsAfterMouseOff(Qt::LeftButton | Qt::RightButton), Qt::NoButton);
        QCOMPARE(UiInputOwnership::buttonsAfterMouseOff(Qt::NoButton), Qt::NoButton);
    }
};

QTEST_APPLESS_MAIN(TestInputOwnership)
#include "test_input_ownership.moc"
