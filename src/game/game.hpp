#pragma once
// The running game, without platform code: data, world, process kernel and
// usecode machine (what CRUSYS.C sets up before entering the main loop).
//
// The original main loop (KERNEL.C 31CF, called from the entry point at
// 1048:0079 with a period of 0) runs kernel slices back to back; time comes
// from the 60 Hz system timer and the timed processes, and the display is a
// process too. Here the platform layer calls update() with the real elapsed
// time, then render(), once per presented frame.

#include "core/anim_dat.hpp"
#include "core/data_files.hpp"
#include "core/game_config.hpp"
#include "core/news.hpp"
#include "core/self_update.hpp"
#include "core/dtable.hpp"
#include "core/font.hpp"
#include "core/xform.hpp"
#include "core/flex.hpp"
#include "core/palette.hpp"
#include "core/surface.hpp"
#include "core/trig.hpp"
#include "core/typeflags.hpp"
#include "engine/audio/audio.hpp"
#include "engine/input/keyboard.hpp"
#include "engine/input/mouse_queue.hpp"
#include "engine/kernel.hpp"
#include "engine/ui/help_screen.hpp"
#include "engine/ui/main_menu.hpp"
#include "engine/ui/message_gump.hpp"
#include "engine/ui/modal_gump.hpp"
#include "engine/ui/movie_player.hpp"
#include "engine/ui/mouse_cursor.hpp"
#include "engine/ui/pickup_area.hpp"
#include "engine/ui/status_bar.hpp"
#include "engine/usecode/uc_machine.hpp"
#include "engine/usecode/usecode_file.hpp"
#include "engine/world/avatar_mover.hpp"
#include "engine/world/combat_control.hpp"
#include "core/weapon_overlay.hpp"
#include "editor/generator/manifest.hpp"
#include "engine/world/barrel_leaks.hpp"
#include "engine/world/glass_debris.hpp"
#include "engine/world/scenery_debris.hpp"
#include "engine/world/christmas_rockets.hpp"
#include "engine/world/christmas_snow.hpp"
#include "engine/world/christmas_trees.hpp"
#include "engine/world/laser_sight.hpp"
#include "engine/world/casings.hpp"
#include "engine/world/damage_marks.hpp"
#include "engine/world/lighting.hpp"
#include "engine/world/minigun.hpp"
#include "engine/world/rail_beam.hpp"
#include "engine/world/railgun.hpp"
#include "engine/world/enemy_moves.hpp"
#include "engine/world/no_regret_moves.hpp"
#include "engine/world/render.hpp"
#include "engine/world/world.hpp"
#include "engine/world/world_mouse.hpp"
#include "game/voxel_generator.hpp"
#include "game/voxel_silencer.hpp"

#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <set>
#include <vector>

namespace crusader::editor::gen {
struct GameData;  // editor/generator/campaign.hpp
}

namespace crusader {

// A data file of the game: the mod folder's copy when there is one (the
// level editor writes STATIC/FIXED.DAT, STATIC/GLOB.FLX... there), else the
// data folder's.
// @orig none: mod folders are a port addition
std::filesystem::path game_file(const std::filesystem::path& data, const std::filesystem::path& mod,
                                const std::string& relative);

// Port addition: what is drawn over a frame's true-colour picture (the
// laser sight, the snow, the fireworks), as it was when the frame was
// made (Game::frame_overlays). With the overlapped lighting the lit
// picture comes back from the GPU while the next frame is made: these are
// drawn over it then.
struct FrameOverlays {
    int width = 0, height = 0, view_left = 0, view_top = 0;
    // The world's picture before what comes over it (null: nothing is
    // drawn over the frame), and the final one (nothing is drawn where they
    // differ: status bar, windows, cursor); the game's own until own()
    // copies them.
    const std::uint8_t* world_layer = nullptr;
    const std::uint8_t* final_layer = nullptr;
    Palette palette;  // for a picture not lit
    std::optional<LaserSight> laser;
    bool laser_smoke = false;           // through the lighting's smoke
    std::vector<PuffState> laser_puffs;  // the puffs its beam crosses
    bool christmas = false;
    std::vector<ChristmasSnow::Shown> flakes;
    std::vector<ChristmasRockets::Burst> bursts;
    std::vector<ChristmasRockets::Glitter> glitter;
    std::optional<RailBeams> rails;  // the rail gun's shots and charge

    // Keeps copies of the layers (the game draws its next frame in them).
    void own();
    // Game::render_laser's and render_christmas's work, from this.
    bool draw_laser(std::vector<std::uint32_t>& argb, bool lit) const;
    bool draw_christmas(std::vector<std::uint32_t>& argb, bool ready) const;
    // The rail gun's shots, once `argb` is `ready`.
    bool draw_rails(std::vector<std::uint32_t>& argb, bool ready) const;
    // All of them, over `argb` (the lit picture when `lit`, else made from
    // the final layer): whether `argb` is the picture to show.
    bool draw(std::vector<std::uint32_t>& argb, bool lit) const {
        bool ready = draw_laser(argb, lit) || lit;
        ready = draw_rails(argb, ready) || ready;
        return draw_christmas(argb, ready) || ready;
    }

private:
    std::vector<std::uint8_t> own_world_, own_final_;
    void to_argb(std::vector<std::uint32_t>& argb) const;
};

class Game {
public:
    static constexpr int kScreenWidth = 640;
    static constexpr int kScreenHeight = 480;
    static constexpr int kQuickSave = 13;  // SAVEGAME.13, slot 12 (F4 / F5)
    static constexpr int kAutoSave = 12;   // SAVEGAME.12, port addition (F6): the autosave

    // `saves`: where the saved games are read and written, data/SAVEGAME
    // when empty (the tests use a copy of the original saves). `mod`: a
    // folder made by the level editor; its files replace those of the data
    // (game_file), and its games are saved in mod/SAVEGAME.
    explicit Game(const std::filesystem::path& data, const std::filesystem::path& saves = {},
                  const std::filesystem::path& mod = {});
    Game(const Game&) = delete;
    Game& operator=(const Game&) = delete;

    // Loads SAVEGAME/SAVEGAME.<slot>, puts the camera on the player and shows
    // the status bar (end of GAMEPAL_1028_0000).
    void load_save(int slot);
    // Same, from any file (the tests keep saves under names telling their bug).
    void load_save_file(const std::filesystem::path& path);

    // Game_save (CRUSYS_1058_0115): writes SAVEGAME/SAVEGAME.<slot> under
    // the name of that slot (save_names(), entry 9). Only the entries the
    // port holds are written: 9, 90, 91, the item table and its lists (0,
    // 1), the NPC table (10), the player block (20), the tracked items (50
    // to 52), the usecode globals (60) and the music (70, 71). The sprite
    // manager (30 to 33), the YAMM memory (40, 41) and the kernel's processes
    // (100 and up) are not, so the original cannot load these saves yet.
    void save_game(int slot);
    // CRUSYS_1058_0528: the name of save slot `slot` (1-based), at most 31
    // characters; the save screen sets it before saving.
    void set_save_name(int slot, const std::string& name);
    const LoadScreen::Names& save_names() const { return save_names_; }
    // The end of the save screen (FUN_1008_041a): the name, the disk space
    // check, then save_game.
    void save_named(int slot, const std::string& name);
    // save_game, a failure shown in the message box; false then.
    bool save_or_report(int slot);

    // Port addition (GameConfig::autosave): saves the game in slot kAutoSave
    // and shows the floppy disk for a moment. Does nothing when switched off,
    // in a menu, a screen or a movie, or when the player is not the controlled
    // NPC. It happens when a keycard is picked up, a door opens with one or
    // with a code, a chest opens with a code (the keypad matched), a mission
    // starts and a movie ends; the last two wait until the player may act
    // again (request_autosave).
    void autosave();
    void request_autosave();
    // The floppy disk is on screen.
    bool autosave_icon_shown() const { return autosave_icon_us_ > 0; }

    // Port addition (F3 by default, a before / after): the original game,
    // every enhancement of the port off (GameConfig::without_enhancements):
    // the controls, the camera, the 640 x 480 view with sharp pixels, the
    // precise aim, the leaking barrels, the autosave, the fixes, the cheats,
    // No Regret's moves, the Christmas mode. The picture's enhancements (3D
    // lighting, laser sight, impact and blood marks, casings, glass and
    // scenery debris, the voxel Silencer) are hidden but kept running, so
    // that F3 again shows them as they are. Not saved; the settings
    // (config(), CRUSADER.CFG, the enhancements window) are not changed: the
    // game plays with played_config().
    void toggle_original_view();
    bool original_view() const { return original_view_; }
    // The settings the game plays with: config(), or with F3 the original
    // game's (toggle_original_view).
    const GameConfig& played_config() const { return original_view_ ? original_config_ : config_; }

    // Port only: where the saved games are read and written (data/SAVEGAME
    // by default); the slot names are read again from there.
    void set_save_dir(const std::filesystem::path& dir);




    // A new game (GAMEPAL_1028_0000, menu result 0): everything is cleared,
    // the usecode globals come from USECODE/UNKDS.DAT (FLAG_1410_0051), the
    // player is made again (NPC_10f0_000c / 385c: item 1, shape 1, 150 hit
    // points; difficulty 3 unless 1..4), with the datalink (0x4D4, through
    // MainActor::I_addItemCru) and a container (0x598) in his inventory.
    // Then a teleport to egg 0x1E of map 1 (SHAPHAND_1098_011f) loads the
    // first mission when the kernel runs.
    void new_game(int difficulty);
    // Where new_game puts the player: the egg (teleport egg of frame 1 whose
    // quality low byte is `egg`) of a map. The first mission's by default;
    // the level editor starts the map it edits (--map, --egg).
    void set_start(int map, std::uint16_t egg) {
        start_map_ = map;
        start_egg_ = egg;
    }

    // Port addition: Crusader: No Limit, the main menu's "CRUSADER / NO
    // LIMIT" (main_menu.hpp). A level of the procedural generator
    // (docs/GENERATEUR.md) is generated from a random seed into its own mod
    // folder, "gen-SEED" in the No Limit folder ("mods" next to the data
    // folder, as the editor's --generate writes it), its seed in the folder's
    // NOLIMIT.JSON; the game then plays that folder as with --mod (its
    // FIXED.DAT, its SAVEGAME folder for the load and save screens) and a new
    // game starts at the level's arrival egg. The menu's "new game" goes back
    // to the game's own files and saves. False when no level could be made
    // (the game is left as it was).
    bool start_no_limit(int difficulty) { return start_no_limit(difficulty, 1, nullptr); }
    void set_no_limit_dir(const std::filesystem::path& dir) { no_limit_dir_ = dir; }
    MinigunArt& minigun_art() { return minigun_art_; }
    RailgunArt& railgun_art() { return railgun_art_; }
    const RailBeams& rail_beams() const { return rail_beams_; }
    const RailShot& last_rail_shot() const { return last_rail_shot_; }
    // The seed of the next level (tests); 0: a random one.
    void set_no_limit_seed(std::uint32_t seed) { no_limit_next_seed_ = seed; }
    // While a No Limit level is played: its seed and mod folder.
    bool no_limit() const { return no_limit_seed_ != 0; }
    std::uint32_t no_limit_seed() const { return no_limit_seed_; }
    const std::filesystem::path& mod() const { return mod_; }

    // Advances the clock by `elapsed_us` and runs one kernel slice. While the
    // menu is open, only the processes that run at any level do.
    void update(std::uint32_t elapsed_us);

    // Draws the view (the original's screen origin, see World::set_camera),
    // then the status bar, or the menu; then the mouse cursor if shown.
    // `screen` is 640 x 480, or larger for the native resolution: the view then
    // shows more around the camera, and the menus, screens, films and cursor
    // stay 640 x 480 in the middle (see ui_x / ui_y for the mouse).
    void render(Surface8& screen, RenderStats* stats = nullptr);
    // Port addition (GameConfig::lighting): the screen just rendered, with the
    // world lit in 3D, in `argb` (0xAARRGGBB). False when there is nothing to
    // light (option off, cutscene, menu): show `screen` as it is.
    // With `overlap`, on a GPU that can: the frame handed over to it
    // (lit_submitted() true, `argb` not written), its picture to collect
    // from the GPU (LightingGpu::collect) while the next one is made.
    bool render_lit(const Surface8& screen, std::vector<std::uint32_t>& argb, bool overlap = false);
    bool lit_submitted() const { return lighting_ && lighting_->submitted(); }
    // The GPU lost a frame submitted (its collect failed).
    void lighting_gpu_failed() {
        if (lighting_) lighting_->gpu_failed();
    }
    // What render_laser and render_christmas would draw over the frame just
    // made (`lit`: render_lit lit it), to draw later (FrameOverlays::own).
    FrameOverlays frame_overlays(const Surface8& screen, bool lit) const;
    // Port addition (GameConfig::laser_sight): adds the laser sight to the
    // true-colour picture `argb` of `screen` (made from `screen` first when
    // `lit` is false). False when there is nothing to add: show the picture
    // as it was.
    bool render_laser(const Surface8& screen, std::vector<std::uint32_t>& argb, bool lit);
    // Port addition (the Christmas mode, christmas_snow.hpp,
    // christmas_rockets.hpp): adds the falling snow and the fireworks' sparks
    // to `argb` as render_laser adds its beam (`argb` made from `screen`
    // first when `ready` is false). False when there is none.
    bool render_christmas(const Surface8& screen, std::vector<std::uint32_t>& argb, bool ready);
    // The GPU that shades the lighting (null: the processor). Kept by the caller.
    void set_lighting_gpu(LightingGpu* gpu);
    void load_voxel_silencer(const std::filesystem::path& path);
    // @orig none: voxel rendering. Lets the VOXEL SILENCER option generate the
    // library (data/voxels/Silencer.svx) when it has none: in a thread of its
    // own, its progress in GameConfig::voxel_generation. Off by default, so
    // that the tests never start one.
    void allow_voxel_generation() { voxel_generation_allowed_ = true; }
    // @orig none: voxel rendering. Generates the library now (--generate-voxels),
    // its progress on stderr; 0 once written.
    int generate_voxel_library_now();
    // @orig none: voxel rendering option
    bool voxel_mode_enabled() const { return voxel_enabled_; }
    // @orig none: analogue movement option
    bool analogue_movement_enabled() const { return free_movement_; }
    bool roll_combo_available() const;
    void update_roll_input(bool held, std::optional<double> direction);
    // @orig none: voxel renderer diagnostics
    unsigned voxel_draws() const { return voxel_draws_; }
    // @orig none: voxel renderer diagnostics
    unsigned voxel_walk_draws() const { return voxel_walk_draws_; }
    // The 3D lighting (null until first switched on), for the tests.
    const WorldLighting* lighting() const { return lighting_.get(); }
    // Port addition (smoke): the muzzle of the player's weapon as the last
    // render drew it (WPNOVLAY.DAT), on the screen (view pixels) and in the
    // world (usecode units); none when no weapon is drawn.
    struct GunTip {
        int sx, sy;
        World::Point at;
    };
    const std::optional<GunTip>& gun_tip() const { return gun_tip_; }
    // The stance the last render showed the Silencer in while his minigun
    // turned without firing (hold_minigun_pose); 0 when none.
    std::uint16_t minigun_still_action() const { return minigun_pose_.action; }
    const BarrelLeaks& barrel_leaks() const { return barrel_leaks_; }
    const GlassDebris& glass_debris() const { return glass_debris_; }
    const SceneryDebris& scenery_debris() const { return scenery_debris_; }
    DamageMarks& damage_marks() { return damage_marks_; }
    const ChristmasRockets& christmas_rockets() const { return christmas_rockets_; }
    const ChristmasTrees& christmas_trees() const { return christmas_trees_; }
    ChristmasSnow& christmas_snow() { return christmas_snow_; }
    // Where the 640 x 480 area starts in the last rendered screen; the mouse
    // coordinates the game takes are relative to it.
    int ui_x() const { return ui_x_; }
    int ui_y() const { return ui_y_; }

    // Moves the camera by (dx, dy) usecode units at its current height.
    void move_camera(std::int32_t dx, std::int32_t dy);

    // A key went down or up (PC set-1 scancode, E0 prefix, BIOS shift state),
    // as the keyboard interrupt handler sees it.
    void key(std::uint8_t scancode, bool extended, bool pressed, std::uint16_t flags, std::uint8_t ascii = 0);
    const Keyboard& keyboard() const { return keyboard_; }

    // Mouse driver events, in screen coordinates (MouseCtl_on_driver_event);
    // button 1 is the left one, 2 the right one. In play they go through the
    // mouse queue (mouse_queue.hpp) to the game view (world_mouse.hpp);
    // the menus and screens take the left button at once.
    void mouse_move(int x, int y);
    void mouse_button(bool pressed, int x, int y) { mouse_button(1, pressed, x, y); }
    void mouse_button(int button, bool pressed, int x, int y);
    const MouseCursor& cursor() const { return cursor_; }
    // Controller screen (options): it waits for a button press to bind, which
    // the platform gives with pad_button() instead of sending its key.
    bool waiting_for_pad() const;
    void pad_button(PadInput input);
    // Weasel's shop asks a yes / no question: the controller's A sends Y.
    bool asks_yes_no() const;
    // Keyboard screen (options, issue #34): it waits for a key or a mouse
    // button to bind, which the platform gives with key_input() (an input of
    // key_config.hpp) instead of sending it.
    bool waiting_for_key() const;
    void key_input(int input);
    // Installs the platform's rumble handler for gameplay events.
    void set_vibration_handler(std::function<void(std::uint16_t, std::uint16_t, std::uint32_t)> handler) {
        vibration_handler_ = std::move(handler);
    }
    void preview_vibration();
    // In play (no menu, screen, message box or movie), the game view puts the
    // mouse back at (320, 200) after each move: only relative motion counts.
    // Directional aiming: the right stick's direction on the screen (degrees,
    // counter-clockwise from east) while it is pushed, applied by update().
    void set_aim_stick(bool active, double screen_deg) {
        aim_stick_ = active;
        aim_stick_deg_ = screen_deg;
    }
    void set_move_stick(bool active, double screen_deg, std::uint8_t scancode = 0);
    // The fire key comes from a trigger pressed part of the way
    // (Gamepad::fire_partial): the minigun only turns its barrels.
    // @orig none: port-only gamepad (the minigun's partial press)
    void set_fire_partial(bool partial) {
        if (world_) world_->state.fire_partial = partial;
    }
    bool spider_control_active() const;
    void set_free_movement(bool enabled);
    bool mouse_in_play() const { return !modal() && !movie_; }
    // True in play while the controlled NPC has its weapon out. The controller
    // then strafes with the left stick while the right stick aims.
    bool weapon_out() const;
    const WorldMouse& world_mouse() const { return *world_mouse_; }
    ShapeCache& shapes() { return shapes_; }
    ShapeCache& gumps() { return gumps_; }

    // In-game menu (Escape, WORLD_13e8_10c3). Closing it with "quit" sets
    // quit_requested(); with a slot chosen in "load", that game is loaded at
    // the next update (CRUSYS_1058_02f1).
    void open_menu();
    const MainMenu* menu() const { return menu_.get(); }

    // Game::I_playCredits (intrinsic 0x095, 13E8:003F), the end of the game:
    // at the next update the music stops, the credits run, then the movies
    // of the start-up (T01, T02) and the start-up menu, with no game to go
    // back to (see play_end_credits in game.cpp).
    void play_credits() { end_credits_pending_ = true; }

    // Normal launch (Game_start, 1028:0000), with no game given on the
    // command line: the movies T01 and T02, then the start-up menu with no
    // game running ("back" and "save" do nothing), where "new game" and
    // "load" lead into a game.
    void start_up();

    // The engine's message box (message_gump.hpp, the WorldHooks::show_message
    // of the world): the game freezes as for the menu until a key, or a click
    // on "Ok", closes it. Nothing when one is already open.
    void show_message(const std::string& text);
    const MessageGump* message() const { return message_.get(); }

    // A screen opened by a function key of the game view (World_on_key):
    // help, options, load screen, the questions of F4 / F5 / Alt+X and the
    // notice after a quick load; or the computer screen of
    // ComputerGump::I_readComputer and the keypad of KeypadGump::I_showKeypad.
    // The game is frozen while it is open.
    const ModalGump* screen() const { return screen_.get(); }

    // A cutscene (the movie intrinsics, see movie_player.hpp): FLICS/<name>,
    // nothing when it does not exist. The kernel pass ends at once; until the
    // movie is over, update() plays it instead of running the kernel, and
    // render() shows it.
    void play_movie(const std::string& name, MovieKind kind);
    const MoviePlayer* movie() const { return movie_.get(); }

    // ComputerGump::I_readComputer (computer_gump.hpp): the text on the
    // computer screen, in the menu mode, until it is closed. The calling
    // process goes on afterwards. Nothing when a screen is already open.
    void read_computer(const std::string& text);
    // KeypadGump::I_showKeypad (keypad_gump.hpp): the keypad for `code`, in
    // the menu mode, until it is closed; then process `pid` gets its result
    // (-1 cancelled, else the value entered) as the call's result. Nothing
    // (result 0) when a screen is already open.
    void show_keypad(std::int16_t code, Pid pid);
    // WeaselGump::I_showWeaselGump (weasel_gump.hpp): Weasel's shop for
    // `level`, in the menu mode, until it is closed; its movies are played
    // as cutscenes. Nothing when a screen is already open.
    void show_weasel(int level);
    bool quit_requested() const { return quit_; }

    World& world() { return *world_; }
    Kernel& kernel() { return *kernel_; }
    UCMachine& machine() { return *machine_; }
    // Palette on screen (the DAC): GAMEPAL.PAL in play, MISC.PAL in the menu,
    // changed by the palette fades.
    const Palette& palette() const { return world_->state.screen_palette; }
    const AnimDat& animations() const { return anims_; }
    const FontSet& fonts() const { return fonts_; }
    const StatusBar& status_bar() const { return status_bar_; }
    const CombatControl& combat() const { return *combat_; }
    // The sound system, null without SOUND.FLX.
    Audio* audio() { return audio_.get(); }
    // Without an audio device pulling the mixer (tests, runs without a
    // window), update() mixes the time that passed itself, so that sounds
    // end; with `capture`, the samples are kept.
    void set_audio_device(bool attached) { audio_device_ = attached; }
    void capture_sound(bool on) { capture_ = on; }
    const std::vector<std::int16_t>& captured_sound() const { return captured_; }
    // CRUSADER.CFG, read from the data directory at start-up. Closing the
    // options screen writes it to `path` (config_save); nothing is written
    // until a path is given.
    const GameConfig& config() const { return config_; }
    GameConfig& config() { return config_; }
    // Replaces it, the sound settings applied (tests).
    void set_config(GameConfig config);
    // Port addition: the biggest pixel size the window allows, in hundredths
    // (the enhancements window stops there).
    void set_view_zoom_limit(int limit_pct) { config_.view_zoom_limit_pct = limit_pct; }
    void set_config_file(std::filesystem::path path) { config_file_ = std::move(path); }
    // Port addition (issue #40): the window switched to fullscreen or back
    // (Alt+Enter); CRUSADER.CFG keeps it for the next start.
    void remember_fullscreen(bool on);
    // The two lines at the bottom of the main menu: the port's version (from
    // the build; empty hides the line) and the version of the game data
    // detected in CRUSADER.EXE ("CRUSADER:  No Remorse Vx.yy"), with its language.
    void set_port_version(std::string version) { port_version_ = std::move(version); }
    // Port addition, for consoles without a keyboard (--auto-save-names, given
    // by the PortMaster launcher): the save screens propose the date and time
    // as the name (LoadScreen::set_auto_name), confirmed with the pad's A.
    void set_auto_save_names(bool on) { auto_save_names_ = on; }
    // Port addition: the date is 24 to 31 December (is_christmas), set by the
    // program from the clock: the main menu's Silencer wears a Christmas hat
    // until Ctrl+M turns the Christmas mode off (christmas_hat.hpp), and the
    // missions play the Christmas music (Music::set_christmas, kept up to date
    // with the option by update()).
    void set_christmas(bool on) {
        christmas_ = on;
        if (audio_) audio_->music.set_christmas(on && played_config().christmas);
    }
    // The Christmas mode is on: the date (set_christmas), the option on
    // (GameConfig::christmas, the enhancements window's CHRISTMAS MODE) and
    // not turned off by Ctrl+M. The rockets are then Christmas baubles
    // (christmas_rockets.hpp).
    bool christmas_on() const {
        return christmas_ && played_config().christmas && (!audio_ || audio_->music.christmas_allowed());
    }
    // Port addition (core/news.hpp, engine/ui/news_screen.hpp, GitHub issue
    // #36): the game may go online. `fetch` gets the body at a URL
    // (http_get), on a thread of the game's unless `synchronous` (tools);
    // `open_url` opens a page in the browser. Without it (tests, tools) the
    // main menu has no online part. When the player agreed, the latest
    // release (GameConfig::check_updates) and the news (check_news) are
    // fetched at once; until the player has said, the main menu asks.
    using UrlFetch = std::function<std::optional<std::string>(const std::string& url)>;
    void enable_online(UrlFetch fetch, std::function<void(const std::string&)> open_url, bool synchronous = false);
    // Port addition: at the first launch (CRUSADER.CFG without any key of
    // the enhancements window, GameConfig::fresh_install), the main menu
    // asks which game to play, original or enhanced (EditionQuestion), until
    // the player answers. Set by the program only: tests and tools are not
    // asked.
    void enable_edition_choice() { edition_pending_ = config_.fresh_install(); }
    bool edition_pending() const { return edition_pending_; }
    // Port addition (core/self_update.hpp): the newer version can be installed
    // by the game itself, from the main menu when no game is running: the
    // update button then opens the UpdateDialog. `hooks` give the network,
    // `install_dir` is the folder of the executable `exe_name`, `suffix`
    // names this system's archive in the release (platform_archive_suffix(),
    // null: no install). Needs enable_online. `synchronous`: the install
    // runs in the call that starts it (tests).
    void enable_self_update(UpdateHooks hooks, std::filesystem::path install_dir, std::string exe_name,
                            const char* suffix, bool synchronous = false);
    // An install is done: the program must end and start again
    // (quit_requested() is then set too).
    bool restart_requested() const { return restart_; }
    // What was fetched (once arrived).
    const std::optional<ReleaseInfo>& latest_release() const { return latest_release_; }
    const std::vector<NewsItem>& news() const { return news_; }
    // CRUSYS_1050_093D: the "-laurie" argument enables the cheats (DS:08F0),
    // without turning them on (cheats.hpp).
    void enable_cheats() { world_->state.cheats.enabled = true; }
    const std::string& port_version() const { return port_version_; }
    // "" when CRUSADER.EXE is missing or has no version string.
    const std::string& data_version() const { return data_version_; }
    // "FR" or "US", "" when not recognised.
    const std::string& data_language() const { return data_language_; }
    // Frames that fired a weapon (each calls Item::I_fireWeapon).
    int shots_fired() const { return shots_fired_; }

private:
    // The save screens' name proposer (LoadScreen::set_auto_name): the local
    // date and time with set_auto_save_names, else none.
    std::function<std::string()> auto_save_name_function() const;
    void fire_frame(ObjId actor, int muzzle_a, int muzzle_b, int muzzle_z);
    void burn_in_fires();
    void vibrate(std::uint16_t low_frequency, std::uint16_t high_frequency, std::uint32_t duration_ms,
                 bool preview = false);
    void reset_world();
    // The usecode globals (0x42 bytes in this version), the rest cleared.
    void set_globals(std::span<const std::uint8_t> bytes);
    void on_key(const GameKeyEvent& e);
    void close_menu();
    void close_message();
    // World_on_key's function keys and Alt+X: true when `code` opened a screen.
    bool function_key(std::uint16_t code);
    // Port addition: F4 and F6 with GameConfig::instant_quick_save. Nothing
    // without the file.
    void load_at_once(int slot);
    // Runs `screen` as Gump_run_modal does; `closed` gets it once closed.
    void open_screen(std::unique_ptr<ModalGump> screen, std::function<void(const ModalGump&)> closed);
    void close_screen();
    // A question of the game view (13F8:0000) with its sound; `yes` runs when
    // it is answered 1, the menu mode being left otherwise.
    // `caption`, port addition: a text instead of the shape's words.
    void ask(std::uint16_t shape, int sfx, std::function<void()> yes, const std::string& caption = {});
    // The notice (13F8:0383), the menu mode left when it closes.
    void notify(std::uint16_t shape);
    // World_enter_menu_mode / World_leave_menu_mode (13E8:0E7D / 0EF9).
    void enter_menu_mode();
    void leave_menu_mode();
    // The menu, a message box or a screen holds the game.
    bool modal() const { return menu_ || message_ || screen_; }
    void dispatch_mouse();
    // Palette and cursor of the menu's difficulty screen when it opens or closes.
    void follow_menu_screen();
    void apply_status_bar_mouse_range();
    void draw_keycards(Surface8& screen);
    void run_credits(std::uint32_t ticks_before);
    void play_end_credits();
    void open_menu(bool no_game);
    void start_movie(const std::string& name, MovieKind kind, Surface8 screen);
    void play_weasel_movie(const std::string& name);
    void next_start_up_movie();
    // Without an audio device, mixes the time that passed (see set_audio_device).
    void mix_elapsed(std::uint32_t elapsed_us);
    // A tick of the game process (1038:01B1, 30 Hz): a pass counted and an
    // animation of the scenery asked for (DS:2C52), unless a modal screen
    // pauses the game. The next frame runs that animation (1188:1719), once
    // however many ticks it spans.
    void count_game_pass();
    void animate_scenery();
    // The game view and the status bar, without the cursor. With `keep_view`
    // (a movie's background), under a modal screen or during a movie, the
    // view keeps its size: a screen of another size gets its centre.
    void render_view(Surface8& screen, RenderStats* stats = nullptr, bool keep_view = false);
    bool draw_voxel_silencer(std::vector<DrawItem>& list);
    void apply_voxel_config();
    void update_voxel_generation();
    bool voxel_library_outdated() const;
    std::function<VoxelGeneratorInput()> voxel_generator_input() const;
    void draw_player_weapon(Surface8& surface, const DrawItem& player);
    // The carried minigun or rail gun at (x, y); on the far side
    // (`behind`), hidden by the Silencer's body except where the big gun's
    // frame `shown` (at shown_x, shown_y) showed.
    void draw_carried_gun(Surface8& surface, const DrawItem& player, const ShapeFrame& image, int x, int y,
                          bool behind, const ShapeFrame* shown, int shown_x, int shown_y);
    // The minigun's barrels turning without firing: the Silencer shown in his
    // combat stance (`action`, its first frame) rather than in the shot
    // action's recoil; action 0 when he is not.
    struct StillPose {
        std::uint16_t action = 0;
        std::uint16_t frame = 0;
        bool mirrored = false;
    };
    StillPose minigun_still_pose() const;
    void hold_minigun_pose(std::vector<DrawItem>& list);
    // The player's rail gun fires (railgun.hpp), from the muzzle offset of
    // his firing frame.
    void rail_shot(ObjId npc, int a, int b, int z);
    std::optional<RailBeams::Charge> rail_charge() const;
    void update_player_heading();
    std::optional<float> player_aim_heading() const;
    bool turn_player_freely(const GameKeyEvent& event);
    bool prepare_player_locomotion(const GameKeyEvent& event);
    void handle_control_key(const GameKeyEvent& event);
    template <typename Draw>
    void draw_window(Surface8& screen, int x0, int y0, Draw&& draw);
    Surface8 window_;  // 640 x 480 scratch for draw_window
    int ui_x_ = 0, ui_y_ = 0;
    void update_laser(std::uint32_t elapsed_us);  // port addition (laser_sight)
    bool laser_shown() const;
    void update_movie(std::uint32_t elapsed_us);
    void end_movie();
    void save_config();
    void draw_autosave_icon(Surface8& screen);
    void draw_view_label(Surface8& screen) const;
public:
    // The label in the corner, empty when none is shown.
    std::string view_label() const { return view_label_us_ ? view_label_ : std::string(); }
private:
    // The pending autosave waits until no process of `lineage`
    // (Process::lineage) is left.
    void wait_for_script_line(std::uint32_t lineage);


    // Where the data files are read: the language folder picked, the mod
    // folder, the data folder (data_files.hpp). Before the data it opens.
    DataFiles files_;
    // Data, kept open for the whole run.
    FlexArchive shapes_flex_;
    FlexArchive globs_;
    FlexArchive fixed_;
    std::vector<ShapeInfo> typeflags_;
    TrigTables trig_;
    std::vector<std::uint8_t> damage_;
    AnimDat anims_;
    bool aim_stick_ = false;
    double aim_stick_deg_ = 0;
    std::optional<float> move_stick_heading_;
    bool free_movement_ = false;
    std::optional<float> relative_heading_;
    int relative_direction_ = -1;
    WeaponOverlay weapon_overlay_;
    DamageMarks damage_marks_;  // port addition (GameConfig::impact_marks)
    Casings casings_;           // port addition (GameConfig::casings)
    BarrelLeaks barrel_leaks_;  // port addition (GameConfig::barrel_leaks)
    GlassDebris glass_debris_;  // port addition (GameConfig::glass_debris)
    SceneryDebris scenery_debris_;  // port addition (GameConfig::scenery_debris)
    LaserSight laser_sight_;    // port addition (GameConfig::laser_sight)
    RailBeams rail_beams_;      // port addition (the rail gun)
    RailShot last_rail_shot_;
    ChristmasRockets christmas_rockets_;  // port addition (christmas_on)
    ChristmasTrees christmas_trees_;      // port addition (christmas_on)
    ChristmasSnow christmas_snow_;        // port addition (christmas_on)
    static constexpr std::uint32_t kSpotTicks = 6;
    std::uint32_t spotted_tick_ = 0;      // the kernel's tick of the last spot_on_screen
    std::uint32_t christmas_tick_ = 0;    // the kernel's tick christmas_rockets_ last advanced to
    // The view's picture before the status bar, windows and cursor, while the
    // laser sight shows: the beam goes under them. The fireworks, the snow and
    // the rail gun's beams too.
    std::vector<std::uint8_t> laser_world_layer_;
    std::uint32_t fire_smoke_tick_ = 0;  // the fires' smoke is made up to this tick
    std::optional<GunTip> gun_tip_;      // port addition (smoke), gun_tip()
    std::optional<GunTip> drawn_gun_tip(const ShapeFrame& weapon, int x, int y) const;
    // Port addition (GameConfig::lighting), made when first switched on.
    VoxelSilencer voxel_silencer_;
    std::unique_ptr<VoxelGeneration> voxel_generation_;
    std::unique_ptr<VoxelGeneration> voxel_generation_cancelled_;  // stopping, not waited for
    bool voxel_generation_allowed_ = false;
    bool voxel_library_refreshed_ = false;  // voxel_library_outdated() acted on, this session
    std::optional<double> pending_roll_direction_;
    bool voxel_enabled_ = false;
    bool voxel_was_visible_ = false;
    int minigun_roll_ = 0;  // the minigun's barrels' turn as last drawn (MinigunFirer::roll_phase)
    StillPose minigun_pose_;  // as last drawn (hold_minigun_pose)
    std::uint16_t voxel_previous_pose_ = VoxelSilencer::kMissingPose;
    std::uint16_t voxel_source_frame_ = 0;
    std::uint16_t voxel_action_ = 0;
    std::size_t voxel_action_frame_ = 0;
    bool voxel_source_mirrored_ = false;
    unsigned voxel_draws_ = 0;
    unsigned voxel_walk_draws_ = 0;
    bool player_heading_valid_ = false;
    float player_heading_ = 0.f;
    float player_target_heading_ = 0.f;
    float player_turn_start_ = 0.f;
    float player_turn_time_ = 0.f;
    std::optional<float> last_stick_heading_;
    int last_stick_direction_ = -1;
    float player_heading_elapsed_ = 0.f;
    std::unique_ptr<WorldLighting> lighting_;
    LightingGpu* lighting_gpu_ = nullptr;
    Palette palette_;
    UsecodeFile usecode_;
    ShapeCache shapes_;
    // Port addition (GitHub issue #25): Crusader: No Regret's moves, from the
    // player's copy of No Regret (no_regret_moves.hpp).
    NoRegretMoves no_regret_moves_;
    // Port addition: the side steps and the kneeling of the advanced AI's
    // enemies (enemy_moves.hpp).
    EnemyMoves enemy_moves_;
    // Port addition (GameConfig::minigun): the MG-6 minigun's pictures, made
    // at start-up, and sounds (minigun.hpp).
    MinigunArt minigun_art_;
    MinigunSounds minigun_sounds_;
    // Port addition (GameConfig::railgun): the RG-1 rail gun's (railgun.hpp).
    RailgunArt railgun_art_;
    RailgunSounds railgun_sounds_;
    FlexArchive gumps_flex_;
    ShapeCache gumps_;
    FontSet fonts_;
    XformTable xform_;
    dtable::NpcTypes npc_types_;
    StatusBar status_bar_;
    PickupArea pickup_area_;
    Palette menu_palette_;
    Palette difficulty_palette_;
    MouseCursor cursor_;
    std::filesystem::path data_;
    std::filesystem::path mod_;  // level editor files that replace the data's
    int start_map_ = 1;
    std::uint16_t start_egg_ = 0x1E;  // kTeleportStartEgg
    std::string port_version_;
    std::string data_version_;  // "1.08", "1.23", "1.01"
    std::string data_language_;
    std::span<const std::uint16_t> intrinsic_numbering_;  // of the usecode (intrinsic_numbering.hpp)
    std::filesystem::path save_dir_;  // data_/SAVEGAME unless set_save_dir
    GameConfig config_;
    // config_ without its enhancements (played_config), kept up to date by
    // update() while F3 shows the original game.
    GameConfig original_config_;
    std::filesystem::path config_file_;
    std::unique_ptr<Audio> audio_;  // kept across loads, as the sound driver
    std::function<void(std::uint16_t, std::uint16_t, std::uint32_t)> vibration_handler_;
    bool audio_device_ = false;
    bool credits_music_ = false;
    bool capture_ = false;
    std::vector<std::int16_t> captured_;
    std::uint64_t mixed_us_ = 0, mixed_samples_ = 0;

    // Rebuilt by each load, in this order (the machine refers to the kernel,
    // the intrinsics to the world).
    std::unique_ptr<Kernel> kernel_;
    std::unique_ptr<UCMachine> machine_;
    std::unique_ptr<World> world_;

    Keyboard keyboard_;
    std::unique_ptr<AvatarMover> mover_;
    TimedProcess* key_daemon_ = nullptr;  // owned by the kernel
    CombatControl* combat_ = nullptr;     // owned by the kernel
    MouseQueue mouse_queue_;
    std::uint16_t mouse_buttons_ = 0;     // driver state: bit 0 left, bit 1 right
    std::unique_ptr<WorldMouse> world_mouse_;
    int shots_fired_ = 0;

    std::unique_ptr<MoviePlayer> movie_;
    // Player field +0xC2: the movie resumes the colour cycling when it ends
    // (DS:5FFE clear when it started).
    bool movie_resumes_cycle_ = true;
    // Port addition (issue #24): the keys that stop a movie (Escape, Space,
    // Enter) already held when it started, ignored until they are released.
    std::array<bool, 3> movie_keys_held_at_start_{};
    // A movie of Weasel's shop: the game palette and the colour cycling come
    // back after it (13E0:0CD8).
    bool weasel_movie_ = false;
    bool auto_save_names_ = false;     // set_auto_save_names
    bool christmas_ = false;           // set_christmas
    bool edition_pending_ = false;     // enable_edition_choice
    bool weasel_intro_played_ = false;  // DS:5ECF
    bool restoring_fast_area_ = false;  // load_save_file rebuilds the saved fast area
    // The game process's pass count (type 0x245, +0x40 / +0x44) and its value
    // at the last animation pass of the scenery (DS:2D3B), item_anim.hpp.
    std::uint32_t game_passes_ = 0;
    std::uint32_t animated_at_ = 0;
    bool scenery_due_ = false;  // DS:2C52
    // Sounds of the last movies: the mixer may still read the last one for a
    // buffer after it is stopped.
    std::deque<std::vector<std::int8_t>> movie_sounds_;

    std::unique_ptr<MainMenu> menu_;
    // Port addition: the main menu's online part (enable_online).
    class OnlineMenu final : public MenuOnline {
    public:
        explicit OnlineMenu(Game& game) : game_(&game) {}
        bool ask() const override;
        void answer(bool check) override;
        std::string new_version() const override;
        void open_release() override;
        bool can_install() override;
        void install() override;
        void cancel_install() override;
        UpdateStatus install_status() const override;
        void restart() override;
        const std::vector<NewsItem>& news() const override;
        NewsRead news_read() const override;
        void mark_news_read() override;

    private:
        Game* game_;
    };
    struct OnlineState;
    void start_online_check();
    void choose_edition(bool original);
    // What the check brought, once it has ended; the news selected again
    // when the language changes.
    void poll_online();
    UrlFetch online_fetch_;
    std::function<void(const std::string&)> open_url_;
    bool online_synchronous_ = false;
    std::shared_ptr<OnlineState> online_state_;
    // The release and the news: asked for, then arrived.
    bool release_asked_ = false, news_asked_ = false;
    bool release_received_ = false, news_received_ = false;
    std::optional<ReleaseInfo> latest_release_;
    std::string news_json_;
    std::string news_language_;
    std::vector<NewsItem> news_;
    OnlineMenu online_menu_{*this};
    // The self-update (enable_self_update).
    struct SelfUpdate {
        UpdateHooks hooks;
        std::filesystem::path install_dir;
        std::string exe_name, suffix;
        bool synchronous = false;
    };
    std::optional<SelfUpdate> self_update_;
    std::optional<bool> install_dir_ok_;  // install_dir_writable, asked once
    std::unique_ptr<SelfUpdater> updater_;
    bool restart_ = false;
    Process* menu_process_ = nullptr;  // modal placeholder, owned by the kernel
    MainMenu::Shared menu_shared_;     // DS:5BE8, DS:0098
    LoadScreen::Names save_names_;     // DS:7964
    CreditsData credits_data_;
    HelpScreen::Pictures help_pictures_;
    bool autosave_pending_ = false;    // request_autosave, until the player may act
    std::uint32_t autosave_due_ = 0;   // the kernel tick from which it can run
    // A line of scripts that must end first (the keypad's or the movie's,
    // Process::lineage), waited for until autosave_give_up_ at most.
    std::uint32_t autosave_lineage_ = 0;
    // The line of the script that played the current movie, waited for by
    // the autosave once it ends.
    std::uint32_t movie_lineage_ = 0;
    std::uint32_t autosave_give_up_ = 0;
    bool run_toggled_ = false;         // GameConfig::toggle_run: running is switched on
    std::uint32_t autosave_icon_us_ = 0;  // what is left of the floppy disk's display (F5 at once too)
    bool original_view_ = false;          // F3: the original game, enhancements off (toggle_original_view)
    std::uint32_t view_label_us_ = 0;     // what is left of the display of its label
    std::string view_label_;              // that label (No Limit's objective uses it too)
    std::vector<std::uint8_t> floppy_;    // its palette indices (0xFF: transparent), built when first drawn
    int pending_load_ = 0;             // save to load at the next update (1-based)
    int pending_new_game_ = 0;         // difficulty of a new game to start at the next update
    int pending_no_limit_ = 0;         // difficulty of a No Limit level to start at the next update
    bool menu_no_game_ = false;        // the menu open was opened without a game (DS:5BEE)
    // Crusader: No Limit (start_no_limit).
    std::filesystem::path no_limit_dir_;
    std::uint32_t no_limit_next_seed_ = 0;
    std::uint32_t no_limit_seed_ = 0;
    std::shared_ptr<const editor::gen::GameData> no_limit_data_;  // learnt from the data once
    struct Campaign {
        std::filesystem::path mod, save_dir;
        int start_map = 1;
        std::uint16_t start_egg = 0x1E;
    } campaign_;  // what a No Limit level replaced
    void use_mod(const std::filesystem::path& mod, const std::filesystem::path& save_dir);
    void leave_no_limit();
    void give_no_limit_kit();
    // The end of a No Limit mission, as the original's missions follow one
    // another: the report on the computer screen, Weasel's shop, then the next
    // mission, with what the player carries.
    struct CarriedKit {
        std::vector<std::pair<std::uint16_t, std::uint16_t>> items;  // shape, quality
        std::uint16_t battery = 0, energy = 0, shield = 0, weapon = 0;
    };
    CarriedKit carried_kit() const;
    void give_kit(const CarriedKit& kit);
    // `mission`: its number; with `kit`, what the player comes with.
    bool start_no_limit(int difficulty, int mission, const CarriedKit* kit);
    void end_no_limit_mission();
    // What the mission asks for (gen::Objective): machines to destroy, or
    // enemies to kill. How many are, and the zone of each machine that still
    // stands, in order, from 1 on.
    int objective_done(std::multiset<int>* left = nullptr) const;
    int enemies_killed() const;
    std::string objective_text(int count) const;
    void watch_objective();
    editor::gen::ManifestLevel no_limit_level_;
    int no_limit_zone_ = -1;        // where the player was last seen, -1 not yet
    int no_limit_done_ = -1;        // as last seen, -1 not yet
    std::uint32_t no_limit_look_ = 0;  // the tick of the next look
    bool no_limit_brief_ = false;   // the briefing is still to be shown
    int no_limit_end_ = 0;      // the step to come: 1 the report, 2 the shop, 3 the next mission; 4 sent back to his objective
    bool end_credits_pending_ = false; // Game::I_playCredits: its process has not run yet
    bool end_credits_ = false;         // the credits running are the end of the game's
    std::vector<std::string> next_movies_;  // Game_start: movies to play after the current one
    std::unique_ptr<MessageGump> message_;
    Process* message_process_ = nullptr;  // modal placeholder, owned by the kernel
    std::unique_ptr<ModalGump> screen_;
    std::function<void(const ModalGump&)> screen_closed_;
    Process* screen_process_ = nullptr;   // modal placeholder, owned by the kernel
    std::uint16_t pending_notice_ = 0;    // notice to show after the pending load
    bool sprites_suspended_ = false;      // DS:2D8F: the screen sprites are not drawn
    bool difficulty_shown_ = false;    // the menu shows the difficulty screen
    bool quit_ = false;
    bool status_bar_shown_ = false;    // last state seen, for the mouse range
};

}  // namespace crusader
