#include "QmlOverlayApplication.h"

#include "XcbSyncAck.h"

#include <OgreLogManager.h>
#include <OgreRoot.h>

#include <SDL.h>

#include <QCoreApplication>
#include <QDebug>

// ---------------------------------------------------------------------------
// Renderer selection (oneTimeConfig)
// ---------------------------------------------------------------------------

/// Exact name first, then a case-insensitive substring, so short but unique
/// fragments of the Ogre names work (`--renderer=3+`, `--renderer=gl3plus`,
/// `--renderer=es 2`). A fragment that matches several systems is *not* resolved:
/// `matches` collects the candidates and the caller reports them.
Ogre::RenderSystem* findRenderSystem(Ogre::Root* root, const QString& requested, QStringList& matches)
{
    if (!root)
        return nullptr;

    const QString lower = requested.toLower();
    Ogre::RenderSystem* partial = nullptr;
    int partialCount = 0;

    for (const Ogre::RenderSystem* rs : root->getAvailableRenderers())
    {
        const QString name = QString::fromStdString(rs->getName());
        if (name == requested)
            return const_cast<Ogre::RenderSystem*>(rs);
        if (name.toLower().contains(lower))
        {
            matches << name;
            partial = const_cast<Ogre::RenderSystem*>(rs);
            ++partialCount;
        }
    }

    if (partialCount == 1)
        return partial;
    matches.clear();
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
    // Leaked on purpose: the listener has to outlive Ogre's log, which outlives main().
    static auto* filter = new SwapchainLogFilter;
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
        [](void*, SDL_Event* event) -> int
        {
            if (event->type == SDL_WINDOWEVENT && event->window.event == SDL_WINDOWEVENT_CLOSE)
                QMetaObject::invokeMethod(QCoreApplication::instance(), &QCoreApplication::quit, Qt::QueuedConnection);
            return 0;
        },
        nullptr);
}

void installXcbSyncAck(QWindow* window)
{
    if (!window || !QCoreApplication::instance())
        return;

    // Leaked on purpose: the filter belongs to the application object, which
    // outlives the context that installed it.
    QCoreApplication::instance()->installNativeEventFilter(new XcbSyncAck(unsigned(window->winId())));
}
