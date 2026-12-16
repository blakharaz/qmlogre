#pragma once

#include <Ogre.h>
#include <OgreOverlay.h>
#include <OgreOverlayManager.h>
#include <OgrePanelOverlayElement.h>

/// The Ogre side of a QML overlay: a full-screen `PanelOverlayElement` drawing the
/// texture a `QmlRenderTarget` renders into.
///
/// Names in `OverlayManager` are global, so each instance gets its own suffix at
/// construction - two panels cannot invalidate each other's overlay/element. A
/// repeated `show()` on the same instance replaces only that instance's resources.
/// The panel samples the texture through a material, so `hide()` has to run before
/// the overlay goes away for good (see the note about the sampler in `resize()`).
class QmlOverlayPanel
{
public:
    QmlOverlayPanel();

    // Each instance owns raw OverlayManager handles and a unique set of names:
    // copying would give two owners the same resources.
    QmlOverlayPanel(const QmlOverlayPanel&) = delete;
    QmlOverlayPanel& operator=(const QmlOverlayPanel&) = delete;

    /// Creates the overlay and panel drawing `tex`, and maps the `winW` x `winH`
    /// region of it. `winW`/`winH` are the overlay's pixel size, not the texture's:
    /// the texture is allocated for the largest size seen so it survives a resize
    /// (see QmlRenderTarget::ensureOgreTexture), so the panel starts out mapping
    /// only the window-sized top-left region of it. `flipV` matches the texture's
    /// row order (QmlRenderTarget::textureIsBottomUp).
    void show(const Ogre::TexturePtr& tex, int winW, int winH, bool flipV = false);

    /// Maps the window-sized sub-region of the (possibly larger) texture onto the
    /// full panel, and rebinds the material's sampler when the texture object
    /// itself changed. Returns false when the sampler could not be adopted (the
    /// panel then keeps its previous material and UV region; retry later).
    bool resize(const Ogre::TexturePtr& tex, int winW, int winH, bool flipV = false);

    /// Removes overlay and element from `OverlayManager`.
    void hide();

    Ogre::Overlay* overlay() const
    {
        return mOverlay;
    }
    Ogre::PanelOverlayElement* panel() const
    {
        return mPanel;
    }

private:
    // Per-instance names (OverlayManager's namespace is global).
    Ogre::String mOverlayName;
    Ogre::String mPanelName;
    Ogre::String mMaterialName;

    Ogre::Overlay* mOverlay = nullptr;
    Ogre::PanelOverlayElement* mPanel = nullptr;
};
