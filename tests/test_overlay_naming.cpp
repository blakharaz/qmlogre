// Per-instance and private material naming (issues #3, #87): the suffix keeps
// two panels from destroying each other's globally named Ogre resources, and
// an element's private material carries the element name plus a free id.
#include <QtTest>

#include "OverlayNaming.h"

class TestOverlayNaming : public QObject
{
    Q_OBJECT

private slots:
    void instanceNamesShareOneSuffix() const
    {
        const OverlayInstanceNames first = overlayInstanceNames(0);
        QCOMPARE(first.overlay, std::string("QmlOverlay0"));
        QCOMPARE(first.panel, std::string("QmlPanel0"));
        QCOMPARE(first.material, std::string("QmlOverlayMaterial0"));

        const OverlayInstanceNames second = overlayInstanceNames(7);
        QCOMPARE(second.overlay, std::string("QmlOverlay7"));
        QCOMPARE(second.panel, std::string("QmlPanel7"));
        QCOMPARE(second.material, std::string("QmlOverlayMaterial7"));
    }

    void distinctIdsProduceDistinctNames() const
    {
        const OverlayInstanceNames a = overlayInstanceNames(1);
        const OverlayInstanceNames b = overlayInstanceNames(2);
        QVERIFY(a.overlay != b.overlay);
        QVERIFY(a.panel != b.panel);
        QVERIFY(a.material != b.material);
    }

    void privatePanelMaterialNameCarriesElementAndId() const
    {
        QCOMPARE(privatePanelMaterialName("myPanel", 0), std::string("myPanel_QmlPanelMat0"));
        QCOMPARE(privatePanelMaterialName("panel/with spaces", 42), std::string("panel/with spaces_QmlPanelMat42"));
        QCOMPARE(overlayMaterialNameAttempts, 32);
    }
};

QTEST_APPLESS_MAIN(TestOverlayNaming)
#include "test_overlay_naming.moc"
