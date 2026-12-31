// SDL event -> KeyEvent / MouseEvent translation, using synthetic events
// (SDL itself is not initialised).

#define SDL_MAIN_HANDLED
#include "engine/input/mouse_queue.hpp"
#include "platform/key_remap.hpp"
#include "platform/real_shift.hpp"
#include "platform/sdl_gamepad.hpp"
#include "platform/sdl_input.hpp"

#include <SDL.h>

#include <cstdio>
#include <string>

using namespace crusader;

namespace {

int failures = 0;

#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                \
        }                                                              \
    } while (0)

SDL_Event key(Uint32 type, SDL_Scancode sc, SDL_Keycode sym, Uint16 mod = KMOD_NONE) {
    SDL_Event ev{};
    ev.type = type;
    ev.key.keysym.scancode = sc;
    ev.key.keysym.sym = sym;
    ev.key.keysym.mod = mod;
    return ev;
}

void test_scancodes() {
    bool ext = true;
    CHECK(pc_scancode(SDL_SCANCODE_ESCAPE, &ext) == 0x01 && !ext);
    CHECK(pc_scancode(SDL_SCANCODE_A) == 0x1E);
    CHECK(pc_scancode(SDL_SCANCODE_SPACE) == 0x39);
    CHECK(pc_scancode(SDL_SCANCODE_F10) == 0x44);
    CHECK(pc_scancode(SDL_SCANCODE_UP, &ext) == 0x48 && ext);
    CHECK(pc_scancode(SDL_SCANCODE_KP_8, &ext) == 0x48 && !ext);
    CHECK(pc_scancode(SDL_SCANCODE_RCTRL, &ext) == 0x1D && ext);
    CHECK(pc_scancode(SDL_SCANCODE_APPLICATION) == 0);
}

void test_keys() {
    auto k = translate_key(key(SDL_KEYDOWN, SDL_SCANCODE_A, SDLK_a));
    CHECK(k && k->pressed && k->scancode == 0x1E && k->ascii == 'a');

    k = translate_key(key(SDL_KEYDOWN, SDL_SCANCODE_A, SDLK_a, KMOD_LSHIFT));
    CHECK(k && k->ascii == 'A' && k->shift() && (k->flags & kLeftShift));

    k = translate_key(key(SDL_KEYDOWN, SDL_SCANCODE_A, SDLK_a, KMOD_CAPS | KMOD_RSHIFT));
    CHECK(k && k->ascii == 'a');  // caps + shift cancel out

    k = translate_key(key(SDL_KEYUP, SDL_SCANCODE_A, SDLK_a));
    CHECK(k && !k->pressed && k->ascii == 0);

    k = translate_key(key(SDL_KEYDOWN, SDL_SCANCODE_LEFT, SDLK_LEFT, KMOD_RCTRL));
    CHECK(k && k->extended && k->scancode == 0x4B && k->ascii == 0 && (k->flags & kRightCtrl));

    k = translate_key(key(SDL_KEYDOWN, SDL_SCANCODE_RETURN, SDLK_RETURN));
    CHECK(k && k->ascii == '\r');

    // Keypad (11D0:0013 tables): digits with Num Lock, Shift or Caps Lock
    // only; * - + always; '.' none.
    k = translate_key(key(SDL_KEYDOWN, SDL_SCANCODE_KP_7, SDLK_KP_7, KMOD_NUM));
    CHECK(k && k->scancode == 0x47 && k->ascii == '7');
    k = translate_key(key(SDL_KEYDOWN, SDL_SCANCODE_KP_0, SDLK_KP_0, KMOD_LSHIFT));
    CHECK(k && k->ascii == '0');
    k = translate_key(key(SDL_KEYDOWN, SDL_SCANCODE_KP_8, SDLK_KP_8));
    CHECK(k && k->ascii == 0);
    k = translate_key(key(SDL_KEYDOWN, SDL_SCANCODE_KP_MINUS, SDLK_KP_MINUS));
    CHECK(k && k->ascii == '-');
    k = translate_key(key(SDL_KEYDOWN, SDL_SCANCODE_KP_PERIOD, SDLK_KP_PERIOD, KMOD_NUM));
    CHECK(k && k->ascii == 0);

    SDL_Event other{};
    other.type = SDL_MOUSEMOTION;
    CHECK(!translate_key(other));
}

void test_mouse() {
    SDL_Event ev{};
    ev.type = SDL_MOUSEMOTION;
    ev.motion.x = 320;
    ev.motion.y = 240;
    ev.motion.xrel = -3;
    ev.motion.yrel = 4;
    auto m = translate_mouse(ev);
    CHECK(m && m->kind == MouseEvent::Kind::Move && m->x == 320 && m->y == 240 && m->dx == -3 && m->dy == 4);

    ev = SDL_Event{};
    ev.type = SDL_MOUSEBUTTONDOWN;
    ev.button.button = SDL_BUTTON_RIGHT;
    ev.button.x = 10;
    ev.button.y = 20;
    m = translate_mouse(ev);
    CHECK(m && m->kind == MouseEvent::Kind::ButtonDown && m->button == 2 && m->x == 10);
}

// MOUSECTL.C: clicks held back 13 ticks, double clicks, both buttons, motion.
void test_mouse_queue() {
    MouseQueue q;
    auto ticks = [&](int n) {
        for (int i = 0; i < n; ++i) q.tick();
    };
    // A click: nothing for 12 ticks, then the press and its release.
    q.press(false, 10, 20, 1);
    q.release(false, 11, 21, 0);
    ticks(12);
    CHECK(!q.next());
    ticks(1);
    auto e = q.next();
    CHECK(e && e->type == MouseInput::kPress && e->code == MouseInput::kLeftDown && e->kind() == MouseInput::kLeft &&
          e->x == 10 && e->buttons == 1);
    e = q.next();
    CHECK(e && e->type == MouseInput::kRelease && e->code == MouseInput::kLeftUp && e->x == 11);
    CHECK(!q.next());

    // A double click: the second press at once, the first click lost.
    q.press(true, 0, 0, 2);
    q.release(true, 0, 0, 0);
    ticks(5);
    q.press(true, 0, 0, 2);
    e = q.next();
    CHECK(e && e->type == MouseInput::kDoubleClick && e->code == MouseInput::kRightDown &&
          e->kind() == MouseInput::kRight);
    CHECK(!q.next());
    ticks(20);
    CHECK(!q.next());
    q.release(true, 0, 0, 0);  // nothing held back: at once
    e = q.next();
    CHECK(e && e->type == MouseInput::kRelease && e->code == MouseInput::kRightUp);

    // Both buttons: one press, both dropped.
    q.press(false, 0, 0, 1);
    q.press(true, 0, 0, 3);
    e = q.next();
    CHECK(e && e->type == MouseInput::kPress && e->code == MouseInput::kBothDown && e->kind() == MouseInput::kBoth);
    ticks(13);
    CHECK(!q.next());

    // Motion: only the latest, after the queued events.
    q.move(1, 1, 0);
    q.move(5, 6, 0);
    q.release(false, 7, 7, 0);
    e = q.next();
    CHECK(e && e->type == MouseInput::kRelease);
    e = q.next();
    CHECK(e && e->type == MouseInput::kMotion && e->kind() == MouseInput::kMotionKind && e->x == 5 && e->y == 6);
    CHECK(!q.next());

    // Ten queued events at most.
    for (int i = 0; i < 12; ++i) q.release(false, i, 0, 0);
    int n = 0;
    while (q.next()) ++n;
    CHECK(n == 10);
}

SDL_Event button(Uint32 type, SDL_GameControllerButton b) {
    SDL_Event ev{};
    ev.type = type;
    ev.cbutton.button = static_cast<Uint8>(b);
    return ev;
}

SDL_Event axis(SDL_GameControllerAxis a, int v) {
    SDL_Event ev{};
    ev.type = SDL_CONTROLLERAXISMOTION;
    ev.caxis.axis = static_cast<Uint8>(a);
    ev.caxis.value = static_cast<Sint16>(v);
    return ev;
}

// The settings the controller had before the author's own became the defaults.
PadSettings legacy_settings() {
    PadSettings p;
    p.buttons = PadSettings::default_buttons();
    const int old[] = {kPadFire, kPadCrouch, kPadRollLeft, kPadRollRight, kPadPrevWeapon, kPadNextWeapon,
                       kPadPrevItem, kPadNextItem, kPadRun, kPadUseItem, kPadMenu, kPadConfirm};
    for (int i = 0; i < kPadFirstDirection; ++i) p.buttons[i] = old[i];
    for (int i = kPadFirstDirection; i < kPadButtonCount; ++i) p.buttons[i] = kPadDefaultRole;
    return p;
}

void test_gamepad() {
    Gamepad pad;
    const PadSettings legacy = legacy_settings();
    pad.set_settings(&legacy);
    CHECK(!pad.feed(key(SDL_KEYDOWN, SDL_SCANCODE_A, SDLK_a)));

    // A fires (Space), or confirms (Enter) in a menu; the release matches the press.
    pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_A));
    pad.set_menu(true);
    pad.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_A));
    pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_A));
    pad.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_A));
    auto keys = pad.take_keys();
    CHECK(keys.size() == 4);
    CHECK(keys[0].scancode == 0x39 && keys[0].pressed && keys[0].ascii == ' ');
    CHECK(keys[1].scancode == 0x39 && !keys[1].pressed);
    CHECK(keys[2].scancode == 0x1C && keys[2].pressed && keys[2].ascii == '\r');
    CHECK(keys[3].scancode == 0x1C && !keys[3].pressed);
    CHECK(pad.take_keys().empty());
    // A yes / no question (Weasel's shop): A answers Y, B is still Escape.
    pad.set_question(true);
    pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_A));
    pad.set_question(false);
    pad.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_A));
    pad.set_question(true);
    pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_B));
    pad.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_B));
    pad.set_question(false);
    keys = pad.take_keys();
    CHECK(keys.size() == 4 && keys[0].scancode == 0x15 && keys[0].pressed && keys[0].ascii == 'y');
    CHECK(keys[1].scancode == 0x15 && !keys[1].pressed && keys[2].scancode == 0x01);
    pad.set_menu(false);

    // D-pad and left stick share the arrow; the stick has hysteresis.
    pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_DPAD_UP));
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTY, -30000));  // already up: no second press
    pad.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_DPAD_UP));
    keys = pad.take_keys();
    CHECK(keys.size() == 1 && keys[0].scancode == 0x48 && keys[0].extended && keys[0].pressed);
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTY, -12000));  // between the thresholds: still held
    CHECK(pad.take_keys().empty());
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTY, -5000));
    keys = pad.take_keys();
    CHECK(keys.size() == 1 && keys[0].scancode == 0x48 && !keys[0].pressed);
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, 12000));  // below the on threshold
    CHECK(pad.take_keys().empty());

    // Combinations: B kneels (Ctrl + down): the modifier goes first, comes off last,
    // and the BIOS flags follow it for the keys pressed meanwhile.
    pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_B));
    pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_DPAD_LEFT));
    pad.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_B));
    keys = pad.take_keys();
    CHECK(keys.size() == 5);
    CHECK(keys[0].scancode == 0x1D && keys[0].pressed && keys[0].ctrl());
    CHECK(keys[1].scancode == 0x50 && keys[1].extended && keys[1].pressed && keys[1].ctrl());
    CHECK(keys[2].scancode == 0x4B && keys[2].ctrl());
    CHECK(keys[3].scancode == 0x50 && !keys[3].pressed);
    CHECK(keys[4].scancode == 0x1D && !keys[4].pressed && !keys[4].ctrl());
    pad.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_DPAD_LEFT));
    pad.take_keys();

    // The other moves: X rolls left (Ctrl + left), L3 runs (Shift + up), step aside is Alt.
    pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_X));
    pad.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_X));
    pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_LEFTSTICK));
    pad.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_LEFTSTICK));
    keys = pad.take_keys();
    CHECK(keys.size() == 6);
    CHECK(keys[0].scancode == 0x1D && keys[1].scancode == 0x4B && keys[1].extended && keys[1].ctrl());
    CHECK(keys[4].scancode == 0x2A && keys[4].pressed && keys[4].shift() && keys[5].scancode == 0x2A && !keys[5].pressed);
    PadSettings aside = legacy;
    aside.buttons[kPadY] = kPadStepRight;
    pad.set_settings(&aside);
    pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_Y));
    pad.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_Y));
    keys = pad.take_keys();
    CHECK(keys.size() == 4 && keys[0].scancode == 0x38 && keys[1].scancode == 0x4D && keys[1].extended && keys[1].alt());
    pad.set_settings(&legacy);

    int dx = 0, dy = 0;

    // Triggers act as I / O with hysteresis.
    pad.feed(axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT, 20000));
    pad.feed(axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT, 12000));
    keys = pad.take_keys();
    CHECK(keys.size() == 1 && keys[0].scancode == 0x18 && keys[0].pressed);
    pad.feed(axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT, 0));
    keys = pad.take_keys();
    CHECK(keys.size() == 1 && !keys[0].pressed);

    // Settings: A is remapped (to the medkit), except in a menu where it stays Enter.
    PadSettings custom = legacy;
    custom.buttons[kPadA] = kPadMedkit;
    custom.buttons[kPadRightBumper] = kPadNone;
    custom.aim = 5;
    custom.dead_zone = 0;
    pad.set_settings(&custom);
    pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_A));
    pad.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_A));
    pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER));  // none: nothing sent
    pad.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER));
    keys = pad.take_keys();
    CHECK(keys.size() == 2 && keys[0].scancode == 0x32 && keys[0].ascii == 'm' && !keys[1].pressed);
    pad.set_menu(true);
    pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_A));
    pad.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_A));
    keys = pad.take_keys();
    CHECK(keys.size() == 2 && keys[0].scancode == 0x1C);
    pad.set_menu(false);
    // The release matches the press even when the setting changes while held.
    pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_A));
    custom.buttons[kPadA] = kPadFire;
    pad.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_A));
    keys = pad.take_keys();
    CHECK(keys.size() == 2 && keys[1].scancode == 0x32 && !keys[1].pressed);
    // A faster stick with no dead zone: 4000 already moves; full tilt 1250 px/s.
    pad.feed(axis(SDL_CONTROLLER_AXIS_RIGHTX, 4000));
    pad.mouse_motion(1.0, &dx, &dy);
    CHECK(dx > 0);
    pad.feed(axis(SDL_CONTROLLER_AXIS_RIGHTX, 0));
    pad.mouse_motion(0.1, &dx, &dy);
    pad.feed(axis(SDL_CONTROLLER_AXIS_RIGHTX, 32767));
    pad.mouse_motion(0.1, &dx, &dy);
    CHECK(dx >= 124 && dx <= 125);
    pad.set_settings(&legacy);
    pad.feed(axis(SDL_CONTROLLER_AXIS_RIGHTX, 0));
    pad.mouse_motion(0.1, &dx, &dy);

    // Directions: with the defaults, left stick right is the right arrow and the d-pad too.
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, 30000));
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, 0));
    keys = pad.take_keys();
    CHECK(keys.size() == 2 && keys[0].scancode == 0x4D && keys[0].extended && keys[0].pressed && !keys[1].pressed);
    // Left stick right bound to "step right" (Alt + right): no arrow, the combination, with hysteresis.
    PadSettings dirs = legacy;
    dirs.assign(kPadLeftStickRight, kPadStepRight);
    dirs.assign(kPadRightStickUp, kPadNextItem);
    pad.set_settings(&dirs);
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, 30000));
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, 12000));
    CHECK(pad.take_keys().size() == 2);  // Alt, right: nothing more while it stays past the lower threshold
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, 0));
    keys = pad.take_keys();
    CHECK(keys.size() == 2 && keys[0].scancode == 0x4D && !keys[0].pressed && keys[1].scancode == 0x38 && !keys[1].pressed);
    pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_DPAD_RIGHT));  // d-pad keeps the arrow
    pad.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_DPAD_RIGHT));
    keys = pad.take_keys();
    CHECK(keys.size() == 2 && keys[0].scancode == 0x4D && !keys[0].alt());
    // Right stick up bound to "next item": it fires O and no longer moves the mouse upward.
    int mx = 0, my = 0;
    pad.feed(axis(SDL_CONTROLLER_AXIS_RIGHTY, -32767));
    keys = pad.take_keys();
    CHECK(keys.size() == 1 && keys[0].scancode == 0x18 && keys[0].pressed);
    pad.mouse_motion(0.1, &mx, &my);
    CHECK(my == 0);
    pad.feed(axis(SDL_CONTROLLER_AXIS_RIGHTY, 32767));  // down is still free for the mouse
    pad.take_keys();
    pad.mouse_motion(0.1, &mx, &my);
    CHECK(my > 60);
    pad.feed(axis(SDL_CONTROLLER_AXIS_RIGHTY, 0));
    pad.take_keys();
    // Unbinding a direction gives its role back; a button's binding goes to "none".
    dirs.unbind(kPadStepRight);
    CHECK(dirs.buttons[kPadLeftStickRight] == kPadDefaultRole);
    dirs.unbind(kPadFire);
    CHECK(dirs.buttons[kPadA] == kPadNone);
    // Capture of a direction: no key, no arrow.
    pad.set_settings(&legacy);
    pad.set_capture(true);
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTY, -30000));
    pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_DPAD_LEFT));
    pad.feed(axis(SDL_CONTROLLER_AXIS_RIGHTX, 30000));
    CHECK(pad.take_keys().empty());
    auto got = pad.take_captured();
    CHECK(got.size() == 3 && got[0] == kPadLeftStickUp && got[1] == kPadDpadLeft && got[2] == kPadRightStickRight);
    pad.set_capture(false);
    pad.take_keys();
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTY, 0));
    pad.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_DPAD_LEFT));
    pad.feed(axis(SDL_CONTROLLER_AXIS_RIGHTX, 0));
    pad.take_keys();
    pad.mouse_motion(0.1, &mx, &my);

    // Capture: a press is kept for the controller screen, no key is sent, the release neither.
    pad.set_capture(true);
    pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_LEFTSHOULDER));
    pad.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_LEFTSHOULDER));
    pad.feed(axis(SDL_CONTROLLER_AXIS_TRIGGERLEFT, 30000));
    pad.feed(axis(SDL_CONTROLLER_AXIS_TRIGGERLEFT, 0));
    pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_START));
    pad.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_START));
    pad.set_capture(false);
    CHECK(pad.take_keys().empty());
    const auto captured = pad.take_captured();
    CHECK(captured.size() == 3 && captured[0] == kPadLeftBumper && captured[1] == kPadLeftTrigger && captured[2] == kPadStart);
    CHECK(pad.take_captured().empty());

    // Right stick: dead zone, then motion proportional to time.
    pad.feed(axis(SDL_CONTROLLER_AXIS_RIGHTX, 3000));
    pad.mouse_motion(1.0, &dx, &dy);
    CHECK(dx == 0 && dy == 0);
    pad.feed(axis(SDL_CONTROLLER_AXIS_RIGHTX, 32767));
    pad.mouse_motion(1.0 / 60, &dx, &dy);
    CHECK(dx >= 11 && dx <= 12 && dy == 0);
    pad.feed(axis(SDL_CONTROLLER_AXIS_RIGHTX, -32767));
    pad.mouse_motion(0.1, &dx, &dy);
    CHECK(dx < -60 && dy == 0);

    // The defaults are the author's settings.
    Gamepad fresh;
    fresh.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_A));
    fresh.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_A));
    keys = fresh.take_keys();
    CHECK(keys.size() == 2 && keys[0].scancode == 0x1F && keys[0].ascii == 's');
    fresh.feed(axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT, 30000));  // RT fires
    fresh.feed(axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT, 0));
    keys = fresh.take_keys();
    CHECK(keys.size() == 2 && keys[0].scancode == 0x39);
    // Pressed part of the way, RT holds the fire key down but is no full press
    // (the minigun turns without firing); to the end, it is; let up a little, still.
    CHECK(!fresh.fire_partial());
    fresh.feed(axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT, 20000));
    keys = fresh.take_keys();
    CHECK(keys.size() == 1 && keys[0].scancode == 0x39 && keys[0].pressed && fresh.fire_partial());
    fresh.feed(axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT, 32767));
    CHECK(!fresh.fire_partial() && fresh.take_keys().empty());
    fresh.feed(axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT, 28000));
    CHECK(!fresh.fire_partial());
    fresh.feed(axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT, 20000));
    CHECK(fresh.fire_partial());
    fresh.feed(axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT, 0));
    keys = fresh.take_keys();
    CHECK(keys.size() == 1 && !keys[0].pressed && !fresh.fire_partial());
    // LT (the detonator) pressed part of the way is not the fire.
    fresh.feed(axis(SDL_CONTROLLER_AXIS_TRIGGERLEFT, 20000));
    CHECK(!fresh.fire_partial());
    fresh.feed(axis(SDL_CONTROLLER_AXIS_TRIGGERLEFT, 0));
    fresh.take_keys();
    fresh.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_DPAD_UP));  // use item, no arrow
    fresh.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_DPAD_UP));
    keys = fresh.take_keys();
    CHECK(keys.size() == 2 && keys[0].scancode == 0x16 && !keys[0].extended);
    fresh.feed(axis(SDL_CONTROLLER_AXIS_RIGHTX, 32767));  // turn right: the right arrow, no mouse
    keys = fresh.take_keys();
    CHECK(keys.size() == 1 && keys[0].scancode == 0x4D && keys[0].extended && keys[0].pressed && !keys[0].ctrl());
    fresh.mouse_motion(0.1, &dx, &dy);
    CHECK(dx == 0);
    fresh.feed(axis(SDL_CONTROLLER_AXIS_RIGHTX, 0));
    fresh.take_keys();
    // In menus the d-pad is the arrows and the stick moves the mouse, whatever they are bound to.
    fresh.set_menu(true);
    fresh.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_DPAD_RIGHT));
    fresh.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_DPAD_RIGHT));
    keys = fresh.take_keys();
    CHECK(keys.size() == 2 && keys[0].scancode == 0x4D && keys[0].extended);
    fresh.feed(axis(SDL_CONTROLLER_AXIS_RIGHTX, 32767));
    CHECK(fresh.take_keys().empty());
    fresh.mouse_motion(0.1, &dx, &dy);
    CHECK(dx > 60);
    fresh.feed(axis(SDL_CONTROLLER_AXIS_RIGHTX, 0));
    // A direction held while a menu opens turns into an arrow, and back.
    fresh.set_menu(false);
    fresh.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_DPAD_LEFT));
    fresh.take_keys();
    fresh.set_menu(true);
    keys = fresh.take_keys();
    CHECK(keys.size() == 1 && keys[0].scancode == 0x4B && keys[0].pressed);
    fresh.set_menu(false);
    keys = fresh.take_keys();
    CHECK(keys.size() == 1 && keys[0].scancode == 0x4B && !keys[0].pressed);
}

// Directional movement: the left stick keeps the keypad's absolute screen
// directions with the weapon out, and strafes (Alt + arrow, relative to the
// aim) only while the right stick aims.
// Select + Start and M (Guide) + Start quit, held together only.
void test_gamepad_quit() {
    for (const auto other : {SDL_CONTROLLER_BUTTON_BACK, SDL_CONTROLLER_BUTTON_GUIDE}) {
        Gamepad pad;
        pad.feed(button(SDL_CONTROLLERBUTTONDOWN, other));
        CHECK(!pad.quit_requested());
        pad.feed(button(SDL_CONTROLLERBUTTONUP, other));
        pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_START));
        CHECK(!pad.quit_requested());
        pad.feed(button(SDL_CONTROLLERBUTTONDOWN, other));
        CHECK(pad.quit_requested());
    }
}

void test_gamepad_directional_weapon_out() {
    Gamepad pad;
    pad.set_directional(true);
    pad.set_directional_aim(true);
    pad.set_weapon_out(true);

    // Not aiming: up is the keypad's 8, as without the weapon.
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTY, -30000));
    auto keys = pad.take_keys();
    CHECK(keys.size() == 1);
    CHECK(keys[0].scancode == 0x48 && !keys[0].extended && keys[0].pressed && !keys[0].alt());

    // Aiming east: up is to the left of the aim, a side step (Alt + left).
    // The modifier changes, so the keypad key goes up before Alt goes down.
    pad.feed(axis(SDL_CONTROLLER_AXIS_RIGHTX, 30000));
    keys = pad.take_keys();
    CHECK(keys.size() == 3);
    CHECK(keys[0].scancode == 0x48 && !keys[0].extended && !keys[0].pressed);
    CHECK(keys[1].scancode == 0x38 && keys[1].pressed && keys[1].alt());
    CHECK(keys[2].scancode == 0x4B && keys[2].extended && keys[2].pressed && keys[2].alt());

    // Aiming north (via north-east, still a left step): up is forward (Alt +
    // up); the new key goes down first.
    pad.feed(axis(SDL_CONTROLLER_AXIS_RIGHTY, -30000));
    CHECK(pad.take_keys().empty());
    pad.feed(axis(SDL_CONTROLLER_AXIS_RIGHTX, 0));
    keys = pad.take_keys();
    CHECK(keys.size() == 2);
    CHECK(keys[0].scancode == 0x48 && keys[0].extended && keys[0].pressed && keys[0].alt());
    CHECK(keys[1].scancode == 0x4B && keys[1].extended && !keys[1].pressed && keys[1].alt());

    // Down while aiming north: backward (Alt + down). Straight from up, the
    // stick turned back past the centre: the forward key stays down for the
    // stick's rebound time, then, the stick still pushed down, the backward
    // key goes down before the forward one goes up.
    pad.update(1000);
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTY, 30000));
    CHECK(pad.take_keys().empty());
    pad.update(1050);
    CHECK(pad.take_keys().empty());
    pad.update(1100);
    keys = pad.take_keys();
    CHECK(keys.size() == 2);
    CHECK(keys[0].scancode == 0x50 && keys[0].extended && keys[0].pressed && keys[0].alt());
    CHECK(keys[1].scancode == 0x48 && keys[1].extended && !keys[1].pressed);

    // Right while aiming north: a side step to the right.
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTY, 0));
    pad.take_keys();
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, 30000));
    keys = pad.take_keys();
    CHECK(keys.size() == 2);
    CHECK(keys[0].scancode == 0x38 && keys[0].pressed && keys[0].alt());
    CHECK(keys[1].scancode == 0x4D && keys[1].extended && keys[1].pressed && keys[1].alt());

    // Letting go of the aim: back to the keypad's 6, Alt released first.
    pad.feed(axis(SDL_CONTROLLER_AXIS_RIGHTY, 0));
    keys = pad.take_keys();
    CHECK(keys.size() == 3);
    CHECK(keys[0].scancode == 0x4D && keys[0].extended && !keys[0].pressed && keys[0].alt());
    CHECK(keys[1].scancode == 0x38 && !keys[1].pressed && !keys[1].alt());
    CHECK(keys[2].scancode == 0x4D && !keys[2].extended && keys[2].pressed && !keys[2].alt());

    // Aiming with the weapon holstered keeps the keypad moves.
    pad.set_weapon_out(false);
    pad.feed(axis(SDL_CONTROLLER_AXIS_RIGHTY, -30000));
    CHECK(pad.take_keys().empty());

    // The weapon comes out while aiming: the strafe starts.
    pad.set_weapon_out(true);
    keys = pad.take_keys();
    CHECK(keys.size() == 3);
    CHECK(keys[0].scancode == 0x4D && !keys[0].extended && !keys[0].pressed);
    CHECK(keys[1].scancode == 0x38 && keys[1].pressed && keys[1].alt());
    CHECK(keys[2].scancode == 0x4D && keys[2].extended && keys[2].pressed && keys[2].alt());

    // Capturing an input (the controller screen) lets go of the move key too.
    pad.set_capture(true);
    keys = pad.take_keys();
    CHECK(keys.size() == 2);
    CHECK(keys[0].scancode == 0x4D && !keys[0].pressed && keys[0].alt());
    CHECK(keys[1].scancode == 0x38 && !keys[1].pressed && !keys[1].alt());
}

// Directional movement reads the left stick once both axes are in: letting go
// of it up-left, X snaps back (past the centre) one event before Y, and the
// pair (new X, old Y) once pressed the keypad's 9, which turned the avatar.
// (A trace of an Xbox One controller.)
void test_gamepad_directional_release() {
    Gamepad pad;
    pad.set_directional(true);
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, -27815));
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTY, -16402));
    auto keys = pad.take_keys();
    CHECK(keys.size() == 1 && keys[0].scancode == 0x47 && !keys[0].extended && keys[0].pressed);

    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, 7506));
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTY, -1200));
    keys = pad.take_keys();
    CHECK(keys.size() == 1 && keys[0].scancode == 0x47 && !keys[0].pressed);
}

// Let go of from the left, the stick springs to the right: past the centre
// within a frame (the left key held, its lower threshold), then ringing
// there. The left key stays down for the rebound time, then goes up without
// a step to the right; a real push right after the rebound is a move again.
void test_gamepad_directional_snapback() {
    Gamepad pad;
    pad.set_directional(true);
    pad.update(1000);
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, -32768));
    auto keys = pad.take_keys();
    CHECK(keys.size() == 1 && keys[0].scancode == 0x4B && !keys[0].extended && keys[0].pressed);

    // A weak push in another sector keeps the held key.
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTY, -9000));
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, -9000));
    CHECK(pad.take_keys().empty());
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTY, 0));
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, -32768));
    CHECK(pad.take_keys().empty());

    pad.update(1016);
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, 12000));
    CHECK(pad.take_keys().empty());
    pad.update(1032);
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, 18000));
    CHECK(pad.take_keys().empty());
    pad.update(1048);
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, 0));
    CHECK(pad.take_keys().empty());
    pad.update(1100);
    keys = pad.take_keys();
    CHECK(keys.size() == 1 && keys[0].scancode == 0x4B && !keys[0].pressed);

    pad.update(1300);
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, 30000));
    keys = pad.take_keys();
    CHECK(keys.size() == 1 && keys[0].scancode == 0x4D && !keys[0].extended && keys[0].pressed);
}

// Issue #8: running left, the stick is flicked right. The left key stays
// down for the rebound time; the stick still pushed firmly right, the right
// key then goes down before the left one goes up, so the run turns back
// without the stop (0x27, armed 0x19) a release would play. Flicked back
// within that time, the left key just stays down.
void test_gamepad_directional_turn_back() {
    Gamepad pad;
    pad.set_directional(true);
    pad.update(1000);
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, -32768));
    auto keys = pad.take_keys();
    CHECK(keys.size() == 1 && keys[0].scancode == 0x4B && keys[0].pressed);

    pad.update(1016);
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, 32767));
    CHECK(pad.take_keys().empty());
    pad.update(1064);
    CHECK(pad.take_keys().empty());
    pad.update(1096);
    keys = pad.take_keys();
    CHECK(keys.size() == 2);
    CHECK(keys[0].scancode == 0x4D && !keys[0].extended && keys[0].pressed);
    CHECK(keys[1].scancode == 0x4B && !keys[1].extended && !keys[1].pressed);

    // Flicked left, then back right within the rebound time: no key changes.
    pad.update(2000);
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, -32768));
    CHECK(pad.take_keys().empty());
    pad.update(2032);
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, 32767));
    CHECK(pad.take_keys().empty());
    pad.update(2200);
    CHECK(pad.take_keys().empty());

    // Turned back, then pushed across within the wait: the key of that
    // sector at once, without a stop.
    pad.update(2500);
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, -32768));
    CHECK(pad.take_keys().empty());
    pad.update(2532);
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, 0));
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTY, -32768));
    keys = pad.take_keys();
    CHECK(keys.size() == 2);
    CHECK(keys[0].scancode == 0x48 && !keys[0].extended && keys[0].pressed);
    CHECK(keys[1].scancode == 0x4D && !keys[1].pressed);
    pad.update(2700);
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTY, 0));
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, 32767));
    keys = pad.take_keys();
    CHECK(keys.size() == 2 && keys[0].scancode == 0x4D && keys[0].pressed && keys[1].scancode == 0x48);

    // Let go of during the wait: the key goes up once it is over.
    pad.update(3000);
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, -32768));
    CHECK(pad.take_keys().empty());
    pad.update(3040);
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, 0));
    CHECK(pad.take_keys().empty());
    pad.update(3080);
    keys = pad.take_keys();
    CHECK(keys.size() == 1 && keys[0].scancode == 0x4D && !keys[0].pressed);
}

void test_gamepad_free_movement_turn_back() {
    Gamepad pad;
    pad.set_directional(true);
    pad.set_free_movement(true);
    pad.update(1000);
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, -30000));
    pad.take_keys();

    pad.update(1016);
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, 30000));
    auto keys = pad.take_keys();
    CHECK(keys.size() == 2);
    CHECK(keys[0].scancode == 0x4D && keys[0].pressed);
    CHECK(keys[1].scancode == 0x4B && !keys[1].pressed);

    pad.update(1032);
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, -18000));
    CHECK(pad.take_keys().empty());
    pad.update(1048);
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, 0));
    CHECK(pad.take_keys().empty());
    pad.update(1112);
    keys = pad.take_keys();
    CHECK(keys.size() == 1 && keys[0].scancode == 0x4D && !keys[0].pressed);
}

// While a spider bomb is steered, the left stick only sends the left and right
// arrows, in directional movement too; the right stick still aims, unless held.
void test_gamepad_spider_control() {
    constexpr std::uint8_t kArrowLeft = 0x4B;
    for (const bool directional : {false, true}) {
        Gamepad pad;
        pad.set_directional(directional);
        pad.set_directional_aim(true);
        std::uint32_t now = 1000;
        const auto read = [&] {
            pad.update(now += 200);
            return pad.take_keys();
        };
        pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTY, -30000));
        CHECK(!read().empty());  // he walks
        pad.set_spider_control(true, false);
        for (const KeyEvent& k : read()) CHECK(!k.pressed);  // what was held is let go, nothing new
        pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTY, 30000));
        CHECK(read().empty());
        pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTY, 0));
        pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, -30000));
        auto keys = read();
        CHECK(keys.size() == 1 && keys[0].scancode == kArrowLeft && keys[0].extended && keys[0].pressed);
        double deg = 0;
        pad.feed(axis(SDL_CONTROLLER_AXIS_RIGHTX, 30000));
        CHECK(read().empty() && pad.aim_stick(&deg) && std::abs(deg) < 1);
        pad.set_spider_control(true, true);
        CHECK(!pad.aim_stick(&deg));
        pad.set_spider_control(false, false);
        CHECK(pad.aim_stick(&deg));
        keys = read();
        CHECK(!keys.empty() && keys[0].scancode == kArrowLeft && !keys[0].pressed);
    }
}

void test_gamepad_held_roll_mode() {
    Gamepad pad;
    pad.set_directional(true);
    for (auto bumper : {SDL_CONTROLLER_BUTTON_LEFTSHOULDER, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER}) {
        pad.feed(button(SDL_CONTROLLERBUTTONDOWN, bumper));
        CHECK(!pad.roll_mode_held() && !pad.take_keys().empty());
        pad.feed(button(SDL_CONTROLLERBUTTONUP, bumper));
        pad.take_keys();
    }
    pad.set_roll_combo(true);
    pad.update(100);
    // With the combo, LB still rolls left at once, and RB let go without a
    // flick rolls right (Ctrl + right) then.
    pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_LEFTSHOULDER));
    auto left = pad.take_keys();
    CHECK(left.size() == 2 && left[0].scancode == kScCtrl && left[1].scancode == 0x4B && left[1].pressed);
    pad.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_LEFTSHOULDER));
    pad.take_keys();
    pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER));
    CHECK(pad.roll_mode_held() && pad.take_keys().empty());
    pad.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER));
    auto right = pad.take_keys();
    CHECK(right.size() == 4 && right[1].scancode == 0x4D && right[1].pressed && (right[1].flags & kCtrl) &&
          right[2].scancode == 0x4D && !right[2].pressed);
    pad.update(200);
    pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER));
    pad.update(5000);
    CHECK(pad.roll_mode_held() && !pad.take_roll_direction());

    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, 25000));
    pad.update(5016);
    CHECK(pad.take_roll_direction() == 0.0);
    CHECK(pad.take_keys().empty());
    pad.update(6000);
    CHECK(!pad.take_roll_direction());

    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, 0));
    pad.update(6016);
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTY, -25000));
    pad.update(6032);
    const auto second = pad.take_roll_direction();
    CHECK(second && std::abs(*second - 90.0) < .01 && pad.roll_mode_held());

    pad.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER));
    CHECK(pad.take_keys().empty());  // a move was sent: no roll right
    pad.update(6048);
    double angle = 0;
    CHECK(!pad.roll_mode_held() && !pad.move_stick(&angle));
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTY, 0));
    pad.update(6064);
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, 25000));
    pad.update(6080);
    CHECK(!pad.take_roll_direction() && pad.move_stick(&angle));
}

// Issue #60: the Gravis GamePad layout of the original's joystick driver. The
// d-pad is the arrows, A fires, B, X and Y hold Ctrl, Alt and Shift, which the
// arrows pressed meanwhile carry: Alt + left steps aside, Ctrl + down kneels.
void test_gamepad_gravis() {
    Gamepad pad;
    PadSettings gravis;
    gravis.buttons = PadSettings::gravis_buttons();
    pad.set_settings(&gravis);
    // Each action on one input at most, the four face buttons as the original's.
    for (int action = kPadFire; action < kPadActionCount; ++action) {
        int inputs = 0;
        for (int b : gravis.buttons) inputs += b == action;
        CHECK(inputs <= 1);
    }
    CHECK(gravis.buttons[kPadA] == kPadFire && gravis.buttons[kPadB] == kPadCtrl && gravis.buttons[kPadX] == kPadAlt &&
          gravis.buttons[kPadY] == kPadShift);
    for (int d = kPadDpadUp; d <= kPadDpadRight; ++d) CHECK(gravis.buttons[d] == kPadDefaultRole);
    CHECK(gravis.button_of(kPadUseItem) >= 0 && gravis.button_of(kPadSelect) >= 0 && gravis.button_of(kPadNextWeapon) >= 0 &&
          gravis.button_of(kPadNextItem) >= 0 && gravis.button_of(kPadMedkit) >= 0 && gravis.button_of(kPadMenu) == kPadStart);

    // X held, then the d-pad left: Alt alone, then the left arrow with Alt.
    pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_X));
    pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_DPAD_LEFT));
    pad.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_DPAD_LEFT));
    pad.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_X));
    auto keys = pad.take_keys();
    CHECK(keys.size() == 4);
    CHECK(keys[0].scancode == kScAlt && !keys[0].extended && keys[0].pressed && keys[0].alt());
    CHECK(keys[1].scancode == 0x4B && keys[1].extended && keys[1].pressed && keys[1].alt());
    CHECK(keys[2].scancode == 0x4B && !keys[2].pressed);
    CHECK(keys[3].scancode == kScAlt && !keys[3].pressed && !keys[3].alt());

    // B held with the d-pad down: Ctrl + down, the kneel.
    pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_B));
    pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_DPAD_DOWN));
    keys = pad.take_keys();
    CHECK(keys.size() == 2 && keys[0].scancode == kScCtrl && keys[0].ctrl() && keys[1].scancode == 0x50 &&
          keys[1].extended && keys[1].ctrl() && !keys[1].alt());
    pad.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_DPAD_DOWN));
    pad.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_B));
    keys = pad.take_keys();
    CHECK(keys.size() == 2 && keys[1].scancode == kScCtrl && !keys[1].pressed && !keys[1].ctrl());

    // Y held with the d-pad up: Shift + up, the run. A fires.
    pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_Y));
    pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_DPAD_UP));
    pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_A));
    keys = pad.take_keys();
    CHECK(keys.size() == 3 && keys[0].scancode == kScShift && keys[1].scancode == 0x48 && keys[1].shift() &&
          keys[2].scancode == 0x39 && keys[2].ascii == ' ');
    pad.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_A));
    pad.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_DPAD_UP));
    pad.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_Y));
    keys = pad.take_keys();
    CHECK(keys.size() == 3 && keys[2].scancode == kScShift && !keys[2].pressed);

    // Two inputs holding Alt (X and the left stick's step left, Alt + left):
    // Alt goes down once and up with the last of them, so the d-pad pressed
    // after the stick's release still steps aside.
    pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_X));
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, -30000));
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTX, 0));
    pad.feed(button(SDL_CONTROLLERBUTTONDOWN, SDL_CONTROLLER_BUTTON_DPAD_RIGHT));
    keys = pad.take_keys();
    CHECK(keys.size() == 4);
    CHECK(keys[0].scancode == kScAlt && keys[0].pressed);
    CHECK(keys[1].scancode == 0x4B && keys[1].pressed && keys[1].alt());
    CHECK(keys[2].scancode == 0x4B && !keys[2].pressed && keys[2].alt());
    CHECK(keys[3].scancode == 0x4D && keys[3].pressed && keys[3].alt());
    pad.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_DPAD_RIGHT));
    pad.feed(button(SDL_CONTROLLERBUTTONUP, SDL_CONTROLLER_BUTTON_X));
    keys = pad.take_keys();
    CHECK(keys.size() == 2 && keys[1].scancode == kScAlt && !keys[1].pressed && !keys[1].alt());
}

// Issue #14: Shift + keypad with Num Lock on. The Raw Input reports Windows
// gave for left Shift, keypad 8, keypad 6 down and up, 8 up, Shift up (traced
// with SendInput): the fake Shift reports carry the keypad key's scancode,
// one around the last Shift release has the real one but repeats the release.
void test_real_shift() {
    constexpr std::uint16_t kShift = 0x10, kBreak = 1, kE0 = 2;
    RealShift s;
    auto c = s.raw_key(kShift, 0x2A, 0);  // Shift down
    CHECK(c && !c->right && c->pressed && !c->repeat && s.left());
    CHECK(!s.raw_key(kShift, 0x48, 0));       // fake release before keypad 8
    CHECK(!s.raw_key(0x26, 0x48, 0));         // keypad 8 (as the up arrow)
    CHECK(!s.raw_key(kShift, 0x4D, 0));       // fake press, fake release before keypad 6
    CHECK(!s.raw_key(kShift, 0x4D, 0));
    CHECK(!s.raw_key(0x27, 0x4D, kBreak));    // keypad 6 up
    CHECK(!s.raw_key(kShift, 0x4D, kBreak));  // fake press after it
    CHECK(s.left());
    CHECK((s.apply(KMOD_NUM) & KMOD_LSHIFT) && (s.apply(KMOD_NUM) & KMOD_NUM) && !(s.apply(KMOD_NUM) & KMOD_RSHIFT));
    CHECK(!s.raw_key(kShift, 0x48, kBreak));  // around keypad 8 up
    c = s.raw_key(kShift, 0x2A, kBreak);      // Shift up (sent twice)
    CHECK(c && !c->pressed && !s.left());
    CHECK(!s.raw_key(kShift, 0x2A, kBreak));
    CHECK(s.apply(KMOD_LSHIFT | KMOD_CAPS) == KMOD_CAPS);

    // Held: the typematic presses are repeats. The keyboard's E0 2A is fake.
    s.raw_key(kShift, 0x36, 0);
    c = s.raw_key(kShift, 0x36, 0);
    CHECK(c && c->right && c->pressed && c->repeat && s.right());
    CHECK(!s.raw_key(kShift, 0x2A, kE0 | kBreak) && !s.left() && s.right());
    // Losing the keyboard lets go of what is held.
    const auto released = s.release_all();
    CHECK(released.size() == 1 && released[0].right && !released[0].pressed && !s.right());
    CHECK(s.release_all().empty());
    // A Shift sent by virtual key only (no scancode) counts.
    c = s.raw_key(0xA1, 0, 0);
    CHECK(c && c->right && c->pressed);
}

// The 8BitDo Ultimate 2 Wireless over Bluetooth (issue #23): its right stick
// is axes 2 and 3, not triggers, unless the player maps it themselves. The
// mapping is for Linux only: SDL ignores it elsewhere.
void test_gamepad_mapping_fixes() {
#ifdef __linux__
    const char* guid_text = "05000000c82d00001260000001000000";
    const SDL_JoystickGUID guid = SDL_JoystickGetGUIDFromString(guid_text);
    auto mapping = [&]() {
        char* m = SDL_GameControllerMappingForGUID(guid);
        std::string s = m ? m : "";
        SDL_free(m);
        return s;
    };
    if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) != 0) {
        std::printf("test_gamepad_mapping_fixes skipped: %s\n", SDL_GetError());
        return;
    }
    add_gamepad_mapping_fixes();
    const std::string fixed = mapping();
    CHECK(fixed.find("rightx:a2") != std::string::npos && fixed.find("righty:a3") != std::string::npos);
    CHECK(fixed.find("lefttrigger:b8") != std::string::npos && fixed.find("righttrigger:b9") != std::string::npos);
    SDL_QuitSubSystem(SDL_INIT_GAMECONTROLLER);

    // The player's own mapping, loaded by SDL at its start, stays.
    const std::string user = std::string(guid_text) + ",My pad,a:b0,rightx:a4,righty:a5,platform:Linux";
    SDL_SetHint("SDL_GAMECONTROLLERCONFIG", user.c_str());
    if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) == 0) {
        add_gamepad_mapping_fixes();
        CHECK(mapping().find("rightx:a4") != std::string::npos);
        SDL_QuitSubSystem(SDL_INIT_GAMECONTROLLER);
    }
    SDL_SetHint("SDL_GAMECONTROLLERCONFIG", nullptr);
#endif
}

}  // namespace

// Issue #34: the keyboard and mouse bindings, in play only.
void test_key_remap() {
    KeySettings keys;
    KeyRemap remap;
    remap.set_settings(&keys);
    auto ev = [](std::uint8_t sc, bool ext, bool pressed, std::uint16_t flags = 0, std::uint8_t ascii = 0) {
        KeyEvent k;
        k.scancode = sc;
        k.extended = ext;
        k.pressed = pressed;
        k.flags = flags;
        k.ascii = ascii;
        return k;
    };
    // Defaults: every key passes as it is, in play or not; the repeats are dropped.
    remap.set_play(true);
    auto out = remap.key(ev(0x11, false, true, kNumLock, 'W'));
    CHECK(out.size() == 1 && out[0].scancode == 0x11 && out[0].ascii == 'W' && out[0].pressed && (out[0].flags & kNumLock));
    CHECK(remap.key(ev(0x11, false, true, 0, 'w')).empty());
    out = remap.key(ev(0x11, false, false));
    CHECK(out.size() == 1 && !out[0].pressed && out[0].scancode == 0x11);
    std::vector<KeyEvent> mouse;
    CHECK(!remap.mouse_button(1, true, &mouse) && !remap.mouse_button(1, false, &mouse) && mouse.empty());

    // WASD walk, fire on the middle button, roll left on Z, Ctrl on C, the right button jumps.
    keys.assign(kKeyForward, 0x11);
    keys.assign(kKeyTurnLeft, 0x1E);
    keys.assign(kKeyFire, kInputMouse + 3);
    keys.assign(kKeyRollLeft, 0x2C);
    keys.assign(kKeyCtrl, 0x2E);
    keys.assign(kKeyJump, kInputMouse + 2);
    keys.assign(kKeyNextWeapon, 0x1D);  // left Ctrl: no longer a Ctrl
    out = remap.key(ev(0x11, false, true, 0, 'w'));
    CHECK(out.size() == 1 && out[0].scancode == 0x48 && out[0].extended && out[0].ascii == 0);
    // The up arrow, unbound, still walks: held by both, sent once.
    CHECK(remap.key(ev(0x48, true, true)).empty());
    CHECK(remap.key(ev(0x11, false, false)).empty());
    out = remap.key(ev(0x48, true, false));
    CHECK(out.size() == 1 && out[0].scancode == 0x48 && out[0].extended && !out[0].pressed);
    // Z: Ctrl down first (its bit set), then left; up in the reverse order.
    out = remap.key(ev(0x2C, false, true, 0, 'z'));
    CHECK(out.size() == 2 && out[0].scancode == 0x1D && !out[0].extended && out[0].pressed && (out[0].flags & kCtrl) &&
          out[1].scancode == 0x4B && out[1].extended && (out[1].flags & kLeftCtrl));
    out = remap.key(ev(0x2C, false, false));
    CHECK(out.size() == 2 && out[0].scancode == 0x4B && !out[0].pressed && out[1].scancode == 0x1D && !out[1].pressed &&
          !(out[1].flags & kCtrl));
    // C is Ctrl: A (turn left) with it rolls; the real left Ctrl gives the next weapon, without the Ctrl bit.
    out = remap.key(ev(0x2E, false, true, 0, 'c'));
    CHECK(out.size() == 1 && out[0].scancode == 0x1D && (out[0].flags & kCtrl));
    out = remap.key(ev(0x1E, false, true, 0, 'a'));
    CHECK(out.size() == 1 && out[0].scancode == 0x4B && out[0].extended && (out[0].flags & kCtrl));
    remap.key(ev(0x1E, false, false));
    remap.key(ev(0x2E, false, false));
    out = remap.key(ev(0x1D, false, true, kLeftCtrl | kCtrl));
    CHECK(out.size() == 1 && out[0].scancode == 0x11 && out[0].ascii == 'w' && !(out[0].flags & (kCtrl | kLeftCtrl)));
    remap.key(ev(0x1D, false, false));
    // The mouse: the middle button fires, the right one jumps, the left one stays itself.
    CHECK(remap.mouse_button(3, true, &mouse) && mouse.size() == 1 && mouse[0].scancode == 0x39 && mouse[0].ascii == ' ');
    mouse.clear();
    CHECK(remap.mouse_button(3, false, &mouse) && mouse.size() == 1 && !mouse[0].pressed);
    mouse.clear();
    CHECK(remap.mouse_button(2, true, &mouse) && mouse.size() == 1 && mouse[0].scancode == 0x0F);
    mouse.clear();
    CHECK(!remap.mouse_button(1, true, &mouse) && mouse.empty());
    CHECK(!remap.mouse_button(1, false, &mouse));
    // Out of play (a menu opens while the right button is held): its release
    // still lets go of the key; the other inputs keep their roles.
    remap.set_play(false);
    CHECK(remap.mouse_button(2, false, &mouse) && mouse.size() == 1 && mouse[0].scancode == 0x0F && !mouse[0].pressed);
    out = remap.key(ev(0x11, false, true, 0, 'w'));
    CHECK(out.size() == 1 && out[0].scancode == 0x11 && out[0].ascii == 'w');
    // Back in play with W held: its release is W's.
    remap.set_play(true);
    out = remap.key(ev(0x11, false, false));
    CHECK(out.size() == 1 && out[0].scancode == 0x11 && !out[0].pressed);

    // Issue #57: the wheel and the drop. Unbound, a turn of the wheel sends nothing.
    mouse.clear();
    CHECK(!remap.wheel(true, &mouse) && !remap.wheel(false, &mouse) && mouse.empty());
    keys.assign(kKeyPrevWeapon, kInputMouse + kMouseWheelUp);
    keys.assign(kKeyNextWeapon, kInputMouse + kMouseWheelDown);
    mouse.clear();
    CHECK(remap.wheel(true, &mouse) && mouse.size() == 2 && mouse[0].scancode == 0x10 && mouse[0].pressed &&
          mouse[0].ascii == 'q' && mouse[1].scancode == 0x10 && !mouse[1].pressed);
    mouse.clear();
    CHECK(remap.wheel(false, &mouse) && mouse.size() == 2 && mouse[0].scancode == 0x11 && mouse[0].pressed &&
          !mouse[1].pressed);
    // Out of play (a menu): the wheel is left alone.
    remap.set_play(false);
    mouse.clear();
    CHECK(!remap.wheel(true, &mouse) && mouse.empty());
    remap.set_play(true);
    // Drop weapon on G: Ctrl down, D, then both up.
    keys.assign(kKeyDropWeapon, 0x22);
    out = remap.key(ev(0x22, false, true, 0, 'g'));
    CHECK(out.size() == 2 && out[0].scancode == 0x1D && out[1].scancode == 0x20 && (out[1].flags & kCtrl));
    out = remap.key(ev(0x22, false, false));
    CHECK(out.size() == 2 && out[0].scancode == 0x20 && !out[0].pressed && out[1].scancode == 0x1D && !out[1].pressed);
}

// A combination: an input pressed while a button is held sends its action and
// nothing else; the held button sends its own when it is let go without one.
// By default Select + d-pad down drops the weapon.
void test_gamepad_combos() {
    const auto down = [](SDL_GameControllerButton b) { return button(SDL_CONTROLLERBUTTONDOWN, b); };
    const auto up = [](SDL_GameControllerButton b) { return button(SDL_CONTROLLERBUTTONUP, b); };
    const SDL_GameControllerButton select = SDL_CONTROLLER_BUTTON_BACK, dpad = SDL_CONTROLLER_BUTTON_DPAD_DOWN;
    const PadAction& drop = kPadActions[kPadDropWeapon];
    const auto is_drop = [&](const std::vector<KeyEvent>& k) {
        return k.size() == 4 && k[0].scancode == kScCtrl && k[0].pressed && k[1].scancode == drop.scancode &&
               k[1].pressed && k[1].ctrl() && k[2].scancode == drop.scancode && !k[2].pressed &&
               k[3].scancode == kScCtrl && !k[3].pressed && !k[3].ctrl();
    };
    const auto is_key = [](const std::vector<KeyEvent>& k, int action, bool pressed) {
        return k.size() == 1 && k[0].scancode == kPadActions[action].scancode && k[0].pressed == pressed;
    };
    const auto is_tap = [](const std::vector<KeyEvent>& k, int action) {
        return k.size() == 2 && k[0].scancode == kPadActions[action].scancode && k[0].pressed && !k[0].ctrl() &&
               k[1].scancode == k[0].scancode && !k[1].pressed;
    };
    const PadSettings defaults;
    Gamepad pad;
    pad.set_settings(&defaults);
    // Whichever is let go first: neither the flashlight nor the medical kit.
    for (bool select_first : {true, false}) {
        pad.feed(down(select));
        CHECK(pad.take_keys().empty());
        pad.feed(down(dpad));
        CHECK(is_drop(pad.take_keys()));
        pad.feed(up(select_first ? select : dpad));
        pad.feed(up(select_first ? dpad : select));
        CHECK(pad.take_keys().empty());
    }
    // Twice in a row, Select kept down.
    pad.feed(down(select));
    for (int i = 0; i < 2; ++i) {
        pad.feed(down(dpad));
        CHECK(is_drop(pad.take_keys()));
        pad.feed(up(dpad));
        CHECK(pad.take_keys().empty());
    }
    pad.feed(up(select));
    CHECK(pad.take_keys().empty());
    // Each alone keeps its action: the flashlight at the release, the medical kit.
    pad.feed(down(select));
    CHECK(pad.take_keys().empty());
    pad.feed(up(select));
    CHECK(is_tap(pad.take_keys(), kPadFlashlight));
    pad.feed(down(dpad));
    CHECK(is_key(pad.take_keys(), kPadMedkit, true));
    // The d-pad first, Select after: not the combination.
    pad.feed(down(select));
    pad.feed(up(dpad));
    CHECK(is_key(pad.take_keys(), kPadMedkit, false));
    pad.feed(up(select));
    pad.take_keys();
    // In a menu: no combination, and a menu opened while Select is down does not get its key.
    pad.feed(down(select));
    pad.set_menu(true);
    pad.feed(down(dpad));
    auto keys = pad.take_keys();
    CHECK(keys.size() == 1 && keys[0].scancode == 0x50 && keys[0].pressed);
    pad.feed(up(dpad));
    pad.feed(up(select));
    keys = pad.take_keys();
    CHECK(keys.size() == 1 && keys[0].scancode == 0x50 && !keys[0].pressed);
    pad.set_menu(false);
    // The other d-pad directions and a button that starts nothing are not delayed.
    pad.feed(down(select));
    pad.feed(down(SDL_CONTROLLER_BUTTON_DPAD_UP));
    CHECK(is_key(pad.take_keys(), kPadUseItem, true));
    pad.feed(up(SDL_CONTROLLER_BUTTON_DPAD_UP));
    pad.feed(up(select));
    pad.take_keys();
    pad.feed(down(SDL_CONTROLLER_BUTTON_Y));
    CHECK(is_key(pad.take_keys(), kPadNextWeapon, true));
    pad.feed(up(SDL_CONTROLLER_BUTTON_Y));
    pad.take_keys();
    // An action that is held (Fire), or a jump, on Select goes down at once.
    for (int action : {kPadFire, kPadJump}) {
        PadSettings held = defaults;
        held.assign(kPadBack, action);
        pad.set_settings(&held);
        pad.feed(down(select));
        CHECK(is_key(pad.take_keys(), action, true));
        pad.feed(up(select));
        CHECK(is_key(pad.take_keys(), action, false));
        pad.set_settings(&defaults);
    }

    // Any action, any inputs. LB + RT: fire is held as long as the trigger.
    PadSettings mine = defaults;
    mine.assign({kPadRightTrigger, kPadLeftBumper}, kPadFire);
    mine.assign(kPadLeftBumper, kPadMedkit);
    mine.assign(kPadRightTrigger, kPadNextWeapon);
    // One button starting two combinations; the end on a stick, and on a direction left on its role.
    mine.assign({kPadLeftStickUp, kPadLeftBumper}, kPadFlashlight);
    mine.unbind(kPadPrevItem);
    CHECK(mine.buttons[kPadDpadLeft] == kPadDefaultRole);
    mine.assign({kPadDpadLeft, kPadLeftBumper}, kPadCrouch);
    // And one on the right bumper, which the roll combination delays too.
    mine.assign({kPadX, kPadRightBumper}, kPadDetonate);
    pad.set_settings(&mine);
    pad.feed(down(SDL_CONTROLLER_BUTTON_LEFTSHOULDER));
    CHECK(pad.take_keys().empty());
    pad.feed(axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT, 20000));
    CHECK(is_key(pad.take_keys(), kPadFire, true) && pad.fire_partial());
    pad.feed(axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT, 32767));
    CHECK(!pad.fire_partial());
    pad.feed(up(SDL_CONTROLLER_BUTTON_LEFTSHOULDER));
    CHECK(pad.take_keys().empty());
    pad.feed(axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT, 0));
    CHECK(is_key(pad.take_keys(), kPadFire, false));
    pad.feed(axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT, 32767));
    CHECK(is_key(pad.take_keys(), kPadNextWeapon, true));
    pad.feed(axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT, 0));
    pad.take_keys();
    pad.feed(down(SDL_CONTROLLER_BUTTON_LEFTSHOULDER));
    for (int y : {-20000, -30000, -20000}) pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTY, y));
    CHECK(is_key(pad.take_keys(), kPadFlashlight, true));
    pad.feed(axis(SDL_CONTROLLER_AXIS_LEFTY, 0));
    CHECK(is_key(pad.take_keys(), kPadFlashlight, false));
    pad.feed(down(SDL_CONTROLLER_BUTTON_DPAD_LEFT));  // no left arrow with it
    keys = pad.take_keys();
    CHECK(keys.size() == 2 && keys[0].scancode == kScCtrl && keys[1].scancode == 0x50 && keys[1].ctrl());
    pad.set_menu(true);  // nor in a menu opened meanwhile
    CHECK(pad.take_keys().empty());
    pad.set_menu(false);
    pad.feed(up(SDL_CONTROLLER_BUTTON_DPAD_LEFT));
    keys = pad.take_keys();
    CHECK(keys.size() == 2 && !keys[0].pressed && !keys[1].pressed && !keys[1].ctrl());
    pad.feed(up(SDL_CONTROLLER_BUTTON_LEFTSHOULDER));
    CHECK(pad.take_keys().empty());
    pad.feed(down(SDL_CONTROLLER_BUTTON_DPAD_LEFT));  // alone it is the arrow again
    keys = pad.take_keys();
    CHECK(keys.size() == 1 && keys[0].scancode == 0x4B && keys[0].pressed);
    pad.feed(up(SDL_CONTROLLER_BUTTON_DPAD_LEFT));
    pad.take_keys();
    pad.set_directional(true);
    pad.set_roll_combo(true);
    pad.feed(down(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER));
    CHECK(pad.roll_mode_held() && pad.take_keys().empty());
    pad.feed(down(SDL_CONTROLLER_BUTTON_X));
    CHECK(is_key(pad.take_keys(), kPadDetonate, true));
    pad.feed(up(SDL_CONTROLLER_BUTTON_X));
    CHECK(is_key(pad.take_keys(), kPadDetonate, false));
    pad.feed(up(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER));
    CHECK(!pad.roll_mode_held() && pad.take_keys().empty());
    pad.feed(down(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER));  // alone: its roll
    pad.feed(up(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER));
    CHECK(pad.take_keys().size() == 4);
    pad.set_directional(false);

    // Capture: a button counts at its release, or with the input pressed while it is held.
    pad.set_capture(true);
    pad.feed(down(select));
    CHECK(pad.take_captured().empty());
    pad.feed(down(dpad));
    pad.feed(up(dpad));
    pad.feed(up(select));
    auto got = pad.take_captured();
    CHECK(got.size() == 1 && got[0] == (PadInput{kPadDpadDown, kPadBack}));
    pad.feed(down(dpad));  // a direction at once
    got = pad.take_captured();
    CHECK(got.size() == 1 && got[0] == kPadDpadDown);
    pad.feed(up(dpad));
    pad.feed(down(select));
    pad.set_capture(false);  // cancelled with the button down
    pad.feed(up(select));
    CHECK(pad.take_captured().empty() && pad.take_keys().empty());
}

int main() {
    SDL_SetMainReady();
    test_scancodes();
    test_keys();
    test_real_shift();
    test_mouse();
    test_mouse_queue();
    test_gamepad();
    test_gamepad_combos();
    test_gamepad_quit();
    test_gamepad_directional_weapon_out();
    test_gamepad_directional_release();
    test_gamepad_directional_snapback();
    test_gamepad_directional_turn_back();
    test_gamepad_free_movement_turn_back();
    test_gamepad_spider_control();
    test_gamepad_held_roll_mode();
    test_gamepad_gravis();
    test_gamepad_mapping_fixes();
    test_key_remap();
    std::printf(failures ? "%d failure(s)\n" : "all input checks passed\n", failures);
    return failures ? 1 : 0;
}
