#include "core/key_config.hpp"

#include "core/language.hpp"

namespace crusader {

char (*key_char_hook)(int input) = nullptr;

namespace {

// The characters of an American keyboard, by set 1 scancode (0 for none).
constexpr char kUsChars[0x59] = {
    0,   0,   '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', 0,   0,    // 00
    'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '[', ']', 0,   0,   'A', 'S',  // 10
    'D', 'F', 'G', 'H', 'J', 'K', 'L', ';', '\'', '`', 0,  '\\', 'Z', 'X', 'C', 'V', // 20
    'B', 'N', 'M', ',', '.', '/', 0,   0,   0,   0,   0,   0,   0,   0,   0,   0,    // 30
    0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,    // 40
    0,   0,   0,   0,   0,   0,   '<', 0,   0,                                       // 50
};

}  // namespace

// @orig none: port-only key bindings
std::string input_label(int input) {
    if (is_mouse_input(input)) {
        switch (input - kInputMouse) {
        case 1: return tr("LEFT MOUSE BUTTON");
        case 2: return tr("RIGHT MOUSE BUTTON");
        case 3: return tr("MIDDLE MOUSE BUTTON");
        case 4: return tr("MOUSE BUTTON 4");
        case kMouseWheelUp: return tr("MOUSE WHEEL UP");
        case kMouseWheelDown: return tr("MOUSE WHEEL DOWN");
        default: return tr("MOUSE BUTTON 5");
        }
    }
    if (!is_key_input(input)) return tr("NONE");
    const int sc = input & 0x7F;
    const bool ext = input & 0x80;
    if (!ext) {
        char c = key_char_hook ? key_char_hook(input) : 0;
        if (!c && sc < static_cast<int>(sizeof kUsChars)) c = kUsChars[sc];
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        if (c > ' ' && c < 127) return std::string(1, c);
    }
    if (ext) {
        switch (sc) {
        case 0x1C: return tr("KEYPAD ENTER");
        case 0x1D: return tr("RIGHT CTRL");
        case 0x35: return tr("KEYPAD /");
        case 0x38: return tr("RIGHT ALT");
        case 0x47: return tr("HOME");
        case 0x48: return tr("UP ARROW");
        case 0x49: return tr("PAGE UP");
        case 0x4B: return tr("LEFT ARROW");
        case 0x4D: return tr("RIGHT ARROW");
        case 0x4F: return tr("END");
        case 0x50: return tr("DOWN ARROW");
        case 0x51: return tr("PAGE DOWN");
        case 0x52: return tr("INSERT");
        case 0x53: return tr("DELETE");
        default: break;
        }
    } else {
        switch (sc) {
        case 0x01: return tr("ESCAPE");
        case 0x0E: return tr("BACKSPACE");
        case 0x0F: return tr("TAB");
        case 0x1C: return tr("RETURN");
        case 0x1D: return tr("LEFT CTRL");
        case 0x2A: return tr("LEFT SHIFT");
        case 0x36: return tr("RIGHT SHIFT");
        case 0x37: return tr("KEYPAD *");
        case 0x38: return tr("LEFT ALT");
        case 0x39: return tr("SPACE");
        case 0x3A: return tr("CAPS LOCK");
        case 0x45: return tr("NUM LOCK");
        case 0x46: return tr("SCROLL LOCK");
        case 0x4A: return tr("KEYPAD -");
        case 0x4E: return tr("KEYPAD +");
        case 0x53: return tr("KEYPAD .");
        case 0x57: return "F11";
        case 0x58: return "F12";
        default: break;
        }
        if (sc >= 0x3B && sc <= 0x44) return "F" + std::to_string(sc - 0x3B + 1);
        // The keypad's digits, 7 8 9 / 4 5 6 / 1 2 3 / 0.
        static constexpr char kKeypad[] = "789-456+1230";
        if (sc >= 0x47 && sc <= 0x52) return std::string(tr("KEYPAD")) + " " + kKeypad[sc - 0x47];
    }
    return std::string(tr("KEY")) + " " + std::to_string(sc);
}

}  // namespace crusader
