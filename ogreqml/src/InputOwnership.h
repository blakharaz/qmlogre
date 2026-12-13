#pragma once

#include <Qt>

/// The per-device input ownership state (issue #60), kept free of Ogre, QQuick
/// and window types so the rules can be unit tested headless. The forwarding
/// path in `QmlRenderTarget.cpp` builds one from its two flags and applies the
/// rules through it, so the flags can never disagree with the tested behaviour.
///
/// Both devices belong to the overlay by default. Switching one off only
/// changes what the component delivers to the Quick window and what its mouse
/// hit test reports: Bites fans every event out to all scene listeners and
/// ignores their return values, so scene input is never gated here. An
/// application that wants a scene action to respect the mode does that in its
/// own listener (the demo's OrbitInput hit test is the existing example).
struct UiInputOwnership
{
    bool mouseEnabled = true;
    bool keysEnabled = true;

    bool acceptsMouse() const
    {
        return mouseEnabled;
    }
    bool acceptsKeys() const
    {
        return keysEnabled;
    }

    /// A scene camera controller asks this before orbiting: a disabled mouse
    /// switch means the scene owns drags even over an interactive QML control.
    bool wantsMouse(bool controlUnderCursor) const
    {
        return mouseEnabled && controlUnderCursor;
    }

    void setMouseEnabled(bool on)
    {
        mouseEnabled = on;
    }
    void setKeysEnabled(bool on)
    {
        keysEnabled = on;
    }

    /// Turns off mid-drag must not leave held buttons in the forwarded state:
    /// the next move would be seen by Qt Quick as a drag, not a hover.
    static constexpr Qt::MouseButtons buttonsAfterMouseOff(Qt::MouseButtons)
    {
        return Qt::NoButton;
    }
};
