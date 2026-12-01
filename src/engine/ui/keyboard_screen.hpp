#pragma once
// The keyboard and mouse screen (port addition, GitHub issue #34; the
// original's keys are fixed), opened from the enhancements window's
// "controles" page. It sets KeySettings (core/key_config.hpp), saved in
// CRUSADER.CFG when the options close.
//
// Look of the controller screen (gamepad_screen.hpp): the screen cleared, a
// red frame, one row per action, 14 pixels apart, the action on the left in
// green, its key or mouse button on the right in the font's red, then
// "par defaut" and "retour". An action left on nothing shows "aucune", or for
// a combination (roll left...) the keys of its parts ("CTRL + FLECHE
// GAUCHE"), which still do it.
//
// Binding: pressing an action's row (a click on its value, Enter) makes the
// screen wait ("APPUYEZ SUR UNE TOUCHE..."): the next key or mouse button
// pressed is bound to the action (the platform layer hands it over with
// key_input(), instead of sending it to the game). The action the input was
// on is unbound. Escape or 10 seconds without a key cancel, so Escape cannot
// be bound. Delete unbinds the focused action.
//
// Keys: up / '8' and down / '2' change row, Enter binds, resets on "par
// defaut" and closes on "retour", Escape closes. Mouse: pressing a row
// focuses it, and binds when on the value.

#include "core/font.hpp"
#include "core/game_config.hpp"
#include "core/surface.hpp"

#include <cstdint>
#include <string>

namespace crusader {

class KeyboardScreen {
public:
    static constexpr int kActionRows = kKeyActionCount;
    static constexpr int kDefaultRow = kActionRows, kBackRow = kActionRows + 1;
    static constexpr int kRows = kActionRows + 2;
    static constexpr int kFont = 14;
    static constexpr std::uint32_t kWaitTicks = 600;  // 10 seconds at 60 Hz

    struct Rect {
        int x0 = 0, y0 = 0, x1 = 0, y1 = 0;  // inclusive
        bool contains(int x, int y) const { return x >= x0 && x <= x1 && y >= y0 && y <= y1; }
    };

    // `focus` is the row, kept by the caller between openings.
    KeyboardScreen(const FontSet& fonts, GameConfig& config, int& focus);

    void draw(Surface8& screen) const;
    // Gump key code (see gump_keys.hpp).
    void key(std::uint16_t code);
    void mouse_down(int x, int y);
    // Timer ticks: the wait for a key times out.
    void update(std::uint32_t ticks);
    // A key or mouse button (an input of key_config.hpp) pressed while waiting().
    void key_input(int input);

    bool closed() const { return closed_; }
    int focus() const { return *focus_; }
    bool waiting() const { return waiting_; }
    // The text of an action's value: its input, or what does it without one.
    std::string value_of(int action) const;
    Rect row_rect(int row) const;
    Rect value_rect(int row) const;

private:
    void activate(int row);  // Enter, or a press on a value

    const FontSet* fonts_;
    GameConfig* config_;
    int* focus_;
    bool closed_ = false;
    bool waiting_ = false;
    std::uint32_t now_ = 0;
    std::uint32_t wait_start_ = 0;
};

}  // namespace crusader
