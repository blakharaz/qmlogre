#include "QmlPanelMaterial.h"

#include "OverlayNaming.h"
#include "OverlayScaling.h"
#include "PanelMaterialRules.h"

#include <OgreRTShaderSystem.h>
#include <QDebug>

namespace
{

    /// The RTSS-generated techniques of a material: they carry the scheme name the
    /// generator produced them for (never "Default") and always come with the GPU
    /// programs RTSS wrote. The second half matters: an application technique written
    /// for a custom hardware scheme has to survive, otherwise a material without a
    /// "Default" technique would leave an unbindable clone.
    bool isShaderGenerated(const Ogre::Technique* tech)
    {
        bool hasProgram = false;
        for (size_t p = 0; p < tech->getNumPasses(); ++p)
            if (tech->getPass(p)->hasVertexProgram() || tech->getPass(p)->hasFragmentProgram())
            {
                hasProgram = true;
                break;
            }
        return isShaderGeneratedTechnique(tech->getSchemeName(), hasProgram);
    }

    /// Drops the RTSS-generated techniques from a cloned panel material.
    ///
    /// The material in use has been rendered through the shader-only render systems'
    /// scheme listener, so it carries techniques RTSS generated from the OLD texture,
    /// and Material::clone copies them. A shader scheme then selects one of those
    /// copies - its sampler parameter was built from the old texture name - and the
    /// scheme-not-found listener never fires to regenerate: the panel keeps sampling
    /// the superseded texture after an allocation grow. Removing the generated ones
    /// leaves the authored recipe, so that listener rebuilds the program from the
    /// updated texture unit on the next frame - the fresh-show() path measured to
    /// work.
    ///
    /// Measured on 14.5.2: the authored technique carries the scheme name "Default"
    /// (MaterialManager::DEFAULT_SCHEME_NAME), the generated copy
    /// "ShaderGeneratorDefaultScheme". The registry route is useless here -
    /// removeAllShaderBasedTechniques() on the clone returns false and the copy keeps
    /// its vertex program - so the copies are dropped by hand.
    void dropShaderGeneratedTechniques(Ogre::Material& mat)
    {
        // The decision (including the all-generated guard) lives in
        // PanelMaterialRules.h, unit tested in tests/.
        std::vector<PanelTechniqueInfo> techniques;
        techniques.reserve(mat.getNumTechniques());
        for (size_t i = 0; i < mat.getNumTechniques(); ++i)
            techniques.push_back({isShaderGenerated(mat.getTechnique(i))});

        // Backwards, so removing one does not move the ones still to visit; size_t
        // for the counter (getNumTechniques/getTechnique are size_t in 14.5, S5276
        // forbids narrowing it) while removeTechnique is the odd one out and takes
        // an unsigned short index - a material never approaches 2^16 techniques.
        for (const size_t index : shaderGeneratedTechniqueRemovals(techniques))
            mat.removeTechnique(static_cast<unsigned short>(index));
    }

    /// Fresh clone of `current` under an unused name, sampling `tex` through its first
    /// texture unit. The recipe survives - blending, extra passes and units included,
    /// which is what an XML-supplied material keeps - only the sampled object changes;
    /// RTSS-generated techniques are dropped from the clone first, see
    /// dropShaderGeneratedTechniques(). The name is checked against the manager before
    /// claiming it: adopting an existing (possibly application-owned) name would let the
    /// panel's teardown remove a material it does not own. Null when no free name was
    /// found or Ogre refused the clone.
    Ogre::MaterialPtr clonePanelMaterialWithTexture(const Ogre::MaterialPtr& current, const Ogre::TexturePtr& tex)
    {
        Ogre::MaterialManager& mm = Ogre::MaterialManager::getSingleton();
        const Ogre::String base = current->getName() + "_" + tex->getName();
        for (int attempt = 0; attempt < overlayMaterialNameAttempts; ++attempt)
        {
            const Ogre::String name = cloneMaterialCandidate(base, attempt);
            if (mm.getByName(name))
                continue; // someone else's material owns this name - never take it over

            Ogre::MaterialPtr clone = current->clone(name);
            if (!clone)
                continue;
            dropShaderGeneratedTechniques(*clone);
            // Chained rather than through Pass*/Technique* locals: Sonar's S5350 wants
            // any named pointer local const, but rebinding the texture unit needs the
            // non-const chain all the way down. Counts are checked through the pure
            // rule first so an empty technique/pass never reaches getPass(0)'s at().
            const std::size_t techniques = clone->getNumTechniques();
            const std::size_t passes = techniques > 0 ? clone->getTechnique(0)->getNumPasses() : 0;
            if (const std::size_t units =
                    passes > 0 ? clone->getTechnique(0)->getPass(0)->getNumTextureUnitStates() : 0;
                !panelMaterialHasSampler(techniques, passes, units))
            {
                mm.remove(name);
                continue;
            }

            clone->getTechnique(0)->getPass(0)->getTextureUnitState(0)->setTexture(tex);
            return clone;
        }

        qWarning() << "QmlPanelMaterial: no free material name for the texture swap of" << current->getName();
        return {};
    }

    /// True when the material's first technique/pass/unit samples exactly `tex`.
    bool materialSamplesTexture(const Ogre::MaterialPtr& mat, const Ogre::TexturePtr& tex)
    {
        if (!mat)
            return false;
        const std::size_t techniques = mat->getNumTechniques();
        const std::size_t passes = techniques > 0 ? mat->getTechnique(0)->getNumPasses() : 0;
        if (const std::size_t units = passes > 0 ? mat->getTechnique(0)->getPass(0)->getNumTextureUnitStates() : 0;
            !panelMaterialHasSampler(techniques, passes, units))
            return false;
        const Ogre::TextureUnitState* tu = mat->getTechnique(0)->getPass(0)->getTextureUnitState(0);
        return tu && tu->_getTexturePtr().get() == tex.get();
    }

    /// Rebinds the panel's sampler by cloning, and returns the material the plumbing
    /// owns afterwards (`ownedName` moved to the clone, or unchanged when nothing was
    /// done). Ownership is explicit because MaterialManager has no way to ask who
    /// created a resource: only a name this plumbing created - `createQmlPanelMaterial`
    /// or a previous clone - may be removed here.
    ///
    /// Two cases produce a clone:
    /// - the sampler points at a different texture object (the measured case: rebuilding
    ///   in place drops the RTSS program and shader-only render systems abort with "no
    ///   Vertex Shader"; `mat->reload()` alone kept sampling the previous texture);
    /// - the panel samples a material nobody here created, because the application
    ///   assigned one with setMaterialName(). Cloning it keeps the panel drawing the QML
    ///   texture through a material we do own, and the application's stays registered -
    ///   removing or renaming it would destroy application data.
    Ogre::String swapPanelMaterial(const Ogre::MaterialPtr& mat, Ogre::PanelOverlayElement* panel,
                                   const Ogre::TexturePtr& tex, const Ogre::String& ownedName)
    {
        const std::size_t techniques = mat->getNumTechniques();
        const std::size_t passes = techniques > 0 ? mat->getTechnique(0)->getNumPasses() : 0;
        if (const std::size_t units = passes > 0 ? mat->getTechnique(0)->getPass(0)->getNumTextureUnitStates() : 0;
            !panelMaterialHasSampler(techniques, passes, units))
            return ownedName;

        const Ogre::Pass* pass = mat->getTechnique(0)->getPass(0);
        const bool owned = (mat->getName() == ownedName);
        if (const Ogre::TextureUnitState* tu = pass->getTextureUnitState(0);
            owned && tu && tu->_getTexturePtr().get() == tex.get())
            return ownedName; // the hot path: same texture, same material we created

        const Ogre::MaterialPtr replacement = clonePanelMaterialWithTexture(mat, tex);
        if (!replacement)
            return ownedName; // keep the current sampler rather than adopt a foreign name

        const Ogre::String replacementName = replacement->getName();
        panel->setMaterialName(replacementName);

        // Only the material this plumbing created goes away - the superseded one when it
        // was ours, the previous clone when the application had replaced it in the
        // meantime. A material the application assigned is left registered.
        if (shouldRemoveSupersededMaterial(ownedName, replacementName))
            if (Ogre::MaterialManager* mm = Ogre::MaterialManager::getSingletonPtr(); mm && mm->getByName(ownedName))
                mm->remove(ownedName);

        return replacementName;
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

QmlPanelMapping mapQmlPanelTexture(Ogre::PanelOverlayElement* panel, const Ogre::TexturePtr& tex, int winW, int winH,
                                   bool flipV, const Ogre::String& ownedName)
{
    if (!panel || !tex)
        return {ownedName, false};

    // Rebind when the texture object changed, and adopt the material when the panel
    // samples one this plumbing did not create (see swapPanelMaterial for the measured
    // why); an ordinary readback resize keeps the same object and never reaches a clone.
    Ogre::String currentName = ownedName;
    if (const Ogre::MaterialPtr mat = panel->getMaterial(); mat)
        currentName = swapPanelMaterial(mat, panel, tex, ownedName);

    // Apply the UVs only after confirming the sampler adoption succeeded: mapping a
    // new texture's region through an old sampler would show the wrong frame while
    // input keeps using the new layout. On failure the caller retries the handoff.
    if (const Ogre::MaterialPtr bound = panel->getMaterial(); !bound || !materialSamplesTexture(bound, tex))
        return {currentName, false};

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

    return {currentName, true};
}
