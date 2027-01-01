// The render-system -> backend decision matrix behind createOverlayBackend()
// (issues #3, #87). The factory itself builds Ogre objects, so the naming and
// fallback decisions are kept in BackendSelection.h and tested without Ogre.
#include <QtTest>

#include "BackendSelection.h"

class TestBackendSelection : public QObject
{
    Q_OBJECT

private slots:
    void knownBackendsListTheThreeSupportedNames() const
    {
        const QStringList names = knownOverlayBackendNames();
        QCOMPARE(names, (QStringList{"OpenGL 3+ Rendering Subsystem", "OpenGL Rendering Subsystem",
                                     "Vulkan Rendering Subsystem"}));
    }

    void vulkanSelectsDirectWhenAvailable() const
    {
        const OverlayBackendDecision decision = selectOverlayBackend("Vulkan Rendering Subsystem", true, false, true);
        QCOMPARE(decision.choice, OverlayBackendChoice::VulkanDirect);
        QVERIFY(!decision.directMissingFromBuild);
        QVERIFY(!decision.directUnsupported);
        QVERIFY(!decision.unknownFellBackToGl);
        QVERIFY(!decision.unknownStayedOff);
    }

    void vulkanDirectWithoutPluginHeadersFallsBackToReadback() const
    {
        // The factory logs that this build has no direct path and still returns
        // the readback Vulkan backend.
        const OverlayBackendDecision decision = selectOverlayBackend("Vulkan Rendering Subsystem", true, false, false);
        QCOMPARE(decision.choice, OverlayBackendChoice::VulkanReadback);
        QVERIFY(decision.directMissingFromBuild);
        QVERIFY(!decision.directUnsupported);
    }

    void vulkanReadbackIsTheDefault() const
    {
        const OverlayBackendDecision decision = selectOverlayBackend("Vulkan Rendering Subsystem", false, false, true);
        QCOMPARE(decision.choice, OverlayBackendChoice::VulkanReadback);
        QVERIFY(!decision.directMissingFromBuild);
        QVERIFY(!decision.directUnsupported);
    }

    void openGlSubsystemsUseTheirOwnBackend() const
    {
        const OverlayBackendDecision gl3 = selectOverlayBackend("OpenGL 3+ Rendering Subsystem", false, false, true);
        QCOMPARE(gl3.choice, OverlayBackendChoice::Gl3Plus);
        const OverlayBackendDecision legacy = selectOverlayBackend("OpenGL Rendering Subsystem", false, false, true);
        QCOMPARE(legacy.choice, OverlayBackendChoice::GlLegacy);
    }

    void directRequestOnOpenGlWarnsAndStaysOnReadback() const
    {
        for (const char* name : {"OpenGL 3+ Rendering Subsystem", "OpenGL Rendering Subsystem"})
        {
            const OverlayBackendDecision decision = selectOverlayBackend(name, true, false, true);
            QVERIFY(decision.directUnsupported);
            QVERIFY(decision.choice == OverlayBackendChoice::Gl3Plus ||
                    decision.choice == OverlayBackendChoice::GlLegacy);
        }
    }

    void unknownRendererNeedsFallbackToAssumeOpenGl() const
    {
        const OverlayBackendDecision noFallback =
            selectOverlayBackend("Direct3D9 Rendering Subsystem", false, false, true);
        QCOMPARE(noFallback.choice, OverlayBackendChoice::None);
        QVERIFY(noFallback.unknownStayedOff);
        QVERIFY(!noFallback.unknownFellBackToGl);

        const OverlayBackendDecision fallback =
            selectOverlayBackend("Direct3D9 Rendering Subsystem", false, true, true);
        QCOMPARE(fallback.choice, OverlayBackendChoice::Gl3Plus);
        QVERIFY(fallback.unknownFellBackToGl);
        QVERIFY(!fallback.unknownStayedOff);

        // Direct on an unknown renderer still reports that the direct path is
        // unsupported, on top of whichever fallback applies.
        const OverlayBackendDecision directFallback =
            selectOverlayBackend("Direct3D9 Rendering Subsystem", true, true, true);
        QVERIFY(directFallback.directUnsupported);
        QVERIFY(directFallback.unknownFellBackToGl);
    }

    void plannedPlatformRenderSystemsStayOffWithoutFallback() const
    {
        // Ogre 14.5.2 names, verified from the plugin sources: no backend exists
        // for Direct3D11 or Metal yet (docs/ARCHITECTURE.md, "Platform extension
        // points"), so without a fallback the overlay stays off - the scene still
        // renders - and with the GL fallback the decision is the same "assume
        // OpenGL 3+" as any unknown renderer, which then fails loudly at texture
        // allocation when the window exposes no GLCONTEXT. Pinning both halves
        // keeps a future backend from silently changing the degradation contract.
        for (const char* name : {"Direct3D11 Rendering Subsystem", "Metal Rendering Subsystem"})
        {
            const OverlayBackendDecision noFallback = selectOverlayBackend(name, false, false, true);
            QCOMPARE(noFallback.choice, OverlayBackendChoice::None);
            QVERIFY(noFallback.unknownStayedOff);
            QVERIFY(!noFallback.unknownFellBackToGl);

            const OverlayBackendDecision fallback = selectOverlayBackend(name, false, true, true);
            QCOMPARE(fallback.choice, OverlayBackendChoice::Gl3Plus);
            QVERIFY(fallback.unknownFellBackToGl);
            QVERIFY(!fallback.unknownStayedOff);
        }
    }

    void desktopGles2IsReportedUnsupported() const
    {
        QVERIFY(overlayUnsupportedReasonFor("OpenGL ES 2.x Rendering Subsystem").contains("EAGL/Android"));
        QVERIFY(overlayUnsupportedReasonFor("OpenGL 3+ Rendering Subsystem").isEmpty());
        QVERIFY(overlayUnsupportedReasonFor("Vulkan Rendering Subsystem").isEmpty());
        QVERIFY(overlayUnsupportedReasonFor("").isEmpty());
    }
};

QTEST_APPLESS_MAIN(TestBackendSelection)
#include "test_backend_selection.moc"
