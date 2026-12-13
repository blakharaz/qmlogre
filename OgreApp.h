#pragma once

#include <Ogre.h>

struct Scene
{
    Ogre::SceneManager* smgr = nullptr;
    Ogre::Camera* camera = nullptr;
    Ogre::SceneNode* headNode = nullptr;
    Ogre::Entity* headEntity = nullptr;
};

/// Builds the demo scene. `withHeadEntity` adds the `ogrehead.mesh` entity that
/// setupScene() draws and the material it loads; the headless smoke run (issue #4)
/// passes false, because that mesh is sample media the CI toolchain does not
/// install, and the part under test - the QML overlay panel - needs no Ogre media
/// at all. With false the Scene still gets a SceneManager, camera, lights and
/// viewport, so the render loop composites real frames and the overlay pump runs.
Scene setupScene(Ogre::Root* root, Ogre::RenderWindow* win, bool withHeadEntity = true);

/// Declares and loads only the media setupScene() uses, instead of letting Bites
/// read the installed resources.cfg and pull in the whole Ogre media tree.
/// `mediaDir` is that tree's root (Bites' getDefaultMediaDir()). Bites' setup()
/// calls the first after Root::initialise() and the second after the window
/// exists - that order matters: the script registers materials whose textures are
/// only findable once the groups are initialised. See the .cpp for why the sample
/// materials are left out.
void declareSceneResources(const Ogre::String& mediaDir);
void loadSceneResources(const Ogre::String& mediaDir);
