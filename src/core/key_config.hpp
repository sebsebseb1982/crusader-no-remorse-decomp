#pragma once
// Keyboard and mouse bindings (port addition, GitHub issue #34; the original
// has fixed keys): which key or mouse button does each action in play.
// Stored in CRUSADER.CFG (game_config.hpp), applied by the platform layer
// (platform/key_remap.hpp) and edited by the keyboard screen
// (engine/ui/keyboard_screen.hpp).
//
// An action is a key of the original controls, or a combination of them
// (PadAction, as for the controller): the input bound to it sends that key,
// so the engine needs nothing more. An input bound to nothing keeps its
// original role (its own key, or the mouse button's walk and fire), so the
// default bindings are the original keys and the combinations (Ctrl + left
// rolls...) are bound to nothing: they work with the keys of their parts.
//
// An input is a number: a key's PC set 1 scancode, + 0x80 for an E0 key
// (arrows, right Ctrl...); 0x100 + n for mouse button n (1 left, 2 right,
// 3 middle, 4 and 5 the side buttons, 6 wheel up, 7 wheel down: a turn of the
// wheel is a press and a release at once); 0 for none.

#include "core/pad_config.hpp"

#include <array>
#include <string>

namespace crusader {

constexpr int kInputNone = 0;
constexpr int kInputMouse = 0x100;
constexpr int kMouseButtons = 7;
constexpr int kMouseWheelUp = 6, kMouseWheelDown = 7;

constexpr int key_input(int scancode, bool extended) { return (scancode & 0x7F) | (extended ? 0x80 : 0); }
constexpr bool is_mouse_input(int input) { return input > kInputMouse && input <= kInputMouse + kMouseButtons; }
constexpr bool is_key_input(int input) { return input > 0 && input < 0x100; }

// The rows of the keyboard screen, in order. Appended only: CRUSADER.CFG
// stores the inputs in this order.
enum KeyActionId : int {
    kKeyForward, kKeyBackward, kKeyTurnLeft, kKeyTurnRight, kKeyFire,
    kKeyShift, kKeyCtrl, kKeyAlt,
    kKeyRun, kKeyRollLeft, kKeyRollRight, kKeyStepLeft, kKeyStepRight, kKeyCrouch, kKeyFrontRoll,
    kKeyJump, kKeyPrevWeapon, kKeyNextWeapon, kKeyPrevItem, kKeyNextItem, kKeyUseItem, kKeyMedkit,
    kKeySelect, kKeyConfirm, kKeyFlashlight, kKeyDetonate,
    // Port addition: the original display / the enhanced one
    // (Game::toggle_original_view).
    kKeyOriginalView,
    // Ctrl + D, the active weapon dropped (GitHub issue #57): with D on a
    // direction (WASD) the combination cannot be typed any more.
    kKeyDropWeapon,
    kKeyActionCount,
};

// F3, the key of the original display / the enhanced one: free in the
// original. Game::key takes it for itself. (Not F12, Steam's screenshot key:
// GitHub issue #51.)
constexpr std::uint8_t kScOriginalView = 0x3D;
// D, with Ctrl: the original's drop of the active weapon.
constexpr std::uint8_t kScDrop = 0x20;

// The keys they send: those of the controller's actions (the same labels),
// the original's three modifiers, Shift (run), Ctrl (roll, kneel) and Alt
// (step aside, aim while walking), and the port's own F3.
constexpr std::array<PadAction, kKeyActionCount> kKeyActions = {{
    kPadActions[kPadForward],
    kPadActions[kPadBackward],
    kPadActions[kPadTurnLeft],
    kPadActions[kPadTurnRight],
    kPadActions[kPadFire],
    kPadActions[kPadShift],
    {"CTRL", kScCtrl, false, 0},
    {"ALT", kScAlt, false, 0},
    kPadActions[kPadRun],
    kPadActions[kPadRollLeft],
    kPadActions[kPadRollRight],
    kPadActions[kPadStepLeft],
    kPadActions[kPadStepRight],
    kPadActions[kPadCrouch],
    kPadActions[kPadFrontRoll],
    kPadActions[kPadJump],
    kPadActions[kPadPrevWeapon],
    kPadActions[kPadNextWeapon],
    kPadActions[kPadPrevItem],
    kPadActions[kPadNextItem],
    kPadActions[kPadUseItem],
    kPadActions[kPadMedkit],
    kPadActions[kPadSelect],
    kPadActions[kPadConfirm],
    kPadActions[kPadFlashlight],
    kPadActions[kPadDetonate],
    {"ORIGINAL DISPLAY", kScOriginalView, false, 0},
    {"DROP WEAPON", kScDrop, false, 0, kScCtrl},
}};

// The action of `modifier` (a PadAction's modifier scancode), -1 for none.
constexpr int modifier_action(int modifier) {
    return modifier == kScShift ? kKeyShift : modifier == kScCtrl ? kKeyCtrl : modifier == kScAlt ? kKeyAlt : -1;
}

// The action sending `scancode` alone (no modifier), -1 for none: the part of
// a combination that is not the modifier (left for "roll left").
// @orig none: port-only key bindings
constexpr int plain_action(int scancode, bool extended) {
    for (int a = 0; a < kKeyActionCount; ++a) {
        const PadAction& k = kKeyActions[a];
        if (!k.modifier && k.scancode == scancode && k.extended == extended) return a;
    }
    return -1;
}

struct KeySettings {
// @orig none: port-only key bindings
    static constexpr std::array<int, kKeyActionCount> default_inputs() {
        std::array<int, kKeyActionCount> in{};
        for (int a = 0; a < kKeyActionCount; ++a) {
            const PadAction& k = kKeyActions[a];
            in[a] = k.modifier ? kInputNone : key_input(k.scancode, k.extended);
        }
        return in;
    }
    // The input of each action (KeyActionId), or kInputNone.
    std::array<int, kKeyActionCount> inputs = default_inputs();

    // The action bound to `input`, or -1.
// @orig none: port-only key bindings
    int action_of(int input) const {
        if (input == kInputNone) return -1;
        for (int a = 0; a < kKeyActionCount; ++a) {
            if (inputs[a] == input) return a;
        }
        return -1;
    }
    // Binds `action` to `input`: the action the input had is unbound (an
    // input does one thing).
// @orig none: port-only key bindings
    void assign(int action, int input) {
        if (action < 0 || action >= kKeyActionCount) return;
        for (int& in : inputs) {
            if (in == input) in = kInputNone;
        }
        inputs[action] = input;
    }
    void unbind(int action) {
        if (action >= 0 && action < kKeyActionCount) inputs[action] = kInputNone;
    }
    bool is_default() const { return inputs == default_inputs(); }
};

// The name of an input for the keyboard screen, in capitals ("ESPACE",
// "FLECHE GAUCHE", "SOURIS DROITE", "W"...), translated. The keys that type
// a character are named by key_char_hook when the platform sets it (the
// character of the player's keyboard layout, 0 when it has none), else as on
// an American keyboard.
std::string input_label(int input);
extern char (*key_char_hook)(int input);

}  // namespace crusader
