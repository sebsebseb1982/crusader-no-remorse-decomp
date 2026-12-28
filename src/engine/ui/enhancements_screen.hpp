#pragma once
// The enhancements window (port addition, the original has nothing like it),
// opened from the options screen's "ameliorations" button (a "+" icon and its
// name). It gathers what the port adds to the original options, on six or
// seven pages listed by its first one:
// - "controles": the keyboard and mouse screen (keyboard_screen.hpp), the
//   controller screen (gamepad_screen.hpp), the
//   "mode directionnel" toggle (GameConfig::directional_move): the left stick
//   walks the NPC where it points instead of the tank controls, "visee
//   directionnelle" (GameConfig::directional_aim): the right stick puts the
//   crosshair where it points, "degaine en visant" (GameConfig::draw_on_aim):
//   pushing that stick draws the weapon, "visee precise"
//   (GameConfig::precise_aim): shots only lock on a target they can reach,
//   "course permanente" (GameConfig::toggle_run), and controller vibration
//   (GameConfig::vibration / vibration_intensity);
// - "affichage": "resolution native" (GameConfig::native_resolution): the
//   view fills the screen, "zoom" (GameConfig::view_zoom): auto, then pixels
//   of 1 to 4 screen pixels, "lissage" (GameConfig::smooth_scaling):
//   bilinear filtering, "images par seconde" (GameConfig::frame_limit):
//   max (the screen's rate) or 60 (one frame a tick, for G-SYNC /
//   FreeSync screens), and "suivi camera" (GameConfig::follow_player): the
//   controlled NPC stays at the centre of the screen, then the 3D lighting
//   and its options, "qualite eclairage" (GameConfig::lighting_quality:
//   basse, moyenne, haute) among them;
// - "effets": "impacts" (GameConfig::impact_marks): shots mark the scenery,
//   "sang" (GameConfig::blood_marks, gore_mode): off, the wounded
//   bleed on it, or "gore": much more, and "douilles" (GameConfig::casings):
//   firearms eject casings that stay on the floor (casings.hpp), and
//   "fuites des barils" (GameConfig::barrel_leaks): the explosive barrels
//   take more bullets, each pierces them, their fuel runs out into a pool
//   that catches fire when they blow up and burns whoever stands in it
//   (barrel_leaks.hpp), and "debris" (GameConfig::debris): a glass wall's
//   debris fly the way the shot that broke it went (glass_debris.hpp), the
//   rest of the scenery that breaks bursts into pieces of what it was made
//   of and held (scenery_debris.hpp), and blasts blow them about, and
//   "chutes fluides" (GameConfig::smooth_falls): the player falls at once and
//   at every tick (gravity.hpp);
// - "jeu": "sauvegarde auto" (GameConfig::autosave): the game saves itself at
//   the key moments of a mission, "sauveg. directe"
//   (GameConfig::instant_quick_save): F4, F5 and F6 without their question
//   nor their notice, "ia avancee" (GameConfig::advanced_ai):
//   the enemies hunt the player (hunt.hpp), "tir en mouvement"
//   (GameConfig::fire_on_move): the player fires while he walks
//   (moving_fire.hpp), "portee realiste" (GameConfig::realistic_reach):
//   nothing is used through a wall (reach.hpp), "voir les passes"
//   (GameConfig::keycard_display): the keycards owned, by the status bar
//   (status_bar.hpp), "correctifs original"
//   (GameConfig::fix_original_bugs): bugs of the original game's scripts are
//   corrected, and "langue" (GameConfig::language): the
//   language of the port's texts, auto (the data's), then the others offered
//   (language.hpp), in turn, "mises a jour" (GameConfig::check_updates):
//   the main menu's update notice, and "nouveautes" (GameConfig::
//   check_news): its news (news_screen.hpp);
// - "no regret": the Crusader: No Regret moves (GitHub issue #25), offered
//   only when the player's No Regret data is found (core/no_regret.hpp): the
//   front roll and the crouched steps (GameConfig::front_roll and
//   crouched_steps, engine/world/no_regret_moves.hpp), with their keys under
//   the panel;
// - "bonus": "minigun" (GameConfig::minigun): the MG-6 minigun sold by
//   Weasel and given by F10 (minigun.hpp), "rail gun"
//   (GameConfig::railgun): the RG-1 rail gun, likewise (railgun.hpp), "mode noel"
//   (GameConfig::christmas): the Christmas mode of 24 to 31 December
//   (christmas_hat.hpp), offered only then (set_christmas_option), and
//   "butin des cendres" (GameConfig::remains_loot): an enemy burnt, blown
//   apart or vaporised drops its loot beside its remains (death_loot.hpp).
//
// Look: the screen cleared, a small red framed window (colour 0x57) in the
// middle, the title (the page's name on a page) with the "+" icon in green,
// and one row per entry, "retour" last, outlined as the controller screen's
// rows. Keys: up / '8' and down / '2' change row, Enter opens or toggles,
// Escape (or "retour") goes back from a page to the first one, with the
// page's row focused, and closes the window from the first one. Left / right
// adjust vibration intensity, the lighting quality and the ambient light. Mouse: pressing a row
// focuses and activates it. While the controller or keyboard screen is open it gets every event.

#include "core/font.hpp"
#include "core/no_regret.hpp"
#include "core/game_config.hpp"
#include "core/surface.hpp"
#include "engine/ui/gamepad_screen.hpp"
#include "engine/ui/keyboard_screen.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>

namespace crusader {

// A frame with its corners cut like the original buttons', filled with `fill`
// (a palette index) unless it is negative.
void draw_rounded_box(Surface8& screen, int x0, int y0, int x1, int y1, int fill, std::uint8_t colour);

// `text` in font `font`, every pixel of it in palette index `tint`; (x, y)
// is the pen position (glyphs hang from their baseline).
void print_tinted(Surface8& screen, const FontSet& fonts, int font, int x, int y, const std::string& text, int tint);

// A "+" in a square frame of `size` pixels, top-left at (x, y).
void draw_plus_icon(Surface8& screen, int x, int y, int size, std::uint8_t colour);

class EnhancementsScreen {
public:
    enum class Page { Main, Controls, Display, Effects, Game, Bonus, NoRegret };
    enum class Entry {
        // The first page: one row per page.
        Controls, Display, Effects, Game, Bonus, NoRegret,
        // Controls.
        Keyboard, Pad, Directional, Aim, Draw, PreciseAim, Run, Vibration, VibrationIntensity,
        // Display.
        Native, Zoom, Smooth, FrameRate, Follow, Lighting, LightingQuality, Smoke, Flashlight, CeilingLights, Ambient,
        // Effects.
        Impact, Blood, Casings, BarrelLeaks, Debris, SmoothFalls, LaserSight, LaserColour,
        // Game.
        Autosave, InstantQuickSave, AdvancedAi, FireOnMove, RealisticReach, Keycards, FixBugs, Language, Updates, News,
        VoxelSilencer, AnalogueMovement,
        // Bonus.
        Minigun, Railgun, Christmas, RemainsLoot,
        // No Regret (only offered when No Regret's data is found).
        FrontRoll, CrouchedSteps,
        // Last on every page.
        Back,
    };
    static constexpr int kFont = 14;

    struct Rect {
        int x0 = 0, y0 = 0, x1 = 0, y1 = 0;  // inclusive
        bool contains(int x, int y) const { return x >= x0 && x <= x1 && y >= y0 && y <= y1; }
    };

    // `pad_focus` is the controller screen's row, kept by the caller.
    EnhancementsScreen(const FontSet& fonts, GameConfig& config, int& pad_focus,
                       std::function<void()> vibration_preview = {});

    void draw(Surface8& screen) const;
    void key(std::uint16_t code);
    void mouse_down(int x, int y);
    void update(std::uint32_t ticks);
    bool waiting() const { return pad_ && pad_->waiting(); }
    void pad_button(PadInput input) {
        if (pad_) pad_->pad_button(input);
    }
    // The keyboard screen waits for a key or a mouse button to bind.
    bool waiting_for_key() const { return keys_ && keys_->waiting(); }
    void key_input(int input) {
        if (keys_) keys_->key_input(input);
    }

    bool closed() const { return closed_; }
    Page page() const { return page_; }
    int focus() const { return focus_; }
    // The rows of the page shown, top to bottom.
    std::span<const Entry> entries() const;
    // The row of `entry` on the page shown, -1 when it is not there.
    int row_of(Entry entry) const;
    // Whether `entry` is greyed and does nothing: the 3D lighting's options
    // (quality, smoke, flashlight, ceiling lights, ambient light) while it is off.
    bool inactive(Entry entry) const;
    const GamepadScreen* gamepad() const { return pad_.get(); }
    const KeyboardScreen* keyboard() const { return keys_.get(); }
    Rect row_rect(int row) const;
    // The name of an option's row (left of its value), or of a row that
    // opens something (centred), in the language in use.
    static std::string option_name(Entry entry);
    // Offers the third 16:9 (854 x 480) state on Native Resolution (Android).
    static void set_widescreen_option(bool on);
    static bool widescreen_option();
    // Offers CHRISTMAS MODE on the BONUS page: only from 24 to 31 December
    // (is_christmas) or with --christmas, when it changes something.
    static void set_christmas_option(bool on);
    static bool christmas_option();

private:
    void activate(int row);
    void open(Page page);
    void back();

    const FontSet* fonts_;
    GameConfig* config_;
    int* pad_focus_;
    std::function<void()> vibration_preview_;
    Page page_ = Page::Main;
    int focus_ = 0;
    bool closed_ = false;
    std::unique_ptr<GamepadScreen> pad_;
    int keys_focus_ = 0;
    std::unique_ptr<KeyboardScreen> keys_;
    static bool widescreen_option_;
    static bool christmas_option_;
};

}  // namespace crusader
