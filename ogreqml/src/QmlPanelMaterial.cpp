#include "QmlPanelMaterial.h"

#include "OverlayScaling.h"

void createQmlPanelMaterial(const Ogre::String& name, const Ogre::TexturePtr& tex)
{
    Ogre::MaterialManager& mm = Ogre::MaterialManager::getSingleton();

    // May be called again (e.g. after re-creating the overlay); rebuild the
    // existing material in that case instead of failing on a duplicate name.
    Ogre::MaterialPtr mat = mm.getByName(name);
    if (!mat)
        mat = mm.create(name, Ogre::RGN_DEFAULT);

    mat->removeAllTechniques();
    Ogre::Pass* pass = mat->createTechnique()->createPass();
    pass->setLightingEnabled(false);
    pass->setDepthCheckEnabled(false);
    pass->setDepthWriteEnabled(false);
    // The QML readback hands over premultiplied pixels (the Qt scene graph's
    // native format, and what glReadPixels returns unconverted), so composite with
    // src * 1 + dst * (1 - srcAlpha) - Ogre's documented blend for premultiplied
    // textures - instead of the straight-alpha SBT_TRANSPARENT_ALPHA default.
    pass->setSceneBlending(Ogre::SBF_ONE, Ogre::SBF_ONE_MINUS_SOURCE_ALPHA);

    Ogre::TextureUnitState* tu = pass->createTextureUnitState();
    tu->setTexture(tex);
    tu->setTextureAddressingMode(Ogre::TextureUnitState::TAM_CLAMP);
}

void mapQmlPanelTexture(Ogre::PanelOverlayElement* panel, const Ogre::TexturePtr& tex, int winW, int winH, bool flipV)
{
    if (!panel || !tex)
        return;

    // The texture is a fixed allocation that only ever grows; the window-sized
    // image is written into its top-left. Map exactly that sub-region onto the
    // full relative panel, so a smaller window samples a smaller texel rect and
    // the copy never stretches the scene (fixed-size text stays pixel-exact).
    const Ogre::uint32 texW = tex->getWidth();
    if (const Ogre::uint32 texH = tex->getHeight(); texW && texH)
    {
        // A bottom-up frame (flipV): the panel's top edge samples the last row
        // of the region instead of the first - the flip the readback no longer does.
        const QmlPanelUvRect uv = qmlPanelUvRect(winW, winH, int(texW), int(texH), flipV);
        panel->setUV(uv.left, uv.top, uv.right, uv.bottom);
    }

    // Rebind the material's sampler only when the texture object actually changed
    // (i.e. the allocation grew). Ordinary resizes keep the same GPU texture, so
    // the sampler stays valid and cannot latch onto a stale, original-size object.
    Ogre::MaterialPtr mat = panel->getMaterial();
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
