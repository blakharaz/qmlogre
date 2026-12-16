// The Vulkan swapchain log filter rule (issues #3, #87): only the two noisy
// per-resize messages are dropped, and only at LML_NORMAL so real render-system
// failures at LML_CRITICAL stay visible.
#include <QtTest>

#include "SwapchainLogRules.h"

class TestSwapchainLogFilter : public QObject
{
    Q_OBJECT

private slots:
    void dropsPresentModeLinesAtNormalLevel() const
    {
        QVERIFY(shouldSkipSwapchainLog("Vulkan: Window::swapBuffers: ] presentMode = VK_PRESENT_MODE_FIFO_KHR", true));
    }

    void dropsSuboptimalLinesAtNormalLevel() const
    {
        // The spelling "out fo date" is what Ogre's Vulkan plugin actually logs.
        QVERIFY(shouldSkipSwapchainLog("Vulkan: ] swapchain suboptimal or out fo date", true));
    }

    void keepsTheSameLinesAtCriticalLevel() const
    {
        QVERIFY(
            !shouldSkipSwapchainLog("Vulkan: Window::swapBuffers: ] presentMode = VK_PRESENT_MODE_FIFO_KHR", false));
        QVERIFY(!shouldSkipSwapchainLog("Vulkan: ] swapchain suboptimal or out fo date", false));
    }

    void keepsUnrelatedMessages() const
    {
        QVERIFY(!shouldSkipSwapchainLog("", true));
        QVERIFY(!shouldSkipSwapchainLog("Vulkan: device lost", true));
        QVERIFY(!shouldSkipSwapchainLog("presentMode = without the bracket prefix", true));
    }

    void markerMustMatchTheEmittingSubsystem() const
    {
        // The filter intentionally keys on the closing bracket prefix, so a
        // message that merely mentions the phrase elsewhere is not dropped.
        QVERIFY(!shouldSkipSwapchainLog("Vulkan: presentMode = VK_PRESENT_MODE_IMMEDIATE_KHR", true));
        QVERIFY(!shouldSkipSwapchainLog("Vulkan: swapchain suboptimal or out of date", true));
    }
};

QTEST_APPLESS_MAIN(TestSwapchainLogFilter)
#include "test_swapchain_log_filter.moc"
