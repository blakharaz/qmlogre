#include "QmlOverlayPanel.h"

namespace {

/// Names in OverlayManager are global; one component, one set of names.
const Ogre::String kOverlayName = "QmlOverlay";
const Ogre::String kPanelName = "QmlPanel";
const Ogre::String kMaterialName = "QmlOverlayMaterial";

} // namespace

void QmlOverlayPanel::createMaterial(const Ogre::String& name, const Ogre::TexturePtr& tex)
{
    Ogre::MaterialManager& mm = Ogre::MaterialManager::getSingleton();

    // May be called again (e.g. after re-creating the overlay); rebuild the
    // existing material in that case instead of failing on a duplicate name.
    Ogre::MaterialPtr mat = mm.getByName(name);
    if (!mat)
        mat = mm.create(name, "General");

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

void QmlOverlayPanel::show(const Ogre::TexturePtr& tex, int winW, int winH)
{
    Ogre::OverlayManager& om = Ogre::OverlayManager::getSingleton();

    // Overlay and element names are global; drop leftovers from a previous call.
    if (Ogre::Overlay* old = om.getByName(kOverlayName))
        om.destroy(old);
    if (om.hasOverlayElement(kPanelName))
        om.destroyOverlayElement(kPanelName);

    mOverlay = static_cast<Ogre::Overlay*>(om.create(kOverlayName));

    mPanel = static_cast<Ogre::PanelOverlayElement*>(om.createOverlayElement("Panel", kPanelName));

    // Relative metrics: the panel always covers the whole viewport, whatever its
    // size, so there is no pixel->fraction conversion to keep in sync. Pixel
    // metrics also follow the viewport (measured: a 100x50 pixel element stays
    // 100x50 at every window size), but for a full-screen blit there is nothing
    // to convert in the first place.
    mPanel->setMetricsMode(Ogre::GMM_RELATIVE);
    mPanel->setPosition(0, 0);
    mPanel->setDimensions(1.0, 1.0);

    createMaterial(kMaterialName, tex);
    mPanel->setMaterialName(kMaterialName);

    mOverlay->add2D(mPanel);
    mOverlay->show();

    // A fresh panel maps the whole texture, but the texture is allocated for the
    // whole screen, not for the window (QmlRenderTarget::initialize): map only the
    // window-sized region now, otherwise the first frame shows the UI shrunk into
    // the panel until some resize event fixes the UV. The Qt host happens to get
    // a resize event while its window is created; SDL does not, which is where
    // this showed up as "rendered at half size until the first resize".
    resize(tex, winW, winH);
}

void QmlOverlayPanel::resize(const Ogre::TexturePtr& tex, int winW, int winH)
{
    if (!mPanel || !tex)
        return;

    // The texture is a fixed allocation that only ever grows; the window-sized
    // image is blitted into its top-left. Map exactly that sub-region onto the
    // full relative panel, so a smaller window samples a smaller texel rect and
    // the blit never stretches the scene (fixed-size text stays pixel-exact).
    const Ogre::uint32 texW = tex->getWidth(), texH = tex->getHeight();
    if (texW && texH)
        mPanel->setUV(0.0f, 0.0f, float(winW) / float(texW), float(winH) / float(texH));

    // Rebind the material's sampler only when the texture object actually changed
    // (i.e. the allocation grew). Ordinary resizes keep the same GPU texture, so
    // the sampler stays valid and cannot latch onto a stale, original-size object.
    Ogre::MaterialPtr mat = mPanel->getMaterial();
    if (mat && mat->getNumTechniques() > 0) {
        Ogre::Pass* pass = mat->getTechnique(0)->getPass(0);
        if (pass && pass->getNumTextureUnitStates() > 0) {
            Ogre::TextureUnitState* tu = pass->getTextureUnitState(0);
            if (tu->_getTexturePtr().get() != tex.get()) {
                tu->setTexture(tex);
                mat->reload();
            }
        }
    }
}

void QmlOverlayPanel::hide()
{
    Ogre::OverlayManager& om = Ogre::OverlayManager::getSingleton();
    if (mOverlay)
        om.destroy(mOverlay);
    if (mPanel)
        om.destroyOverlayElement(mPanel);
    mOverlay = nullptr;
    mPanel = nullptr;
}
