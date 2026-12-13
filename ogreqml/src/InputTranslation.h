#pragma once

#include <QString>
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
constexpr Qt::MouseButton ogreButtonToQt(int button)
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

/// What a `QKeyEvent` needs from an OgreBites::KeyboardEvent (issue #61) -
/// free of both types so the two key encodings can be tested headless.
struct KeyTranslation
{
    Qt::Key key = Qt::Key_unknown;
    /// Typed text, only for printable keys. The Bites bridge produces no
    /// TEXTINPUT event, so this is synthesized from the key sym.
    QString text;

    bool isValid() const
    {
        return key != Qt::Key_unknown;
    }
};

/// Maps the two sym encodings the component can receive onto Qt keys:
///
/// - printable ASCII on both hosts (the Qt bridge lowercases the key), with
///   Escape/Return/Delete special-cased in OgreInput.h;
/// - raw `Qt::Key` values for everything else on the Qt host (the bridge's
///   `std::tolower()` leaves those large values unchanged on this toolchain);
/// - SDL keycodes for the same keys on the SDL host (OgreInput.h's SDL
///   compat enum, e.g. F1 = (1<<30)|0x3A, LEFT = (1<<30)|0x50).
///
/// Modifiers are deliberately rejected: the bridge drops `keysym.mod` (it is
/// commented out in convert()), so a Shift/Control sym carries no information
/// about the modifier state and injecting it as a key would be misleading.
/// Unknown syms are rejected too, instead of putting a bogus key into a field.
/// The small control/navigation switches are kept separate (Sonar S1479: at
/// most 30 cases per switch). Their priority is unchanged: keypad, controls,
/// navigation, printable ASCII, then invalid.
inline KeyTranslation controlKeyToQt(int sym)
{
    switch (sym)
    {
    // Control keys from either host, in both encodings.
    case 27: // SDLK_ESCAPE, also the Qt bridge's special case
    case int(Qt::Key_Escape):
        return {Qt::Key_Escape, {}};
    case 13: // SDLK_RETURN, also the Qt bridge's special case
    case int(Qt::Key_Return):
        return {Qt::Key_Return, {}};
    case 9: // tab
    case int(Qt::Key_Tab):
        return {Qt::Key_Tab, {}};
    case 8: // backspace
    case int(Qt::Key_Backspace):
        return {Qt::Key_Backspace, {}};
    case 127: // SDLK_DELETE
    case int(Qt::Key_Delete):
        return {Qt::Key_Delete, {}};

    default:
        break;
    }
    return {};
}

inline KeyTranslation navigationKeyToQt(int sym)
{
    constexpr int sdlBase = 1 << 30;
    switch (sym)
    {
    case int(Qt::Key_Insert):
    case sdlBase | 0x49:
        return {Qt::Key_Insert, {}};
    case int(Qt::Key_Home):
    case sdlBase | 0x4A:
        return {Qt::Key_Home, {}};
    case int(Qt::Key_End):
    case sdlBase | 0x4D:
        return {Qt::Key_End, {}};
    case int(Qt::Key_PageUp):
    case sdlBase | 0x4B:
        return {Qt::Key_PageUp, {}};
    case int(Qt::Key_PageDown):
    case sdlBase | 0x4E:
        return {Qt::Key_PageDown, {}};
    case int(Qt::Key_Left):
    case sdlBase | 0x50:
        return {Qt::Key_Left, {}};
    case int(Qt::Key_Right):
    case sdlBase | 0x4F:
        return {Qt::Key_Right, {}};
    case int(Qt::Key_Up):
    case sdlBase | 0x52:
        return {Qt::Key_Up, {}};
    case int(Qt::Key_Down):
    case sdlBase | 0x51:
        return {Qt::Key_Down, {}};

    default:
        break;
    }
    return {};
}

/// SDL keypad symbols, split out of the main switch to keep that switch short
/// (Sonar S1479: at most 30 cases). Same mapping as before - the keypad arrives
/// as (1<<30)|scancode and maps to the main-row code plus synthesized text.
inline KeyTranslation sdlKeypadToQt(int sym)
{
    constexpr int sdlBase = 1 << 30;
    switch (sym)
    {
    case sdlBase | 0x54: // SDLK_KP_DIVIDE
        return {Qt::Key_Slash, QStringLiteral("/")};
    case sdlBase | 0x55: // SDLK_KP_MULTIPLY
        return {Qt::Key_Asterisk, QStringLiteral("*")};
    case sdlBase | 0x56: // SDLK_KP_MINUS
        return {Qt::Key_Minus, QStringLiteral("-")};
    case sdlBase | 0x57: // SDLK_KP_PLUS
        return {Qt::Key_Plus, QStringLiteral("+")};
    case sdlBase | 0x58: // SDLK_KP_ENTER
    case int(Qt::Key_Enter):
        return {Qt::Key_Enter, {}};
    case sdlBase | 0x59: // SDLK_KP_1
        return {Qt::Key_1, QStringLiteral("1")};
    case sdlBase | 0x5A: // SDLK_KP_2
        return {Qt::Key_2, QStringLiteral("2")};
    case sdlBase | 0x5B: // SDLK_KP_3
        return {Qt::Key_3, QStringLiteral("3")};
    case sdlBase | 0x5C: // SDLK_KP_4
        return {Qt::Key_4, QStringLiteral("4")};
    case sdlBase | 0x5D: // SDLK_KP_5
        return {Qt::Key_5, QStringLiteral("5")};
    case sdlBase | 0x5E: // SDLK_KP_6
        return {Qt::Key_6, QStringLiteral("6")};
    case sdlBase | 0x5F: // SDLK_KP_7
        return {Qt::Key_7, QStringLiteral("7")};
    case sdlBase | 0x60: // SDLK_KP_8
        return {Qt::Key_8, QStringLiteral("8")};
    case sdlBase | 0x61: // SDLK_KP_9
        return {Qt::Key_9, QStringLiteral("9")};
    case sdlBase | 0x62: // SDLK_KP_0
        return {Qt::Key_0, QStringLiteral("0")};
    case sdlBase | 0x63: // SDLK_KP_PERIOD
        return {Qt::Key_Period, QStringLiteral(".")};
    default:
        break;
    }
    return {};
}

inline KeyTranslation ogreKeySymToQt(int sym)
{
    constexpr int sdlBase = 1 << 30;
    constexpr int sdlF1 = sdlBase | 0x3A;
    constexpr int sdlF12 = sdlBase | 0x45;

    if (sym >= int(Qt::Key_F1) && sym <= int(Qt::Key_F12))
        return {Qt::Key(sym), {}};
    if (sym >= sdlF1 && sym <= sdlF12)
        return {Qt::Key(int(Qt::Key_F1) + sym - sdlF1), {}};

    if (const KeyTranslation keypad = sdlKeypadToQt(sym); keypad.isValid())
        return keypad;

    if (const KeyTranslation control = controlKeyToQt(sym); control.isValid())
        return control;
    if (const KeyTranslation navigation = navigationKeyToQt(sym); navigation.isValid())
        return navigation;

    if (sym >= 0x20 && sym <= 0x7E)
    {
        // No TEXTINPUT event crosses the bridge: synthesize unshifted text.
        // Qt's letter keys are the uppercase codes, but the bridge applies
        // std::tolower() to every key - so a Qt-host "A" arrives as 'a' (97)
        // and has to be mapped back to Qt::Key_A (65). An SDL host can deliver
        // the uppercase sym with Shift held; its text stays lowercase because
        // the bridge loses all modifier bits.
        const bool letter = sym >= 'a' && sym <= 'z';
        const int keyCode = letter ? sym - ('a' - 'A') : sym;
        const int ch = sym >= 'A' && sym <= 'Z' ? sym + ('a' - 'A') : sym;
        return {Qt::Key(keyCode), QString(QChar(ushort(ch)))};
    }
    return {};
}
