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
/// panel, and swaps the material when the texture object actually changed (growing
/// the allocation, or any case that hands over a recreated texture). An ordinary
/// readback resize keeps the same GPU texture, so no swap happens. When one does, the
/// material in use is *cloned* under a fresh, unclaimed name - recipe preserved, so
/// an XML-supplied material keeps its blending and units, but the RTSS-generated
/// techniques (still bound to the old texture) are dropped so the shader scheme
/// regenerates from the updated recipe - and only its first texture unit is rebound;
/// the panel is switched to the clone and the superseded material is removed.
/// (Rebuilding in place would drop the RTSS program - shader-only render
/// systems abort - and `mat->reload()` on the unchanged material was measured to keep
/// sampling the old texture.)
/// Returns the name of the material the panel samples now - callers that remove
/// their material at teardown must update their stored name when a swap changed it.
/// `flipV` says the texture's rows are bottom-up (GL's native readback order, see
/// OverlayBackend::readbackIsBottomUp): the panel then samples the region with an
/// inverted V, which is where the flip moves from the per-frame copy to free.
Ogre::String mapQmlPanelTexture(Ogre::PanelOverlayElement* panel, const Ogre::TexturePtr& tex, int winW, int winH,
                                bool flipV = false);
