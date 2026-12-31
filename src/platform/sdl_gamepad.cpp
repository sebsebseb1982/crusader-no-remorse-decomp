#include "platform/sdl_gamepad.hpp"

#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace crusader {

namespace {

constexpr int kStickOn = 16000;   // left stick: digital threshold, with hysteresis
constexpr int kStickOff = 10000;
constexpr int kFirmTurn = 24000;
constexpr int kTriggerOn = 16000;
constexpr int kTriggerOff = 8000;
// A trigger pressed to the end (fire_partial): on above, off below, with the
// same kind of hysteresis. A trigger that is only a button reads 32767 at once.
constexpr int kTriggerFullOn = 30000;
constexpr int kTriggerFullOff = 26000;

// CRUSADER_PAD_DEBUG=1 prints the controller and every raw / mapped input to
// stdout, to diagnose a device whose SDL mapping is off (the PortMaster log).
bool debug_enabled() {
    static const bool on = std::getenv("CRUSADER_PAD_DEBUG") != nullptr;
    return on;
}

constexpr std::uint8_t kArrows[4] = {0x48, 0x50, 0x4B, 0x4D};  // up, down, left, right (E0)

// Keypad keys (not extended), by 45 degree sector counter-clockwise from east:
// right, up-right (PgUp), up, up-left (Home), left, down-left (End), down,
// down-right (PgDn). AvatarMover::handle_key reads them as screen directions.
constexpr std::uint8_t kMoveKeys[8] = {0x4D, 0x49, 0x48, 0x47, 0x4B, 0x4F, 0x50, 0x51};
constexpr double kMoveHold = 30.0;  // degrees from the held sector's axis before the stick changes it

// While aiming, the stick's direction relative to the aim picks one of the
// original's Alt moves, which keep the aim: forward, left, backward, right
// (indices in kArrows), counter-clockwise from the aim.
constexpr int kStrafeArrows[4] = {0, 2, 1, 3};
constexpr double kStrafeHold = 60.0;

// How long a stick's rebound lasts after a release (milliseconds): a push the
// other way within it is not a move.
constexpr std::uint32_t kSnapbackMs = 80;
// The turn (degrees) past which the stick is taken to have crossed the centre.
constexpr double kReversal = 120.0;

double angle_between(double a, double b) {
    const double d = std::fmod(std::fabs(a - b), 360.0);
    return d > 180.0 ? 360.0 - d : d;
}

// The sector of `angle` among `count` equal ones (0 centred on angle 0), kept
// on `held` while the angle stays within `hold` degrees of its axis.
int sector_of(double angle, int count, int held, double hold) {
    const double width = 360.0 / count;
    int want = ((static_cast<int>(std::lround(angle / width)) % count) + count) % count;
    if (held >= 0) {
        double off = std::fmod(std::fabs(angle - held * width), 360.0);
        if (off > 180.0) off = 360.0 - off;
        if (off < hold) want = held;
    }
    return want;
}

// Actions sent once: they can wait for the release of a button that may start
// a combination. The others are held, or (the jump) must answer at once.
bool can_wait(int action) {
    switch (action) {
        case kPadPrevWeapon: case kPadNextWeapon: case kPadPrevItem: case kPadNextItem: case kPadUseItem:
        case kPadMedkit: case kPadMenu: case kPadConfirm: case kPadSelect: case kPadFlashlight: case kPadDetonate:
        case kPadDropWeapon:
            return true;
        default: return false;
    }
}

}  // namespace

// Controllers whose SDL mapping is wrong, corrected from a player's
// CRUSADER_PAD_DEBUG log:
// - 8BitDo Ultimate 2 Wireless over Bluetooth on Linux (issue #23): SDL's entry
//   (sdl2-compat on Fedora) has no right stick and takes its axes 2 and 3 for
//   the triggers, so the right stick fired. The triggers are buttons 8 and 9
//   (also axes 5 and 4). Over USB the pad has another GUID, mapped right.
const char* const kGamepadMappingFixes[] = {
    "05000000c82d00001260000001000000,8BitDo Ultimate 2 Wireless,a:b0,b:b1,x:b3,y:b4,back:b10,guide:b12,start:b11,"
    "leftstick:b13,rightstick:b14,leftshoulder:b6,rightshoulder:b7,dpup:h0.1,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,"
    "leftx:a0,lefty:a1,rightx:a2,righty:a3,lefttrigger:b8,righttrigger:b9,platform:Linux",
};

// Replaces SDL's built-in mappings with the corrections. SDL keeps a mapping
// the player gives in SDL_GAMECONTROLLERCONFIG(_FILE) over these.
void add_gamepad_mapping_fixes() {
    for (const char* mapping : kGamepadMappingFixes) SDL_GameControllerAddMapping(mapping);
}

Gamepad::~Gamepad() {
    if (controller_) SDL_GameControllerClose(reinterpret_cast<SDL_GameController*>(controller_));
}

void Gamepad::init() {
    if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) != 0) return;
    add_gamepad_mapping_fixes();
    for (int i = 0; i < SDL_NumJoysticks() && !controller_; ++i) open(i);
}

void Gamepad::rumble(std::uint16_t low_frequency, std::uint16_t high_frequency, std::uint32_t duration_ms) {
    if (controller_) {
        SDL_GameControllerRumble(reinterpret_cast<SDL_GameController*>(controller_), low_frequency, high_frequency,
                                 duration_ms);
    }
}

void Gamepad::open(int device_index) {
    if (controller_ || !SDL_IsGameController(device_index)) return;
    SDL_GameController* c = SDL_GameControllerOpen(device_index);
    if (!c) return;
    controller_ = reinterpret_cast<_SDL_GameController*>(c);
    instance_ = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(c));
    if (debug_enabled()) {
        char guid[64];
        SDL_JoystickGetGUIDString(SDL_JoystickGetDeviceGUID(device_index), guid, sizeof guid);
        char* mapping = SDL_GameControllerMapping(c);
        std::printf("[pad] opened #%d \"%s\" guid=%s\n[pad] mapping: %s\n", device_index, SDL_GameControllerName(c), guid,
                    mapping ? mapping : "(none)");
        SDL_free(mapping);
        std::fflush(stdout);
    }
}

// @orig none: port-only gamepad (the minigun's partial press)
bool Gamepad::fire_partial() const {
    for (int t = 0; t < 2; ++t) {
        const int slot = t == 0 ? kPadLeftTrigger : kPadRightTrigger;
        if (sent_[slot] == &kPadActions[kPadFire] && !triggers_full_[t]) return true;
    }
    return false;
}

bool Gamepad::quit_requested() const {
    return held_[SDL_CONTROLLER_BUTTON_START] && (held_[SDL_CONTROLLER_BUTTON_BACK] || held_[SDL_CONTROLLER_BUTTON_GUIDE]);
}

void Gamepad::release_all() {
    std::fill(std::begin(waits_), std::end(waits_), false);  // let go without their actions
    capture_held_ = -1;
    for (int s = kPadFirstDirection; s < kPadButtonCount; ++s) {
        if (active_[s]) direction(s, false);
    }
    trigger(0, false);
    trigger(1, false);
    triggers_full_[0] = triggers_full_[1] = false;
    roll_held_ = false;  // a held RB lets go without its action
    for (int b = 0; b < SDL_CONTROLLER_BUTTON_MAX; ++b) button(b, false);
    right_x_ = right_y_ = 0;
    left_x_ = left_y_ = 0;
    reversing_ = false;  // let go now, without waiting for the stick
    roll_direction_.reset();
    roll_stick_consumed_ = false;
    update_move();
    update_aim();
}

bool Gamepad::feed(const SDL_Event& ev) {
    if (debug_enabled()) {
        switch (ev.type) {
            case SDL_JOYAXISMOTION:
                if (std::abs(ev.jaxis.value) > 4000) std::printf("[pad] raw axis %d = %d\n", ev.jaxis.axis, ev.jaxis.value);
                break;
            case SDL_JOYBUTTONDOWN:
            case SDL_JOYBUTTONUP:
                std::printf("[pad] raw button %d %s\n", ev.jbutton.button, ev.type == SDL_JOYBUTTONDOWN ? "down" : "up");
                break;
            case SDL_JOYHATMOTION: std::printf("[pad] raw hat %d = %d\n", ev.jhat.hat, ev.jhat.value); break;
            case SDL_CONTROLLERBUTTONDOWN:
            case SDL_CONTROLLERBUTTONUP:
                std::printf("[pad] mapped %s %s\n", SDL_GameControllerGetStringForButton(static_cast<SDL_GameControllerButton>(ev.cbutton.button)),
                            ev.type == SDL_CONTROLLERBUTTONDOWN ? "down" : "up");
                break;
            case SDL_CONTROLLERAXISMOTION:
                if (std::abs(ev.caxis.value) > 4000)
                    std::printf("[pad] mapped %s = %d\n", SDL_GameControllerGetStringForAxis(static_cast<SDL_GameControllerAxis>(ev.caxis.axis)), ev.caxis.value);
                break;
            default: break;
        }
        std::fflush(stdout);
    }
    switch (ev.type) {
        case SDL_CONTROLLERDEVICEADDED:
            open(ev.cdevice.which);
            return true;
        case SDL_CONTROLLERDEVICEREMOVED:
            if (controller_ && ev.cdevice.which == instance_) {
                release_all();
                SDL_GameControllerClose(reinterpret_cast<SDL_GameController*>(controller_));
                controller_ = nullptr;
                instance_ = -1;
            }
            return true;
        case SDL_CONTROLLERBUTTONDOWN:
        case SDL_CONTROLLERBUTTONUP:
            if (controller_ && ev.cbutton.which != instance_) return true;
            button(ev.cbutton.button, ev.type == SDL_CONTROLLERBUTTONDOWN);
            return true;
        case SDL_CONTROLLERAXISMOTION:
            if (controller_ && ev.caxis.which != instance_) return true;
            axis(ev.caxis.axis, ev.caxis.value);
            return true;
        default:
            return false;
    }
}

void Gamepad::press_key(std::uint8_t scancode, bool extended, bool pressed, std::uint8_t ascii) {
    // The BIOS shift flags follow the modifier keys, as the keyboard ISR keeps them.
    std::uint16_t mod = 0;
    int holder = -1;
    if (!extended) {
        if (scancode == kScCtrl) mod = kLeftCtrl | kCtrl, holder = 0;
        else if (scancode == kScAlt) mod = kLeftAlt | kAlt, holder = 1;
        else if (scancode == kScShift) mod = kLeftShift, holder = 2;
    }
    // A modifier another input already holds goes neither down again nor up
    // before the last of them lets go.
    if (holder >= 0) {
        std::uint8_t& holds = modifier_holds_[holder];
        if (pressed && holds++ > 0) return;
        if (!pressed && holds > 1) {
            --holds;
            return;
        }
        if (!pressed) holds = 0;
    }
    if (pressed) flags_ |= mod;
    else flags_ = static_cast<std::uint16_t>(flags_ & ~mod);

    KeyEvent k;
    k.scancode = scancode;
    k.extended = extended;
    k.pressed = pressed;
    k.flags = flags_;
    k.ascii = pressed ? ascii : 0;
    keys_.push_back(k);
}

// The d-pad and left stick directions left on their role are the arrow keys
// (an arrow is down while either is). Held back while an input is captured.
void Gamepad::refresh_arrows() {
    auto role = [&](int slot) { return active_[slot] && has_role(slot); };
    for (int d = 0; d < 4; ++d) {
        const bool left = spider_control_ ? d >= kLeft && active_[kPadLeftStickUp + d] : role(kPadLeftStickUp + d);
        const bool down = !capture_ && (role(kPadDpadUp + d) || left);
        if (down == arrow_down_[d]) continue;
        arrow_down_[d] = down;
        press_key(kArrows[d], true, down);
    }
}

// A direction input crossed its threshold: its action, if it has one, goes
// down or up like a button's.
void Gamepad::direction(int slot, bool on) {
    active_[slot] = on;
    if (!held_for_spider(slot)) input(slot, on);
    refresh_arrows();
}

// @orig none: port addition, the sticks while a spider bomb is steered
bool Gamepad::held_for_spider(int slot) const {
    if (slot >= kPadLeftStickUp && slot <= kPadLeftStickRight) return spider_control_;
    return hold_aim_ && slot >= kPadRightStickUp && slot <= kPadRightStickRight;
}

// In menus the directions always act as the arrows and the mouse, so that
// no setting makes them unusable. One that ends a combination has no role until
// it is let go.
bool Gamepad::has_role(int slot) const {
    return !combined_[slot] && (menu_ || settings_->buttons[slot] == kPadDefaultRole);
}

void Gamepad::set_menu(bool menu) {
    if (menu_ == menu) return;
    menu_ = menu;
    refresh_arrows();
    sync_left_stick();
    sync_right_stick();
}

void Gamepad::set_capture(bool on) {
    if (capture_ == on) return;
    capture_ = on;
    capture_held_ = -1;
    refresh_arrows();
    sync_left_stick();
    sync_right_stick();
}

void Gamepad::set_directional(bool on) {
    if (directional_ == on) return;
    directional_ = on;
    sync_left_stick();
}

void Gamepad::set_weapon_out(bool on) {
    if (weapon_out_ == on) return;
    weapon_out_ = on;
    if (directional_active()) update_move();
}

void Gamepad::set_directional_aim(bool on) {
    if (directional_aim_ == on) return;
    directional_aim_ = on;
    sync_right_stick();
}

// @orig none: analogue movement
void Gamepad::set_spider_control(bool on, bool hold_aim) {
    if (spider_control_ != on) {
        for (int s = kPadLeftStickUp; s <= kPadLeftStickRight; ++s)
            if (active_[s]) direction(s, false);
        spider_control_ = on;
        sync_left_stick();
    }
    if (hold_aim_ != hold_aim) {
        for (int s = kPadRightStickUp; s <= kPadRightStickRight; ++s)
            if (active_[s]) direction(s, false);
        hold_aim_ = hold_aim;
        sync_right_stick();
    }
}

bool Gamepad::aim_stick(double* deg) const {
    if (!aim_directional_active() || !aim_on_) return false;
    *deg = aim_deg_;
    return true;
}

// The right stick is either four digital directions (turns, mouse) or one aim
// direction; when the mode changes, the old one lets go.
void Gamepad::sync_right_stick() {
    if (aim_directional_active()) {
        for (int s = kPadRightStickUp; s <= kPadRightStickRight; ++s) {
            if (active_[s]) direction(s, false);
        }
        update_aim();
    } else {
        update_aim();
        stick(kPadRightStickUp, kLeft, kRight, right_x_);
        stick(kPadRightStickUp, kUp, kDown, right_y_);
    }
}

void Gamepad::update_aim() {
    if (!aim_directional_active()) {
        aim_on_ = false;
    } else {
        const double len = std::hypot(static_cast<double>(right_x_), static_cast<double>(right_y_));
        aim_on_ = len > (aim_on_ ? kStickOff : kStickOn);
        if (aim_on_) aim_deg_ = std::atan2(-static_cast<double>(right_y_), static_cast<double>(right_x_)) * 180.0 / 3.14159265358979;
    }
    if (directional_active()) update_move();  // the strafe follows the aim
}

// The left stick is either four arrow-like directions or one keypad move; when
// the mode changes, whatever the old one holds goes up and the new one reads the stick.
void Gamepad::sync_left_stick() {
    if (directional_active()) {
        for (int s = kPadLeftStickUp; s <= kPadLeftStickRight; ++s) {
            if (active_[s]) direction(s, false);
        }
        update_move();
    } else {
        update_move();  // the stick is back to the digital directions: no move key stays down
        stick(kPadLeftStickUp, kLeft, kRight, left_x_);
        stick(kPadLeftStickUp, kUp, kDown, left_y_);
    }
}

// The key of the stick's 8-way sector, down while the stick is past its
// threshold. A new sector goes down before the old one goes up, so the
// avatar turns on the spot instead of stopping in between. While aiming with
// the weapon out, the stick strafes instead: an Alt move relative to the aim.
//
// A released stick springs back past the centre: within a frame it may go
// from one side to the other, and it rings there for a few milliseconds. A
// turn of more than kReversal degrees between two frames is that rebound, or
// a quick turn back: the held key stays down for kSnapbackMs, then the stick
// decides. Still pushed firmly the other way, it is a turn back: the new key
// goes down before the old one goes up, as a player turning on the keypad
// does, and the avatar turns without stopping (a release followed by a press
// would play the run's stop, 0x27, first). Otherwise the key goes up. A push
// that way within kSnapbackMs of a release is ignored, and only a firm push
// (past kStickOn) changes the sector of a held key.
// Free movement accepts a near-full opposite push immediately, while still
// waiting out weaker rebounds and keeping the old key held until the new press.
// @orig none: analogue movement
bool Gamepad::move_stick(double* deg, std::uint8_t* scancode) const {
    if (!directional_active() || move_dir_ < 0 || !move_scancode_ || (weapon_out_ && aim_on_)) return false;
    *deg = stick_deg_;
    if (scancode) *scancode = static_cast<std::uint8_t>(move_scancode_);
    return true;
}

void Gamepad::update_move() {
    if (roll_mode_held() || roll_stick_consumed_) {
        move_dir_ = strafe_dir_ = -1;
        reversing_ = released_ = false;
        set_move_key(0, false, false);
        return;
    }
    const double len = std::hypot(static_cast<double>(left_x_), static_cast<double>(left_y_));
    const double angle = std::atan2(-static_cast<double>(left_y_), static_cast<double>(left_x_)) * 180.0 / 3.14159265358979;
    const bool held = move_scancode_ != 0;
    bool off = !directional_active() || len <= (held ? kStickOff : kStickOn);
    if (released_ && now_ms_ - released_ms_ >= kSnapbackMs) released_ = false;
    const bool reversed = !off && angle_between(angle, stick_deg_) > kReversal;
    const bool firm_turn = free_movement_ && !(weapon_out_ && aim_on_) && reversed && len >= kFirmTurn;
    if (!directional_active()) {
        reversing_ = false;
    } else if (firm_turn) {
        reversing_ = released_ = false;
        move_dir_ = strafe_dir_ = -1;
    } else if (reversing_) {
        if (now_ms_ - reversal_ms_ < kSnapbackMs) {
            if (off || reversed) return;  // still undecided: the old key stays down
            reversing_ = false;           // back towards the held sector
        } else {
            reversing_ = false;
            if (reversed && len <= kStickOn) {
                off = true;  // a rebound still ringing
            } else if (reversed) {
                move_dir_ = strafe_dir_ = -1;  // the new sector, not the held one
                stick_deg_ = angle;
            }
        }
    } else if (held && reversed) {
        reversing_ = true;
        reversal_ms_ = now_ms_;
        return;
    }
    if (!off && released_ && angle_between(angle, stick_deg_) > kReversal) off = true;
    if (off) {
        if (held) {
            released_ = true;
            released_ms_ = now_ms_;
        }
        move_dir_ = strafe_dir_ = -1;
        set_move_key(0, false, false);
        return;
    }
    stick_deg_ = angle;
    const bool weak = held && len <= kStickOn;  // keeps the held sector
    if (weapon_out_ && aim_on_) {
        move_dir_ = -1;
        if (!weak || strafe_dir_ < 0) strafe_dir_ = sector_of(angle - aim_deg_, 4, strafe_dir_, kStrafeHold);
        set_move_key(kArrows[kStrafeArrows[strafe_dir_]], true, true);
    } else {
        strafe_dir_ = -1;
        if (!weak || move_dir_ < 0) move_dir_ = sector_of(angle, 8, move_dir_, kMoveHold);
        set_move_key(kMoveKeys[move_dir_], false, false);
    }
}

void Gamepad::set_move_key(int scancode, bool extended, bool alt) {
    if (scancode == move_scancode_ && extended == move_extended_ && alt == move_alt_) return;
    if (alt != move_alt_) {
        // The modifier changes: let go of the old key before Alt, then press
        // Alt before the new key, so each key carries the right flags.
        if (move_scancode_ != 0) press_key(static_cast<std::uint8_t>(move_scancode_), move_extended_, false);
        if (move_alt_) press_key(kScAlt, false, false);
        if (alt) press_key(kScAlt, false, true);
        if (scancode != 0) press_key(static_cast<std::uint8_t>(scancode), extended, true);
    } else {
        if (scancode != 0) press_key(static_cast<std::uint8_t>(scancode), extended, true);
        if (move_scancode_ != 0) press_key(static_cast<std::uint8_t>(move_scancode_), move_extended_, false);
    }
    move_scancode_ = scancode;
    move_extended_ = extended;
    move_alt_ = alt;
}

void Gamepad::trigger(int index, bool on) {
    if (triggers_[index] == on) return;
    triggers_[index] = on;
    input(index == 0 ? kPadLeftTrigger : kPadRightTrigger, on);
}

// @orig none: port-only gamepad (combinations)
int Gamepad::combo_action(int slot) const {
    if (menu_ || capture_) return -1;
    for (int a = 0; a < kPadActionCount; ++a) {
        const PadInput& c = settings_->combos[a];
        if (c.button == slot && c.held >= 0 && down_[c.held]) return a;
    }
    return -1;
}

// @orig none: port-only gamepad (combinations)
void Gamepad::input(int slot, bool pressed) {
    down_[slot] = pressed;
    if (!pressed) {
        if (capture_ && capture_held_ == slot) {
            captured_.push_back(slot);
            capture_held_ = -1;
        }
        combined_[slot] = false;
        // A menu opened meanwhile: the key was for the game.
        if (std::exchange(waits_[slot], false) && !menu_ && !capture_) press_slot(slot, true);
        press_slot(slot, false);
        return;
    }
    if (capture_) {
        if (capture_held_ < 0 && slot < kPadFirstDirection) {
            capture_held_ = slot;
        } else {
            captured_.push_back({slot, capture_held_});
            capture_held_ = -1;
        }
        return;
    }
    if (const int action = combo_action(slot); action >= 0) {
        const int held = settings_->combos[action].held;
        waits_[held] = false;
        if (held == kPadRightBumper && roll_held_) roll_flicked_ = true;  // its release sends nothing
        combined_[slot] = true;
        press_slot(slot, true, action);
        return;
    }
    const bool starts = std::any_of(settings_->combos.begin(), settings_->combos.end(),
                                    [&](const PadInput& c) { return c.button >= 0 && c.held == slot; });
    if (starts && !menu_ && can_wait(settings_->buttons[slot])) waits_[slot] = true;
    else press_slot(slot, true);
}

// A configurable button went down or up. The action is the one set for it,
// except in menus where A, B and Start are fixed (Enter, Esc, Esc), so that
// a bad setting never locks the player out.
void Gamepad::press_slot(int slot, bool pressed, int action) {
    if (pressed) {
        if (sent_[slot]) return;
        if (menu_) {
            if (slot == kPadA) action = kPadConfirm;
            else if (slot == kPadB || slot == kPadStart) action = kPadMenu;
        }
        if (menu_ && slot >= kPadFirstDirection) return;
        if (action < 0 || action >= kPadActionCount) return;  // the default role, or nothing
        // Run is Shift held with the move key (stick or d-pad), never Shift + up: that Up would be
        // released with the stick and stop the run while the button is still held.
        if (action == kPadRun) action = kPadShift;
        static constexpr PadAction kYes{"YES", 0x15, false, 'y'};
        const PadAction& a = menu_ && question_ && slot == kPadA ? kYes : kPadActions[action];
        if (a.scancode == 0) return;
        sent_[slot] = &a;
        if (a.modifier) press_key(a.modifier, false, true);
        press_key(a.scancode, a.extended, true, a.ascii);
        // Let go at once: the moves made meanwhile must not carry its Ctrl.
        if (action == kPadDropWeapon) press_slot(slot, false);
    } else if (sent_[slot]) {
        // The key sent at the press is the one released, even if a menu opened meanwhile.
        const PadAction& a = *sent_[slot];
        press_key(a.scancode, a.extended, false);
        if (a.modifier) press_key(a.modifier, false, false);
        sent_[slot] = nullptr;
    }
}

void Gamepad::button(int b, bool pressed) {
    if (b < 0 || b >= 32 || held_[b] == pressed) return;
    held_[b] = pressed;
    switch (b) {
        case SDL_CONTROLLER_BUTTON_DPAD_UP: direction(kPadDpadUp, pressed); break;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: direction(kPadDpadDown, pressed); break;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: direction(kPadDpadLeft, pressed); break;
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: direction(kPadDpadRight, pressed); break;
        case SDL_CONTROLLER_BUTTON_A: input(kPadA, pressed); break;
        case SDL_CONTROLLER_BUTTON_B: input(kPadB, pressed); break;
        case SDL_CONTROLLER_BUTTON_X: input(kPadX, pressed); break;
        case SDL_CONTROLLER_BUTTON_Y: input(kPadY, pressed); break;
        case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: input(kPadLeftBumper, pressed); break;
        case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER:
            // With the roll combo, RB held with a flick of the left stick is
            // a move; RB let go without one is its own action (the roll right
            // by default), sent then.
            if (pressed && roll_combo_ && directional_active() && combo_action(kPadRightBumper) < 0) {
                down_[kPadRightBumper] = true;
                roll_held_ = true;
                roll_flicked_ = false;
            } else if (!pressed && roll_held_) {
                roll_held_ = down_[kPadRightBumper] = false;
                roll_direction_.reset();
                if (!roll_flicked_) {
                    press_slot(kPadRightBumper, true);
                    press_slot(kPadRightBumper, false);
                }
            } else {
                input(kPadRightBumper, pressed);
            }
            break;
        case SDL_CONTROLLER_BUTTON_LEFTSTICK: input(kPadLeftStick, pressed); break;
        case SDL_CONTROLLER_BUTTON_RIGHTSTICK: input(kPadRightStick, pressed); break;
        case SDL_CONTROLLER_BUTTON_START: input(kPadStart, pressed); break;
        case SDL_CONTROLLER_BUTTON_BACK: input(kPadBack, pressed); break;
        default: break;
    }
}

// The two directions of a stick axis, on past kStickOn and off below kStickOff.
void Gamepad::stick(int first_slot, Dir negative, Dir positive, int value) {
    const bool n = active_[first_slot + negative], p = active_[first_slot + positive];
    const bool now_n = value < 0 && (n ? value < -kStickOff : value < -kStickOn);
    const bool now_p = value > 0 && (p ? value > kStickOff : value > kStickOn);
    if (now_n != n) direction(first_slot + negative, now_n);
    if (now_p != p) direction(first_slot + positive, now_p);
}

void Gamepad::axis(int a, int value) {
    switch (a) {
        // A stick read as one direction waits for update(), when both its
        // axes are in; read as four directions, each axis stands alone.
        case SDL_CONTROLLER_AXIS_LEFTX:
            left_x_ = value;
            if (directional_active()) left_moved_ = true;
            else stick(kPadLeftStickUp, kLeft, kRight, value);
            break;
        case SDL_CONTROLLER_AXIS_LEFTY:
            left_y_ = value;
            if (directional_active()) left_moved_ = true;
            else stick(kPadLeftStickUp, kUp, kDown, value);
            break;
        case SDL_CONTROLLER_AXIS_RIGHTX:
            right_x_ = value;
            if (aim_directional_active()) right_moved_ = true;
            else stick(kPadRightStickUp, kLeft, kRight, value);
            break;
        case SDL_CONTROLLER_AXIS_RIGHTY:
            right_y_ = value;
            if (aim_directional_active()) right_moved_ = true;
            else stick(kPadRightStickUp, kUp, kDown, value);
            break;
        case SDL_CONTROLLER_AXIS_TRIGGERLEFT:
        case SDL_CONTROLLER_AXIS_TRIGGERRIGHT: {
            const int t = a == SDL_CONTROLLER_AXIS_TRIGGERLEFT ? 0 : 1;
            triggers_full_[t] = triggers_full_[t] ? value > kTriggerFullOff : value > kTriggerFullOn;
            trigger(t, triggers_[t] ? value > kTriggerOff : value > kTriggerOn);
            break;
        }
        default: break;
    }
}

std::vector<PadInput> Gamepad::take_captured() {
    std::vector<PadInput> out;
    out.swap(captured_);
    return out;
}

// @orig none: analogue movement
std::optional<double> Gamepad::take_roll_direction() {
    return std::exchange(roll_direction_, std::nullopt);
}

// @orig none: analogue movement
bool Gamepad::update_roll_combo() {
    if (!roll_held_ && !roll_stick_consumed_) return false;
    if (!roll_combo_ || !directional_active()) {
        roll_held_ = false;
        roll_direction_.reset();
        roll_stick_consumed_ = false;
        return true;
    }
    const double length = std::hypot(double(left_x_), double(left_y_));
    if (roll_stick_consumed_ && length <= kStickOff) roll_stick_consumed_ = false;
    if (roll_held_ && !roll_stick_consumed_ && length > kStickOn) {
        roll_direction_ = std::atan2(-double(left_y_), double(left_x_)) * 180.0 / 3.14159265358979;
        roll_stick_consumed_ = true;
        roll_flicked_ = true;
    }
    return true;
}

void Gamepad::update(std::uint32_t now_ms) {
    now_ms_ = now_ms;
    const bool roll_read = update_roll_combo();
    // update_aim() updates the move too (the strafe follows the aim). After a
    // release, and during a turn back, the move is read every frame: a push held
    // back as a rebound is pressed once the rebound is over, and a turn back
    // is decided once its wait is over.
    if (right_moved_) update_aim();
    else if ((roll_read || left_moved_ || released_ || reversing_) && directional_active()) update_move();
    left_moved_ = right_moved_ = false;
}

std::vector<KeyEvent> Gamepad::take_keys() {
    update(now_ms_);
    std::vector<KeyEvent> out;
    out.swap(keys_);
    return out;
}

void Gamepad::mouse_motion(double seconds, int* dx, int* dy) {
    if (aim_directional_active() || hold_aim_) {
        *dx = *dy = 0;
        rem_x_ = rem_y_ = 0;
        return;
    }
    // Dead zone on the stick's length, then a quadratic response: fine aim
    // near the centre, full speed at the edge.
    const double dead_zone = PadSettings::kDeadZones[std::clamp(settings_->dead_zone, 0, PadSettings::kDeadZoneLevels - 1)];
    const double max_speed = PadSettings::kAimSpeeds[std::clamp(settings_->aim, 1, PadSettings::kAimLevels) - 1];
    auto speed = [&](int v, int other) {
        const double len = std::hypot(static_cast<double>(v), static_cast<double>(other));
        if (len <= dead_zone) return 0.0;
        const double t = std::min(1.0, (len - dead_zone) / (32767.0 - dead_zone));
        return (v / len) * t * t * max_speed;
    };
    // A direction bound to an action no longer moves the mouse.
    auto moves = [&](int slot) { return has_role(slot); };
    double sx = speed(right_x_, right_y_), sy = speed(right_y_, right_x_);
    if ((sx < 0 && !moves(kPadRightStickLeft)) || (sx > 0 && !moves(kPadRightStickRight))) sx = 0;
    if ((sy < 0 && !moves(kPadRightStickUp)) || (sy > 0 && !moves(kPadRightStickDown))) sy = 0;
    rem_x_ += sx * seconds;
    rem_y_ += sy * seconds;
    *dx = static_cast<int>(rem_x_);
    *dy = static_cast<int>(rem_y_);
    rem_x_ -= *dx;
    rem_y_ -= *dy;
    if (right_x_ == 0 && right_y_ == 0) rem_x_ = rem_y_ = 0;
}

}  // namespace crusader
