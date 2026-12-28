#pragma once
// CRUSADER.CFG, "key=value" lines: read at start-up (1020:0000) and written
// back by config_save (1020:0C7F) when the options screen closes.
//
// Port addition: the defaults below are the original's and the port's first
// ones. A file without any key of the enhancements window (a fresh install, or
// the original game's file) instead gets the settings the port's author plays
// with (set_fresh_install_defaults: the camera, controls, marks, lighting...);
// these keys are then always written, "false" included, so that a file the
// port wrote keeps what the player switched off.
//
// Only the keys of the options screen, the subtitles and "noweasel" are
// decoded here; the others (sound card, CD letter, mouse buttons...) are kept
// as they are. Defaults are the data segment's initial values, used when a
// key is missing.
//
// The original rewrites the whole file from its globals, with lines ending in
// "\n\r"; the port replaces the lines of the keys it knows, keeps the other
// lines and their order, and ends lines with "\r\n" like the installer.

#include "core/key_config.hpp"
#include "core/pad_config.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace crusader {

class GameConfig {
public:
    int sound_volume = 0x40;   // "soundvolume" (DS:464B), 0..0x40
    int music_volume = 0x20;   // "musicvolume" (DS:464D)
    bool filter = true;        // "filter" (DS:464F): the mixer's oversampling
    int animation = 0;         // "animation" (DS:0636): 0 shows the animations
    int frameskip = 0;         // "frameskip" (DS:2887): 0, or 3 for one frame in two
    bool limit_blasts = false; // "limitblasts" (DS:2888)
    int mouse_speed = 2;       // "mousespeed" (DS:6001), 0..3
    bool big_video = false;    // "bigvideo" (DS:68CE: mode 0x13 / 8 when big, else 0x101 / 0)
    bool subtitles = false;    // "subtitles" (DS:0179): the cutscenes' subtitles
    bool no_weasel = false;    // "noweasel" (DS:0178): no movies in Weasel's shop
    // Port addition, written only when set: "frontroll", Crusader: No Regret's
    // front roll (Ctrl + Up). Offered by the No Regret page of the
    // enhancements window, only when No Regret's data is found (GitHub issue
    // #25, engine/world/no_regret_moves.hpp).
    bool front_roll = false;
    // Port addition, written only when set: "crouchedsteps", Crusader: No
    // Regret's crouched steps (kneeling, Alt + arrows). Same data requirement
    // as "frontroll".
    bool crouched_steps = false;
    // "voxelsilencer" enables the locally generated Silencer library.
    bool voxel_silencer = false;
    bool analogue_movement = false;
    bool voxel_library_available = false;  // session state, never stored
    // Session state, never stored: while the library is generated (the option
    // switched on without one, game/voxel_generator.hpp), how far it is, 0..1,
    // else -1; and whether the last generation failed.
    float voxel_generation = -1;
    bool voxel_generation_failed = false;
    // Port addition, kept as written (the port never writes it): "noregret",
    // the No Regret install folder or CD image to take the moves from, before
    // the "noregret" folders (core/no_regret.hpp).
    std::string no_regret_path;
    // Port addition, written only when set: "followplayer", the camera keeps
    // the controlled NPC at the centre of the screen.
    bool follow_player = false;
    // Port addition, written only when set: "directionalmove", the controller's
    // left stick walks the NPC in the direction it points (the keypad's screen
    // directions) instead of the original's tank controls.
    bool directional_move = false;
    // Port addition, written only when set: "directionalaim", the right stick
    // puts the crosshair in the direction it points.
    bool directional_aim = false;
    // Port addition, written when switched off: "drawonaim", pushing the
    // directional aim stick draws the weapon when it is holstered, without the
    // fire key first.
    bool draw_on_aim = true;
    // Port addition, written only when set: "preciseaim", the controlled NPC's
    // shots only lock on a target they can reach (a line of fire from the
    // muzzle), so an enemy one floor up or down, behind the slab, no longer
    // takes the shot from the one in sight; the target marker then always
    // shows the target the shot goes to.
    bool precise_aim = false;
    // Port addition, written only when set: "advancedai", the enemies find
    // their way to the player and hunt him where they last saw him, instead of
    // walking straight at him wherever he is, take cover, kneel and step
    // aside between two bursts, and fall back when wounded
    // (engine/world/hunt.hpp, enemy_moves.hpp).
    bool advanced_ai = false;
    // Port addition, written only when set: "fireonmove", the player fires
    // while he walks or steps aside, not running, instead of only standing
    // or kneeling still (engine/world/moving_fire.hpp).
    bool fire_on_move = false;
    // Port addition, written only when set: "instantquicksave", the quick save
    // (F5) and the quick loads (F4, F6) act at once, without the question
    // before nor the notice after.
    bool instant_quick_save = false;
    // Port addition, written only when set: "keycarddisplay", a box of the
    // keycards owned by the status bar (engine/ui/status_bar.hpp; issue #73).
    bool keycard_display = false;
    // Port addition, written only when set: "realisticreach", the player does
    // not use, search nor pick up what is behind a wall or a window
    // (engine/world/reach.hpp).
    bool realistic_reach = false;
    // Port addition, written when switched off: "nativeresolution", the view
    // takes the whole screen (more scenery around the camera) instead of the
    // original 640 x 480.
    bool native_resolution = true;
    // Port addition (Android), written only when set: "widescreen169", original
    // 480p vertical height in strict 16:9 widescreen (854 x 480).
    bool widescreen_16_9 = false;
    // Port addition, written when switched off: "autosave", the game saves
    // itself (slot Game::kAutoSave) at the key moments of a mission.
    bool autosave = true;
    // Port addition, written only when set: "togglerun", the Shift key switches
    // running on and off at each press instead of running while it is held.
    bool toggle_run = false;
    // Port addition, written only when set: "impactmarks", shots leave marks
    // on the scenery they hit (holes, burns, scorches; damage_marks.hpp).
    bool impact_marks = false;
    // Port addition, written only when set: "bloodmarks", the wounded bleed
    // on the scenery (damage_marks.hpp).
    bool blood_marks = false;
    // Port addition, written only when set: "goremode", with the blood, much
    // more of it (DamageMarks::bleed).
    bool gore_mode = false;
    // Port addition, written only when set: "casings", firearms eject
    // casings that stay on the floor (casings.hpp).
    bool casings = false;
    // Port addition, written only when set: "barrelleaks", the explosive
    // barrels take more bullets, each pierces them, their fuel runs out into a
    // pool that catches fire when they blow up and burns whoever stands in it
    // (barrel_leaks.hpp).
    bool barrel_leaks = false;
    // Port addition: "debris", what breaks bursts into pieces that fly, bounce
    // and scatter on the floor, which blasts blow about: a glass wall's
    // debris fly the way the shot that broke it went (glass_debris.hpp), the
    // rest of the scenery bursts into pieces of what it was made of and held
    // (scenery_debris.hpp). Files written before read "glassdebris" and
    // "scenerydebris", the two options it gathers: on when either was.
    bool debris = false;
    // Port addition, written only when set: "smoothfalls", the player falls at
    // once and at every tick (engine/world/gravity.hpp).
    bool smooth_falls = false;
    // Port addition, written only when set: "lasersight", a beam from the
    // muzzle shows where the next shot goes in the aiming mode, locking on
    // the target it would take (laser_sight.hpp).
    bool laser_sight = false;
    // Port addition, written only when not red: "lasercolor", the laser
    // sight's colour: red (0, the default), green (1) or blue (2).
    int laser_colour = 0;
    // Port addition, a cheat written only when set: "remainsloot", an enemy
    // burnt, melted, electrocuted or blown apart drops beside its remains the
    // loot its body would have held (death_loot.hpp); the original destroys it.
    bool remains_loot = false;
    // Port addition, written only when set: "language", the language picked
    // (language.hpp): the name of a folder of the languages folder, in lower
    // case ("fr", "en", "pt-br"...); empty for AUTO (the data's).
    std::string language;
    // Port addition, written only when set: "fixoriginalbugs", bugs of the
    // original game's scripts and data that can block a mission are corrected
    // (enhancements.md, "Original game bug fixes"). Off, the port plays them as
    // the original does.
    bool fix_original_bugs = false;
    // Port addition, written when not 0: "viewzoom", the largest pixel size of
    // the native view, in hundredths of a screen pixel per game pixel (100 = x1,
    // 150 = x1.5, 200 = x2...); written as "1", "1.5", "2". 0 takes the biggest
    // whole multiple that fits the window, 100 gives the finest picture. A
    // fractional size stretches unevenly (some game pixels are wider), but fits
    // windows that are not a whole multiple of 640 x 480 (1360 x 768...).
    int view_zoom_pct = 0;
    // Port addition, written only when set: "smoothscaling", the picture is
    // stretched to the window with bilinear filtering (soft, as DOSBox's
    // "output=opengl") instead of keeping sharp pixels. Only visible when the
    // game pixels are bigger than the screen's (zoom above x1, or the 640 x 480
    // view in a bigger window).
    bool smooth_scaling = false;
    // Port addition, written only when set: "framelimit", the most frames a
    // second the game shows; 0, no limit: the screen's refresh rate (vertical
    // sync). 60 is the rate of the game's ticks (Kernel::kTicksPerSecond):
    // each tick is shown once, and a variable refresh rate screen (G-SYNC,
    // FreeSync) then runs at 60 Hz, every step of the game shown as long
    // (issue #59). On a fixed-rate screen it changes nothing but the work done.
    int frame_limit = 0;
    // Port addition, written only when set: "lighting", the world is lit in
    // 3D (engine/world/lighting.hpp): lamps, screens, flashes and explosions
    // light the scene around them, with shadows.
    bool lighting = false;
    // Port addition, written when not medium: "lightingquality", how much
    // work the 3D lighting does (LightingQuality): 0 "low" (old GPUs: the
    // shadows at half resolution, the smoke coarser), 1 "medium", 2 "high"
    // (smoother shadows, the lamps' soft too, finer smoke).
    int lighting_quality = 1;
    // Port addition, written when off: "volumetricsmoke", with the 3D
    // lighting, explosions and shots leave smoke and liquids steam, volumes
    // lit by the scene.
    bool volumetric_smoke = true;
    // Port addition, written when off: "flashlight", with the 3D lighting,
    // the Silencer carries a lamp that lights in front of him. L (or the
    // controller's FLASHLIGHT action) switches it in play.
    bool flashlight = true;
    // Port addition, written when off: "ceilinglights", with the 3D
    // lighting, lamps under the rooms' ceilings light them
    // (engine/world/ceiling_lights.hpp).
    bool ceiling_lights = true;
    // Port addition, written when not 85: "ambientlight", with the 3D
    // lighting, the light the scene keeps where no lamp reaches, in percent
    // (0: only the lamps light it, 100: the scene is not darkened at all).
    int ambient_light = 85;
    // Port addition, written once answered: "checkupdates", the game looks
    // online for a newer version of the port (news.hpp). -1 (no key) asks
    // the player on the main menu, then 1 or 0.
    int check_updates = -1;
    // Port addition, written once answered: "checknews", the game fetches
    // the port's news (news.hpp), as check_updates. The main menu's question
    // answers both; a file written before has only "checkupdates", which
    // answered both then.
    int check_news = -1;
    // Port addition, written only when off: "christmas", the Christmas mode
    // from 24 to 31 December (christmas_hat.hpp: the main menu's hat;
    // christmas_rockets.hpp: the rockets as baubles bursting into fireworks;
    // No Regret's Christmas music). Off, those days are like any other.
    bool christmas = true;
    // Port addition, written only when off: "minigun", the MG-6 minigun and
    // its belts (minigun.hpp) are sold by Weasel and given by the F10 cheat.
    bool minigun = true;
    // Port addition, written only when off: "railgun", the RG-1 rail gun
    // (railgun.hpp) is sold by Weasel and given by the F10 cheat.
    bool railgun = true;
    // Port addition, written when not 0: "newsread", the old way to tell the
    // news read, the date of the newest one (UTC seconds); the ones before it
    // are read. Not written any more by the game: it hid a second news of the
    // same day.
    std::int64_t news_read = 0;
    // Port addition, written when not empty: "newsseen", the ids (hex, comma
    // separated) of the news the player saw (news.hpp); the others are
    // counted on the main menu's news button. The last 64 are kept.
    std::vector<std::uint32_t> news_seen;
    // Port addition, written only when set: "fullscreen", the window was in
    // desktop fullscreen when the player last switched it (Alt+Enter), so the
    // game starts that way again (issue #40). Not an enhancements key: a file
    // with only it still gets the fresh install's settings.
    bool fullscreen = false;
    // Port addition, written when changed: controller rumble and its strength
    // (0..100 percent).
    bool vibration = true;
    int vibration_intensity = 100;
    // Not saved: the biggest pixel size the window allows, in hundredths (set
    // by the platform layer), where the zoom choices stop.
    int view_zoom_limit_pct = 400;
    // The zoom choices after `current` (0 = auto, then x1, x1.5, x2, x3, x4),
    // the ones above `limit_pct` left out; back to 0 (auto) after the last.
    static int next_view_zoom(int current_pct, int limit_pct);
    // Port addition, written only when changed: "padmap" (comma-separated
    // action numbers, see PadButton), "padcombos" (comma-separated
    // action:held+pressed, or "none"), "padaim" and "paddeadzone".
    PadSettings pad;
    // Port addition (issue #34), written only when changed: "keymap" (comma-
    // separated inputs, in the order of KeyActionId).
    KeySettings keys;

    // A missing or unreadable file gives the defaults.
    static GameConfig load(const std::filesystem::path& path);
    static GameConfig parse(std::string_view text);

    // Port addition (F3, Game::toggle_original_view): these settings with
    // every enhancement of the port off, the original game's: controls,
    // camera, view (640 x 480, sharp pixels), effects, lighting, autosave,
    // fixes, cheats, No Regret's moves, Christmas mode. What the original
    // has too (volumes, subtitles...) and what is not part of the game
    // (bindings, controller, language, news, window) is kept.
    GameConfig without_enhancements() const;
    // Not written: the file had no key of the enhancements window (a fresh
    // install, set_fresh_install_defaults). The game then asks the player
    // once which game to play (Game::enable_edition_choice).
    bool fresh_install() const { return fresh_install_; }

    std::string text() const;
    // Throws std::runtime_error when the file cannot be written.
    void save(const std::filesystem::path& path) const;

private:
    void set_fresh_install_defaults();
    void set(std::string_view key, const std::string& value);
    void erase(std::string_view key);

    std::vector<std::string> lines_;  // as read, without line ends
    bool fresh_install_ = false;
};

}  // namespace crusader
