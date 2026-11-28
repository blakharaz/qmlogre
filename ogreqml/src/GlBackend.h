#pragma once

#include "QtGlBackend.h"

/// Ogre's two desktop OpenGL render systems ("OpenGL 3+ Rendering Subsystem" and
/// "OpenGL Rendering Subsystem"). The Qt Quick side is the plain Qt GL one; what makes
/// this subclass exist is that an OpenGL render system has a **context** that must be
/// current while an Ogre texture is written to (`blitFromMemory`), and that context is
/// not shared with the Qt-side one.
class GlBackend final : public QtGlBackend
{
public:
    GlBackend() = default;

    void activateOgreContext() override;

private:
    /// The "no GLCONTEXT on this window" warning is per frame otherwise; once is enough.
    bool mMissingContextReported = false;
};
