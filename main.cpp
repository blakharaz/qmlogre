#include <QCommandLineParser>
#include <QGuiApplication>
#include <QString>

#include "OgreApp.h"
#include "QmlOverlayApplication.h"
#include "SceneControls.h"

/// The prototype's application: the ogreqml component plus a demo scene. What is
/// left here is exactly what the component cannot know: the scene itself, the media
/// it uses, and the camera orbit.
template <typename Base>
class QmlProtoAppT : public Base
{
public:
    using Base::Base;

    /// QML reads the pose through this; it exists from createScene() on.
    SceneControls* controls() { return mControls; }

    /// The camera orbit, so the host can unhook it at the end.
    OrbitInput* orbit() { return mOrbit; }

protected:
    /// Component hook: the window, the render system and the resource groups all
    /// exist here, and it runs before the QML overlay is created, so the bridge
    /// exposed to QML can be built from the scene.
    void createScene() override
    {
        mScene = setupScene(this->getRoot(), this->getRenderWindow());

        // Bites registers its OverlaySystem on its internal dummy scene only, so
        // every scene manager that should draw the overlay has to be attached.
        this->attachSceneManager(mScene.smgr);

        mControls = new SceneControls();
        mControls->setTarget(mScene.headNode, mScene.headEntity);
        this->addContextObject(QStringLiteral("sceneControls"), mControls);

        mOrbit = new OrbitInput(mScene);
        // Drag and sliders drive the same angles, so the orbit writes through the
        // same bridge QML uses.
        mOrbit->setRotateHandler([this](float pitch, float yaw) { mControls->rotateBy(pitch, yaw); });
        this->addInputListener(mOrbit);
    }

    /// Media scoping: only what setupScene() uses, not the whole installed media
    /// tree (see declareSceneResources for why).
    void locateResources() override { declareSceneResources(Base::getDefaultMediaDir()); }
    void loadResources() override { loadSceneResources(Base::getDefaultMediaDir()); }

private:
    Scene mScene;
    SceneControls* mControls = nullptr;
    OrbitInput* mOrbit = nullptr;
};

using QmlProtoApp = QmlProtoAppT<QmlOverlayApplication>;
using QmlProtoAppSdl = QmlProtoAppT<QmlOverlayApplicationSdl>;

/// Command line / environment configuration read before Ogre comes up, so that
/// --help and a bad --renderer/--windowing value never start the engine.
struct AppSettings
{
    /// Overlay scaling rule: --ui-scale=none|area|width|height (the component validates it).
    QString uiScaleMode;
    /// Render system to force instead of ogre.cfg: --renderer / OGREQML_RENDERER.
    QString renderer;
    /// Window host: "qt" or "sdl" (--windowing / OGREQML_WINDOWING).
    QString windowing = QStringLiteral("qt");
    /// False when the arguments were rejected (or --help was asked for).
    bool ok = true;
};

/// Parses the command line over the `OGREQML_*` environment defaults. Returns with
/// `ok` false for an unknown --windowing; --help is handled by the parser itself,
/// which ends the process before Ogre is loaded.
static AppSettings settingsFromCommandLine(const QStringList& arguments)
{
    AppSettings settings;
    settings.uiScaleMode = qEnvironmentVariable("OGREQML_UI_SCALE");
    settings.renderer = qEnvironmentVariable("OGREQML_RENDERER");
    settings.windowing = qEnvironmentVariable("OGREQML_WINDOWING", settings.windowing);

    QCommandLineParser parser;
    parser.setApplicationDescription(
        "Ogre 3D + Qt Quick (QML) overlay prototype.\n"
        "Drag the head with the left mouse button; the QML panel on top takes its own clicks.");
    parser.addHelpOption();
    parser.addOption({ { QStringLiteral("u"), QStringLiteral("ui-scale") },
                       "Overlay scaling: none (reflow, fixed text), area, width, height. "
                       "Can also be set with OGREQML_UI_SCALE.",
                       QStringLiteral("mode") });
    parser.addOption({ { QStringLiteral("r"), QStringLiteral("renderer") },
                       "Render system name or fragment, for example vulkan, 3+, es 2, Direct3D9 "
                       "Rendering Subsystem. Overrides what ogre.cfg remembers. "
                       "Can also be set with OGREQML_RENDERER.",
                       QStringLiteral("name") });
    parser.addOption({ { QStringLiteral("w"), QStringLiteral("windowing") },
                       "Window host: qt (Bites' Qt host) or sdl. "
                       "Can also be set with OGREQML_WINDOWING.",
                       QStringLiteral("host") });

    parser.process(arguments);

    settings.uiScaleMode = parser.value(QStringLiteral("ui-scale"));
    if (!parser.value(QStringLiteral("renderer")).isEmpty())
        settings.renderer = parser.value(QStringLiteral("renderer"));
    if (!parser.value(QStringLiteral("windowing")).isEmpty())
        settings.windowing = parser.value(QStringLiteral("windowing"));

    if (settings.windowing != QStringLiteral("qt") && settings.windowing != QStringLiteral("sdl")) {
        qCritical().noquote() << "Unknown windowing host" << settings.windowing
                              << "- expected \"qt\" or \"sdl\".";
        settings.ok = false;
        return settings;
    }
    return settings;
}

/// Starts the app, creates its window and scene, then drives the QML + Ogre frame
/// loop on the Qt event loop. One implementation for both hosts: they share the
/// Bites interface and only differ in how the native window is reached.
template <typename App>
int runApp(const AppSettings& settings)
{
    App context(Ogre::String("OgreQmlProto"));

    // The overlay's QML lives in a Qt resource, compiled in by qt_add_resources.
    context.setQmlSource(QStringLiteral(":/overlay.qml"));
    context.setUiScaleMode(settings.uiScaleMode);
    context.setRenderer(settings.renderer);

    context.initApp();
    if (context.configFailed())
        return 1;

    // Fail early with the reason when the platform's GL integration cannot pair the
    // Qt and Ogre contexts - otherwise the overlay just goes dead mid-run, which is
    // how this misconfiguration looked before run.sh existed (PLAN.md).
    if (const QString why = checkGlIntegration(context.getRenderWindow()); !why.isEmpty()) {
        qCritical().noquote() << "GL integration check:" << why;
        context.shutdown();
        return 1;
    }

    // Orbit uses the scene the app built in createScene(). Its hit test skips the
    // drag when an interactive QML control is under the cursor.
    context.orbit()->setUiHitTest([&context](float x, float y) { return context.wantsMouse(x, y); });

    context.startRenderLoop();
    QGuiApplication::exec();

    // The controls bridge is exposed to QML: take the overlay (and with it the QML
    // engine) down while both are still alive, then the objects the app registered
    // itself.
    context.shutdownOverlay();
    context.removeWindowInputListener(context.orbit());
    delete context.orbit();
    delete context.controls();

    // Bites' closeApp() additionally calls Root::saveConfig(), which would write the
    // render system of *this* run into ogre.cfg - so a single --renderer=vulkan run
    // would silently change the default of every later one. shutdown() is the same
    // teardown without the save; the Root object stays for the process to reclaim.
    context.shutdown();
    return 0;
}

/// True when Qt is running on X11. This Ogre build's windowing plugins only know
/// X11 (PLAN.md §12): Wayland surfaces, eglfs and linuxfb cannot hand over a display
/// Bites' Qt path understands, so the Qt host requires the xcb plugin.
static bool qtXcbPlatform()
{
    return QGuiApplication::platformName() == QLatin1String("xcb");
}

int main(int argc, char** argv)
{
    QStringList arguments;
    for (int i = 0; i < argc; ++i)
        arguments << QString::fromLocal8Bit(argv[i]);

    QGuiApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("OgreQmlProto"));

    const AppSettings settings = settingsFromCommandLine(arguments);
    if (!settings.ok)
        return 1;

    if (settings.windowing == QStringLiteral("sdl")) {
        // SDL2 would pick Wayland on a Wayland session, but this Ogre build's GL
        // plugins only have X11 windowing and Bites' SDL path only forwards an X11
        // window handle (PLAN.md §12), so stay on X11 unless the user picked a driver.
        if (qEnvironmentVariableIsEmpty("SDL_VIDEODRIVER"))
            qputenv("SDL_VIDEODRIVER", "x11");
        return runApp<QmlProtoAppSdl>(settings);
    }

    if (!qtXcbPlatform()) {
        qCritical().noquote()
            << "Qt platform plugin" << QGuiApplication::platformName()
            << "is not supported with --windowing=qt: this Ogre build only has X11"
            << "windowing. Use QT_QPA_PLATFORM=xcb (see run.sh), or --windowing=sdl.";
        return 1;
    }
    return runApp<QmlProtoApp>(settings);
}
