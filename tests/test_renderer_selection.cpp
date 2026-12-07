// The renderer-name fragment rules behind --renderer= (issue #3).
// QmlOverlayApplication's findRenderSystem() delegates every naming decision to
// matchRenderSystemName(); this is that rule, tested without an Ogre::Root.
#include <QtTest>

#include "RendererSelection.h"

class TestRendererSelection : public QObject
{
    Q_OBJECT

private:
    // The list and order Ogre's RenderSystem plugins produce on Linux.
    const QStringList mNames = {"Direct3D9 Rendering Subsystem", "OpenGL Rendering Subsystem",
                                "OpenGL 3+ Rendering Subsystem"};

private slots:
    void exactNameWins() const
    {
        QStringList matches;
        QCOMPARE(matchRenderSystemName(mNames, QStringLiteral("OpenGL 3+ Rendering Subsystem"), matches),
                 QStringLiteral("OpenGL 3+ Rendering Subsystem"));
    }

    void uniqueFragmentResolves() const
    {
        QStringList matches;
        QCOMPARE(matchRenderSystemName(mNames, QStringLiteral("3+"), matches),
                 QStringLiteral("OpenGL 3+ Rendering Subsystem"));
    }

    void fragmentMatchingIsCaseInsensitive() const
    {
        QStringList matches;
        QCOMPARE(matchRenderSystemName(mNames, QStringLiteral("3D9"), matches),
                 QStringLiteral("Direct3D9 Rendering Subsystem"));
    }

    void ambiguousFragmentIsRejected() const
    {
        // "GL" alone hits both GL render systems ("GL alone is ambiguous" in
        // the README): the matcher refuses instead of guessing, and clears the
        // candidate list - oneTimeConfig() then reports the full available list.
        QStringList matches;
        QCOMPARE(matchRenderSystemName(mNames, QStringLiteral("GL"), matches), QString());
        QVERIFY(matches.isEmpty());
    }

    void exactMatchBeatsAnEarlierPartial() const
    {
        // The scan returns on the exact name even when a partial match was seen
        // first - the quirk callers rely on (matches is only read when the
        // returned name is empty).
        const QStringList names = {"OpenGL Rendering Subsystem (software)", "OpenGL Rendering Subsystem"};
        QStringList matches;
        QCOMPARE(matchRenderSystemName(names, QStringLiteral("OpenGL Rendering Subsystem"), matches),
                 QStringLiteral("OpenGL Rendering Subsystem"));
    }

    void unknownFragmentYieldsNothing() const
    {
        QStringList matches;
        QCOMPARE(matchRenderSystemName(mNames, QStringLiteral("es 2"), matches), QString());
        QVERIFY(matches.isEmpty());
    }

    void emptyRequestIsAmbiguous() const
    {
        // An empty fragment is a substring of every name: no pick, and the
        // candidate list is cleared before returning.
        QStringList matches;
        QCOMPARE(matchRenderSystemName(mNames, QString(), matches), QString());
        QVERIFY(matches.isEmpty());
    }
};

QTEST_APPLESS_MAIN(TestRendererSelection)
#include "test_renderer_selection.moc"
