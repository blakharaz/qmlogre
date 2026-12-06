#include "OgreApp.h"
#include <RTShaderSystem/OgreRTShaderSystem.h>

#include <fstream>
#include <memory>

Scene setupScene(Ogre::Root* root, Ogre::RenderWindow* win)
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

    Ogre::SceneNode* headNode = s.smgr->getRootSceneNode()->createChildSceneNode("headNode");
    s.headNode = headNode;
    s.headEntity = s.smgr->createEntity("ogreHead", "ogrehead.mesh");
    headNode->attachObject(s.headEntity);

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

void declareSceneResources(const Ogre::String& mediaDir)
{
    Ogre::ResourceGroupManager& rgm = Ogre::ResourceGroupManager::getSingleton();

    // Ogre's own media: the render systems load their support shaders from Main, the
    // RTSS its libraries from RTShaderLib. Terrain is skipped, this app has none.
    rgm.addResourceLocation(mediaDir + "/Main", "FileSystem", Ogre::RGN_INTERNAL);
    rgm.addResourceLocation(mediaDir + "/RTShaderLib", "FileSystem", Ogre::RGN_INTERNAL);

    // What setupScene() draws: ogrehead.mesh, and the textures of the one material
    // script it needs (GreenSkin.jpg, spheremap.png, tusk.jpg).
    rgm.addResourceLocation(mediaDir + "/models", "FileSystem", Ogre::RGN_DEFAULT);
    rgm.addResourceLocation(mediaDir + "/materials/textures", "FileSystem", Ogre::RGN_DEFAULT);

    // materials/scripts is deliberately *not* a location: a group that contains it
    // is parsed file by file, and the installed tree is full of sample materials
    // that reference media (and shader features) this app does not have. The
    // Vulkan render system reported 29 ScriptCompiler errors and 5 GLSLang
    // failures from them alone; the one script we want is loaded explicitly below.
}

void loadSceneResources(const Ogre::String& mediaDir)
{
    const Ogre::String script = mediaDir + "/materials/scripts/Ogre.material";

    auto file = std::make_unique<std::ifstream>(script);
    if (file->is_open())
    {
        // Named "Ogre.material" so script errors point at the file, not the path.
        // freeOnClose=false: this scope's unique_ptr owns the stream, and it
        // outlives the DataStreamPtr.
        Ogre::DataStreamPtr stream(
            std::make_unique<Ogre::FileStreamDataStream>("Ogre.material", file.get(), false).release());
        Ogre::MaterialManager::getSingleton().parseScript(stream, Ogre::RGN_DEFAULT);
    }
    else
    {
        // Not fatal: the entity then falls back to untextured passes, and the mesh
        // lookup reports the same broken media directory if that is the cause.
        Ogre::LogManager::getSingleton().logError("Media script " + script +
                                                  " not found - ogrehead.mesh will be untextured");
    }

    Ogre::ResourceGroupManager::getSingleton().initialiseAllResourceGroups();
}

bool OrbitInput::mousePressed(const OgreBites::MouseButtonEvent& evt)
{
    if (evt.button != OgreBites::BUTTON_LEFT)
        return false;
    if (mUiHitTest && mUiHitTest(float(evt.x), float(evt.y)))
        return false;

    down = true;
    lx = static_cast<Ogre::Real>(evt.x);
    ly = static_cast<Ogre::Real>(evt.y);
    return true;
}

bool OrbitInput::mouseReleased(const OgreBites::MouseButtonEvent&)
{
    down = false;
    return true;
}

bool OrbitInput::mouseMoved(const OgreBites::MouseMotionEvent& evt)
{
    if (!down || !mRotateHandler)
        return false;

    // Same sign as the sliders: dragging right/into positive yaw and down into
    // positive pitch, so a drag and a slider never disagree.
    const auto x = static_cast<Ogre::Real>(evt.x);
    const auto y = static_cast<Ogre::Real>(evt.y);
    const Ogre::Real yaw = (x - lx) * 0.4f;
    const Ogre::Real pitch = (y - ly) * 0.2f;

    mRotateHandler(pitch, yaw);

    lx = x;
    ly = y;
    return true;
}
