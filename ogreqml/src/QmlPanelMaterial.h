#pragma once

#include <Ogre.h>
#include <OgrePanelOverlayElement.h>

/// The material and texture-region plumbing a QML panel needs, shared by
/// `QmlOverlayPanel` (created from C++) and `QmlPanelOverlayElement` (declared in
/// `.overlay` XML) so there is exactly one copy of the measured UV logic.

/// Unlit, alpha-blended, clamped single-texture material. Rebuilds the material in
/// place when `name` already exists: MaterialManager names are global and the overlay
/// may be re-shown after a teardown.
void createQmlPanelMaterial(const Ogre::String& name, const Ogre::TexturePtr& tex);

/// Maps the `winW` x `winH` region of the (possibly larger) texture onto the whole
/// panel, and rebinds the material's sampler only when the texture object actually
/// changed. Growing the allocation is the only case that rebinds; an ordinary resize
/// keeps the same GPU texture, so the sampler cannot latch onto a stale object.
void mapQmlPanelTexture(Ogre::PanelOverlayElement* panel, const Ogre::TexturePtr& tex,
                        int winW, int winH);
