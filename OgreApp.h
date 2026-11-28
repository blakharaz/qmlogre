#pragma once

#include <functional>

#include <Ogre.h>
#include <OgreInput.h>

struct Scene
{
    Ogre::SceneManager* smgr = nullptr;
    Ogre::Camera* camera = nullptr;
    Ogre::SceneNode* headNode = nullptr;
    Ogre::Entity* headEntity = nullptr;
};

Scene setupScene(Ogre::Root* root, Ogre::RenderWindow* win);

/// Declares and loads only the media setupScene() uses, instead of letting Bites
/// read the installed resources.cfg and pull in the whole Ogre media tree.
/// `mediaDir` is that tree's root (Bites' getDefaultMediaDir()). Bites' setup()
/// calls the first after Root::initialise() and the second after the window
/// exists - that order matters: the script registers materials whose textures are
/// only findable once the groups are initialised. See the .cpp for why the sample
/// materials are left out.
void declareSceneResources(const Ogre::String& mediaDir);
void loadSceneResources(const Ogre::String& mediaDir);

class OrbitInput : public OgreBites::InputListener
{
public:
    /// Ogre fires every listener for every event, so orbiting has to opt out
    /// itself when the pointer is over an interactive QML control.
    void setUiHitTest(std::function<bool(float, float)> test)
    {
        mUiHitTest = std::move(test);
    }

    /// Receives the orbit delta in degrees (pitch, yaw). The scene pose lives in
    /// SceneControls, so a drag and the QML sliders drive the same angles.
    void setRotateHandler(std::function<void(float, float)> handler)
    {
        mRotateHandler = std::move(handler);
    }

    bool mousePressed(const OgreBites::MouseButtonEvent& evt) override;
    bool mouseReleased(const OgreBites::MouseButtonEvent& evt) override;
    bool mouseMoved(const OgreBites::MouseMotionEvent& evt) override;

private:
    bool down = false;
    /// Last pointer position; Ogre::Real so orbit deltas never round through int.
    Ogre::Real lx = 0;
    Ogre::Real ly = 0;
    std::function<bool(float, float)> mUiHitTest;
    std::function<void(float, float)> mRotateHandler;
};
