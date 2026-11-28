#include "OgreApp.h"
#include <RTShaderSystem/OgreRTShaderSystem.h>

#include <fstream>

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

    std::ifstream* file = new std::ifstream(script);
    if (file->is_open()) {
        // Named "Ogre.material" so script errors point at the file, not the path.
        Ogre::DataStreamPtr stream(new Ogre::FileStreamDataStream("Ogre.material", file));
        Ogre::MaterialManager::getSingleton().parseScript(stream, Ogre::RGN_DEFAULT);
    } else {
        delete file;
        // Not fatal: the entity then falls back to untextured passes, and the mesh
        // lookup reports the same broken media directory if that is the cause.
        Ogre::LogManager::getSingleton().logError(
            "Media script " + script + " not found - ogrehead.mesh will be untextured");
    }

    Ogre::ResourceGroupManager::getSingleton().initialiseAllResourceGroups();
}

void createOverlayMaterial(const Ogre::String& matName, const Ogre::TexturePtr& tex)
{
    Ogre::MaterialManager& mm = Ogre::MaterialManager::getSingleton();

    // May be called again (e.g. after re-creating the overlay); rebuild the
    // existing material in that case instead of failing on a duplicate name.
    Ogre::MaterialPtr mat = mm.getByName(matName);
    if (!mat)
        mat = mm.create(matName, "General");

    mat->removeAllTechniques();
    Ogre::Pass* pass = mat->createTechnique()->createPass();
    pass->setLightingEnabled(false);
    pass->setDepthCheckEnabled(false);
    pass->setDepthWriteEnabled(false);
    pass->setSceneBlending(Ogre::SBT_TRANSPARENT_ALPHA);

    Ogre::TextureUnitState* tu = pass->createTextureUnitState();
    tu->setTexture(tex);
    tu->setTextureAddressingMode(Ogre::TextureUnitState::TAM_CLAMP);
}

QmlOverlayStage setupQmlOverlay(const Ogre::TexturePtr& tex, int winW, int winH)
{
    Ogre::OverlayManager& om = Ogre::OverlayManager::getSingleton();

    // Overlay and element names are global; drop leftovers from a previous call.
    if (Ogre::Overlay* old = om.getByName("QmlOverlay"))
        om.destroy(old);
    if (om.hasOverlayElement("QmlPanel"))
        om.destroyOverlayElement("QmlPanel");

    QmlOverlayStage stage;
    stage.overlay = om.create("QmlOverlay");

    stage.panel = static_cast<Ogre::PanelOverlayElement*>(om.createOverlayElement("Panel", "QmlPanel"));

    // Relative metrics: the panel always covers the whole viewport, whatever its
    // size, so there is no pixel->fraction conversion to keep in sync. Pixel
    // metrics also follow the viewport (measured: a 100x50 pixel element stays
    // 100x50 at every window size), but for a full-screen blit there is nothing
    // to convert in the first place.
    stage.panel->setMetricsMode(Ogre::GMM_RELATIVE);
    stage.panel->setPosition(0, 0);
    stage.panel->setDimensions(1.0, 1.0);

    createOverlayMaterial("QmlOverlayMaterial", tex);
    stage.panel->setMaterialName("QmlOverlayMaterial");

    stage.overlay->add2D(stage.panel);
    stage.overlay->show();

    // A fresh panel maps the whole texture, but the texture is allocated for the
    // whole screen, not for the window (QmlRenderTarget::initialize): map only the
    // window-sized region now, otherwise the first frame shows the UI shrunk into
    // the panel until some resize event fixes the UV. The Qt host happens to get
    // a resize event while its window is created; SDL does not, which is where
    // this showed up as "rendered at half size until the first resize".
    resizeQmlOverlay(stage, tex, winW, winH);

    return stage;
}

void resizeQmlOverlay(const QmlOverlayStage& stage, const Ogre::TexturePtr& tex, int winW, int winH)
{
    if (!stage.panel || !tex)
        return;

    // The texture is a fixed allocation that only ever grows; the window-sized
    // image is blitted into its top-left. Map exactly that sub-region onto the
    // full relative panel, so a smaller window samples a smaller texel rect and
    // the blit never stretches the scene (fixed-size text stays pixel-exact).
    if (tex->getWidth() && tex->getHeight())
    {
        const Ogre::uint32 texW = tex->getWidth();
        const Ogre::uint32 texH = tex->getHeight();
        stage.panel->setUV(0.0f, 0.0f, float(winW) / float(texW), float(winH) / float(texH));
    }

    // Rebind the material's sampler only when the texture object actually changed
    // (i.e. the allocation grew). Ordinary resizes keep the same GPU texture, so
    // the sampler stays valid and cannot latch onto a stale, original-size object.
    Ogre::MaterialPtr mat = stage.panel->getMaterial();
    if (mat && mat->getNumTechniques() > 0)
    {
        const Ogre::Pass* pass = mat->getTechnique(0)->getPass(0);
        if (pass && pass->getNumTextureUnitStates() > 0)
        {
            Ogre::TextureUnitState* tu = pass->getTextureUnitState(0);
            if (tu->_getTexturePtr().get() != tex.get())
            {
                tu->setTexture(tex);
                mat->reload();
            }
        }
    }
}

void destroyQmlOverlay(const QmlOverlayStage& stage)
{
    Ogre::OverlayManager& om = Ogre::OverlayManager::getSingleton();
    if (stage.overlay)
        om.destroy(stage.overlay);
    if (stage.panel)
        om.destroyOverlayElement(stage.panel);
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
