#pragma once
#include <Windows.h>

// One stable, human-readable label for the menu, capture and HUD.
// Returned pointers are immutable; multiple labels may be used in one expression.
// Every label fits the existing shared-memory char[16] fields (including NUL).
namespace KeyNames
{
    inline const char *Name(int key) noexcept
    {
        static constexpr const char *letters[] = {
            "A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M",
            "N", "O", "P", "Q", "R", "S", "T", "U", "V", "W", "X", "Y", "Z"
        };
        static constexpr const char *digits[] = {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9"};
        static constexpr const char *numpad[] = {
            "Num 0", "Num 1", "Num 2", "Num 3", "Num 4", "Num 5", "Num 6", "Num 7", "Num 8", "Num 9"
        };
        static constexpr const char *function[] = {
            "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12",
            "F13", "F14", "F15", "F16", "F17", "F18", "F19", "F20", "F21", "F22", "F23", "F24"
        };
        if (key >= 'A' && key <= 'Z') return letters[key - 'A'];
        if (key >= '0' && key <= '9') return digits[key - '0'];
        if (key >= VK_NUMPAD0 && key <= VK_NUMPAD9) return numpad[key - VK_NUMPAD0];
        if (key >= VK_F1 && key <= VK_F24) return function[key - VK_F1];
        switch (key)
        {
            case 0: return "Unbound";
            case VK_LBUTTON: return "Left Mouse";
            case VK_RBUTTON: return "Right Mouse";
            case VK_MBUTTON: return "Middle Mouse";
            case VK_XBUTTON1: return "Mouse 4";
            case VK_XBUTTON2: return "Mouse 5";
            case VK_CANCEL: return "Ctrl Break";
            case VK_BACK: return "Backspace";
            case VK_TAB: return "Tab";
            case VK_CLEAR: return "Clear";
            case VK_RETURN: return "Enter";
            case VK_SHIFT: return "Shift";
            case VK_CONTROL: return "Ctrl";
            case VK_MENU: return "Alt";
            case VK_LSHIFT: return "Left Shift";
            case VK_RSHIFT: return "Right Shift";
            case VK_LCONTROL: return "Left Ctrl";
            case VK_RCONTROL: return "Right Ctrl";
            case VK_LMENU: return "Left Alt";
            case VK_RMENU: return "Right Alt";
            case VK_PAUSE: return "Pause";
            case VK_CAPITAL: return "Caps Lock";
            case VK_ESCAPE: return "Esc";
            case VK_SPACE: return "Space";
            case VK_PRIOR: return "Page Up";
            case VK_NEXT: return "Page Down";
            case VK_HOME: return "Home";
            case VK_END: return "End";
            case VK_LEFT: return "Left Arrow";
            case VK_UP: return "Up Arrow";
            case VK_RIGHT: return "Right Arrow";
            case VK_DOWN: return "Down Arrow";
            case VK_SELECT: return "Select";
            case VK_PRINT: return "Print";
            case VK_EXECUTE: return "Execute";
            case VK_SNAPSHOT: return "Print Screen";
            case VK_INSERT: return "Insert";
            case VK_DELETE: return "Delete";
            case VK_HELP: return "Help";
            case VK_LWIN: return "Left Win";
            case VK_RWIN: return "Right Win";
            case VK_APPS: return "Menu";
            case VK_SLEEP: return "Sleep";
            case VK_MULTIPLY: return "Num *";
            case VK_ADD: return "Num +";
            case VK_SEPARATOR: return "Num Separator";
            case VK_SUBTRACT: return "Num -";
            case VK_DECIMAL: return "Num .";
            case VK_DIVIDE: return "Num /";
            case VK_NUMLOCK: return "Num Lock";
            case VK_SCROLL: return "Scroll Lock";
            case VK_BROWSER_BACK: return "Browser Back";
            case VK_BROWSER_FORWARD: return "Browser Forward";
            case VK_BROWSER_REFRESH: return "Browser Refresh";
            case VK_BROWSER_STOP: return "Browser Stop";
            case VK_BROWSER_SEARCH: return "Browser Search";
            case VK_BROWSER_FAVORITES: return "Favorites";
            case VK_BROWSER_HOME: return "Browser Home";
            case VK_VOLUME_MUTE: return "Mute";
            case VK_VOLUME_DOWN: return "Volume Down";
            case VK_VOLUME_UP: return "Volume Up";
            case VK_MEDIA_NEXT_TRACK: return "Next Track";
            case VK_MEDIA_PREV_TRACK: return "Previous Track";
            case VK_MEDIA_STOP: return "Media Stop";
            case VK_MEDIA_PLAY_PAUSE: return "Play/Pause";
            case VK_LAUNCH_MAIL: return "Mail";
            case VK_LAUNCH_MEDIA_SELECT: return "Media Select";
            case VK_LAUNCH_APP1: return "Launch App 1";
            case VK_LAUNCH_APP2: return "Launch App 2";
            case VK_OEM_1: return "; :";
            case VK_OEM_PLUS: return "= +";
            case VK_OEM_COMMA: return ", <";
            case VK_OEM_MINUS: return "- _";
            case VK_OEM_PERIOD: return ". >";
            case VK_OEM_2: return "/ ?";
            case VK_OEM_3: return "` ~";
            case VK_OEM_4: return "[ {";
            case VK_OEM_5: return "\\ |";
            case VK_OEM_6: return "] }";
            case VK_OEM_7: return "' \"";
            case VK_OEM_8: return "OEM 8";
            case VK_OEM_102: return "ISO \\ |";
            case VK_KANA: return "Kana/Hangul";
            case VK_JUNJA: return "Junja";
            case VK_FINAL: return "Final";
            case VK_KANJI: return "Kanji/Hanja";
            case VK_CONVERT: return "IME Convert";
            case VK_NONCONVERT: return "IME No Convert";
            case VK_ACCEPT: return "IME Accept";
            case VK_MODECHANGE: return "IME Mode";
            case VK_PROCESSKEY: return "IME Process";
            case VK_PACKET: return "Unicode Input";
            case VK_ATTN: return "Attention";
            case VK_CRSEL: return "Cursor Select";
            case VK_EXSEL: return "Extend Select";
            case VK_EREOF: return "Erase EOF";
            case VK_PLAY: return "Play";
            case VK_ZOOM: return "Zoom";
            case VK_PA1: return "PA1";
            case VK_OEM_CLEAR: return "Clear";
            default: return "Unknown key";
        }
    }
} // namespace KeyNames
