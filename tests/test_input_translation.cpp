// The input button mapping behind mouse forwarding (issue #14): the two button
// enums disagree, and Ogre's Qt input bridge only normalises the right button,
// so a middle click reaches the component with Qt's raw value (4) - the same
// number as OgreBites::BUTTON_WHEEL_UP. A regression in ogreButtonToQt() must
// fail this test (issue #3's acceptance condition).
#include <QtTest>

#include <array>

#include "InputTranslation.h"

class TestInputTranslation : public QObject
{
    Q_OBJECT

private slots:
    void ogreButtonsMapToQtButtons() const
    {
        QCOMPARE(ogreButtonToQt(1), Qt::LeftButton);   // OgreBites::BUTTON_LEFT
        QCOMPARE(ogreButtonToQt(3), Qt::RightButton);  // OgreBites::BUTTON_RIGHT
        QCOMPARE(ogreButtonToQt(2), Qt::MiddleButton); // OgreBites::BUTTON_MIDDLE
    }

    void enumCollisionIsDocumented() const
    {
        // The mapping's whole difficulty: Ogre and Qt number the buttons
        // differently, and the Qt bridge's raw middle value collides with
        // BUTTON_WHEEL_UP. If an upgrade changes these values, the raw-id
        // mapping below is what must be revisited.
        QCOMPARE(int(Qt::LeftButton), 1);
        QCOMPARE(int(Qt::RightButton), 2);
        QCOMPARE(int(Qt::MiddleButton), 4);
    }

    void middleClickFromTheQtBridgeMapsToMiddle() const
    {
        // The regression this guards: before the fix, the raw Qt middle value
        // was not recognised, so middle-drag camera pan (and middle-click
        // links in QML) never worked through the Ogre Qt bridge.
        QCOMPARE(ogreButtonToQt(int(Qt::MiddleButton)), Qt::MiddleButton);
    }

    void nonButtonsAreRejected() const
    {
        // Ids that are neither a Qt-remapped button nor the documented raw
        // middle value: the caller returns false and the event falls through
        // to the scene. BUTTON_WHEEL_UP (4) is deliberately absent - that is
        // the raw middle value handled above; wheel motion arrives as
        // MOUSEWHEEL events, never as button events with these ids.
        QCOMPARE(ogreButtonToQt(0), Qt::NoButton);
        QCOMPARE(ogreButtonToQt(5), Qt::NoButton); // BUTTON_WHEEL_DOWN
        QCOMPARE(ogreButtonToQt(42), Qt::NoButton);
    }

    void printableKeysBecomeText() const
    {
        // The Qt bridge lowercases printable keys; the SDL host sends real
        // SDL codes (which are ASCII for printable keys). Both encodings have
        // to land in a QML TextField as unshifted text (issue #61).
        const KeyTranslation lower = ogreKeySymToQt('a');
        QVERIFY(lower.isValid());
        QCOMPARE(lower.key, Qt::Key_A);
        QCOMPARE(lower.text, QStringLiteral("a"));

        const KeyTranslation upper = ogreKeySymToQt('A');
        QCOMPARE(upper.key, Qt::Key_A);
        QCOMPARE(upper.text, QStringLiteral("a"));

        QCOMPARE(ogreKeySymToQt('1').text, QStringLiteral("1"));
        QCOMPARE(ogreKeySymToQt(' ').key, Qt::Key_Space);
        QCOMPARE(ogreKeySymToQt(' ').text, QStringLiteral(" "));
    }

    void controlKeysCoverBothHostEncodings() const
    {
        // Escape and Return are special-cased by the Qt bridge; Tab and
        // Backspace are their ASCII control codes on SDL and raw Qt::Key values
        // on the Qt host; Delete is ASCII DEL. None produces typed text.
        QCOMPARE(ogreKeySymToQt(27).key, Qt::Key_Escape);
        QCOMPARE(ogreKeySymToQt(int(Qt::Key_Escape)).key, Qt::Key_Escape);
        QCOMPARE(ogreKeySymToQt(13).key, Qt::Key_Return);
        QCOMPARE(ogreKeySymToQt(int(Qt::Key_Return)).key, Qt::Key_Return);
        QCOMPARE(ogreKeySymToQt(9).key, Qt::Key_Tab);
        QCOMPARE(ogreKeySymToQt(int(Qt::Key_Tab)).key, Qt::Key_Tab);
        QCOMPARE(ogreKeySymToQt(8).key, Qt::Key_Backspace);
        QCOMPARE(ogreKeySymToQt(int(Qt::Key_Backspace)).key, Qt::Key_Backspace);
        QCOMPARE(ogreKeySymToQt(127).key, Qt::Key_Delete);
        QCOMPARE(ogreKeySymToQt(int(Qt::Key_Delete)).key, Qt::Key_Delete);
        for (int sym : {27, int(Qt::Key_Escape), 13, int(Qt::Key_Return), 9, int(Qt::Key_Tab), 8,
                        int(Qt::Key_Backspace), 127, int(Qt::Key_Delete)})
            QVERIFY(ogreKeySymToQt(sym).text.isEmpty());
    }

    void navigationKeysCoverBothHostEncodings() const
    {
        constexpr int sdlBase = 1 << 30;
        struct Case
        {
            Qt::Key key;
            int sdlScancode;
        };
        constexpr std::array<Case, 8> cases{{
            {Qt::Key_Insert, 0x49},
            {Qt::Key_Home, 0x4A},
            {Qt::Key_PageUp, 0x4B},
            {Qt::Key_End, 0x4D},
            {Qt::Key_Left, 0x50},
            {Qt::Key_Right, 0x4F},
            {Qt::Key_Up, 0x52},
            {Qt::Key_Down, 0x51},
        }};
        for (const Case& c : cases)
        {
            const KeyTranslation qt = ogreKeySymToQt(int(c.key));
            QCOMPARE(qt.key, c.key);
            QVERIFY(qt.text.isEmpty());
            const KeyTranslation sdl = ogreKeySymToQt(sdlBase | c.sdlScancode);
            QCOMPARE(sdl.key, c.key);
            QVERIFY(sdl.text.isEmpty());
        }
        // PageDown's SDL scancode (0x4E) is distinct from End's (0x4D).
        QCOMPARE(ogreKeySymToQt(sdlBase | 0x4E).key, Qt::Key_PageDown);
        QCOMPARE(ogreKeySymToQt(int(Qt::Key_PageDown)).key, Qt::Key_PageDown);
    }

    void qtBridgeSendsRawQtKeys() const
    {
        // Ogre's Qt bridge leaves non-printable keys as raw Qt::Key values:
        // std::tolower() passes the large values through unchanged (measured
        // on this toolchain, see PLAN.md §16).
        QCOMPARE(ogreKeySymToQt(Qt::Key_Left).key, Qt::Key_Left);
        QCOMPARE(ogreKeySymToQt(Qt::Key_Up).key, Qt::Key_Up);
        QCOMPARE(ogreKeySymToQt(Qt::Key_F2).key, Qt::Key_F2);
        QCOMPARE(ogreKeySymToQt(Qt::Key_F3).key, Qt::Key_F3);
        QVERIFY(ogreKeySymToQt(Qt::Key_Left).text.isEmpty());
    }

    void sdlHostSendsSdlKeycodes() const
    {
        // SDL's F2/F3 and arrow codes are the values the demo's shortcuts and
        // the QML field see on --windowing=sdl. F1 = (1<<30)|0x3A in OgreInput.h.
        constexpr int sdlBase = 1 << 30;
        QCOMPARE(ogreKeySymToQt(sdlBase | 0x3B).key, Qt::Key_F2);
        QCOMPARE(ogreKeySymToQt(sdlBase | 0x3C).key, Qt::Key_F3);
        QCOMPARE(ogreKeySymToQt(sdlBase | 0x50).key, Qt::Key_Left);
        QCOMPARE(ogreKeySymToQt(sdlBase | 0x4F).key, Qt::Key_Right);
        QCOMPARE(ogreKeySymToQt(sdlBase | 0x4D).key, Qt::Key_End);
    }

    void sdlHostSendsKeypadKeycodes() const
    {
        // Regression (CodeRabbit review of #61): with --windowing=sdl the
        // keypad arrives as (1<<30)|scancode - Bites' SDLInputMapping.h copies
        // keysym.sym verbatim and OgreInput.h's SDL compat enum names the same
        // values (KP_1 = 0x40000059). They must type into a TextField like the
        // main-row digits do, not be rejected.
        constexpr int sdlBase = 1 << 30;
        const KeyTranslation one = ogreKeySymToQt(sdlBase | 0x59); // SDLK_KP_1
        QVERIFY(one.isValid());
        QCOMPARE(one.key, Qt::Key_1);
        QCOMPARE(one.text, QStringLiteral("1"));

        QCOMPARE(ogreKeySymToQt(sdlBase | 0x61).key, Qt::Key_9); // KP_9
        QCOMPARE(ogreKeySymToQt(sdlBase | 0x62).key, Qt::Key_0); // KP_0

        const KeyTranslation period = ogreKeySymToQt(sdlBase | 0x63); // KP_PERIOD
        QCOMPARE(period.key, Qt::Key_Period);
        QCOMPARE(period.text, QStringLiteral("."));

        QCOMPARE(ogreKeySymToQt(sdlBase | 0x57).text, QStringLiteral("+")); // KP_PLUS
        QCOMPARE(ogreKeySymToQt(sdlBase | 0x56).text, QStringLiteral("-")); // KP_MINUS
        QCOMPARE(ogreKeySymToQt(sdlBase | 0x55).key, Qt::Key_Asterisk);     // KP_MULTIPLY
        QCOMPARE(ogreKeySymToQt(sdlBase | 0x54).key, Qt::Key_Slash);        // KP_DIVIDE

        // Keypad Enter has its own Qt code; it must not be swallowed.
        QCOMPARE(ogreKeySymToQt(sdlBase | 0x58).key, Qt::Key_Enter); // SDLK_KP_ENTER
        QCOMPARE(ogreKeySymToQt(int(Qt::Key_Enter)).key, Qt::Key_Enter);
    }

    void sdlKeypadMapsEveryDigitIncludingTheMiddleOfThePad() const
    {
        // KP_1 is 0x59 .. KP_9 is 0x61, KP_0 is 0x62. The middle digits 2-8
        // have their own switch cases and must carry both key and text.
        constexpr int sdlBase = 1 << 30;
        for (int digit = 0; digit <= 9; ++digit)
        {
            const int scancode = digit == 0 ? 0x62 : 0x59 + (digit - 1);
            const KeyTranslation translated = ogreKeySymToQt(sdlBase | scancode);
            QVERIFY(translated.isValid());
            QCOMPARE(int(translated.key), int(Qt::Key_0) + digit);
            QCOMPARE(translated.text, QString::number(digit));
        }
    }

    void unusableKeysAreRejected() const
    {
        // Modifiers arrive with no `mod` bits in the bridge, and unknown codes
        // would inject bogus keys into a text field. Both are skipped.
        QVERIFY(!ogreKeySymToQt(0).isValid());
        QVERIFY(!ogreKeySymToQt(Qt::Key_Shift).isValid());
        QVERIFY(!ogreKeySymToQt((1 << 30) | 0xE1).isValid()); // SDLK_LSHIFT
        QVERIFY(!ogreKeySymToQt(4242).isValid());
    }
};

QTEST_APPLESS_MAIN(TestInputTranslation)
#include "test_input_translation.moc"
