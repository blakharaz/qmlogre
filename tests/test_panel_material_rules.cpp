// The material-clone rules behind QmlPanelMaterial (issues #3, #87): which
// techniques are RTSS-generated copies, the reverse-order removal list that
// keeps the authored recipe safe, clone-name candidate generation and the
// ownership rule that protects application-assigned materials.
#include <QtTest>

#include "PanelMaterialRules.h"

class TestPanelMaterialRules : public QObject
{
    Q_OBJECT

private slots:
    void generatedTechniqueNeedsANonDefaultSchemeAndAGpuProgram() const
    {
        // Measured on 14.5.2: the authored technique is "Default", the generated
        // copy is "ShaderGeneratorDefaultScheme" and carries a GPU program.
        QVERIFY(!isShaderGeneratedTechnique("Default", true));
        QVERIFY(!isShaderGeneratedTechnique("Default", false));
        QVERIFY(isShaderGeneratedTechnique("ShaderGeneratorDefaultScheme", true));
        // A custom application technique without a program is authored.
        QVERIFY(!isShaderGeneratedTechnique("MyCustomScheme", false));
        // A non-default scheme with a program is exactly what RTSS writes.
        QVERIFY(isShaderGeneratedTechnique("MyCustomScheme", true));
    }

    void removalListIsReverseOrderAndKeepsAuthoredTechniques() const
    {
        // Techniques 1 and 3 are generated, 0 and 2 are authored. Removing in
        // reverse order prevents an earlier removal from shifting later indices.
        const std::vector<PanelTechniqueInfo> techniques{{false}, {true}, {false}, {true}};
        const std::vector<size_t> removals = shaderGeneratedTechniqueRemovals(techniques);
        QCOMPARE(removals, (std::vector<size_t>{3, 1}));
    }

    void allGeneratedMaterialKeepsItsTechniques() const
    {
        // A material whose recipe is entirely generated must not be stripped
        // down to an empty clone that cannot be rebound.
        const std::vector<PanelTechniqueInfo> techniques{{true}, {true}};
        QVERIFY(shaderGeneratedTechniqueRemovals(techniques).empty());
    }

    void noGeneratedTechniquesMeansNoRemovals() const
    {
        QVERIFY(shaderGeneratedTechniqueRemovals({}).empty());
        QVERIFY(shaderGeneratedTechniqueRemovals({{false}, {false}}).empty());
    }

    void firstTechniquePassAndUnitMustAllBePresent() const
    {
        // Ogre's getPass(0) and getTextureUnitState(0) are at() lookups: a
        // technique without a pass (createTechnique() without createPass(), or
        // an empty script technique) throws std::out_of_range instead of
        // returning null. Every level has to be checked before indexing.
        QVERIFY(!panelMaterialHasSampler(0, 0, 0));
        QVERIFY(!panelMaterialHasSampler(1, 0, 0));
        QVERIFY(!panelMaterialHasSampler(1, 1, 0));
        QVERIFY(panelMaterialHasSampler(1, 1, 1));
        QVERIFY(panelMaterialHasSampler(2, 3, 1));
    }

    void cloneNameCandidatesStartAtTheBaseName() const
    {
        QCOMPARE(cloneMaterialCandidate("Mat_tex", 0), std::string("Mat_tex"));
        QCOMPARE(cloneMaterialCandidate("Mat_tex", 1), std::string("Mat_tex_1"));
        QCOMPARE(cloneMaterialCandidate("Mat_tex", 31), std::string("Mat_tex_31"));
    }

    void onlyPreviouslyOwnedMaterialsAreRemoved() const
    {
        // The application's own material must survive a swap; only a name this
        // plumbing created earlier and that the replacement supersedes goes.
        QVERIFY(!shouldRemoveSupersededMaterial("", "clone_tex"));
        QVERIFY(!shouldRemoveSupersededMaterial("same", "same"));
        QVERIFY(shouldRemoveSupersededMaterial("owned_old", "owned_new"));
    }
};

QTEST_APPLESS_MAIN(TestPanelMaterialRules)
#include "test_panel_material_rules.moc"
