#include "platform/key_remap.hpp"

namespace crusader {

namespace {

constexpr std::uint16_t kModifierBits =
    kRightShift | kLeftShift | kCtrl | kAlt | kLeftCtrl | kLeftAlt | kRightCtrl | kRightAlt;

// The shift-state bits a modifier key sets (an input: scancode + 0x80 for E0).
constexpr std::uint16_t modifier_bits(int input) {
    switch (input) {
    case 0x2A: return kLeftShift;
    case 0x36: return kRightShift;
    case 0x1D: return kLeftCtrl | kCtrl;
    case 0x9D: return kRightCtrl | kCtrl;
    case 0x38: return kLeftAlt | kAlt;
    case 0xB8: return kRightAlt | kAlt;
    default: return 0;
    }
}

}  // namespace

// @orig none: port-only key bindings
std::uint16_t KeyRemap::flags() const {
    std::uint16_t f = keyboard_flags_ & ~kModifierBits;
    for (const int m : {0x2A, 0x36, 0x1D, 0x9D, 0x38, 0xB8}) {
        if (count_[static_cast<std::size_t>(m)] > 0) f |= modifier_bits(m);
    }
    return f;
}

// One press or release of key `key` (an input), unless another input holds it.
// @orig none: port-only key bindings
void KeyRemap::send(int key, bool pressed, std::uint8_t ascii, std::vector<KeyEvent>* out) {
    int& count = count_[static_cast<std::size_t>(key)];
    if (pressed ? count++ > 0 : count == 0 || --count > 0) return;
    KeyEvent k;
    k.scancode = static_cast<std::uint8_t>(key & 0x7F);
    k.extended = key & 0x80;
    k.pressed = pressed;
    k.ascii = pressed ? ascii : 0;
    k.flags = flags();
    out->push_back(k);
}

// @orig none: port-only key bindings
void KeyRemap::press(int input, const KeyEvent* e, std::vector<KeyEvent>* out) {
    Sent& s = sent_[static_cast<std::size_t>(input)];
    s = {};
    const int action = play_ ? settings_->action_of(input) : -1;
    if (action >= 0) {
        const PadAction& a = kKeyActions[static_cast<std::size_t>(action)];
        s.key = key_input(a.scancode, a.extended);
        s.modifier = a.modifier ? key_input(a.modifier, false) : 0;
        // A key on its own action types as the keyboard says (capitals with Shift).
        s.ascii = s.key == input && !s.modifier && e ? e->ascii : a.ascii;
    } else if (e) {
        s.key = input;  // its own key, as the keyboard sent it
        s.ascii = e->ascii;
    }
    if (s.modifier) send(s.modifier, true, 0, out);
    if (s.key) send(s.key, true, s.ascii, out);
}

// @orig none: port-only key bindings
void KeyRemap::release(int input, const KeyEvent*, std::vector<KeyEvent>* out) {
    const Sent s = sent_[static_cast<std::size_t>(input)];
    sent_[static_cast<std::size_t>(input)] = {};
    if (s.key) send(s.key, false, 0, out);
    if (s.modifier) send(s.modifier, false, 0, out);
}

// @orig none: port-only key bindings
std::vector<KeyEvent> KeyRemap::key(const KeyEvent& e) {
    std::vector<KeyEvent> out;
    keyboard_flags_ = e.flags;
    const int input = key_input(e.scancode, e.extended);
    bool& down = down_[static_cast<std::size_t>(input)];
    if (e.pressed) {
        if (down) return out;  // the typematic repeat: the game repeats keys itself
        down = true;
        press(input, &e, &out);
    } else {
        if (!down) {  // a key held before the window had the keyboard
            out.push_back(e);
            return out;
        }
        down = false;
        release(input, &e, &out);
    }
    return out;
}

// @orig none: port-only key bindings
bool KeyRemap::mouse_button(int button, bool pressed, std::vector<KeyEvent>* out) {
    if (button < 1 || button > kMouseButtons) return false;
    const int input = kInputMouse + button;
    bool& down = down_[static_cast<std::size_t>(input)];
    if (pressed) {
        down = true;
        press(input, nullptr, out);
    } else {
        if (!down) return false;
        down = false;
        if (!sent_[static_cast<std::size_t>(input)].key) return false;
        release(input, nullptr, out);
        return true;
    }
    return sent_[static_cast<std::size_t>(input)].key != 0;
}

// @orig none: port-only key bindings (GitHub issue #57)
bool KeyRemap::wheel(bool up, std::vector<KeyEvent>* out) {
    const int input = kInputMouse + (up ? kMouseWheelUp : kMouseWheelDown);
    if (!play_ || settings_->action_of(input) < 0) return false;
    press(input, nullptr, out);
    release(input, nullptr, out);
    return true;
}

}  // namespace crusader
