#include "OgreApp.h"
#include <RTShaderSystem/OgreRTShaderSystem.h>

#include <fstream>
#include <memory>

Scene setupScene(Ogre::Root* root, Ogre::RenderWindow* win, bool withHeadEntity)
{
    Scene s;

    s.smgr = root->createSceneManager("DefaultSceneManager");

    Ogre::RTShader::ShaderGenerator::getSingleton().addSceneManager(s.smgr);

    s.camera = s.smgr->createCamera("cam");
    s.camera->setNearClipDistance(0.1f);
    s.camera->setFarClipDistance(500.0f);

    Ogre::SceneNode* camNode = s.smgr->getRootSceneNode()->createChildSceneNode("camNode");
    camNode->setPosition(Ogre::Vector3(0, 0, 100));
    camNode->attachObject(s.camera);

    if (withHeadEntity)
    {
        Ogre::SceneNode* headNode = s.smgr->getRootSceneNode()->createChildSceneNode("headNode");
        s.headNode = headNode;
        s.headEntity = s.smgr->createEntity("ogreHead", "ogrehead.mesh");
        headNode->attachObject(s.headEntity);
    }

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
    // Follow the window, otherwise resizing stretches the scene.
    s.camera->setAutoAspectRatio(true);

    return s;
}

void declareSceneResources(const Ogre::String& mediaDir, bool withHeadEntity)
{
    Ogre::ResourceGroupManager& rgm = Ogre::ResourceGroupManager::getSingleton();

    // Ogre's own media: the render systems load their support shaders from Main, the
    // RTSS its libraries from RTShaderLib. Terrain is skipped, this app has none.
    rgm.addResourceLocation(mediaDir + "/Main", "FileSystem", Ogre::RGN_INTERNAL);
    rgm.addResourceLocation(mediaDir + "/RTShaderLib", "FileSystem", Ogre::RGN_INTERNAL);

    // What setupScene() draws: ogrehead.mesh, and the textures of the one material
    // script it needs (GreenSkin.jpg, spheremap.png, tusk.jpg). Left out for a
    // media-free scene (--no-media, issue #4): the CI toolchain installs only
    // Main/packs/RTShaderLib/Terrain from Media - measured by listing the toolchain
    // release tarball - so these two directories simply are not there. Ogre 14 accepts
    // a missing FileSystem location without a word (measured), but registering them for
    // a scene that loads nothing would leave loadSceneResources()'s "script not found"
    // error in a smoke log where nothing failed.
    if (withHeadEntity)
    {
        rgm.addResourceLocation(mediaDir + "/models", "FileSystem", Ogre::RGN_DEFAULT);
        rgm.addResourceLocation(mediaDir + "/materials/textures", "FileSystem", Ogre::RGN_DEFAULT);
    }

    // materials/scripts is deliberately *not* a location: a group that contains it
    // is parsed file by file, and the installed tree is full of sample materials
    // that reference media (and shader features) this app does not have. The
    // Vulkan render system reported 29 ScriptCompiler errors and 5 GLSLang
    // failures from them alone; the one script we want is loaded explicitly below.
}

void loadSceneResources(const Ogre::String& mediaDir, bool withHeadEntity)
{
    const Ogre::String script = mediaDir + "/materials/scripts/Ogre.material";

    // A media-free scene (--no-media, issue #4) draws no entity, so there is no
    // material to parse and no error to report about one.
    std::unique_ptr<std::ifstream> scriptFile;
    if (withHeadEntity)
        scriptFile = std::make_unique<std::ifstream>(script);

    if (scriptFile && scriptFile->is_open())
    {
        // Named "Ogre.material" so script errors point at the file, not the path.
        // freeOnClose=false: this scope's unique_ptr owns the stream, and it
        // outlives the DataStreamPtr.
        Ogre::DataStreamPtr stream(
            std::make_unique<Ogre::FileStreamDataStream>("Ogre.material", scriptFile.get(), false).release());
        Ogre::MaterialManager::getSingleton().parseScript(stream, Ogre::RGN_DEFAULT);
    }
    else if (withHeadEntity)
    {
        // Not fatal: the entity then falls back to untextured passes, and the mesh
        // lookup reports the same broken media directory if that is the cause.
        Ogre::LogManager::getSingleton().logError("Media script " + script +
                                                  " not found - ogrehead.mesh will be untextured");
    }

    Ogre::ResourceGroupManager::getSingleton().initialiseAllResourceGroups();
}
