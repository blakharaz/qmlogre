#include <QCommandLineParser>
#include <QGuiApplication>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QTimer>
#include <QWindow>

#include <OgreApplicationContextQt.h>
#include <OgreOverlaySystem.h>
#include <OgreRoot.h>

#include <functional>
#include <memory>

#include "OgreApp.h"
#include "QmlOverlay.h"
#include "SceneControls.h"
#include "XcbSyncAck.h"

class QmlInputForwarder : public OgreBites::InputListener
{
public:
    explicit QmlInputForwarder(QmlOverlay* overlay) : mOverlay(overlay)
    {
    }
    bool mousePressed(const OgreBites::MouseButtonEvent& evt) override
    {
        return mOverlay ? mOverlay->mousePressed(evt) : false;
    }
    bool mouseReleased(const OgreBites::MouseButtonEvent& evt) override
    {
        return mOverlay ? mOverlay->mouseReleased(evt) : false;
    }
    bool mouseMoved(const OgreBites::MouseMotionEvent& evt) override
    {
        return mOverlay ? mOverlay->mouseMoved(evt) : false;
    }

private:
    QmlOverlay* mOverlay;
};

/// Initial window size. The QML layout is designed for this size (see
/// QmlOverlay's kDesignWidth/kDesignHeight). It must not come from the render
/// system's "Video Mode" default: that differs per system (legacy GL defaults to
/// 320x200, GL3+ to 1024x768), so the window would change size with --renderer.
static constexpr uint32_t kInitialWidth = 1024;
static constexpr uint32_t kInitialHeight = 768;

/// Bites does not tell applications about window geometry changes, so we catch
/// them here and hand the new size to the QML overlay and its Ogre panel.
class QmlApplicationContext : public OgreBites::ApplicationContextQt
{
public:
    using OgreBites::ApplicationContextQt::ApplicationContextQt;

    void setResizeHandler(std::function<void(int, int)> handler)
    {
        mResizeHandler = std::move(handler);
    }

    /// Renderer to force instead of restoring/saving the Bites config. A name that
    /// matches no installed render system makes oneTimeConfig() fail, and main()
    /// then exits - silently keeping the default would hide the typo.
    void setRenderer(const QString& name)
    {
        mRenderer = name;
    }

    /// True when startup was rejected (bad --renderer value or an unsupported
    /// render system); main() then exits without touching the window.
    bool configFailed() const
    {
        return mConfigFailed;
    }

    /// The native Qt window Bites created for the first render window. Bites
    /// stores the handle opaquely (SDL_Window* on this build), so the pointer
    /// round-trip through reinterpret_cast is the only option: NOSONAR
    QWindow* nativeWindow() const
    {
        return mWindows.empty() ? nullptr : reinterpret_cast<QWindow*>(mWindows[0].native); // NOSONAR
    }

    /// The app owns its initial window size (the QML design size); see
    /// kInitialWidth. Bites would otherwise use the render system's "Video Mode".
    /// The using-declaration keeps the Qt host's createWindow(QWindow*) overload
    /// visible - declaring this one would otherwise hide it by name.
    using OgreBites::ApplicationContextQt::createWindow;
    OgreBites::NativeWindowPair createWindow(const Ogre::String& name, uint32_t w = 0, uint32_t h = 0,
                                             Ogre::NameValuePairList miscParams = Ogre::NameValuePairList()) override
    {
        if (w == 0 && h == 0)
        {
            w = kInitialWidth;
            h = kInitialHeight;
        }
        return OgreBites::ApplicationContextQt::createWindow(name, w, h, std::move(miscParams));
    }

    void windowResized(Ogre::RenderWindow* win) override
    {
        OgreBites::ApplicationContextQt::windowResized(win);
        if (mResizeHandler && win)
            mResizeHandler(int(win->getWidth()), int(win->getHeight()));
    }

protected:
    /// Reports that --renderer= matched nothing; lists the substring candidates
    /// when there were any, else the full set of installed render systems.
    void reportUnmatchedRenderer()
    {
        if (mMatches.isEmpty())
            for (const Ogre::RenderSystem* avail : mRoot->getAvailableRenderers())
                mMatches << QString::fromStdString(avail->getName());

        qCritical().noquote() << "Unknown renderer" << mRenderer
                              << (mMatches.isEmpty() ? QStringLiteral(".")
                                                     : QStringLiteral(": no render system matched."));
        for (const QString& candidate : mMatches)
            qCritical().noquote() << "   " << candidate;
    }

    /// Replaces Bites' restoreConfig()/config-dialog pair when a renderer was
    /// requested; the pair stays in charge otherwise.
    bool oneTimeConfig() override
    {
        if (mRenderer.isEmpty())
        {
            if (!OgreBites::ApplicationContextQt::oneTimeConfig())
                return false;
        }
        else
        {
            Ogre::RenderSystem* rs = findRenderSystem(mRenderer, mMatches);
            if (!rs)
            {
                reportUnmatchedRenderer();
                mConfigFailed = true;
                return false;
            }

            mRoot->setRenderSystem(rs);
        }

        // Refuse a render system the overlay is known not to work with *before*
        // setup() tries to create a window with it, so the failure is a clear
        // message instead of an Ogre exception or a half-initialised window.
        if (const Ogre::RenderSystem* rs = mRoot->getRenderSystem(); rs && !overlayUnsupportedReason(*rs).isEmpty())
        {
            qCritical().noquote() << "Render system" << QString::fromStdString(rs->getName())
                                  << "is not supported:" << overlayUnsupportedReason(*rs);
            mConfigFailed = true;
            return false;
        }
        return true;
    }

    /// Exact name first, then a case-insensitive substring, so short but unique
    /// fragments of the Ogre names work (`--renderer=3+`, `--renderer=gl3plus`,
    /// `--renderer=es 2`). A fragment that matches several systems is *not*
    /// resolved: `matches` collects the candidates and the caller reports them.
    Ogre::RenderSystem* findRenderSystem(const QString& requested, QStringList& matches) const
    {
        const QString lower = requested.toLower();
        Ogre::RenderSystem* partial = nullptr;
        int partialCount = 0;

        // getAvailableRenderers() hands out the Root-owned RenderSystem*s; we
        // only forward them, so no const-casting is involved.
        for (Ogre::RenderSystem* rs : mRoot->getAvailableRenderers())
        {
            const QString name = QString::fromStdString(rs->getName());
            if (name == requested)
                return rs;
            if (name.toLower().contains(lower))
            {
                matches << name;
                partial = rs;
                ++partialCount;
            }
        }

        if (partialCount == 1)
            return partial;
        matches.clear();
        return nullptr;
    }

private:
    std::function<void(int, int)> mResizeHandler;
    QString mRenderer;
    QStringList mMatches;
    bool mConfigFailed = false;
};

/// Command line / environment configuration read before Ogre comes up, so that
/// --help and a bad --renderer value never start the engine.
struct AppSettings
{
    /// Overlay scaling rule: --ui-scale=none|area|width|height. QmlOverlay validates it.
    QString uiScaleMode;
    /// Render system name to force instead of the Bites config file (--renderer=).
    QString renderer;
};

static AppSettings settingsFromCommandLine(const QCoreApplication& app)
{
    QCommandLineParser parser;
    parser.setApplicationDescription("Ogre3D 14 + Qt Quick overlay prototype");
    parser.addHelpOption();

    QCommandLineOption scaleOption(QStringLiteral("ui-scale"),
                                   QStringLiteral("How the overlay UI scales with the window: "
                                                  "none|area|width|height (default: none).\n"
                                                  "Can also be set with OGREQML_UI_SCALE."),
                                   QStringLiteral("mode"));
    parser.addOption(scaleOption);

    QCommandLineOption rendererOption(QStringLiteral("renderer"),
                                      QStringLiteral("Render system to use: exact Ogre name, or a fragment that "
                                                     "matches exactly one (\"3+\", \"gl3plus\"). Default: whatever "
                                                     "ogre.cfg remembers.\n"
                                                     "Can also be set with OGREQML_RENDERER."),
                                      QStringLiteral("name"));
    parser.addOption(rendererOption);

    parser.process(app);

    AppSettings settings;
    settings.uiScaleMode =
        parser.isSet(scaleOption) ? parser.value(scaleOption) : qEnvironmentVariable("OGREQML_UI_SCALE", "none");
    settings.renderer =
        parser.isSet(rendererOption) ? parser.value(rendererOption) : qEnvironmentVariable("OGREQML_RENDERER");
    return settings;
}

int main(int argc, char* argv[])
{
    QGuiApplication app(argc, argv);

    // Read the configuration before Ogre comes up, so --help does not start the engine.
    const AppSettings settings = settingsFromCommandLine(app);

    QmlApplicationContext ctx("OgreQmlProto");
    ctx.useQtEventLoop(true);
    if (!settings.renderer.isEmpty())
        ctx.setRenderer(settings.renderer);
    ctx.initApp();
    if (ctx.configFailed())
        return 1;

    auto* win = ctx.getRenderWindow();
    auto* root = ctx.getRoot();

    // What we asked for, and what Ogre actually ended up with - the overlay backend
    // is chosen from the latter, so it is worth having in the log.
    if (!settings.renderer.isEmpty())
        qInfo().noquote() << "Requested renderer" << settings.renderer;
    qInfo().noquote() << "Using render system" << QString::fromStdString(root->getRenderSystem()->getName());

    auto scene = setupScene(root, win);

    // Single owner of the head pose / wireframe state, shared by the QML
    // controls and the mouse orbit.
    SceneControls controls(scene.headNode, scene.headEntity);

    // Bites only registers its OverlaySystem on the internal dummy scene.
    // Our own scene manager needs the render-queue listener for overlays.
    scene.smgr->addRenderQueueListener(ctx.getOverlaySystem());

    // Owned here, used by the resize handler, the hit test, the input
    // forwarder and the frame timer - all of which only need a raw pointer.
    auto qmlOverlay = std::make_unique<QmlOverlay>(win);
    // The Qt Quick scene graph must use the same graphics API as the render system
    // Ogre actually ended up with (the overlay picks its backend from it). This is
    // a global setting and it has to be applied before any QQuickWindow exists,
    // i.e. before initialize() creates one.
    QQuickWindow::setGraphicsApi(qmlOverlay->graphicsApi());

    qmlOverlay->setUiScaleMode(settings.uiScaleMode);
    qmlOverlay->setContextObject("sceneControls", &controls);
    if (!qmlOverlay->initialize("overlay.qml"))
    {
        qWarning() << "Failed to initialize QML overlay, continuing without it";
    }
    QmlOverlay* overlay = qmlOverlay.get();

    QmlOverlayStage stage;
    if (overlay->isInitialized())
    {
        stage = setupQmlOverlay(overlay->getOgreTexture());
    }

    ctx.setResizeHandler(
        [overlay, stage](int w, int h)
        {
            if (overlay->isInitialized())
            {
                overlay->resize(w, h);
                resizeQmlOverlay(stage, overlay->getOgreTexture(), w, h);
            }
        });

    OrbitInput input;
    input.setUiHitTest([overlay](float x, float y) { return overlay->wantsMouse(x, y); });
    input.setRotateHandler([&controls](float pitch, float yaw) { controls.rotateBy(pitch, yaw); });
    ctx.addInputListener(&input);

    QmlInputForwarder qmlInput(overlay);
    ctx.addInputListener(&qmlInput);

    const auto x11WinId = static_cast<unsigned>(ctx.nativeWindow()->winId());

    // Answer KWin's _NET_WM_SYNC_REQUEST ourselves: Qt only drives the window's
    // XSync counter from the QWidget paint path, which a bare QWindow does not
    // have (see PLAN.md §14 - the first drag-resize stall is still unresolved).
    // Stack-owned: destroyed before the QGuiApplication, so the installed
    // filter pointer can never dangle into an event dispatch.
    XcbSyncAck syncAck(x11WinId);
    app.installNativeEventFilter(&syncAck);

    QTimer renderTimer;
    QObject::connect(&renderTimer, &QTimer::timeout,
                     [overlay, root]
                     {
                         overlay->renderIfDirty();

                         overlay->activateOgreContext();
                         if (!root->renderOneFrame())
                         {
                             // Ogre says the render system is gone (window destroyed, context
                             // lost, ...). Calling it again would only walk a half-dead engine,
                             // so end the loop instead of spinning on it.
                             qWarning() << "Ogre render system shut down, quitting";
                             QCoreApplication::quit();
                         }
                     });
    renderTimer.start(16);

    const int status = QGuiApplication::exec();

    // Ordered teardown. The Qt event filter and the resize handler live in ctx,
    // which is destroyed after main's locals, so it can still fire while the
    // overlay is already gone: unregister first, then destroy the overlay.
    renderTimer.stop();
    ctx.setResizeHandler(nullptr);
    qmlOverlay.reset();

    return status;
}
