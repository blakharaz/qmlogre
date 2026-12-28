#pragma once

#include "ThreadedGlBackend.h"

/// Shared half of the two desktop OpenGL backends. An OpenGL render system has a
/// **context** that must be current while an Ogre texture is written to
/// (`blitFromMemory`), and that context is not shared with the Qt-side one; the
/// window hands it over through the `GLCONTEXT` custom attribute. This class owns
/// the attribute fetch and the once-only "no GLCONTEXT" warning, and delegates the
/// actual `setCurrent()` to the plugin-specific leaf: each leaf binds its own
/// render system's `<RenderSystems/.../OgreGLContext.h>` in its own translation
/// unit, which is the only place the component couples to a plugin's class layout
/// (PLAN.md §10 — the two headers are identical in Ogre 14.5.2, but relying on
/// that is a bet on them *staying* identical).
///
/// The Qt Quick side is the plain Qt GL one (QtGlBackend); nothing here differs
/// between GL3+ and legacy GL except that binding.
class GlBackend : public ThreadedGlBackend
{
public:
    bool activateOgreContext() override;

    /// Makes `win`'s Ogre GL context current through this leaf's plugin binding,
    /// without touching any of the backend's own resources. False when the window
    /// exposes no GLCONTEXT — i.e. it is not an OpenGL render system. Used by
    /// checkGlIntegration() to reproduce the Qt/Ogre pairing at startup.
    bool setWindowContextCurrent(Ogre::RenderWindow* win);

protected:
    /// `ogreGlContext` is the `Ogre::GLContext*` the plugin put on its window;
    /// each leaf casts it with its own plugin's header. The type stays void*:
    /// GlBackend.h must not include any plugin header (PLAN.md §10).
    virtual void setCurrentContext(void* ogreGlContext) = 0; // NOSONAR

private:
    /// The "no GLCONTEXT on this window" warning is per frame otherwise; once is enough.
    bool mMissingContextReported = false;
};

/// "OpenGL 3+ Rendering Subsystem" (RenderSystem_GL3Plus).
class Gl3PlusBackend final : public GlBackend
{
protected:
    void setCurrentContext(void* ogreGlContext) override;
};

/// "OpenGL Rendering Subsystem" (legacy fixed-pipeline GL, RenderSystem_GL).
class GlLegacyBackend final : public GlBackend
{
protected:
    void setCurrentContext(void* ogreGlContext) override;
};
