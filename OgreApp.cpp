#include "OgreApp.h"
#include <RTShaderSystem/OgreRTShaderSystem.h>

Scene setupScene(Ogre::Root* root, Ogre::RenderWindow* win) {
    Scene s;

    s.smgr = root->createSceneManager("DefaultSceneManager");

    Ogre::RTShader::ShaderGenerator::getSingleton().addSceneManager(s.smgr);

    s.camera = s.smgr->createCamera("cam");
    s.camera->setNearClipDistance(0.1f);
    s.camera->setFarClipDistance(500.0f);

    Ogre::SceneNode* camNode = s.smgr->getRootSceneNode()->createChildSceneNode("camNode");
    camNode->setPosition(Ogre::Vector3(0, 0, 100));
    camNode->attachObject(s.camera);

    Ogre::SceneNode* headNode = s.smgr->getRootSceneNode()->createChildSceneNode("headNode");
    headNode->attachObject(s.smgr->createEntity("ogreHead", "ogrehead.mesh"));

    Ogre::SceneNode* lightNode = camNode->createChildSceneNode("lightNode");
    Ogre::Light* light = s.smgr->createLight("mainLight");
    light->setType(Ogre::Light::LT_POINT);
    light->setDiffuseColour(Ogre::ColourValue(1.0f, 1.0f, 1.0f));
    light->setAttenuation(500.0f, 1.0f, 0.0f, 0.0f);
    lightNode->attachObject(light);

    Ogre::SceneNode* fillNode = camNode->createChildSceneNode("fillNode");
    fillNode->translate(0, 5, 0);
    Ogre::Light* fill = s.smgr->createLight("fillLight");
    fill->setType(Ogre::Light::LT_POINT);
    fill->setDiffuseColour(Ogre::ColourValue(0.3f, 0.3f, 0.5f));
    fill->setAttenuation(500.0f, 1.0f, 0.0f, 0.0f);
    fillNode->attachObject(fill);

    s.smgr->setAmbientLight(Ogre::ColourValue(0.3f, 0.3f, 0.3f));
    s.smgr->setShadowTechnique(Ogre::SHADOWTYPE_NONE);

    Ogre::Viewport* vp = win->addViewport(s.camera);
    vp->setDimensions(0.0f, 0.0f, 1.0f, 1.0f);
    vp->setBackgroundColour(Ogre::ColourValue(0.2f, 0.2f, 0.2f));
    s.camera->setAspectRatio(Ogre::Real(win->getWidth()) / Ogre::Real(win->getHeight()));

    return s;
}

bool OrbitInput::mousePressed(const OgreBites::MouseButtonEvent& evt) {
    down = true;
    lx = evt.x;
    ly = evt.y;
    return true;
}

bool OrbitInput::mouseReleased(const OgreBites::MouseButtonEvent&) {
    down = false;
    return true;
}

bool OrbitInput::mouseMoved(const OgreBites::MouseMotionEvent& evt) {
    if (!down) return true;
    float dx = (evt.x - lx) * 0.4f;
    float dy = (evt.y - ly) * 0.2f;
    Ogre::SceneNode* headNode = scene.smgr->getSceneNode("headNode");
    if (headNode) {
        headNode->rotate(Ogre::Vector3::UNIT_Y, Ogre::Degree(-dx));
        headNode->rotate(Ogre::Vector3::UNIT_X, Ogre::Degree(dy));
    }
    lx = evt.x;
    ly = evt.y;
    return true;
}
