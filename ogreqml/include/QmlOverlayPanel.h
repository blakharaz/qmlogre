#pragma once

#include <Ogre.h>
#include <OgreOverlay.h>
#include <OgreOverlayManager.h>
#include <OgrePanelOverlayElement.h>

/// The Ogre side of a QML overlay: a full-screen `PanelOverlayElement` drawing the
/// texture a `QmlRenderTarget` renders into.
///
/// Names in `OverlayManager` are global, so `show()` drops the instances of a
/// previous call instead of failing on the duplicate name. The panel samples the
/// texture through a material, so `hide()` has to run before the overlay goes away
/// for good (see the note about the sampler in `resize()`).
class QmlOverlayPanel
{
public:
    /// Creates the overlay and panel drawing `tex`, and maps the `winW` x `winH`
    /// region of it. `winW`/`winH` are the overlay's pixel size, not the texture's:
    /// the texture is allocated for the largest size seen so it survives a resize
    /// (see QmlRenderTarget::ensureOgreTexture), so the panel starts out mapping
    /// only the window-sized top-left region of it.
    void show(const Ogre::TexturePtr& tex, int winW, int winH);

    /// Maps the window-sized sub-region of the (possibly larger) texture onto the
    /// full panel, and rebinds the material's sampler when the texture object
    /// itself changed.
    void resize(const Ogre::TexturePtr& tex, int winW, int winH);

    /// Removes overlay and element from `OverlayManager`.
    void hide();

    Ogre::Overlay* overlay() const { return mOverlay; }
    Ogre::PanelOverlayElement* panel() const { return mPanel; }

private:
    /// Unlit, alpha-blended, clamped single-texture material used by the panel.
    static void createMaterial(const Ogre::String& name, const Ogre::TexturePtr& tex);

    Ogre::Overlay* mOverlay = nullptr;
    Ogre::PanelOverlayElement* mPanel = nullptr;
};
