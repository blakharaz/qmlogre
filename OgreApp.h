#pragma once

#include <Ogre.h>
#include <OgreInput.h>

struct Scene {
    Ogre::SceneManager* smgr = nullptr;
    Ogre::Camera* camera = nullptr;
};

Scene setupScene(Ogre::Root* root, Ogre::RenderWindow* win);

class OrbitInput : public OgreBites::InputListener {
public:
    OrbitInput(Scene& s) : scene(s) {}
    bool mousePressed(const OgreBites::MouseButtonEvent& evt) override;
    bool mouseReleased(const OgreBites::MouseButtonEvent& evt) override;
    bool mouseMoved(const OgreBites::MouseMotionEvent& evt) override;
private:
    Scene& scene;
    bool down = false;
    int lx = 0, ly = 0;
};
