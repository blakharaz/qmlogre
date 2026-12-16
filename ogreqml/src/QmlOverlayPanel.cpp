#include "QmlOverlayPanel.h"

#include "OverlayNaming.h"
#include "QmlPanelMaterial.h"

#include <atomic>

QmlOverlayPanel::QmlOverlayPanel()
{
    // Function-local static: unique per panel, no global mutable state. The
    // suffix keeps two instances from deleting each other's global resources.
    static std::atomic<int> nextId{0};
    const OverlayInstanceNames names = overlayInstanceNames(nextId.fetch_add(1));
    mOverlayName = names.overlay;
    mPanelName = names.panel;
    mMaterialName = names.material;
}

void QmlOverlayPanel::show(const Ogre::TexturePtr& tex, int winW, int winH, bool flipV)
{
    // A repeated show() replaces this instance's own resources, never another
    // panel's. Call hide() first so no dangling handles survive the replacement.
    hide();

    Ogre::OverlayManager& om = Ogre::OverlayManager::getSingleton();
    mOverlay = om.create(mOverlayName);
    mPanel = static_cast<Ogre::PanelOverlayElement*>(om.createOverlayElement("Panel", mPanelName));

    // Relative metrics: the panel always covers the whole viewport, whatever its
    // size, so there is no pixel->fraction conversion to keep in sync. Pixel
    // metrics also follow the viewport (measured: a 100x50 pixel element stays
    // 100x50 at every window size), but for a full-screen blit there is nothing
    // to convert in the first place.
    mPanel->setMetricsMode(Ogre::GMM_RELATIVE);
    mPanel->setPosition(0, 0);
    mPanel->setDimensions(1.0, 1.0);

    createQmlPanelMaterial(mMaterialName, tex);
    mPanel->setMaterialName(mMaterialName);

    mOverlay->add2D(mPanel);
    mOverlay->show();

    // A fresh panel maps the whole texture, but the texture is allocated for the
    // whole screen, not for the window (QmlRenderTarget::initialize): map only the
    // window-sized region now, otherwise the first frame shows the UI shrunk into
    // the panel until some resize event fixes the UV. The Qt host happens to get
    // a resize event while its window is created; SDL does not, which is where
    // this showed up as "rendered at half size until the first resize".
    (void)resize(tex, winW, winH, flipV);
}

bool QmlOverlayPanel::resize(const Ogre::TexturePtr& tex, int winW, int winH, bool flipV)
{
    // The UV mapping and the sampler-swap rule live in mapQmlPanelTexture,
    // shared with QmlPanelOverlayElement so both paths map the region identically.
    // mMaterialName is both the handle hide() removes by and the ownership marker -
    // a swap moves it to the clone this class created, an application material never
    // lands in it.
    const QmlPanelMapping mapped = mapQmlPanelTexture(mPanel, tex, winW, winH, flipV, mMaterialName);
    if (!mapped.materialName.empty())
        mMaterialName = mapped.materialName;
    return mapped.mapped;
}

void QmlOverlayPanel::hide()
{
    // Bites' shutdown() may destroy OverlayManager before the application's
    // destructor reaches us; with nothing left to release, do not touch the
    // singleton (getSingleton() asserts when it is gone).
    if (!mOverlay && !mPanel)
        return;

    if (Ogre::OverlayManager* om = Ogre::OverlayManager::getSingletonPtr())
    {
        if (mOverlay)
            om->destroy(mOverlay);
        if (mPanel)
            om->destroyOverlayElement(mPanel);
    }
    mOverlay = nullptr;
    mPanel = nullptr;

    // The material holds the texture; this panel owns its per-instance name.
    if (Ogre::MaterialManager* mm = Ogre::MaterialManager::getSingletonPtr())
        mm->remove(mMaterialName);
}
