#include <QGuiApplication>
#include <QCommandLineParser>
#include <QTimer>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QWindow>

#include <OgreApplicationContextQt.h>
#include <OgreOverlaySystem.h>

#include <functional>
#include <memory>

#include "OgreApp.h"
#include "QmlOverlay.h"
#include "SceneControls.h"
#include "XcbSyncAck.h"

class QmlInputForwarder : public OgreBites::InputListener {
public:
    QmlInputForwarder(QmlOverlay* overlay) : mOverlay(overlay) {}
    bool mousePressed(const OgreBites::MouseButtonEvent& evt) override {
        return mOverlay ? mOverlay->mousePressed(evt) : false;
    }
    bool mouseReleased(const OgreBites::MouseButtonEvent& evt) override {
        return mOverlay ? mOverlay->mouseReleased(evt) : false;
    }
    bool mouseMoved(const OgreBites::MouseMotionEvent& evt) override {
        return mOverlay ? mOverlay->mouseMoved(evt) : false;
    }
private:
    QmlOverlay* mOverlay;
};

/// Bites does not tell applications about window geometry changes, so we catch
/// them here and hand the new size to the QML overlay and its Ogre panel.
class QmlApplicationContext : public OgreBites::ApplicationContextQt {
public:
    using OgreBites::ApplicationContextQt::ApplicationContextQt;

    void setResizeHandler(std::function<void(int, int)> handler) {
        mResizeHandler = std::move(handler);
    }

    /// The native Qt window Bites created for the first render window.
    QWindow* nativeWindow() const {
        return mWindows.empty() ? nullptr : reinterpret_cast<QWindow*>(mWindows[0].native);
    }

    void windowResized(Ogre::RenderWindow* win) override {
        OgreBites::ApplicationContextQt::windowResized(win);
        if (mResizeHandler && win)
            mResizeHandler(int(win->getWidth()), int(win->getHeight()));
    }

private:
    std::function<void(int, int)> mResizeHandler;
};

/// Overlay scaling rule: --ui-scale=none|area|width|height, falling back to
/// the OGREQML_UI_SCALE environment variable. QmlOverlay validates the value.
static QString uiScaleModeFromConfig(const QCoreApplication& app)
{
    QCommandLineParser parser;
    parser.setApplicationDescription("Ogre3D 14 + Qt Quick overlay prototype");
    parser.addHelpOption();

    QCommandLineOption scaleOption(
        QStringLiteral("ui-scale"),
        QStringLiteral("How the overlay UI scales with the window: "
                       "none|area|width|height (default: none).\n"
                       "Can also be set with OGREQML_UI_SCALE."),
        QStringLiteral("mode"));
    parser.addOption(scaleOption);
    parser.process(app);

    if (parser.isSet(scaleOption))
        return parser.value(scaleOption);
    return qEnvironmentVariable("OGREQML_UI_SCALE", "none");
}

int main(int argc, char *argv[]) {
    QGuiApplication app(argc, argv);

    // Read the configuration before Ogre comes up, so --help does not start the engine.
    const QString uiScaleMode = uiScaleModeFromConfig(app);

    QmlApplicationContext ctx("OgreQmlProto");
    ctx.useQtEventLoop(true);
    ctx.initApp();

    auto* win = ctx.getRenderWindow();
    auto* root = ctx.getRoot();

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

    qmlOverlay->setUiScaleMode(uiScaleMode);
    qmlOverlay->setContextObject("sceneControls", &controls);
    if (!qmlOverlay->initialize("overlay.qml")) {
        qWarning() << "Failed to initialize QML overlay, continuing without it";
    }
    QmlOverlay* overlay = qmlOverlay.get();

    QmlOverlayStage stage;
    if (overlay->isInitialized()) {
        stage = setupQmlOverlay(overlay->getOgreTexture());
    }

    ctx.setResizeHandler([overlay, stage](int w, int h) {
        if (overlay->isInitialized()) {
            overlay->resize(w, h);
            resizeQmlOverlay(stage, overlay->getOgreTexture(), w, h);
        }
    });

    OrbitInput input(scene);
    input.setUiHitTest([overlay](float x, float y) {
        return overlay->wantsMouse(x, y);
    });
    input.setRotateHandler([&controls](float pitch, float yaw) {
        controls.rotateBy(pitch, yaw);
    });
    ctx.addInputListener(&input);

    QmlInputForwarder qmlInput(overlay);
    ctx.addInputListener(&qmlInput);

    const unsigned x11WinId = unsigned(ctx.nativeWindow()->winId());

    // Answer KWin's _NET_WM_SYNC_REQUEST ourselves: Qt only drives the window's
    // XSync counter from the QWidget paint path, which a bare QWindow does not
    // have (see PLAN.md §14 - the first drag-resize stall is still unresolved).
    auto* syncAck = new XcbSyncAck(x11WinId);
    app.installNativeEventFilter(syncAck);

    QTimer renderTimer;
    QObject::connect(&renderTimer, &QTimer::timeout, [overlay, root] {
        overlay->renderIfDirty();

        overlay->activateOgreContext();
        if (!root->renderOneFrame()) {
            // Ogre says the render system is gone (window destroyed, context
            // lost, ...). Calling it again would only walk a half-dead engine,
            // so end the loop instead of spinning on it.
            qWarning() << "Ogre render system shut down, quitting";
            QCoreApplication::quit();
        }
    });
    renderTimer.start(16);

    const int status = app.exec();

    // Ordered teardown. The Qt event filter and the resize handler live in ctx,
    // which is destroyed after main's locals, so it can still fire while the
    // overlay is already gone: unregister first, then destroy the overlay.
    renderTimer.stop();
    ctx.setResizeHandler(nullptr);
    qmlOverlay.reset();

    return status;
}
