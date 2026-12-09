#pragma once
// The keyboard and mouse bindings applied (port addition, GitHub issue #34):
// the keys and mouse buttons of the player -> the keys of the original
// controls, as KeySettings (core/key_config.hpp) says.
//
// In play, an input bound to an action sends the action's key, with its
// modifier for a combination (Ctrl + left for "roll left": the modifier goes
// down first and up last), instead of its own key or mouse button. An input
// bound to nothing keeps its role. In the menus, screens and message boxes
// every input keeps its role, so that the names are typed and the menus
// clicked as usual. A release undoes what the press did, wherever it comes.
//
// The Shift, Ctrl and Alt bits of the key events follow the keys sent: a
// modifier key bound to another action no longer sets its bit, a key bound
// to a modifier sets it. The other bits (Num Lock, Caps Lock) are the
// keyboard's. Two inputs sending the same key send one press and one release
// (the game counts a key once).

#include "core/key_config.hpp"
#include "platform/sdl_input.hpp"

#include <array>
#include <vector>

namespace crusader {

class KeyRemap {
public:
    // The bindings in use (read at every event); the defaults until set.
    void set_settings(const KeySettings* settings) { settings_ = settings ? settings : &defaults_; }
    // In play: the bindings apply.
    void set_play(bool on) { play_ = on; }

    // A key of the keyboard (translate_key()): the key events for the game.
    std::vector<KeyEvent> key(const KeyEvent& e);
    // A mouse button (1 left, 2 right, 3 middle, 4 and 5 the side buttons):
    // true when it is taken over, its key events then in `out`; false when
    // the game gets the button as it is.
    bool mouse_button(int button, bool pressed, std::vector<KeyEvent>* out);
    // A turn of the mouse wheel (`up`: away from the player), one notch: bound
    // to an action it presses and releases the action's key at once (the keys
    // in `out`, true); otherwise nothing is sent and the game ignores it.
    bool wheel(bool up, std::vector<KeyEvent>* out);

private:
    struct Sent {
        int modifier = 0;  // input of the modifier key sent first, 0 for none
        int key = 0;       // input of the key sent, 0 for none (the event passed as it is)
        std::uint8_t ascii = 0;
    };
    // Presses the keys of `action` for `input`, or passes `e` on.
    void press(int input, const KeyEvent* e, std::vector<KeyEvent>* out);
    void release(int input, const KeyEvent* e, std::vector<KeyEvent>* out);
    void send(int key, bool pressed, std::uint8_t ascii, std::vector<KeyEvent>* out);
    std::uint16_t flags() const;

    KeySettings defaults_;
    const KeySettings* settings_ = &defaults_;
    bool play_ = false;
    std::uint16_t keyboard_flags_ = 0;          // the last event's, as the keyboard has them
    std::array<bool, 0x100 + kMouseButtons + 1> down_{};  // inputs held
    std::array<Sent, 0x100 + kMouseButtons + 1> sent_{};  // what their press sent
    std::array<int, 0x100> count_{};            // presses of each key sent, not yet released
};

}  // namespace crusader
