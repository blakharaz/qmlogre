#pragma once

#include <Qt>

/// The pure input rules of the overlay, kept free of `OgreBites`/`QQuickItem`
/// types so the button mapping can be unit tested headless (issue #3). The
/// forwarding path in `QmlRenderTarget.cpp` applies them.

/// Maps an Ogre button id to the Qt button the Quick window expects.
///
/// The two enums do not agree and the Qt input bridge only normalises the right
/// button, so the middle click arrives with Qt's raw value (4) - which equals
/// `OgreBites::BUTTON_WHEEL_UP`. Treating that as the middle button is the
/// middle-click fix (issue #14): wheel *moves* arrive as MOUSEWHEEL events, so
/// no real wheel button ever reaches this mapping as a button event.
constexpr inline Qt::MouseButton ogreButtonToQt(int button)
{
    switch (button)
    {
    case 1: // OgreBites::BUTTON_LEFT
        return Qt::LeftButton;
    case 3: // OgreBites::BUTTON_RIGHT
        return Qt::RightButton;
    case 2: // OgreBites::BUTTON_MIDDLE
    case 4: // Qt::MiddleButton, the raw value the Qt bridge leaves behind
        return Qt::MiddleButton;
    default:
        return Qt::NoButton;
    }
}
