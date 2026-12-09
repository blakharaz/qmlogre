#include "QmlPanelMaterial.h"

#include "OverlayScaling.h"

#include <QDebug>
#include <format>

namespace
{

    /// Fresh clone of `current` under an unused name, sampling `tex` through its first
    /// texture unit. The recipe survives - blending, extra passes and units included,
    /// which is what an XML-supplied material keeps - only the sampled object changes.
    /// The name is checked against the manager before claiming it: adopting an existing
    /// (possibly application-owned) name would let the panel's teardown remove a material
    /// it does not own. Null when no free name was found or Ogre refused the clone.
    Ogre::MaterialPtr clonePanelMaterialWithTexture(const Ogre::MaterialPtr& current, const Ogre::TexturePtr& tex)
    {
        Ogre::MaterialManager& mm = Ogre::MaterialManager::getSingleton();
        const Ogre::String base = current->getName() + "_" + tex->getName();
        for (int attempt = 0; attempt < 32; ++attempt)
        {
            const Ogre::String name = attempt == 0 ? base : std::format("{}_{}", base, attempt);
            if (mm.getByName(name))
                continue; // someone else's material owns this name - never take it over

            Ogre::MaterialPtr clone = current->clone(name);
            // Chained rather than through Pass*/Technique* locals: Sonar's S5350 wants
            // any named pointer local const, but rebinding the texture unit needs the
            // non-const chain all the way down.
            if (!clone || clone->getNumTechniques() == 0 || clone->getTechnique(0)->getNumPasses() == 0 ||
                clone->getTechnique(0)->getPass(0)->getNumTextureUnitStates() == 0)
            {
                if (clone)
                    mm.remove(name);
                continue;
            }

            clone->getTechnique(0)->getPass(0)->getTextureUnitState(0)->setTexture(tex);
            return clone;
        }

        qWarning() << "QmlPanelMaterial: no free material name for the texture swap of" << current->getName();
        return {};
    }

    /// Swaps the panel's material when its sampler points at a different texture object.
    /// Rebuilding in place is not an option (measured): removeAllTechniques drops the RTSS
    /// program attached to the old Technique, and a shader-only render system aborts with
    /// "no Vertex Shader" on the next frame. A fresh material under a fresh name goes
    /// through exactly the show() path - RTSS generates the program, and the render system
    /// resolves the new texture with nothing cached - then the superseded material is
    /// removed. (mat->reload() alone was measured to keep sampling the previous texture
    /// after the texture object was swapped.)
    void swapPanelMaterialIfRebound(const Ogre::MaterialPtr& mat, Ogre::PanelOverlayElement* panel,
                                    const Ogre::TexturePtr& tex)
    {
        if (mat->getNumTechniques() == 0)
            return;

        const Ogre::Pass* pass = mat->getTechnique(0)->getPass(0);
        if (!pass || pass->getNumTextureUnitStates() == 0)
            return;

        if (const Ogre::TextureUnitState* tu = pass->getTextureUnitState(0); tu->_getTexturePtr().get() == tex.get())
            return;

        const Ogre::MaterialPtr replacement = clonePanelMaterialWithTexture(mat, tex);
        if (!replacement)
            return; // keep sampling the old texture rather than adopt a foreign name

        const Ogre::String oldName = mat->getName();
        panel->setMaterialName(replacement->getName());
        if (Ogre::MaterialManager::getSingletonPtr())
            Ogre::MaterialManager::getSingleton().remove(oldName);
    }

} // namespace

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

Ogre::String mapQmlPanelTexture(Ogre::PanelOverlayElement* panel, const Ogre::TexturePtr& tex, int winW, int winH,
                                bool flipV)
{
    if (!panel || !tex)
        return {};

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

    // Swap when the texture object actually changed (see swapPanelMaterialIfRebound
    // for the measured why); an ordinary readback resize keeps the same object and
    // never reaches the swap.
    if (const Ogre::MaterialPtr mat = panel->getMaterial(); mat)
        swapPanelMaterialIfRebound(mat, panel, tex);

    // The name the panel samples now: changed by a swap, and the caller's handle
    // for removing "its" material at teardown.
    if (const Ogre::MaterialPtr cur = panel->getMaterial(); cur)
        return cur->getName();
    return {};
}
