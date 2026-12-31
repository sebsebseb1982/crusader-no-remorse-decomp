#pragma once
// Game controller (Xbox or any SDL_GameController) -> the keyboard and mouse
// events the game already understands. The original has no gamepad (only the
// PC joystick, which the port does not reproduce), so each input is turned
// into a key of the original controls, or a combination of keys.
//
// The defaults (the author's settings, PadSettings in core/pad_config.hpp):
//   left stick          up / down: forward / backward, left / right: step aside   RT  fire (Space)
//   right stick         up / down: aim (mouse)     right stick left / right  turn left / right
//   A / B / X / Y       select (S) / jump / confirm / next weapon
//   LB / RB             roll left / right          L3 / R3  run (Shift) / kneel or stand (Ctrl + down)
//   d-pad               use item / medkit / previous item / next item
//   Start               menu                       Select + d-pad down  drop the weapon
// The actions of the inputs, and the right stick's speed and dead zone, come
// from PadSettings, set by the controller screen. An action may be a
// combination (Ctrl + left rolls, Alt + left steps aside): the modifier goes
// down first and up last.
//
// An action may be on a combination instead (PadSettings::combos): its input
// pressed while a given button is held. The held button's own action, when it
// is one sent once, waits for the release and is not sent after a combination;
// one that is held (fire, a move...) goes down at once.
//
// The inputs are the buttons, the triggers and the directions of the d-pad
// and of both sticks (PadButton). A direction left on its default keeps its
// role (arrow key, or mouse motion for the right stick); once bound to an
// action it fires that action instead, with a hysteresis on the stick, and
// the right stick no longer moves the mouse that way. In menus, message boxes
// and screens A, B and Start are Enter, Esc and Esc, and the directions keep
// their roles (arrows, mouse), whatever they are bound to.
//
// Directional movement (an enhancement) turns the left stick into the numeric
// keypad's absolute screen directions. While the right stick aims (directional
// aiming) with the weapon out, it strafes instead: the original's Alt moves
// (forward, backward, side steps) relative to the aim, which keep the aim.

#include "core/pad_config.hpp"
#include "platform/sdl_input.hpp"

#include <array>
#include <optional>
#include <cstdint>
#include <vector>

union SDL_Event;
struct _SDL_GameController;

namespace crusader {

// Puts right the SDL mappings of the controllers SDL gets wrong (init() calls
// it). A mapping the player gives in SDL_GAMECONTROLLERCONFIG still wins.
void add_gamepad_mapping_fixes();

class Gamepad {
public:
    Gamepad() = default;
    ~Gamepad();
    Gamepad(const Gamepad&) = delete;
    Gamepad& operator=(const Gamepad&) = delete;

    // Initialises the SDL subsystem and opens the controllers already plugged in.
    void init();
    // Starts a vibration on the connected controller, if it supports rumble.
    void rumble(std::uint16_t low_frequency, std::uint16_t high_frequency, std::uint32_t duration_ms);

    // The settings in use (read at every event); the default ones until set.
    void set_settings(const PadSettings* settings) { settings_ = settings ? settings : &defaults_; }

    // Feeds one SDL event (device hot-plug, buttons, axes). Returns true when
    // the event belonged to the controller.
    bool feed(const SDL_Event& ev);
    // Virtual controller inputs (Android touch overlay), independent of physical devices.
    void inject_button(int sdl_button, bool pressed) { button(sdl_button, pressed); }
    void inject_axis(int sdl_axis, int value) { axis(sdl_axis, value); }
    // Applies the stick moves fed since the last call, once the events of a
    // frame are all in. A stick's two axes come as separate events: read one
    // at a time, a released stick pairs its new X with its old Y, and that
    // ghost direction turned the avatar around. `now_ms` (SDL_GetTicks) times
    // the stick's rebound after a release. take_keys() calls it too, at the
    // last time given.
    void update(std::uint32_t now_ms);

    // While on, a press of an input (button, trigger or direction) sends no
    // key: it is kept for take_captured(), so the controller screen can bind
    // it. The arrow keys of the d-pad and left stick are held back as well.
    // A button or trigger counts once let go, or with the input pressed while
    // it is held (a combination); a direction at once.
    void set_capture(bool on);
    // Inputs and combinations captured since the last call.
    std::vector<PadInput> take_captured();

    // True in menus, message boxes and screens: A confirms, B cancels.
    void set_menu(bool menu);

    // True while a screen asks a yes / no question (Weasel's shop): A sends Y.
    void set_question(bool on) { question_ = on; }

    // Directional movement (the enhancements window's option): in play, the
    // left stick sends the keypad's screen directions (8 ways, the original's
    // absolute moves) instead of its tank bindings, and "run" is Shift alone.
    void set_directional(bool on);
    // @orig none: analogue movement option
    void set_free_movement(bool on) { free_movement_ = on; }
    // @orig none: optional forward roll controls
    void set_roll_combo(bool on) { roll_combo_ = on; }
    // @orig none: optional forward roll controls
    bool roll_mode_held() const { return roll_held_ && roll_combo_ && directional_active(); }
    std::optional<double> take_roll_direction();
    // The controlled NPC has its weapon out: while the right stick aims,
    // directional movement then strafes (Alt + arrow, relative to the aim).
    void set_weapon_out(bool on);
    // Directional aiming: in play, the right stick no longer turns or moves the
    // mouse; aim_stick() gives the direction it points, for the engine to put
    // the crosshair there.
    void set_directional_aim(bool on);
    // While steering a spider bomb, the left stick sends relative turns, and
    // with `hold_aim` the right stick does nothing.
    void set_spider_control(bool on, bool hold_aim);
    // True while the right stick is pushed in directional aiming; `deg` is its
    // direction on the screen, counter-clockwise from east.
    bool aim_stick(double* deg) const;
    // The continuous screen angle and keypad key of the held stick.
    bool move_stick(double* deg, std::uint8_t* scancode = nullptr) const;

    // Keys produced since the last call.
    std::vector<KeyEvent> take_keys();

    // Right stick as a mouse motion over `seconds` (sub-pixel remainders kept).
    void mouse_motion(double seconds, int* dx, int* dy);

    bool connected() const { return controller_ != nullptr; }

    // The fire action is on a trigger (an analogue input) pressed only part of
    // the way: past its threshold, so the fire key is down, but not to the
    // full press (kTriggerFull). The minigun then only turns its barrels
    // (GameState::fire_partial); a trigger pressed to the end fires it.
    bool fire_partial() const;

    // Select + Start, or Guide + Start (M + Start on Anbernic handhelds, the exit
    // hotkey of the other games there), held together: the way out on handhelds,
    // where nothing else (PortMaster's gptokeyb is not used) can quit the game.
    bool quit_requested() const;

private:
    enum Dir { kUp, kDown, kLeft, kRight };

    void button(int sdl_button, bool pressed);
    // An input went down or up: captured, a combination, or its own action.
    void input(int slot, bool pressed);
    // The action whose combination `slot` completes with the buttons held, or -1.
    int combo_action(int slot) const;
    void press_slot(int slot, bool pressed) { press_slot(slot, pressed, settings_->buttons[slot]); }
    void press_slot(int slot, bool pressed, int action);
    void axis(int sdl_axis, int value);
    void stick(int first_slot, Dir negative, Dir positive, int value);
    void direction(int slot, bool on);
    void refresh_arrows();
    bool directional_active() const { return directional_ && !spider_control_ && !menu_ && !capture_; }
    void sync_left_stick();  // after a change of mode: the stick as arrows or as keypad moves
    void update_move();
    bool update_roll_combo();
    // The move key currently held, with Alt first for the strafes. A new key
    // goes down before the old one goes up, unless the modifier changes: then
    // the old one and Alt are released first, so that the new key is not sent
    // with the wrong flags.
    void set_move_key(int scancode, bool extended, bool alt);
    bool aim_directional_active() const { return directional_aim_ && !hold_aim_ && !menu_ && !capture_; }
    void sync_right_stick();
    void update_aim();
    bool has_role(int slot) const;  // a direction acting as arrow key or mouse
    bool held_for_spider(int slot) const;  // a stick direction without its action
    void trigger(int index, bool on);
    void press_key(std::uint8_t scancode, bool extended, bool pressed, std::uint8_t ascii = 0);
    void open(int device_index);
    void release_all();

    _SDL_GameController* controller_ = nullptr;
    int instance_ = -1;
    bool menu_ = false;
    bool question_ = false;
    bool capture_ = false;
    std::vector<PadInput> captured_;
    int capture_held_ = -1;  // a button down while capturing: alone, or the start of a combination
    bool active_[kPadButtonCount] = {};  // direction inputs past their threshold
    bool arrow_down_[4] = {};            // the arrow key as last sent
    bool held_[32] = {};       // buttons down
    bool down_[kPadButtonCount] = {};      // inputs down
    bool waits_[kPadButtonCount] = {};     // down, its action not sent yet (it may start a combination)
    bool combined_[kPadButtonCount] = {};  // down as the end of a combination: neither its action nor its role
    PadSettings defaults_;
    const PadSettings* settings_ = &defaults_;
    // The key each configurable button sent when pressed, for its release.
    std::array<const PadAction*, kPadButtonCount> sent_{};
    bool triggers_[2] = {};
    bool triggers_full_[2] = {};  // pressed to the end (kTriggerFull)
    int right_x_ = 0, right_y_ = 0;
    int left_x_ = 0, left_y_ = 0;
    bool left_moved_ = false, right_moved_ = false;  // a vector stick awaiting update()
    bool directional_ = false;
    bool free_movement_ = false;
    bool roll_combo_ = false;
    bool roll_held_ = false;
    bool roll_stick_consumed_ = false;
    bool roll_flicked_ = false;  // RB held has sent a move: its release sends nothing
    std::optional<double> roll_direction_;
    bool directional_aim_ = false;
    bool spider_control_ = false;
    bool hold_aim_ = false;
    bool weapon_out_ = false;  // with aim_on_: directional movement strafes
    bool aim_on_ = false;      // right stick past its threshold
    double aim_deg_ = 0;
    int move_dir_ = -1;    // keypad sector held (index in kMoveKeys), or -1
    int strafe_dir_ = -1;  // strafe held (index in kStrafeArrows), or -1
    int move_scancode_ = 0;    // the move key actually down (0: none)
    double stick_deg_ = 0;     // the left stick's direction at the last move read
    bool released_ = false;    // the move key went up less than kSnapbackMs ago
    std::uint32_t released_ms_ = 0;
    bool reversing_ = false;   // the stick turned past kReversal: the held key waits kSnapbackMs
    std::uint32_t reversal_ms_ = 0;
    std::uint32_t now_ms_ = 0;  // the time given to update()
    bool move_extended_ = false;
    bool move_alt_ = false;    // and Alt, held with it for a strafe
    double rem_x_ = 0, rem_y_ = 0;
    std::uint16_t flags_ = 0;  // modifiers held (Ctrl, Alt, Shift)
    // How many inputs hold each modifier (Ctrl, Alt, Shift): the CTRL button
    // and a roll, ALT and a strafe... The key goes up with the last of them.
    std::uint8_t modifier_holds_[3] = {};
    std::vector<KeyEvent> keys_;
};

}  // namespace crusader
