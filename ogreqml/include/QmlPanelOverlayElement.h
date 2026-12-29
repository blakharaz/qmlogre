#pragma once

#include <Ogre.h>
#include <OgreOverlayElementFactory.h>
#include <OgrePanelOverlayElement.h>

#include <QPointer>

#include <string_view>

class QmlRenderTarget;

/// A `PanelOverlayElement` that can be declared in `.overlay` XML and draws the
/// texture a `QmlRenderTarget` renders into:
///
///     overlay MyQmlHud
///     {
///         overlay_element HudPanel QmlPanel
///         {
///             metrics_mode relative
///             left 0 top 0 width 1 height 1
///             target hud      // the name passed to registerTarget()
///         }
///     }
///
/// The element never owns the render target and never holds a raw pointer to one:
/// it re-resolves `target` by name every update, and the registry keeps `QPointer`s,
/// so a panel whose target was destroyed simply stops drawing instead of sampling a
/// dangling object. It also means the `.overlay` file may be parsed before the
/// target exists - which is exactly what happens when resources load.
///
/// The texture region the panel samples is derived from the target's current window
/// size and texture allocation, on every update - `QmlOverlayPanel::resize()` shares
/// the same measured mapping.
///
/// With no `material` in the XML the element builds its own unlit alpha material. If
/// the XML *does* name one, that material is cloned for this instance before the
/// QML texture is bound to its first texture unit - the script cannot reference the
/// texture by name, and another element sharing the original must keep its sampler.
class QmlPanelOverlayElement : public Ogre::PanelOverlayElement
{
public:
    /// Makes `target` reachable from XML as `target <name>`.
    static void registerTarget(const Ogre::String& name, QmlRenderTarget* target);

    /// Drops a registration. Unregistering is optional for safety - the registry
    /// holds QPointers - but it frees the entry and prevents a name from resolving
    /// to a target that is still alive.
    static void unregisterTarget(const Ogre::String& name);

    static QmlRenderTarget* findTarget(const Ogre::String& name);

    /// Registers the "QmlPanel" element factory with `OverlayManager` (which owns it
    /// from then on). Must run after the `OverlaySystem` is initialized and before
    /// any `.overlay` script using the type is parsed; idempotent. This is what a
    /// loadable Ogre plugin would do in `install()` - the component is a library,
    /// so the call is explicit.
    static void installFactory();

    explicit QmlPanelOverlayElement(const Ogre::String& name);
    ~QmlPanelOverlayElement() override;

    // The destructor releases the auto-created material, so instances are not
    // trivially copyable or movable (Ogre creates them by name in the factory).
    QmlPanelOverlayElement(const QmlPanelOverlayElement&) = delete;
    QmlPanelOverlayElement& operator=(const QmlPanelOverlayElement&) = delete;
    QmlPanelOverlayElement(QmlPanelOverlayElement&&) = delete;
    QmlPanelOverlayElement& operator=(QmlPanelOverlayElement&&) = delete;

    /// The `target` XML property: name of the QmlRenderTarget to draw.
    void setQmlTarget(std::string_view name)
    {
        mTargetName = Ogre::String(name);
    }
    const Ogre::String& getQmlTarget() const
    {
        return mTargetName;
    }

    void _update() override;

    /// Skips queueing while the named target has no texture, without touching
    /// the caller's own visible flag (a target coming back resumes drawing, but
    /// an explicit hide() stays hidden).
    void _updateRenderQueue(Ogre::RenderQueue* queue) override;

    const Ogre::String& getTypeName() const override;

private:
    friend class QmlPanelOverlayElementFactory;

    // Named away from the base's Ogre::PanelOverlayElement::msTypeName (shadowing)
    // and initialized on first use: no namespace-scope dynamic initializer.
    static const Ogre::String& typeName();

    Ogre::String mTargetName;

    /// Re-resolved from `mTargetName` in every `_update()`, so it may be null or
    /// swap to another target between frames.
    QmlRenderTarget* mTarget = nullptr;

    /// Name of the auto-created material ("" when the XML supplied one).
    Ogre::String mAutoMaterialName;

    /// Refreshed in _update(); true only while there is a texture to draw.
    bool mTargetAvailable = false;
};

/// Creates `QmlPanelOverlayElement`s; register through `installFactory()`.
class QmlPanelOverlayElementFactory : public Ogre::OverlayElementFactory
{
public:
    Ogre::OverlayElement* createOverlayElement(const Ogre::String& instanceName) override;
    const Ogre::String& getTypeName() const override;
};
