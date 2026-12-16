// The QML source resolution order behind initialize() (issues #3, #87): scheme
// URLs are kept, ":/" means qrc, a bare name is looked up in the resource
// system first, then as a working-directory path, then next to the binary.
#include <QtTest>

#include <functional>

#include "QmlSourceResolution.h"

namespace
{
    struct ExistsProbe
    {
        QStringList queried;
        std::function<bool(const QString&)> callback = [this](const QString& path)
        {
            queried << path;
            return false;
        };
    };
} // namespace

class TestQmlSourceResolution : public QObject
{
    Q_OBJECT

private slots:
    void urlsWithASchemeAreUsedAsGiven() const
    {
        ExistsProbe probe;
        QCOMPARE(qmlUrlFor("qrc:/ui/overlay.qml", probe.callback, "/opt/app"), QUrl("qrc:/ui/overlay.qml"));
        QCOMPARE(qmlUrlFor("file:///tmp/ui.qml", probe.callback, "/opt/app"), QUrl("file:///tmp/ui.qml"));
        QCOMPARE(qmlUrlFor("http://example.test/ui.qml", probe.callback, "/opt/app"),
                 QUrl("http://example.test/ui.qml"));
        QVERIFY(probe.queried.isEmpty());
    }

    void colonPrefixedResourcePathGetsTheQrcScheme() const
    {
        ExistsProbe probe;
        QCOMPARE(qmlUrlFor(":/overlay.qml", probe.callback, "/opt/app"), QUrl("qrc:/overlay.qml"));
        QVERIFY(probe.queried.isEmpty());
    }

    void bareNameResolvingInResourcesBecomesAQrcUrl() const
    {
        ExistsProbe probe;
        probe.callback = [&probe](const QString& path)
        {
            probe.queried << path;
            return path == ":/overlay.qml";
        };
        QCOMPARE(qmlUrlFor("overlay.qml", probe.callback, "/opt/app"), QUrl("qrc:/overlay.qml"));
        QCOMPARE(probe.queried, QStringList{":/overlay.qml"});
    }

    void workingDirectoryPathIsUsedWhenNotAResource() const
    {
        ExistsProbe probe;
        probe.callback = [&probe](const QString& path)
        {
            probe.queried << path;
            return path == "ui/overlay.qml";
        };
        QCOMPARE(qmlUrlFor("ui/overlay.qml", probe.callback, "/opt/app"), QUrl::fromLocalFile("ui/overlay.qml"));
        QCOMPARE(probe.queried, (QStringList{":/ui/overlay.qml", "ui/overlay.qml"}));
    }

    void otherwiseFallsBackNextToTheBinary() const
    {
        ExistsProbe probe;
        QCOMPARE(qmlUrlFor("ui/overlay.qml", probe.callback, "/opt/app"),
                 QUrl::fromLocalFile("/opt/app/ui/overlay.qml"));
        QCOMPARE(probe.queried, (QStringList{":/ui/overlay.qml", "ui/overlay.qml"}));
    }
};

QTEST_APPLESS_MAIN(TestQmlSourceResolution)
#include "test_qml_source_resolution.moc"
