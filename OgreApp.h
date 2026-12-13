#pragma once

#include <Ogre.h>

struct Scene
{
    Ogre::SceneManager* smgr = nullptr;
    Ogre::Camera* camera = nullptr;
    Ogre::SceneNode* headNode = nullptr;
    Ogre::Entity* headEntity = nullptr;
};

/// Builds the demo scene. `withHeadEntity` adds the `ogrehead.mesh` entity the demo
/// draws; the headless smoke run (issue #4) passes false, because that mesh is not
/// installed by the CI toolchain and the part under test - the QML overlay panel -
/// needs no Ogre media at all. With false the Scene still gets a SceneManager, camera,
/// lights and viewport, so the render loop composites real frames and the overlay pump
/// runs.
Scene setupScene(Ogre::Root* root, Ogre::RenderWindow* win, bool withHeadEntity);

/// Declares and loads only the media setupScene() uses, instead of letting Bites
/// read the installed resources.cfg and pull in the whole Ogre media tree.
/// `mediaDir` is that tree's root (Bites' getDefaultMediaDir()). Bites' setup()
/// calls the first after Root::initialise() and the second after the window
/// exists - that order matters: the script registers materials whose textures are
/// only findable once the groups are initialised. See the .cpp for why the sample
/// materials are left out, and for what `withHeadEntity` skips (a media-free scene
/// registers no locations and parses no material script, so its log says nothing
/// about media it never asked for).
void declareSceneResources(const Ogre::String& mediaDir, bool withHeadEntity);
void loadSceneResources(const Ogre::String& mediaDir, bool withHeadEntity);
