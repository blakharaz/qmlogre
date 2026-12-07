// External consumer of the OgreQml package (PLAN.md §13, issue #27): no sources
// from the ogreqml tree, only find_package(OgreQml) + OgreQml::ogreqml. A dummy
// scene plus the QML overlay through QmlOverlayApplication - the acceptance path
// that was first measured against a scratch application in §13.
#include <QGuiApplication>
#include <QObject>

#include <RTShaderSystem/OgreRTShaderSystem.h>

#include <OverlayBackend.h>
#include <QmlOverlayApplication.h>

/// QML bridge through addContextObject() - the app-side hook of §13's layering.
class Bridge : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString label READ label CONSTANT)

public:
    using QObject::QObject;

    QString label() const
    {
        return QStringLiteral("consumer: overlay from an installed package");
    }
};

class ConsumerApp : public QmlOverlayApplication
{
public:
    using QmlOverlayApplication::QmlOverlayApplication;

protected:
    void createScene() override
    {
        mSmgr = this->getRoot()->createSceneManager("DefaultSceneManager");
        // Bites enables the shader generator globally; RTSS asserts "no active
        // SceneManager" unless each one is registered explicitly - something the
        // component cannot do for a consumer's own scene manager.
        Ogre::RTShader::ShaderGenerator::getSingleton().addSceneManager(mSmgr);

        Ogre::Camera* camera = mSmgr->createCamera("cam");
        camera->setNearClipDistance(0.1f);
        camera->setFarClipDistance(500.0f);
        // The overlay's scene manager listener draws into this viewport; without
        // one, neither the head nor the QML panel reaches the window.
        Ogre::Viewport* vp = this->getRenderWindow()->addViewport(camera);
        vp->setDimensions(0.0f, 0.0f, 1.0f, 1.0f);
        camera->setAutoAspectRatio(true);
        // Same pairing as the prototype: camera at +z, entity at the origin.
        mSmgr->getRootSceneNode()->createChildSceneNode(Ogre::Vector3(0, 0, 100))->attachObject(camera);
        mSmgr->getRootSceneNode()->createChildSceneNode()->attachObject(mSmgr->createEntity("ogrehead.mesh"));

        this->attachSceneManager(mSmgr);
        this->addContextObject(QStringLiteral("bridge"), &mBridge);
    }

private:
    Ogre::SceneManager* mSmgr = nullptr;
    Bridge mBridge;
};

#include "main.moc"

int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("OgreQmlConsumer"));

    ConsumerApp ctx("OgreQmlConsumer");
    // A QML file that is not part of the package - resolved relative to the
    // working directory (see QmlRenderTarget::initialize()).
    ctx.setQmlSource(QStringLiteral("consumer.qml"));
    // No ogre.cfg for this app name: without setRenderer() Bites would sit in
    // its config dialog - the other thing the component cannot decide for a
    // consumer.
    ctx.setRenderer(QStringLiteral("3+"));

    ctx.initApp();
    if (ctx.configFailed())
        return 1;
    if (const QString why = checkGlIntegration(ctx.getRenderWindow()); !why.isEmpty())
    {
        qCritical().noquote() << "GL integration check:" << why;
        // Overlay first: the QML engine and the bridge it uses must still exist.
        ctx.shutdownOverlay();
        ctx.shutdown();
        return 1;
    }

    if (!ctx.overlay() || !ctx.overlay()->isInitialized())
    {
        qCritical() << "consumer: QML overlay failed to initialize";
        ctx.shutdownOverlay();
        ctx.shutdown();
        return 1;
    }

    // Unbuffered and before the frame loop: Qt's own logging is block-buffered
    // when stderr is redirected, and the smoke run ends on kill-on-timeout
    // (§13 scratch-harness note). The second marker is a real readiness check:
    // a window can map even when the QML file failed to load.
    fprintf(stderr, "consumer: window mapped %dx%d\n", ctx.getRenderWindow()->getWidth(),
            ctx.getRenderWindow()->getHeight());
    fprintf(stderr, "consumer: overlay ready\n");
    fflush(stderr);

    ctx.startRenderLoop();
    QGuiApplication::exec();

    ctx.shutdownOverlay();
    ctx.shutdown();
    return 0;
}
