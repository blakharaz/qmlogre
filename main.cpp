#include <QApplication>
#include <OgreApplicationContextQt.h>
#include "OgreApp.h"

int main(int argc, char *argv[]) {
    QApplication app(argc, argv);

    OgreBites::ApplicationContextQt ctx("OgreQmlProto");
    ctx.useQtEventLoop(true);
    ctx.initApp();

    auto* win = ctx.getRenderWindow();
    auto* root = ctx.getRoot();

    auto scene = setupScene(root, win);

    OrbitInput input(scene);
    ctx.addInputListener(&input);
    ctx.startTimer(16);

    return app.exec();
}
