#include "QmlOverlayPanel.h"

#include "QmlPanelMaterial.h"

namespace
{

    /// Names in OverlayManager are global; one component, one set of names.
    const Ogre::String kOverlayName = "QmlOverlay";
    const Ogre::String kPanelName = "QmlPanel";
    const Ogre::String kMaterialName = "QmlOverlayMaterial";

} // namespace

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

    createQmlPanelMaterial(kMaterialName, tex);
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
    // The UV mapping and the sampler-rebinding rule live in mapQmlPanelTexture,
    // shared with QmlPanelOverlayElement so both paths map the region identically.
    mapQmlPanelTexture(mPanel, tex, winW, winH);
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
