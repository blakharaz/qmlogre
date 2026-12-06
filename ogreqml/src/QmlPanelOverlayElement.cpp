#include "QmlPanelOverlayElement.h"

#include "QmlPanelMaterial.h"
#include "QmlRenderTarget.h"

#include <OgreOverlayManager.h>

#include <map>

Ogre::String QmlPanelOverlayElement::msTypeName = "QmlPanel";

namespace
{

    /// XML property `target` (see ParamCommand).
    class CmdQmlTarget : public Ogre::ParamCommand
    {
    public:
        Ogre::String doGet(const void* target) const override
        {
            return static_cast<const QmlPanelOverlayElement*>(target)->getQmlTarget();
        }
        void doSet(void* target, const Ogre::String& val) override
        {
            static_cast<QmlPanelOverlayElement*>(target)->setQmlTarget(val);
        }
    };

    // The dictionary keeps a bare pointer; static storage keeps it alive for as long
    // as the (also static) dictionary can reference it.
    CmdQmlTarget msCmdQmlTarget;

    /// Name -> target. QPointer, not a raw pointer: elements resolve through this map
    /// every frame, and a destroyed QmlRenderTarget must resolve to null rather than
    /// dangle. Accessed only from the main thread, like everything else here.
    std::map<Ogre::String, QPointer<QmlRenderTarget>>& targetRegistry()
    {
        static std::map<Ogre::String, QPointer<QmlRenderTarget>> registry;
        return registry;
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
    if (om.getOverlayElementFactoryMap().count(msTypeName))
        return;
    om.addOverlayElementFactory(new QmlPanelOverlayElementFactory);
}

QmlPanelOverlayElement::QmlPanelOverlayElement(const Ogre::String& name) : Ogre::PanelOverlayElement(name)
{
    // XML <properties> only reach setParameter() through the per-class parameter
    // dictionary, so the class has to declare its own alongside the base ones.
    if (createParamDictionary("QmlPanelOverlayElement"))
    {
        addBaseParameters();
        getParamDictionary()->addParameter(
            Ogre::ParameterDef("target", "The name of the QmlRenderTarget whose texture this panel draws.",
                               Ogre::PT_STRING),
            &msCmdQmlTarget);
    }
}

void QmlPanelOverlayElement::initialise()
{
    Ogre::PanelOverlayElement::initialise();
}

void QmlPanelOverlayElement::_update()
{
    // Re-resolve every frame rather than cache a pointer at set-parameter time:
    // at parse time the target usually does not exist yet, and it may disappear
    // while the overlay lives on.
    mTarget = findTarget(mTargetName);

    if (mTarget)
    {
        const Ogre::TexturePtr tex = mTarget->getOgreTexture();
        if (tex)
        {
            if (getMaterialName().empty() && mAutoMaterialName.empty())
            {
                // Per-instance name: several QML panels can be live at once.
                mAutoMaterialName = getName() + "_QmlPanelMat";
                createQmlPanelMaterial(mAutoMaterialName, tex);
                setMaterialName(mAutoMaterialName);
            }
            mapQmlPanelTexture(this, tex, mTarget->width(), mTarget->height());
        }
    }

    Ogre::PanelOverlayElement::_update();
}

const Ogre::String& QmlPanelOverlayElement::getTypeName() const
{
    return msTypeName;
}

Ogre::OverlayElement* QmlPanelOverlayElementFactory::createOverlayElement(const Ogre::String& instanceName)
{
    return new QmlPanelOverlayElement(instanceName);
}

const Ogre::String& QmlPanelOverlayElementFactory::getTypeName() const
{
    return QmlPanelOverlayElement::msTypeName;
}
