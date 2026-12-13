#include "QmlOverlayApplication.h"

#include "HiDpiScaling.h"
#include "RendererSelection.h"
#include "XcbSyncAck.h"

#include <OgreLogManager.h>
#include <OgreRenderWindow.h>
#include <OgreRoot.h>

#include <SDL.h>

#include <QCoreApplication>
#include <QDebug>

#include <memory>

// ---------------------------------------------------------------------------
// Renderer selection (oneTimeConfig)
// ---------------------------------------------------------------------------

/// Adapts the pure matching rule (RendererSelection.h, unit tested in tests/) to
/// the engine's renderer list.
Ogre::RenderSystem* findRenderSystem(Ogre::Root* root, const QString& requested, QStringList& matches)
{
    if (!root)
        return nullptr;

    QStringList names;
    names.reserve(int(root->getAvailableRenderers().size()));
    for (const Ogre::RenderSystem* rs : root->getAvailableRenderers())
        names << QString::fromStdString(rs->getName());

    const QString chosen = matchRenderSystemName(names, requested, matches);
    if (chosen.isEmpty())
        return nullptr;

    for (Ogre::RenderSystem* rs : root->getAvailableRenderers())
        if (QString::fromStdString(rs->getName()) == chosen)
            return rs;
    return nullptr;
}

// ---------------------------------------------------------------------------
// Vulkan log noise
// ---------------------------------------------------------------------------

/// Ogre's Vulkan window logs its present mode every time the swapchain is
/// recreated, and sometimes a "swapchain suboptimal" line when present reports the
/// old size. Both are the normal consequence of a resize, but they fire once per
/// resize step, so dragging the window fills the console with them. Drop exactly
/// those two messages at LML_NORMAL: the render system's real failures are logged
/// at LML_CRITICAL and stay visible, as does everything else.
class SwapchainLogFilter final : public Ogre::LogListener
{
public:
    void messageLogged(const Ogre::String& message, Ogre::LogMessageLevel level, bool, const Ogre::String&,
                       bool& skipThisMessage) override
    {
        if (level != Ogre::LML_NORMAL)
            return;
        if (message.find("] presentMode = ") != Ogre::String::npos ||
            message.find("] swapchain suboptimal or out fo date") != Ogre::String::npos)
            skipThisMessage = true;
    }
};

void installSwapchainLogFilter()
{
    // Leaked on purpose: the listener has to outlive Ogre's log, which outlives
    // main() - so the unique_ptr is released instead of kept.
    static auto* filter = std::make_unique<SwapchainLogFilter>().release();
    static bool installed = false;
    if (installed)
        return;
    if (Ogre::LogManager* logs = Ogre::LogManager::getSingletonPtr())
    {
        if (Ogre::Log* log = logs->getDefaultLog())
        {
            log->addListener(filter);
            installed = true;
        }
    }
}

// ---------------------------------------------------------------------------
// Host workarounds
// ---------------------------------------------------------------------------

void installSdlCloseWatch()
{
    // Treat the window manager's close request as "quit the app". The watch runs on
    // this thread, inside the SDL host's pollEvents().
    SDL_AddEventWatch(
        [](void*, SDL_Event* event) // NOSONAR - SDL_EventWatch (a C API) fixes this signature
        {
            if (event->type == SDL_WINDOWEVENT && event->window.event == SDL_WINDOWEVENT_CLOSE)
                QMetaObject::invokeMethod(QCoreApplication::instance(), &QCoreApplication::quit, Qt::QueuedConnection);
            return 0;
        },
        nullptr);
}

void installXcbSyncAck(const QWindow* window)
{
    if (!window || !QCoreApplication::instance())
        return;

    // Owned by a static unique_ptr: the filter belongs to the application object,
    // which outlives the context that installed it; the static also makes the
    // installation happen exactly once.
    static const std::unique_ptr<XcbSyncAck> ack = [&window]
    {
        auto filter = std::make_unique<XcbSyncAck>(unsigned(window->winId()));
        QCoreApplication::instance()->installNativeEventFilter(filter.get());
        return filter;
    }();
    (void)ack;
}

void resizeOgreWindowToPixels(Ogre::RenderWindow* win, const QWindow* qtWindow, qreal dpr)
{
    if (!win || !qtWindow)
        return;

    // Measured (PLAN.md §19): the Qt/X11 window's X11 drawable is
    // qRound(QWindow::size() * devicePixelRatio) - Qt resizes the native window
    // to physical pixels - while Bites describes that same window to the render
    // system at the QWindow's logical size. Every viewport Ogre computes is then
    // a logical-sized rectangle over a physical framebuffer: at ratio 1.5 the
    // scene draws into two thirds of the window, and picking reads the wrong
    // viewport fractions. Re-describe the window at the drawable size; the
    // overlay keeps working in logical pixels (QmlRenderTarget's own geometry).
    const OverlayGeometry geom = overlayGeometry(qtWindow->width(), qtWindow->height(), dpr);
    if (geom.pixelW == int(win->getWidth()) && geom.pixelH == int(win->getHeight()))
        return;

    // Pure bookkeeping (extent + viewport dimensions) - RenderWindow::resize
    // never touches the native window, which stays Qt's.
    win->resize(unsigned(geom.pixelW), unsigned(geom.pixelH));
}
