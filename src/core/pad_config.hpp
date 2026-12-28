#pragma once
// Game controller settings (port addition, the original has no gamepad): what
// each button does, and the right stick's response. Stored in CRUSADER.CFG
// (game_config.hpp), read by the SDL layer (platform/sdl_gamepad.hpp) and
// edited by the controller screen (engine/ui/gamepad_screen.hpp).
//
// An action is a key of the original controls: the gamepad sends it as the
// keyboard would, so the engine needs nothing more.

#include <array>
#include <cstdint>

namespace crusader {

struct PadAction {
    const char* label;         // shown by the screen (English, translated by tr)
    std::uint8_t scancode;     // PC set 1; 0 for "none"
    bool extended;
    std::uint8_t ascii;
    std::uint8_t modifier = 0;  // scancode of a key held with it (Ctrl 0x1D, Alt 0x38, Shift 0x2A)
};

// The moves are the original's key combinations (docs/animation.md): Ctrl +
// left / right roll, Alt + left / right step aside, Ctrl + down kneels or
// stands, Shift + up runs.
enum PadActionId : int {
    kPadNone, kPadFire, kPadRun, kPadRollLeft, kPadRollRight, kPadStepLeft, kPadStepRight, kPadCrouch,
    kPadShift, kPadPrevWeapon, kPadNextWeapon, kPadPrevItem, kPadNextItem, kPadUseItem, kPadMedkit,
    kPadJump, kPadMenu, kPadConfirm, kPadSelect,
    // The plain arrows, so that any direction can be moved to any input (appended: CRUSADER.CFG stores indices).
    kPadForward, kPadBackward, kPadTurnLeft, kPadTurnRight,
    // Port addition: L, the Silencer's lamp with the 3D lighting (GameConfig::flashlight).
    kPadFlashlight,
    // Port addition: Ctrl + up, No Regret's front roll when its moves are on
    // (engine/world/no_regret_moves.hpp), the original's jump otherwise.
    kPadFrontRoll,
    // B, the detpacs set off (issue #44).
    kPadDetonate,
    // Ctrl and Alt alone, held like SHIFT: with the d-pad's arrows they make
    // the original's moves, as the Gravis GamePad's buttons 2 and 3 did (issue #60).
    kPadCtrl, kPadAlt,
    // Ctrl + D, the original's drop of the active weapon. Rare, and it costs the
    // weapon: on a combination by default (default_combos).
    kPadDropWeapon,
    kPadActionCount,
};

constexpr std::uint8_t kScShift = 0x2A, kScCtrl = 0x1D, kScAlt = 0x38;

constexpr std::array<PadAction, kPadActionCount> kPadActions = {{
    {"NONE", 0, false, 0},
    {"FIRE", 0x39, false, ' '},
    {"RUN", 0x48, true, 0, kScShift},
    {"ROLL LEFT", 0x4B, true, 0, kScCtrl},
    {"ROLL RIGHT", 0x4D, true, 0, kScCtrl},
    {"STEP LEFT", 0x4B, true, 0, kScAlt},
    {"STEP RIGHT", 0x4D, true, 0, kScAlt},
    {"KNEEL OR STAND", 0x50, true, 0, kScCtrl},
    {"SHIFT", 0x2A, false, 0},
    {"PREVIOUS WEAPON", 0x10, false, 'q'},
    {"NEXT WEAPON", 0x11, false, 'w'},
    {"PREVIOUS ITEM", 0x17, false, 'i'},
    {"NEXT ITEM", 0x18, false, 'o'},
    {"USE ITEM", 0x16, false, 'u'},
    {"MEDICAL KIT", 0x32, false, 'm'},
    {"JUMP", 0x0F, false, '\t'},
    {"MENU", 0x01, false, 27},
    {"ENTER", 0x1C, false, '\r'},
    {"SELECT OBJECT", 0x1F, false, 's'},  // S: the selection mode, then the next object
    {"MOVE FORWARD", 0x48, true, 0},
    {"MOVE BACKWARD", 0x50, true, 0},
    {"TURN LEFT", 0x4B, true, 0},
    {"TURN RIGHT", 0x4D, true, 0},
    {"FLASHLIGHT", 0x26, false, 'l'},
    {"FRONT ROLL", 0x48, true, 0, kScCtrl},
    {"DETONATE BOMB", 0x30, false, 'b'},
    {"CTRL", kScCtrl, false, 0},
    {"ALT", kScAlt, false, 0},
    {"DROP WEAPON", 0x20, false, 0, kScCtrl},
}};

// The inputs of the controller, in the order of PadSettings::buttons: the
// buttons and triggers, then the four directions (up, down, left, right) of the
// left stick, of the right stick and of the d-pad.
enum PadButton : int {
    kPadA, kPadB, kPadX, kPadY, kPadLeftBumper, kPadRightBumper, kPadLeftTrigger, kPadRightTrigger,
    kPadLeftStick, kPadRightStick, kPadStart, kPadBack,
    kPadLeftStickUp, kPadLeftStickDown, kPadLeftStickLeft, kPadLeftStickRight,
    kPadRightStickUp, kPadRightStickDown, kPadRightStickLeft, kPadRightStickRight,
    kPadDpadUp, kPadDpadDown, kPadDpadLeft, kPadDpadRight,
    kPadButtonCount,
};
constexpr int kPadFirstDirection = kPadLeftStickUp;

// A direction bound to this keeps its role: arrow key (left stick, d-pad) or
// mouse motion (right stick). A button bound to kPadNone does nothing.
constexpr int kPadDefaultRole = -1;

// How the screen names each input (English, translated by tr).
constexpr std::array<const char*, kPadButtonCount> kPadButtonLabels = {
    "A", "B", "X", "Y", "LB", "RB", "LT", "RT", "LEFT STICK CLICK", "RIGHT STICK CLICK", "START", "SELECT",
    "L STICK UP", "L STICK DOWN", "L STICK LEFT", "L STICK RIGHT",
    "R STICK UP", "R STICK DOWN", "R STICK LEFT", "R STICK RIGHT",
    "D-PAD UP", "D-PAD DOWN", "D-PAD LEFT", "D-PAD RIGHT",
};

// What an action is bound to: an input (PadButton) alone, or pressed while the
// button `held` is down. An action not bound has button -1.
struct PadInput {
    int button = -1;
    int held = -1;
    constexpr PadInput(int b = -1, int h = -1) : button(b), held(h) {}
    friend constexpr bool operator==(const PadInput&, const PadInput&) = default;
    // The held one is a button or a trigger, the other any input. Select +
    // Start is taken: it quits the game (Gamepad::quit_requested).
// @orig none: port-only gamepad settings
    constexpr bool is_combo() const {
        return held >= 0 && held < kPadFirstDirection && button >= 0 && button < kPadButtonCount && button != held &&
               !((held == kPadBack && button == kPadStart) || (held == kPadStart && button == kPadBack));
    }
};

struct PadSettings {
    static constexpr int kAimLevels = 5;       // right stick speed, 1..5
    static constexpr int kDeadZoneLevels = 5;  // right stick dead zone, 0..4
    static constexpr int kDefaultAim = 3;
    static constexpr int kDefaultDeadZone = 2;
    // Pixels per second at full tilt, and the dead zone (of 32767), by level.
    static constexpr std::array<int, kAimLevels> kAimSpeeds = {300, 450, 700, 950, 1250};
    static constexpr std::array<int, kDeadZoneLevels> kDeadZones = {3000, 5000, 7000, 10000, 13000};

// @orig none: port-only gamepad settings
    
    static constexpr std::array<int, kPadButtonCount> default_buttons() {
        std::array<int, kPadButtonCount> b{};
        for (int& a : b) a = kPadDefaultRole;
        b[kPadA] = kPadSelect;
        b[kPadB] = kPadJump;
        b[kPadX] = kPadConfirm;
        b[kPadY] = kPadNextWeapon;
        b[kPadLeftBumper] = kPadRollLeft;
        b[kPadRightBumper] = kPadRollRight;
        b[kPadLeftTrigger] = kPadDetonate;
        b[kPadRightTrigger] = kPadFire;
        b[kPadLeftStick] = kPadRun;
        b[kPadRightStick] = kPadCrouch;
        b[kPadStart] = kPadMenu;
        b[kPadBack] = kPadFlashlight;
        // Left stick: forward / backward, step aside left / right. Right stick
        // left / right turn (so it no longer moves the mouse sideways), up / down
        // keep the aim; the d-pad uses the inventory and the medkit.
        b[kPadLeftStickUp] = kPadForward;
        b[kPadLeftStickDown] = kPadBackward;
        b[kPadLeftStickLeft] = kPadStepLeft;
        b[kPadLeftStickRight] = kPadStepRight;
        b[kPadRightStickLeft] = kPadTurnLeft;
        b[kPadRightStickRight] = kPadTurnRight;
        b[kPadDpadUp] = kPadUseItem;
        b[kPadDpadDown] = kPadMedkit;
        b[kPadDpadLeft] = kPadPrevItem;
        b[kPadDpadRight] = kPadNextItem;
        return b;
    }
    // The preset "GRAVIS GAMEPAD" (issue #60): the original's own driver for
    // that pad (US SEG130, JoystickProcess::run, its table DS:6435) moved with
    // the d-pad's arrows and gave its four buttons fire, Ctrl, Alt and Shift,
    // held: button 1 fire, 2 Ctrl (with the arrows: roll, kneel), 3 Alt (step
    // aside), 4 Shift (run). Here they are A, B, X, Y, in SDL's order. Two
    // buttons together sent U (1+2), S (2+3), and Q / W / I / O (1+3 with
    // the d-pad); these keys go on the shoulders and triggers instead, which
    // a GamePad Pro has, the medkit on Select. The sticks keep their defaults
    // for a controller that has them.
// @orig none: port-only gamepad settings (the layout of US SEG130's Gravis table)
    static constexpr std::array<int, kPadButtonCount> gravis_buttons() {
        std::array<int, kPadButtonCount> b = default_buttons();
        b[kPadA] = kPadFire;
        b[kPadB] = kPadCtrl;
        b[kPadX] = kPadAlt;
        b[kPadY] = kPadShift;
        b[kPadLeftBumper] = kPadSelect;
        b[kPadRightBumper] = kPadUseItem;
        b[kPadLeftTrigger] = kPadNextItem;
        b[kPadRightTrigger] = kPadNextWeapon;
        b[kPadLeftStick] = kPadDetonate;
        b[kPadRightStick] = kPadFlashlight;
        b[kPadBack] = kPadMedkit;
        for (int d = kPadDpadUp; d <= kPadDpadRight; ++d) b[d] = kPadDefaultRole;
        return b;
    }
// @orig none: port-only gamepad settings
    static constexpr std::array<PadInput, kPadActionCount> default_combos() {
        std::array<PadInput, kPadActionCount> c{};
        c[kPadDropWeapon] = {kPadDpadDown, kPadBack};
        return c;
    }
    // The action (PadActionId) of each input, or kPadDefaultRole.
    std::array<int, kPadButtonCount> buttons = default_buttons();
    // The combination of each action, button -1 for none. The two inputs keep
    // the actions they have alone.
    std::array<PadInput, kPadActionCount> combos = default_combos();
    int aim = kDefaultAim;            // 1..kAimLevels
    int dead_zone = kDefaultDeadZone;  // 0..kDeadZoneLevels - 1

    // The input bound to `action` alone, or -1.
// @orig none: port-only gamepad settings
    
    int button_of(int action) const {
        for (int b = 0; b < kPadButtonCount; ++b) {
            if (buttons[b] == action) return b;
        }
        return -1;
    }
    // The input or the combination `action` is on.
// @orig none: port-only gamepad settings
    PadInput input_of(int action) const {
        const int button = button_of(action);
        return button >= 0 ? PadInput{button} : combos[action];
    }
    // Binds `action` to an input or a combination: its previous action is
    // unbound, and so is the input `action` was on (an action has one input).
// @orig none: port-only gamepad settings
    void assign(PadInput input, int action) {
        unbind(action);
        if (input.held < 0) {
            buttons[input.button] = action;
            return;
        }
        for (PadInput& c : combos) {
            if (c == input) c = {};
        }
        combos[action] = input;
    }
    // Takes `action` off its input: a button then does nothing, a direction
    // goes back to its role.
// @orig none: port-only gamepad settings
    void unbind(int action) {
        combos[action] = {};
        for (int b = 0; b < kPadButtonCount; ++b) {
            if (buttons[b] == action) buttons[b] = b >= kPadFirstDirection ? kPadDefaultRole : kPadNone;
        }
    }

    bool is_default() const {
        const PadSettings d;
        return buttons == d.buttons && combos == d.combos && aim == d.aim && dead_zone == d.dead_zone;
    }
};

}  // namespace crusader
