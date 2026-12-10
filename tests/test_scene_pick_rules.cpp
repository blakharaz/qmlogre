// The pure rules behind the demo's scene-mouse mode (issue #62): what counts
// as a click rather than an orbit drag, how window pixels become the viewport
// fractions a ray query needs, and how a shortcut matches both key encodings.
// Kept free of Ogre types so they can run headless (the ray query itself needs
// a scene and is checked by running the demo).
#include <QtTest>

#include "ScenePickRules.h"

class TestScenePickRules : public QObject
{
    Q_OBJECT

private slots:
    void aPressAndReleaseAtTheSamePointIsAClick() const
    {
        QVERIFY(isSceneClick(0, 0));
        QVERIFY(isSceneClick(1, -2));
    }

    void aDragIsNotAClick() const
    {
        // Orbit drags start with the same left-button press/release pair; only
        // the distance travelled separates them.
        QVERIFY(!isSceneClick(40, 0));
        QVERIFY(!isSceneClick(0, -90));
        QVERIFY(!isSceneClick(-12, 12));
    }

    void theSlopBoundaryIsInclusive() const
    {
        QVERIFY(isSceneClick(kClickSlopPx, 0));
        QVERIFY(!isSceneClick(kClickSlopPx + 1, 0));
    }

    void windowPixelsBecomeViewportFractions() const
    {
        const QPointF centre = viewportFraction(512, 384, 1024, 768);
        QCOMPARE(centre.x(), 0.5);
        QCOMPARE(centre.y(), 0.5);

        const QPointF origin = viewportFraction(0, 0, 1024, 768);
        QCOMPARE(origin.x(), 0.0);
        QCOMPARE(origin.y(), 0.0);
    }

    void invalidGeometryIsRejected() const
    {
        // A ray query with a garbage fraction picks an arbitrary point, so the
        // caller must be able to tell "no viewport" from a real coordinate.
        QVERIFY(!isInsideViewport(0, 0, 0, 0));
        QVERIFY(!isInsideViewport(512, 384, 1024, 0));
        QVERIFY(!isInsideViewport(-1, 5, 1024, 768));
        QVERIFY(!isInsideViewport(1024, 5, 1024, 768));
        QVERIFY(isInsideViewport(1023, 767, 1024, 768));
    }

    void shortcutsMatchBothKeyEncodings() const
    {
        // Raw Qt::Key values arrive from Bites' Qt host, SDL codes from its SDL
        // host; both have to toggle the same mode.
        QVERIFY(keySymMatches(int(Qt::Key_F2), Qt::Key_F2, kSdlF2));
        QVERIFY(keySymMatches(kSdlF2, Qt::Key_F2, kSdlF2));
        QVERIFY(!keySymMatches(int(Qt::Key_F3), Qt::Key_F2, kSdlF2));
        QVERIFY(!keySymMatches(int('a'), Qt::Key_F2, kSdlF2));
    }
};

QTEST_APPLESS_MAIN(TestScenePickRules)
#include "test_scene_pick_rules.moc"
