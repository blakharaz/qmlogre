#include "QmlPanelOverlayElement.h"

#include "QmlPanelMaterial.h"
#include "QmlRenderTarget.h"

#include <OgreOverlayManager.h>

#include <QDebug>

#include <atomic>
#include <format>
#include <map>
#include <memory>

const Ogre::String QmlPanelOverlayElement::sTypeName = "QmlPanel";

namespace
{

    /// XML property `target` (see ParamCommand).
    class CmdQmlTarget : public Ogre::ParamCommand
    {
    public:
        Ogre::String doGet(const void* target) const override // NOSONAR - ParamCommand's callback API is fixed to void*
        {
            return static_cast<const QmlPanelOverlayElement*>(target)->getQmlTarget();
        }
        void doSet(void* target, const Ogre::String& val) override // NOSONAR - ditto
        {
            static_cast<QmlPanelOverlayElement*>(target)->setQmlTarget(val);
        }
    };

    /// Name -> target. QPointer, not a raw pointer: elements resolve through this map
    /// every frame, and a destroyed QmlRenderTarget must resolve to null rather than
    /// dangle. Accessed only from the main thread, like everything else here.
    std::map<Ogre::String, QPointer<QmlRenderTarget>, std::less<>>& targetRegistry()
    {
        static std::map<Ogre::String, QPointer<QmlRenderTarget>, std::less<>> registry;
        return registry;
    }

    /// Creates a private material for one panel element. Empty when no free name
    /// can be found or Ogre refuses the clone: never adopt a material we did not
    /// create, since teardown removes it by name.
    Ogre::MaterialPtr createPrivatePanelMaterial(const Ogre::String& elementName, const Ogre::MaterialPtr& original,
                                                 const Ogre::TexturePtr& tex)
    {
        const Ogre::MaterialManager* mm = Ogre::MaterialManager::getSingletonPtr();
        if (!mm)
            return {};

        static std::atomic<int> nextId{0};
        for (int attempt = 0; attempt < 32; ++attempt)
        {
            const Ogre::String name = std::format("{}_QmlPanelMat{}", elementName, nextId.fetch_add(1));
            if (mm->getByName(name))
                continue; // an application material owns this name - try the next one

            if (original)
            {
                // Clone the *assigned* material (not a by-name lookup that could
                // pick another resource group's material) and check the result.
                if (const Ogre::MaterialPtr clone = original->clone(name); clone)
                    return clone;
                continue; // a collision handler rejected the name
            }

            createQmlPanelMaterial(name, tex);
            if (const Ogre::MaterialPtr created = mm->getByName(name); created)
                return created;
        }
        qWarning() << "QmlPanelOverlayElement: no free material name for" << elementName;
        return {};
    }

} // namespace

void QmlPanelOverlayElement::registerTarget(const Ogre::String& name, QmlRenderTarget* target)
{
    if (name.empty() || !target)
        return;
    targetRegistry()[name] = target;
}

void QmlPanelOverlayElement::unregisterTarget(const Ogre::String& name)
{
    targetRegistry().erase(name);
}

QmlRenderTarget* QmlPanelOverlayElement::findTarget(const Ogre::String& name)
{
    auto it = targetRegistry().find(name);
    return it == targetRegistry().end() ? nullptr : it->second;
}

void QmlPanelOverlayElement::installFactory()
{
    Ogre::OverlayManager& om = Ogre::OverlayManager::getSingleton();
    if (om.getOverlayElementFactoryMap().contains(sTypeName))
        return;
    // Ogre takes ownership of the factory from here on.
    om.addOverlayElementFactory(std::make_unique<QmlPanelOverlayElementFactory>().release());
}

QmlPanelOverlayElement::QmlPanelOverlayElement(const Ogre::String& name) : Ogre::PanelOverlayElement(name)
{
    // XML <properties> only reach setParameter() through the per-class parameter
    // dictionary, so the class has to declare its own alongside the base ones.
    if (createParamDictionary("QmlPanelOverlayElement"))
    {
        // Qualified: addBaseParameters is virtual on PanelOverlayElement, but this
        // runs in a constructor and must register exactly the base parameters.
        Ogre::PanelOverlayElement::addBaseParameters();

        // The dictionary keeps a bare pointer; the function-local static keeps it
        // alive for as long as the (also static) dictionary can reference it.
        static CmdQmlTarget cmdQmlTarget;
        getParamDictionary()->addParameter(
            Ogre::ParameterDef("target", "The name of the QmlRenderTarget whose texture this panel draws.",
                               Ogre::PT_STRING),
            &cmdQmlTarget);
    }
}

QmlPanelOverlayElement::~QmlPanelOverlayElement()
{
    // Only the material we created ourselves; an application-supplied one stays.
    if (!mAutoMaterialName.empty())
        if (Ogre::MaterialManager* mm = Ogre::MaterialManager::getSingletonPtr())
            mm->remove(mAutoMaterialName);
}

void QmlPanelOverlayElement::_update()
{
    // Re-resolve every frame rather than cache a pointer at set-parameter time:
    // at parse time the target usually does not exist yet, and it may disappear
    // while the overlay lives on.
    mTarget = findTarget(mTargetName);
    mTargetAvailable = false;

    if (const Ogre::TexturePtr tex = mTarget ? mTarget->getOgreTexture() : Ogre::TexturePtr(); tex)
    {
        mTargetAvailable = true;
        if (mAutoMaterialName.empty())
        {
            if (const Ogre::MaterialPtr material = createPrivatePanelMaterial(getName(), getMaterial(), tex); material)
            {
                mAutoMaterialName = material->getName();
                setMaterialName(mAutoMaterialName);
            }
            else
            {
                // No private material: do not draw through a caller-owned one.
                mTargetAvailable = false;
            }
        }
        if (mTargetAvailable)
        {
            // A texture-object swap moves the handle to a fresh clone; the destructor
            // removes by mAutoMaterialName, so keep it on the material this class
            // created - it is also what marks that material as ours to remove.
            // The sampled region is the physical-pixel extent (issue #64) - the
            // frame the render target produced, not the logical window size.
            const QmlPanelMapping mapped = mapQmlPanelTexture(this, tex, mTarget->pixelWidth(), mTarget->pixelHeight(),
                                                              mTarget->textureIsBottomUp(), mAutoMaterialName);
            if (!mapped.materialName.empty())
                mAutoMaterialName = mapped.materialName;
            // Do not draw an old sampler through a new texture's UV region; the next
            // update retries the handoff once the material can be adopted.
            if (!mapped.mapped)
                mTargetAvailable = false;
        }
    }

    // Queueing is gated on mTargetAvailable rather than on setVisible(): an
    // explicit hide() by the application survives a target coming back, while a
    // missing target cannot leave the previous frame's image on screen.
    Ogre::PanelOverlayElement::_update();
}

void QmlPanelOverlayElement::_updateRenderQueue(Ogre::RenderQueue* queue)
{
    if (mTargetAvailable)
        Ogre::PanelOverlayElement::_updateRenderQueue(queue);
}

const Ogre::String& QmlPanelOverlayElement::getTypeName() const
{
    return sTypeName;
}

Ogre::OverlayElement* QmlPanelOverlayElementFactory::createOverlayElement(const Ogre::String& instanceName)
{
    // Ogre takes ownership of the element (the overlay or the caller deletes it).
    return std::make_unique<QmlPanelOverlayElement>(instanceName).release();
}

const Ogre::String& QmlPanelOverlayElementFactory::getTypeName() const
{
    return QmlPanelOverlayElement::sTypeName;
}
