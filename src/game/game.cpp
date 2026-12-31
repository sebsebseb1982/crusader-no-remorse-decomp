#include "game/game.hpp"

#include "engine/usecode/audio_intrinsics.hpp"
#include "engine/usecode/intrinsic_numbering.hpp"
#include "engine/usecode/item_intrinsics.hpp"
#include "engine/usecode/movie_intrinsics.hpp"
#include "engine/usecode/world_intrinsics.hpp"
#include "engine/usecode/npc_intrinsics.hpp"
#include "engine/usecode/uc_process.hpp"
#include "engine/world/activity.hpp"
#include "engine/world/actor_create.hpp"
#include "engine/world/aim_mode.hpp"
#include "engine/world/attack.hpp"
#include "engine/world/ceiling_lights.hpp"
#include "engine/world/cheats.hpp"
#include "engine/world/auto_firer.hpp"
#include "engine/world/minigun.hpp"
#include "engine/world/moving_fire.hpp"
#include "engine/world/gravity.hpp"
#include "core/data_info.hpp"
#include "core/dtable.hpp"
#include "core/language.hpp"
#include "engine/palette_fader.hpp"
#include "engine/world/projectile.hpp"
#include "engine/ui/computer_gump.hpp"
#include "engine/ui/floppy_icon.hpp"
#include "engine/ui/gump_keys.hpp"
#include "engine/ui/keypad_gump.hpp"
#include "engine/ui/weasel_gump.hpp"
#include "engine/ui/shape_dialog.hpp"
#include "engine/world/item_selection.hpp"
#include "engine/world/player_commands.hpp"
#include "engine/world/actor_anim.hpp"
#include "engine/world/inventory.hpp"
#include "engine/world/item_anim.hpp"
#include "engine/world/item_damage.hpp"
#include "engine/world/palette_cycle.hpp"
#include "engine/world/pickup_list.hpp"
#include "engine/world/teleport.hpp"
#include "editor/generator/campaign.hpp"
#include "editor/generator/expedition.hpp"
#include "editor/project.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <thread>
#include <cstdio>
#include <cctype>
#include <cmath>
#include <numbers>
#include <ctime>
#include <fstream>
#include <iterator>
#include <mutex>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace crusader {

namespace {

// The laser sight's colour from GameConfig::laser_colour (0 red, 1 green, 2
// blue); anything else reads as red.
// @orig none: port addition (laser sight)
LaserColour laser_colour(int value) {
    switch (value) {
    case 1: return LaserColour::kGreen;
    case 2: return LaserColour::kBlue;
    default: return LaserColour::kRed;
    }
}

// The light the beam's dot casts on what it meets, in the lighting's own units
// (the beam and its halo take laser_rgb).
// @orig none: port addition (laser sight)
RGB laser_point_rgb(LaserColour colour) {
    switch (colour) {
    case LaserColour::kBlue: return RGB{10, 35, 200};
    case LaserColour::kGreen: return RGB{10, 200, 6};
    case LaserColour::kRed: break;
    }
    return RGB{200, 10, 6};
}

// 1468:2869: Escape, Space and Enter held stop a movie.
constexpr std::array<std::uint8_t, 3> kMovieStopKeys = {0x01, 0x39, 0x1C};

struct WeaponVibration {
    std::uint16_t low_frequency;
    std::uint16_t high_frequency;
    std::uint32_t duration_ms;
};

// @orig none: port-only gamepad vibration
WeaponVibration weapon_vibration(std::uint16_t shape) {
    switch (shape) {
    case 0x32E:  // BA-40 pistol
        return {28000, 18000, 70};
    case 0x32F:  // BA-41 machine gun
    case 0x38B:  // AC-88
        return {34000, 26000, 120};
    case 0x38E:  // AR-7
        return {32000, 22000, 85};
    case 0x332:  // SG-A1 shotgun
        return {60000, 48000, 130};
    case 0x333:  // RP-22 machine gun (fire type 1)
    case 0x334:  // RP-32 machine gun (fire type 1)
        return {44000, 34000, 110};
    case 0x388:  // GL-303 grenade launcher
        return {48000, 38000, 160};
    case 0x38C:  // EM-4
    case 0x330:  // PA-21
    case 0x38D:  // PL-1
    case 0x38A:  // PA-31
    case 0x386:  // UV-9
        return {15000, 9000, 55};
    case minigun::kWeapon:  // port addition: short and strong, twenty a second
        return {40000, 30000, 45};
    case railgun::kWeapon:  // port addition: the strongest, for its one shot
        return {65000, 52000, 260};
    default:
        return {};
    }
}

// KDAEMON.C: 45 Hz timed process, at every level, repeating held keys.
class KeyDaemon : public TimedProcess {
public:
    explicit KeyDaemon(Keyboard& keyboard) : keyboard_(keyboard) {
        set_rate(Keyboard::kDaemonRate);
        set_runs_at_any_level(true);
    }

protected:
    void tick() override { keyboard_.repeat(kernel().ticks()); }

private:
    Keyboard& keyboard_;
};

// The game process (type 0x245, made at 1038:00BB): a 30 Hz timed process,
// at every level. Its tick (message 2) counts a pass and asks the next
// drawing of the view for an animation pass of the scenery, unless the game
// is paused (Game::count_game_pass).
class GameClock : public TimedProcess {
public:
    static constexpr std::uint16_t kType = 0x245;
    static constexpr std::uint32_t kRate = 30;

    explicit GameClock(std::function<void()> on_tick) : on_tick_(std::move(on_tick)) {
        set_type(kType);
        set_rate(kRate);
        set_runs_at_any_level(true);
    }

protected:
    void tick() override { on_tick_(); }

private:
    std::function<void()> on_tick_;
};

// MOUSECTL.C: the mouse handler is also a 60 Hz timed process, at every
// level, that sends the held-back clicks (mouse_queue.hpp).
class MouseDaemon : public TimedProcess {
public:
    explicit MouseDaemon(MouseQueue& queue) : queue_(queue) {
        set_rate(Kernel::kTicksPerSecond);
        set_runs_at_any_level(true);
    }

protected:
    void tick() override { queue_.tick(); }

private:
    MouseQueue& queue_;
};

// Stands for the modal menu or message box in the kernel: raised one level,
// it freezes the game's processes until it terminates (see Game::open_menu).
class ModalProcess : public Process {
protected:
    void run() override {}
};

// Key daemon rate and repeat delay while the menu is open (IRGUMP_13d0_0000).
constexpr std::uint32_t kMenuDaemonRate = 10;
constexpr std::uint32_t kMenuRepeatDelay = 20;

// The options screen and the load screen of the menu, opened by F2 / F8.
class OptionsGump : public ModalGump {
public:
    OptionsGump(ShapeCache& gumps, GameConfig& config, Audio* audio, int& focus, const FontSet& fonts,
                std::function<void()> vibration_preview)
        : s_(gumps, config, audio, focus, &fonts, std::move(vibration_preview)) {}
    void draw(Surface8& screen) const override { s_.draw(screen); }
    void key(std::uint16_t code) override { s_.key(code); }
    void mouse_down(int x, int y) override { s_.mouse_down(x, y); }
    void mouse_move(int x, int y) override { s_.mouse_move(x, y); }
    void mouse_up(int x, int y) override { s_.mouse_up(x, y); }
    void update(std::uint32_t ticks) override { s_.update(ticks); }
    bool waiting_for_pad() const override { return s_.waiting_for_pad(); }
    void pad_button(PadInput input) override { s_.pad_button(input); }
    bool waiting_for_key() const override { return s_.waiting_for_key(); }
    void key_input(int input) override { s_.key_input(input); }
    bool closed() const override { return s_.closed(); }

private:
    OptionsScreen s_;
};

class LoadGump : public ModalGump {
public:
    LoadGump(ShapeCache& gumps, const FontSet& fonts, const LoadScreen::Names& names, int& selected,
             LoadScreen::Mode mode = LoadScreen::Mode::kLoad)
        : s_(gumps, fonts, names, selected, mode) {}
    void draw(Surface8& screen) const override { s_.draw(screen); }
    void key(std::uint16_t code) override { s_.key(code); }
    void mouse_down(int x, int y) override { s_.mouse_down(x, y); }
    bool closed() const override { return s_.result().has_value(); }
    int result() const override { return s_.result().value_or(0); }
    int slot() const { return s_.slot(); }
    const std::string& name() const { return s_.name(); }
    void set_auto_name(std::function<std::string()> auto_name) { s_.set_auto_name(std::move(auto_name)); }

private:
    LoadScreen s_;
};

constexpr std::size_t kSavedGlobals = 0x42;

// The autosave: the floppy disk stays 2.5 s, doubled, 8 pixels from the corner; a request waits
// 1 s (kernel ticks, 60 a second) for the scripts to settle.
constexpr std::uint32_t kAutosaveIconUs = 2'500'000;
constexpr std::uint32_t kAutosaveDelayTicks = 60;
// How long the autosave after a keypad or a movie waits at most for the
// scripts the code or the movie's script started (a door slides in half a
// second), once the player may act: 10 s.
constexpr std::uint32_t kAutosaveLineageTicks = 600;

// The shapes that DOOR's event 0x21 moves (class 0x0A06, French usecode:
// the shapes it compares with getShape), the doors, gates and walls that
// TRIGGER opens and shuts. TRIGGER's event 0x22 waits until the item's
// status bit 0x1000 is clear, sets it, runs that event and clears it again:
// a lock held while the door moves.
constexpr std::uint16_t kTriggerDoorShapes[] = {
    0x005, 0x033, 0x046, 0x06C, 0x07B, 0x095, 0x099, 0x09C, 0x0A9, 0x0C2, 0x0CB, 0x0D0, 0x100, 0x107,
    0x189, 0x193, 0x1AB, 0x1C7, 0x1ED, 0x1EE, 0x215, 0x289, 0x28F, 0x2D5, 0x2D6, 0x2DA, 0x2DB, 0x30A,
    0x30B, 0x30E, 0x312, 0x368, 0x36B, 0x393, 0x394, 0x3AD, 0x3B9, 0x3BA, 0x3BD, 0x3BE, 0x3C6, 0x3C7,
    0x3F8, 0x3FF, 0x400, 0x415, 0x428, 0x43F, 0x440, 0x46A, 0x46B, 0x46C, 0x4D8, 0x53B, 0x53C, 0x53D,
    0x53E};
constexpr int kFloppyScale = 2, kFloppyMargin = 8;
// The label of Game::toggle_original_view (F3): 2 s, in the main menu's version font.
constexpr std::uint32_t kViewLabelUs = 2'000'000;
// The same label, for what a No Limit mission asks (watch_objective), and how
// long after the arrival its briefing comes.
constexpr std::uint32_t kObjectiveLabelUs = 4'000'000;
constexpr std::uint32_t kBriefingTicks = 60;
constexpr int kViewLabelFont = 7;

std::vector<std::uint8_t> load_damage_table(const std::filesystem::path& file) {
    const auto flex = FlexArchive::open(file);
    const auto entry = flex.entry(0);
    return {entry.begin(), entry.end()};
}

}  // namespace

// @orig none: mod folders are a port addition
std::filesystem::path game_file(const std::filesystem::path& data, const std::filesystem::path& mod,
                                const std::string& relative) {
    if (!mod.empty()) {
        std::filesystem::path p = mod / relative;
        if (std::filesystem::exists(p)) return p;
    }
    return data / relative;
}

// @orig none: loads the data and builds the port's subsystems
Game::Game(const std::filesystem::path& data, const std::filesystem::path& saves, const std::filesystem::path& mod)
    : files_(data, mod, language_data_folder(GameConfig::load(data / "CRUSADER.CFG").language)),
      shapes_flex_(FlexArchive::open(files_.find("STATIC/SHAPES.FLX"))),
      globs_(FlexArchive::open(files_.find("STATIC/GLOB.FLX"))),
      fixed_(FlexArchive::open(files_.find("STATIC/FIXED.DAT"))),
      typeflags_(load_typeflags(files_.find("STATIC/TYPEFLAG.DAT"))),
      trig_(TrigTables::load(files_.find("STATIC/TRIG.DAT"))),
      damage_(load_damage_table(files_.find("STATIC/DAMAGE.FLX"))),
      anims_(AnimDat::load(files_.find("STATIC/ANIM.DAT"))),
      weapon_overlay_(WeaponOverlay::load(files_.find("STATIC/WPNOVLAY.DAT"))),
      palette_(Palette::load(files_.find("STATIC/GAMEPAL.PAL"))),
      usecode_(UsecodeFile::from_flex(FlexArchive::open(files_.find("USECODE/EUSECODE.FLX")))),
      shapes_(shapes_flex_, ShapeLayout::World),
      gumps_flex_(FlexArchive::open(files_.find("STATIC/GUMPS.FLX"))),
      gumps_(gumps_flex_, ShapeLayout::Flat2D),
      fonts_(FontSet::load(files_.find("STATIC/FONTS.FLX"))),
      xform_(XformTable::load(files_.find("STATIC/XFORMPAL.DAT"))),
      npc_types_(dtable::NpcTypes::load(files_.find("STATIC/DTABLE.FLX"))),
      status_bar_(gumps_, fonts_, xform_, npc_types_),
      pickup_area_(gumps_, fonts_, xform_),
      menu_palette_(Palette::load(files_.find("STATIC/MISC.PAL"))),
      difficulty_palette_(Palette::load(files_.find("STATIC/DIFF.PAL"))),
      cursor_(MouseCursor::load(files_.find("STATIC/MOUSE.SHP"))),
      data_(data),
      mod_(mod),
      save_dir_(!saves.empty() ? saves : mod.empty() ? data / "SAVEGAME" : mod / "SAVEGAME"),
      config_(GameConfig::load(data / "CRUSADER.CFG")),
      save_names_(LoadScreen::read_names(save_dir_)),
      credits_data_(CreditsData::load(files_)),
      help_pictures_(HelpScreen::Pictures::load(files_)) {
    // The US data has no CRUSADER.CFG (the installer writes it): without one,
    // take the installer's choices, the doubled videos and the subtitles.
    if (!std::filesystem::exists(data / "CRUSADER.CFG")) config_.big_video = config_.subtitles = true;
    // dsfx_init: without SOUND.FLX the game runs silent, as with "sound=off".
    if (std::filesystem::exists(files_.find("SOUND/SOUND.FLX"))) {
        audio_ = std::make_unique<Audio>(SoundFlex::open(files_.find("SOUND/SOUND.FLX")), data / "SOUND");
    }
    const DataInfo info = detect_data_info(data);
    // Without a known version, the usecode's intrinsics cannot be numbered:
    // played with the French numbers, other data calls the wrong routines.
    if (!info.known()) {
        throw std::runtime_error("unrecognised game data in '" + data.string() +
                                 "': supported versions are French 1.08, US 1.23, English 1.01 and German 1.07");
    }
    data_version_ = info.version;
    data_language_ = info.language;
    intrinsic_numbering_ = intrinsic_numbering(info);
    set_text_language(info.text_language());
    // The language whose data files were read (port addition).
    set_loaded_data_language(files_.language().empty() ? std::string() : config_.language);
    // Port addition (GitHub issue #25): No Regret's moves, when its data is
    // found (CRUSADER.CFG "noregret", then the noregret folders).
    if (auto regret = find_no_regret(config_.no_regret_path)) {
        const std::string source = regret->source.string();
        if (no_regret_moves_.install(std::move(*regret), shapes_, anims_, weapon_overlay_)) {
            std::fprintf(stderr, "No Regret moves: %zu frames from %s\n", no_regret_moves_.added_frames(),
                         source.c_str());
        }
    }
    set_no_regret_detected(no_regret_moves_.installed());
    // Port addition (advanced AI): whether the option is on or not, as it can
    // change in play and a shape must not.
    enemy_moves_.install(shapes_, anims_, palette_);
    // Port addition: the MG-6 minigun's shapes, icons and typeflags (before
    // the first world takes the typeflags).
    minigun_art_.install(shapes_, gumps_, typeflags_, palette_);
    // In the Silencer's hands: after No Regret's moves, which add frames to
    // the big guns' overlay.
    if (minigun_art_.installed()) minigun_art_.install_carry(shapes_, weapon_overlay_, anims_, palette_);
    // Port addition: the RG-1 rail gun, likewise.
    railgun_art_.install(shapes_, gumps_, typeflags_, palette_);
    if (railgun_art_.installed()) railgun_art_.install_carry(shapes_, weapon_overlay_, anims_, palette_);
    set_config(config_);
    reset_world();
    apply_voxel_config();
    no_limit_dir_ = data.parent_path() / "mods";
}

// @orig 12E0:06BF

// WPNCACHE_1160_005f: a firing frame of an actor's animation. The object that
// fires is the active inventory item when the actor's last action is 13 and
// it has one, else its active weapon. The player's weapon of fire type 6 (909)
// fires through the AutoFirer while the fire key is held: the frame starts it
// when none runs; while it runs, only its own shots fire, and a frame seen
// with the key released ends it. Then Item::I_fireWeapon with the object's
// fire type, the muzzle offset (x, y * 16, z * 8), the actor's direction
// (record +0xC) and aiming, and the object's sound (DTABLE +2) on the actor's
// voice.
// @orig 1160:005F
void Game::fire_frame(ObjId actor, int a, int b, int z) {
    const auto r = world_->npc_record(actor);
    const std::uint16_t last = r.empty() ? 0 : static_cast<std::uint16_t>(r[npc::kLastAnim] | r[npc::kLastAnim + 1] << 8);
    const ObjId item = world_->active_inventory_item(actor);
    const Item* source = world_->get(item != 0 && last == 13 ? item : world_->active_weapon(actor));
    // Port addition (minigun.hpp): the player's minigun fires through its
    // MinigunFirer; the frames of the shot action only turn its barrels.
    if (source && actor == 1 && source->shape == minigun::kWeapon && !world_->state.minigun_firing) {
        spin_minigun(*kernel_, *world_, anims_, &minigun_sounds_, [this](ObjId npc, int ma, int mb, int mz) {
            world_->state.minigun_firing = true;
            fire_frame(npc, ma, mb, mz);
            world_->state.minigun_firing = false;
        });
        return;
    }
    // Port addition (railgun.hpp): the rail gun's shot went off with its
    // charge (rail_shot); his shot action is only its recoil.
    if (source && actor == 1 && source->shape == railgun::kWeapon) return;
    ++shots_fired_;
    if (!source) return;
    const int type = dtable::weapon(source->shape).fire_type();
    const Item* equipped_weapon = world_->get(world_->active_weapon(actor));
    const bool source_is_weapon = dtable::weapon(source->shape).shape() == source->shape;
    const std::uint16_t firing_shape = source_is_weapon ? source->shape : (equipped_weapon ? equipped_weapon->shape : 0);
    if (actor == 1 && type == 6) {
        if (world_->state.auto_firer != 0) {
            if (!world_->state.fire_held) stop_auto_firer(*kernel_, *world_);
            if (!world_->state.auto_firing) return;
        } else if (world_->state.fire_held) {
            world_->state.auto_firer = kernel_->add(std::make_unique<AutoFirer>(
                *world_, anims_, [this](ObjId npc, int ma, int mb, int mz) { fire_frame(npc, ma, mb, mz); }));
        }
    }
    const int dir = r.empty() ? 0 : r[npc::kDirection];
    fire_weapon(*kernel_, *world_, anims_, actor, a * 16, b * 16, z * 8, dir, type, true);
    // Port addition: the casing a firearm ejects.
    if (config_.casings) {
        casings_.eject(*world_, actor, a * 16, b * 16, z * 8, dir, ejection_of(type), kernel_->ticks());
    }
    if (actor == world_->state.controlled_npc) {
        const WeaponVibration vibration = weapon_vibration(firing_shape);
        if (vibration.duration_ms != 0)
            vibrate(vibration.low_frequency, vibration.high_frequency, vibration.duration_ms);
    }
    const std::uint16_t sound = dtable::weapon(source->shape).sound();
    if (sound != 0 && audio_) audio_->sources.retrigger(*world_, sound, actor);
}

// The shot of the player's rail gun: straight from the muzzle of the firing
// frame for the game, from the gun's tip as drawn for the eye.
// @orig none: port addition (the rail gun)
void Game::rail_shot(ObjId npc, int a, int b, int z) {
    const int dir = world_->npc_direction(npc) & 0xF;
    ++shots_fired_;
    last_rail_shot_ = fire_railgun(*kernel_, *world_, anims_, npc, a * 16, b * 16, z * 8, dir);
    std::vector<World::Point> flashes = last_rail_shot_.pierced;
    if (last_rail_shot_.wall) flashes.push_back(last_rail_shot_.to);
    rail_beams_.add(gun_tip_ ? gun_tip_->at : last_rail_shot_.from, last_rail_shot_.to, flashes);
    const WeaponVibration vibration = weapon_vibration(railgun::kWeapon);
    vibrate(vibration.low_frequency, vibration.high_frequency, vibration.duration_ms);
}

// The charge at the gun's tip as last drawn, none when it is not charging.
// @orig none: port addition (the rail gun)
std::optional<RailBeams::Charge> Game::rail_charge() const {
    const RailCharger* charger = kernel_ && gun_tip_ ? railgun_charger(*kernel_, *world_) : nullptr;
    if (!charger || charger->charge() <= 0) return std::nullopt;
    return RailBeams::Charge{{double(gun_tip_->at.x), double(gun_tip_->at.y), double(gun_tip_->at.z)},
                             charger->charge()};
}

// @orig none: applying the port's settings
void Game::set_config(GameConfig config) {
    config_ = std::move(config);
    std::error_code ec;
    config_.voxel_library_available = voxel_silencer_.pose_count() != 0 ||
                                      std::filesystem::is_regular_file(data_ / "voxels" / "Silencer.svx", ec);
    if (world_) world_->state.frameskip = config_.frameskip;
    // ass_init: the volumes and the filter of the configuration.
    if (audio_) {
        audio_->mixer.set_music_volume(config_.music_volume);
        audio_->mixer.set_sound_volume(config_.sound_volume);
        audio_->mixer.set_filter(config_.filter);
    }
    // The language of the port's texts (port addition).
    select_language(config_.language);
}

// @orig 1028:03F6
void Game::reset_world() {
    no_limit_end_ = 0;
    no_limit_done_ = no_limit_zone_ = -1;
    no_limit_brief_ = false;
    no_limit_look_ = 0;
    voxel_was_visible_ = false;
    pending_roll_direction_.reset();
    player_heading_valid_ = false;
    last_stick_heading_.reset();
    relative_heading_.reset();
    rail_beams_.clear();
    // The sounds of the previous world go with it.
    if (audio_) {
        audio_->stop_all();
        audio_->sources.clear();
    }
    machine_.reset();
    // DS:2889 and the cheats are not part of a game.
    const bool target_designation = world_ ? world_->state.target_designation : true;
    const GameState::Cheats cheats = world_ ? world_->state.cheats : GameState::Cheats{};
    world_.reset();
    kernel_ = std::make_unique<Kernel>();
    machine_ = std::make_unique<UCMachine>(*kernel_, usecode_);
    machine_->set_intrinsic_numbering(intrinsic_numbering_);
    world_ = std::make_unique<World>(typeflags_);
    world_->set_free_player_movement(free_movement_);
    world_->state.frameskip = config_.frameskip;
    world_->state.target_designation = target_designation;
    world_->state.cheats = cheats;
    world_->state.cheats.hack_mover = false;  // the new view (13E8:0F77)
    world_->set_damage_table(damage_);
    world_->state.game_palette = palette_;
    world_->state.screen_palette = palette_;
    world_->set_globs(&globs_);
    world_->set_fixed(&fixed_);
    world_->set_trig(&trig_);
    world_->set_audio(audio_.get());
    world_->set_frame_lookup([this](std::uint16_t shape, std::uint16_t frame) -> std::optional<FrameBox> {
        const Shape* s = shapes_.get(shape);
        if (!s || frame >= s->frames().size()) return std::nullopt;
        const ShapeFrame& f = s->frames()[frame];
        return FrameBox{f.width, f.height, f.xoff, f.yoff};
    });
    register_item_intrinsics(*machine_, *world_);
    register_world_intrinsics(*machine_, *world_, &anims_);
    register_audio_intrinsics(*machine_, *world_);
    register_npc_intrinsics(*machine_, *world_, anims_, &npc_types_);
    register_movie_intrinsics(*machine_, [this](const std::string& name, MovieKind kind, UCProcess& caller) {
        play_movie(name, kind);
        // Port addition: the autosave after this movie waits for the script
        // that played it (end_movie).
        movie_lineage_ = movie_ ? caller.lineage() : 0;
    });
    // 13E8:00A8 (unnamed in ScummVM): the keyboard queue and the mouse clicks
    // kept by the mouse handler (DS:8A80..8A84) are forgotten.
    machine_->set_intrinsic(0x0D3, [this](UCMachine&, UCProcess&, std::span<const std::uint8_t>) -> std::uint32_t {
        keyboard_.reset();
        return 0;
    });
    // ComputerGump::I_readComputer(text).
    machine_->set_intrinsic(0x0FE, [this](UCMachine& machine, UCProcess&, std::span<const std::uint8_t> a) -> std::uint32_t {
        if (a.size() < 4 || (a[2] | a[3] << 8) != UCMachine::kSegString) return 0;
        if (const std::string* text = machine.heap().string(static_cast<std::uint16_t>(a[0] | a[1] << 8))) {
            read_computer(*text);
        }
        return 0;
    });
    // KeypadGump::I_showKeypad(code): the result is set once the keypad closes.
    machine_->set_intrinsic(0x0C5, [this](UCMachine&, UCProcess& p, std::span<const std::uint8_t> a) -> std::uint32_t {
        if (a.size() < 2) return 0;
        show_keypad(static_cast<std::int16_t>(a[0] | a[1] << 8), p.pid());
        return 0;
    });
    // WeaselGump::I_showWeaselGump(level): the calling process goes on once
    // the shop is closed.
    machine_->set_intrinsic(0x12D, [this](UCMachine&, UCProcess&, std::span<const std::uint8_t> a) -> std::uint32_t {
        if (a.size() < 2) return 0;
        show_weasel(static_cast<std::int16_t>(a[0] | a[1] << 8));
        return 0;
    });
    // Ultima8Engine::I_moveKeyDownRecently (10A8:4340): DS:322A, the number
    // of keys held, any key.
    machine_->set_intrinsic(0x096, [this](UCMachine&, UCProcess&, std::span<const std::uint8_t>) -> std::uint32_t {
        return keyboard_.held();
    });
    // Game::I_playCredits (13E8:003F): creates a process (vtable DS:628B)
    // whose run is the end of the game (play_end_credits).
    machine_->set_intrinsic(0x095, [this](UCMachine&, UCProcess&, std::span<const std::uint8_t>) -> std::uint32_t {
        play_credits();
        return 0;
    });
    // 11D8:342C: the colour cycling, once the game palette is on screen.
    kernel_->spawn<PaletteCycleProcess>(world_->state);
    kernel_->spawn<PickupListProcess>(world_->state);

    // Keyboard: events go to the avatar mover; the KeyDaemon repeats held keys.
    mover_ = std::make_unique<AvatarMover>(*kernel_, *world_, anims_, keyboard_);
    keyboard_.set_handler([this](const GameKeyEvent& e) { on_key(e); });
    key_daemon_ = &kernel_->spawn<KeyDaemon>(keyboard_);
    combat_ = &kernel_->spawn<CombatControl>(*world_, anims_, keyboard_, *mover_);
    // The mouse in play sends its keys to the Controller too (DS:284E +0x28).
    // The hack mover reads the view: the mouse is in the 640 x 480 window
    // centred in it (ui_x_, ui_y_).
    MouseView mouse_view;
    mouse_view.item_at = [this](int x, int y) -> ObjId {
        const GameState& s = world_->state;
        const auto list = build_display_list(*world_, shapes_, View{s.view_left, s.view_top}, s.screen_right + 1,
                                             s.screen_bottom + 1);
        const auto hits = pick(list, x + ui_x_, y + ui_y_);
        return hits.empty() ? 0 : list[hits.back()].item->id;
    };
    mouse_view.origin = [this] {
        return std::pair<int, int>{world_->state.view_left + ui_x_, world_->state.view_top + ui_y_};
    };
    world_mouse_ = std::make_unique<WorldMouse>(
        *kernel_, *world_, anims_, keyboard_, [this](const GameKeyEvent& e) { handle_control_key(e); },
        std::move(mouse_view));
    mouse_queue_.clear();
    kernel_->spawn<MouseDaemon>(mouse_queue_);
    kernel_->spawn<GameClock>([this] { count_game_pass(); });
    kernel_->spawn<DumbTimer>(*world_, anims_);
    WorldHooks hooks = world_->hooks();
    hooks.fire_weapon = [this](ObjId actor, int a, int b, int z, int) { fire_frame(actor, a, b, z); };
    hooks.explosion = [this](int size) {
        static constexpr std::uint16_t kLowFrequency[] = {32000, 50000, 65535};
        static constexpr std::uint16_t kHighFrequency[] = {24000, 42000, 65535};
        static constexpr std::uint32_t kDurationMs[] = {90, 140, 200};
        const auto level = static_cast<std::size_t>(std::clamp(size, 0, 2));
        vibrate(kLowFrequency[level], kHighFrequency[level], kDurationMs[level]);
    };
    hooks.player_damaged = [this](int damage) {
        const auto strength = static_cast<std::uint16_t>(std::clamp(18000 + damage * 900, 18000, 52000));
        const auto duration = static_cast<std::uint32_t>(std::clamp(65 + damage * 3, 65, 150));
        vibrate(strength, strength / 2, duration);
    };
    // NPCs entering the fast area start their activity again. The controlled
    // NPC is left alone: the port rebuilds the fast area when loading a game
    // where the original restores the saved state, and the reset would undo
    // the player's saved stance.
    hooks.monster_egg = [this](ObjId egg) { spawn_from_egg(*kernel_, *world_, anims_, npc_types_, egg); };
    hooks.egg_hatcher = [this](ObjId egg) { start_egg_hatcher(*kernel_, *world_, egg, restoring_fast_area_); };
    // 1040:04BC: stumble (0x3B, replacing the current animations), stand
    // up (4 in combat, else 0), and a grunt on the NPC's voice.
    hooks.hard_landing = [this](ObjId npc) {
        do_anim(*kernel_, *world_, anims_, npc, 0x3B, kDirCurrent, 10000, true);
        do_anim(*kernel_, *world_, anims_, npc, in_combat(*world_, npc) ? 4 : 0, kDirCurrent, 1, false);
        if (audio_) audio_->sources.retrigger(*world_, 0x8F, npc);
    };
    hooks.npc_entered_fast_area = [this](ObjId npc) {
        if (npc != world_->state.controlled_npc) restart_activity(*kernel_, *world_, anims_, npc);
    };
    hooks.drop_falling = [this](ObjId item) { drop_out_of_fast_area(*kernel_, *world_, item); };
    hooks.show_message = [this](const std::string& text) { show_message(text); };
    hooks.autosave = [this] { autosave(); };
    hooks.autosave_soon = [this] { request_autosave(); };
    hooks.mission_over = [this] {
        if (!no_limit()) return false;
        if (!no_limit_end_) no_limit_end_ = objective_done() < no_limit_level_.objective.count ? 4 : 1;
        return true;
    };
    hooks.designated_target_moved = [this](ObjId item, std::int32_t x, std::int32_t y, std::int32_t z) {
        designated_target_moved(*kernel_, *world_, anims_, item, x, y, z);
    };
    hooks.designated_target_forgotten = [this](ObjId) { redesignate(*kernel_, *world_, anims_); };
    hooks.reset_fire = [this] { combat_->reset_fire(); };
    hooks.got_hit = [this](ObjId item, ObjId other, std::uint16_t force) {
        got_hit(*kernel_, *world_, anims_, item, other, force);
    };
    damage_marks_.clear();
    casings_.clear();
    barrel_leaks_.clear();
    glass_debris_.clear();
    scenery_debris_.clear();
    if (scenery_debris_.art_count(SceneryDebris::Bit::Can) == 0) scenery_debris_.set_palette(palette_);
    christmas_rockets_.clear(audio_.get());
    christmas_trees_.clear();
    christmas_snow_.clear();
    christmas_tick_ = kernel_->ticks();
    for (std::uint16_t pile : {std::uint16_t{0x27A}, std::uint16_t{0x349}}) {
        if (const Shape* s = shapes_.get(pile); s && !s->frames().empty())
            glass_debris_.add_pile_art(pile, s->frames()[0]);
    }
    // A blast takes the casings it reaches off the floor: they fly as debris.
    const auto lift_casings = [this](const World::Point& at, double reach) {
        if (!config_.casings) return;
        for (const DamageMarks::Lifted& c : damage_marks_.lift_casings(at, reach))
            scenery_debris_.add_casing(*world_, c.at, c.shell);
    };
    hooks.item_hit = [this, lift_casings](const ItemHit& hit) {
        if (config_.debris) glass_debris_.hit(*world_, hit, kernel_->ticks());
        if (hit.blast) lift_casings({hit.from_x, hit.from_y, hit.from_z}, SceneryDebris::blast_reach(hit.fire_type));
        if (config_.debris || config_.casings) scenery_debris_.hit(*world_, hit, kernel_->ticks());
    };
    hooks.item_breaking = [this](ObjId item) {
        if (config_.debris) scenery_debris_.breaking(*world_, shapes_, item, kernel_->ticks());
    };
    // An explosion without splash damage blows the debris about all the same.
    hooks.quiet_explosion = [this, lift_casings](std::int32_t x, std::int32_t y, std::int32_t z, int size) {
        const double reach = 64 + 32 * size;
        if (config_.debris) glass_debris_.blast(*world_, {x, y, z}, reach, kernel_->ticks());
        lift_casings({x, y, z}, reach);
        if (config_.debris || config_.casings) scenery_debris_.blast({x, y, z}, reach, kernel_->ticks());
    };
    hooks.shot_landed = [this](ObjId hit, std::int32_t x, std::int32_t y, std::int32_t z, int fire_type) {
        if (config_.impact_marks) damage_marks_.record(*world_, hit, {x, y, z}, fire_type);
        if (played_config().barrel_leaks) barrel_leaks_.shot(*world_, hit, {x, y, z}, fire_type, kernel_->ticks());
        if (config_.debris || config_.casings) scenery_debris_.shot_landed({x, y, z}, fire_type);
        // The Christmas mode: a firework where a rocket lands.
        if (christmas_on() && is_rocket_fire_type(fire_type)) christmas_rockets_.burst(*world_, audio_.get(), {x, y, z});
    };
    hooks.item_exploding = [this](ObjId item) {
        if (played_config().barrel_leaks) barrel_leaks_.exploded(*world_, item, kernel_->ticks());
        // Scenery that the usecode blows up (once: damage_item told it
        // already), and robots.
        if (config_.debris) scenery_debris_.breaking(*world_, shapes_, item, kernel_->ticks(), true);
    };
    hooks.item_damage = [this](ObjId item, int damage, int fire_type) {
        const Item* hit = world_->get(item);
        return played_config().barrel_leaks && hit ? barrel_bullet_damage(hit->shape, damage, fire_type) : damage;
    };
    hooks.shot_fired = [this](ObjId shooter, std::int32_t x, std::int32_t y, std::int32_t z, int dir, int fire_type) {
        // Port addition: the minigun's shots flash bigger than the rifles'.
        if (lighting_)
            lighting_->shot_fired(shooter, x, y, z, dir, fire_type, kernel_->ticks(), holds_minigun(*world_, shooter));
    };
    hooks.charge_railgun = [this] {
        charge_railgun(*kernel_, *world_, anims_, &railgun_sounds_,
                       [this](ObjId npc, int a, int b, int z) { rail_shot(npc, a, b, z); });
    };
    hooks.npc_wounded = [this](const Wound& wound) {
        // The rail gun vaporises: no blood.
        const bool vaporised = wound.shooter == 1 && wound.fire_type == railgun::kFireType && holds_railgun(*world_, 1);
        if (config_.blood_marks && !vaporised) {
            // Port addition: the minigun's bullets bleed more, the more of
            // them an NPC takes in a row.
            const bool by_minigun = wound.shooter != 0 && wound.fire_type == minigun::kFireType &&
                                    holds_minigun(*world_, wound.shooter);
            const int volley = by_minigun && wound.bleeds ? damage_marks_.volley(wound.npc, kernel_->ticks()) : 0;
            damage_marks_.bleed(*world_, wound, config_.gore_mode, volley);
        }
        // A robot that dies bursts into metal (SceneryDebris::breaking skips the others).
        if (config_.debris && wound.killed && !wound.bleeds)
            scenery_debris_.breaking(*world_, shapes_, wound.npc, kernel_->ticks());
    };
    world_->set_hooks(hooks);
    menu_.reset();
    menu_process_ = nullptr;
    message_.reset();
    message_process_ = nullptr;
    screen_.reset();
    screen_closed_ = nullptr;
    screen_process_ = nullptr;
    sprites_suspended_ = false;
    autosave_pending_ = false;
    autosave_lineage_ = 0;
    movie_lineage_ = 0;
}

// Port addition (leaking barrels): the leaks and fires go on with the game's
// clock, whoever stands in a fire burns (fire type 0xC, the game's own
// fire: a human it kills burns and runs), and a fuel barrel that stood in
// one long enough blows up.
// @orig none: port-only barrel leaks
void Game::burn_in_fires() {
    barrel_leaks_.advance(*world_, kernel_->ticks());
    for (ObjId id : barrel_leaks_.take_burns()) {
        const Item* victim = world_->get(id);
        if (!victim) continue;
        const World::Point at = world_->location(*victim);
        apply_damage(*kernel_, *world_, anims_, id, 0, 0x10, BarrelLeaks::kBurnDamage, BarrelLeaks::kBurnFireType,
                     &at);
    }
    // A fuel barrel that stood long enough in a fire blows up.
    for (ObjId id : barrel_leaks_.take_cook_offs()) {
        const Item* barrel = world_->get(id);
        if (!barrel) continue;
        const World::Point at = world_->location(*barrel);
        apply_damage(*kernel_, *world_, anims_, id, 0, 0, BarrelLeaks::kCookDamage, BarrelLeaks::kBurnFireType, &at);
    }
}

// @orig none: port-only gamepad vibration
void Game::vibrate(std::uint16_t low_frequency, std::uint16_t high_frequency, std::uint32_t duration_ms,
                   bool preview) {
    if ((!config_.vibration && !preview) || !vibration_handler_) return;
    const int intensity = std::clamp(config_.vibration_intensity, 0, 100);
    const auto scale = [intensity](std::uint16_t strength) {
        return static_cast<std::uint16_t>(static_cast<std::uint32_t>(strength) * intensity / 100);
    };
    vibration_handler_(scale(low_frequency), scale(high_frequency), duration_ms);
}

void Game::preview_vibration() {
    vibrate(65535, 65535, 240, true);
}

// @orig none: the controller screen's "press a button"
bool Game::waiting_for_pad() const {
    if (menu_) return menu_->waiting_for_pad();
    return screen_ && screen_->waiting_for_pad();
}

// @orig none: Weasel's questions answered with a controller
bool Game::asks_yes_no() const { return !movie_ && !message_ && !menu_ && screen_ && screen_->asks_yes_no(); }

// @orig none
void Game::pad_button(PadInput input) {
    if (menu_) menu_->pad_button(input);
    else if (screen_) screen_->pad_button(input);
}

// @orig none: the keyboard screen's "press a key" (issue #34)
bool Game::waiting_for_key() const {
    if (menu_) return menu_->waiting_for_key();
    return screen_ && screen_->waiting_for_key();
}

// @orig none
void Game::key_input(int input) {
    if (menu_) menu_->key_input(input);
    else if (screen_) screen_->key_input(input);
}

// @orig none: the platform's key events into the keyboard queue (and the port's F3)
void Game::key(std::uint8_t scancode, bool extended, bool pressed, std::uint16_t flags, std::uint8_t ascii) {
    // Port addition: F3, or the input bound to it (platform/key_remap.hpp):
    // the original display / the enhanced one, at any time.
    if (scancode == kScOriginalView && !extended) {
        if (pressed) toggle_original_view();
        return;
    }
    keyboard_.key(scancode, extended, pressed, flags, ascii, kernel_->ticks());
}

namespace {

// @orig none: analogue movement
float heading_from_screen(double screen_deg) {
    // Inverse of the isometric ground projection, screen +y is up here.
    const double radians = screen_deg * (std::numbers::pi / 180.0);
    const double x = std::cos(radians) - 2.0 * std::sin(radians);
    const double y = -std::cos(radians) - 2.0 * std::sin(radians);
    return static_cast<float>(std::atan2(x, -y) * (8.0 / std::numbers::pi));
}

}  // namespace

// @orig none: analogue movement
void Game::set_free_movement(bool enabled) {
    free_movement_ = enabled;
    world_->set_free_player_movement(enabled);
    player_heading_valid_ = false;
    pending_roll_direction_.reset();
    last_stick_heading_.reset();
    relative_heading_.reset();
    if (!enabled) {
        keyboard_.set_immediate_repeat(0);
        world_->set_player_steering(std::nullopt);
        world_->set_player_action_heading(std::nullopt);
    }
}

// @orig none: analogue movement
void Game::set_move_stick(bool active, double screen_deg, std::uint8_t scancode) {
    move_stick_heading_ = active ? std::optional<float>(heading_from_screen(screen_deg)) : std::nullopt;
    // Crossing a stick sector changes the synthesized keypad key. Let it
    // continue the next half-stride without waiting out a fresh key press.
    keyboard_.set_immediate_repeat(active && free_movement_ && mouse_in_play() ? scancode : 0);
    if (active) relative_heading_.reset();
}

// @orig none: analogue movement
bool Game::roll_combo_available() const {
    return free_movement_ && no_regret_moves_.installed() && world_ && world_->state.controlled_npc == 1 &&
           is_no_regret_move(*world_, 1, NoRegretMoves::kFrontRoll);
}

// @orig none: analogue movement
void Game::update_roll_input(bool held, std::optional<double> direction) {
    if (direction) pending_roll_direction_ = direction;
    if (!pending_roll_direction_) return;
    const auto* player = world_->get(1);
    if (!held || !roll_combo_available() || !mouse_in_play() || !player_may_act(*world_) ||
        !player || player->shape != 1 || spider_control_active()) {
        pending_roll_direction_.reset();
        return;
    }
    if (const auto* active = current_anim(*kernel_, 1)) {
        const auto action = active->action();
        // A fresh flick near the end of a roll can start the next move as
        // soon as the current one finishes. Releasing RB cancels the flick.
        if (is_roll(action) || action == 0x28 || action == 0x29) return;
        const bool armed_step = action == 2 || action == 0x2D || action == 0x1C || action == 0x1D ||
                                action == 0x24 || action == 0x2C;
        if (action != 0 && action != 4 && action != 0x25 && action != 0x2E && action != 0x2F &&
            !forward_locomotion(action) && !armed_step) {
            // Finish weapon transitions and attacks before using the queued roll.
            // Discard the input during unrelated actions like jumping or falling.
            if (!aim_action(action) && !holstering(action) && action != 0x0A &&
                !is_no_regret_move(*world_, 1, action)) {
                pending_roll_direction_.reset();
            }
            return;
        }
    }
    const float facing = player_heading_valid_ ? player_heading_ : float(world_->npc_direction(1));
    const float turn = std::remainder(heading_from_screen(*pending_roll_direction_) - facing, 16.0f);
    pending_roll_direction_.reset();
    const bool kneeling = world_->npc_record(1)[npc::kFlags13] & 0x04;
    std::uint16_t action = NoRegretMoves::kFrontRoll;
    if (std::abs(turn) >= 6.0f) action = kneeling ? 0x29 : 0x28;
    else if (turn <= -2.0f) action = kneeling ? 0x17 : 0x3D;
    else if (turn >= 2.0f) action = kneeling ? 0x18 : 0x3E;
    const int sprite_direction = (2 * static_cast<int>(std::lround(facing * .5f))) & 15;
    if (const Pid pid = do_anim(*kernel_, *world_, anims_, 1, action, sprite_direction, 10000, true)) {
        if (auto* anim = dynamic_cast<ActorAnimProcess*>(kernel_->get(pid))) anim->lock_heading(facing);
    }
}

// @orig none: analogue movement
bool Game::spider_control_active() const {
    if (world_->state.controlled_npc != 1) return false;
    constexpr std::uint16_t spider = 0x560;  // CRU_SPID
    const auto deploy = static_cast<std::uint16_t>(usecode_.event_offset(spider, 1));
    const auto steer = static_cast<std::uint16_t>(usecode_.event_offset(spider, 0x20));
    bool active = false;
    kernel_->for_each_process([&](const Process& process) {
        const auto* script = dynamic_cast<const UCProcess*>(&process);
        active |= script && !script->terminated() &&
            (script->started_at(spider, deploy) || script->started_at(spider, steer));
    });
    return active;
}

// @orig none: analogue movement
void Game::handle_control_key(const GameKeyEvent& event) {
    if (spider_control_active()) {
        // CRU_SPID reads the crouching Silencer's aim. Let the original
        // relative turns change it, and stop the movement keys and the jump
        // (Tab, J) from lifting him, whatever the movement options.
        switch (event.scancode) {
        case 0x4B: case 0x4D:
            if (event.extended && event.pressed && !(event.flags & (kCtrl | kAlt))) combat_->handle_key(event);
            return;
        case 0x0F: case 0x24:
        case 0x35: case 0x47: case 0x48: case 0x49: case 0x4C:
        case 0x4F: case 0x50: case 0x51: case 0x52: case 0x53:
            return;
        }
    }
    if (!prepare_player_locomotion(event) && !turn_player_freely(event)) combat_->handle_key(event);
}

// @orig none: analogue movement
bool Game::prepare_player_locomotion(const GameKeyEvent& event) {
    if (!free_movement_ || !player_may_act(*world_) || (event.flags & (kCtrl | kAlt))) return false;
    // Up walks in the current direction. The unmodified keypad directions
    // request absolute movement. Alt-steps and the tank turns stay armed.
    const bool forward = event.extended && event.scancode == 0x48;
    const bool absolute = !event.extended && !(event.flags & kNumLock) &&
        (event.scancode == 0x47 || event.scancode == 0x48 || event.scancode == 0x49 ||
         event.scancode == 0x4B || event.scancode == 0x4D || event.scancode == 0x4F ||
         event.scancode == 0x50 || event.scancode == 0x51);
    if (!forward && !absolute) return false;

    constexpr auto rise = static_cast<std::uint16_t>(ActorAction::kRiseFromKneeling);
    constexpr auto holster = static_cast<std::uint16_t>(ActorAction::kHolsterPistol);
    const auto* anim = current_anim(*kernel_, 1);
    const auto last = world_->npc_word(1, npc::kLastAnim);
    const auto action = anim ? anim->action() : last;
    if (anim && (action == rise || holstering(action))) return true;
    if (!event.pressed) return false;

    const bool armed = world_->get(world_->active_weapon(1));
    // Port addition (moving_fire.hpp): firing, he walks with his gun out; a
    // second later he puts it away as he walks, without stopping.
    const bool shift = event.flags & (kLeftShift | kRightShift);
    const bool runs = (event.flags & kCapsLock) ? !shift : shift;
    const bool keeps_gun = (!runs && walks_armed(*kernel_, *world_)) || (world_->fire_on_move() && armed_advance(action));
    if (world_->npc_record(1)[npc::kFlags13] & 0x04) {
        if (anim) return true;
        if (!do_anim(*kernel_, *world_, anims_, 1, rise, kDirCurrent)) return false;
        // The last rise frame is an upright firing pose. Use the correct
        // holster from that pose before the held movement key repeats.
        if (armed && !keeps_gun) do_anim(*kernel_, *world_, anims_, 1, holster, kDirCurrent, 1);
        return true;
    }
    if (armed && !keeps_gun && (aim_action(action) || turn_action(action)) &&
        (in_combat(*world_, 1) || weapon_drawn(*world_, 1))) {
        return anim || do_anim(*kernel_, *world_, anims_, 1, holster, kDirCurrent) != 0;
    }
    if (last == rise && !armed) {
        leave_aim_mode(*kernel_, *world_);
        clear_in_combat(*kernel_, *world_, anims_, 1);
        set_pose(*world_, anims_, 1, static_cast<std::uint16_t>(ActorAction::kStand));
    }
    return false;
}

// @orig none: analogue movement
std::optional<float> Game::player_aim_heading() const {
    const auto& aim = world_->state.aim;
    if (aim.active && aim.angle >= 0 && aim.angle <= 360 && in_combat(*world_, 1))
        return std::remainder((float(aim.angle) + 90.0f) / 22.5f, 16.0f);
    if (aim_stick_ && in_combat(*world_, 1)) return heading_from_screen(aim_stick_deg_);
    return std::nullopt;
}

// @orig none: analogue movement
bool Game::turn_player_freely(const GameKeyEvent& event) {
    if (!free_movement_ || !event.pressed || !event.extended ||
        (event.scancode != 0x4B && event.scancode != 0x4D) || (event.flags & (kCtrl | kAlt)) ||
        move_stick_heading_ || aim_stick_ || world_->state.controlled_npc != 1 ||
        world_->state.avatar_in_stasis || world_->is_dead(1) || in_combat(*world_, 1))
        return false;
    const auto action = world_->npc_word(1, npc::kLastAnim);
    if (action != 0 && !forward_locomotion(action)) return false;
    auto* anim = current_anim(*kernel_, 1);
    if (anim && anim->action() != 0 && !forward_locomotion(anim->action())) return false;
    const int direction = world_->npc_direction(1) & 15;
    const auto& mouse = world_->state.mouse_turn;
    const float degrees = mouse.active ? std::clamp(mouse.rate * .5f, 1.0f, 20.0f) : 5.0f;
    const float heading = last_stick_direction_ == direction ? last_stick_heading_.value_or(float(direction))
                                                             : float(direction);
    const float from = relative_heading_.value_or(heading);
    const float sign = event.scancode == 0x4B ? -1.0f : 1.0f;
    relative_heading_ = std::remainder(from + sign * degrees / 22.5f, 16.0f);
    relative_direction_ = (2 * static_cast<int>(std::lround(*relative_heading_ * .5f))) & 15;
    if (direction != relative_direction_) {
        if (anim) anim->set_direction(relative_direction_);
        else {
            world_->npc_record(1)[npc::kDirection] = static_cast<std::uint8_t>(relative_direction_);
            if (action == 0) set_pose(*world_, anims_, 1, 0);
        }
    }
    world_->set_player_steering(relative_heading_);
    world_->set_player_action_heading(relative_heading_);
    return true;
}

// The controlled NPC's weapon shows while it is in combat (the flag ActorAnim
// keeps from its last action). The stance bit weapon_drawn reads is only the
// AttackProcess's, an NPC's: the player's keeps whatever the save holds, so a
// player aiming with it clear sent keypad moves against the stick's aim.
bool Game::weapon_out() const {
    if (!mouse_in_play() || !world_) return false;
    const ObjId npc = world_->state.controlled_npc;
    return npc != 0 && in_combat(*world_, npc);
}

// @orig none: the slot's file in the save directory
void Game::load_save(int slot) { load_save_file(save_dir_ / ("SAVEGAME." + std::to_string(slot))); }

// @orig 1058:02F1 1028:0000
void Game::load_save_file(const std::filesystem::path& path) {
    reset_world();
    const auto save = FlexArchive::open(path);
    world_->load_saved_items(save);
    const Item* player = world_->get(1);
    if (!player) throw std::runtime_error("saved game without the player (item 1)");
    // 1058:02F1 ends by setting the BA-40's ammo type from the difficulty read.
    dtable::set_difficulty(world_->state.difficulty);
    // Saves whose cell chains were cut (issue #45) keep items out of every
    // chain, maybe from an earlier map; they are dropped.
    world_->forget_unreachable_items();
    // Saves made by the port before World::destroy emptied equipment slots
    // keep the ids of spent clips in them (SEB22: four of the five ammunition
    // slots, so Weasel refused the GL-303 clips). The original never leaves
    // one; these are emptied.
    world_->forget_lost_equipment();
    // Entry 60 (FLAG_1410_02e7): the usecode globals, as in UNKDS.DAT.
    set_globals(save.entry(60));
    // Entry 91: Weasel's introduction played (DS:5ECF). Entry 90, the alert
    // (DS:135C), is read too but cleared when the game starts again.
    if (const auto weasel = save.entry(91); !weasel.empty()) weasel_intro_played_ = weasel[0] != 0;
    // The stasis of the player (entry 20 +2) is held by a process (a charger,
    // a teleport, a script) that ends it; the processes are not loaded (see
    // below), so none would: the player could never move again.
    world_->state.avatar_in_stasis = false;

    // The kernel's processes (entries 100+) are not loaded yet, so the
    // scripts running at save time cannot resume. Instead the fast area is
    // rebuilt as on arrival: its items enter it again and start their events.
    // Glob items are recreated identically (checked against SAVEGAME.2).
    // The guns and cameras that run WALLGUN's process (their enterFastArea
    // spawns it unless status bit 4 says it runs; their leaveFastArea clears
    // the bit) would otherwise stay idle: their saved process is not loaded.
    static constexpr std::uint16_t kGuardedGuns[] = {0x108, 0x113, 0x1B9, 0x1BA, 0x1CD, 0x25F,
                                                     0x260, 0x2F0, 0x373, 0x399, 0x3A1, 0x4C8};
    world_->for_each([this](const Item& i) {
        if (std::find(std::begin(kGuardedGuns), std::end(kGuardedGuns), i.shape) == std::end(kGuardedGuns)) return;
        if (Item* gun = world_->get(i.id)) gun->flags &= static_cast<std::uint16_t>(~0x0004);
    });
    // A jet of steam being shut off (0x4FB from STEAM1, 0x512 from STEAM2,
    // status 0x1000) waits in STEAMBOX_0327 for its last frame, then becomes
    // the marker 0x3A9 (frame 0 or 1) that a valve opens again. Without that
    // process it would loop forever, and no valve looks for it: finish it.
    std::vector<ObjId> closing;
    world_->for_each([&](const Item& i) {
        if ((i.shape == 0x4FB || i.shape == 0x512) && (i.flags & 0x1000)) closing.push_back(i.id);
    });
    for (ObjId id : closing) {
        Item* steam = world_->get(id);
        const std::uint16_t frame = steam->shape == 0x512 ? 1 : 0;
        world_->set_shape(*steam, 0x3A9);
        world_->set_frame(*steam, frame);
        steam->flags &= static_cast<std::uint16_t>(~0x1000);
    }
    // The flame traps (FLAMEBOX, their jets' QLo its link) likewise. Shut
    // (FLAMEBOX_02F6, equip 0), a jet gets status 0x1000 and waits for its
    // last frame (burning, 0x43B or 0x50A: 27; still lighting up, 0x43A or
    // 0x518: 5), then the jet going out (0x43C or 0x4CB, the bit too) for
    // its frame 4, then becomes the marker 0x439 or 0x438 that a valve
    // lights again (FLAMEBOX_0001). Saved meanwhile, the jet going out
    // looped for good and no valve looked for it: the flames never went
    // out (save MS, map 7: jet 5514, FLAMEBOX 3496). It is finished. Lit
    // (FLAMEBOX_01D9, equip 1), the jet lighting up (without the bit) waits
    // for its frame 5, then becomes the one that burns: saved meanwhile, it
    // lit up for good; it burns. The jets that burn (FLAME1, FLAME2) and
    // NOSTRIL's columns (FLAMELP) hold status 4 while FLAME's process hurts
    // who is in them (FLAME_0001 clears it once nobody is); their gotHit
    // starts it (FLAME_00AB) only while the bit is clear: saved then, they
    // never hurt anyone again. The bit is cleared.
    std::set<std::uint16_t> flame_links;
    world_->for_each([&](const Item& i) {
        if (i.shape == 0x403 && !i.parent && (i.quality & 0xFF) != 0) flame_links.insert(i.quality & 0xFF);
    });
    struct FlameJet {
        ObjId id;
        std::uint16_t shape;
    };
    std::vector<FlameJet> flame_jets;
    world_->for_each([&](const Item& i) {
        if (i.parent) return;
        if (i.shape == 0x43B || i.shape == 0x50A || i.shape == 0x516) {
            if (Item* lit = world_->get(i.id)) lit->flags &= static_cast<std::uint16_t>(~0x0004);
        }
        const bool jet = i.shape == 0x43A || i.shape == 0x43B || i.shape == 0x43C || i.shape == 0x518 ||
                         i.shape == 0x50A || i.shape == 0x4CB;
        if (jet && flame_links.count(i.quality & 0xFF)) flame_jets.push_back({i.id, i.shape});
    });
    for (const auto& [id, shape] : flame_jets) {
        Item* jet = world_->get(id);
        const bool second = shape == 0x518 || shape == 0x50A || shape == 0x4CB;  // FLAMEBOX's state 1
        const bool going_out = shape == 0x43C || shape == 0x4CB || (jet->flags & 0x1000);
        const bool lighting_up = shape == 0x43A || shape == 0x518;
        if (going_out) world_->set_shape(*jet, second ? 0x438 : 0x439);
        else if (lighting_up) world_->set_shape(*jet, second ? 0x50A : 0x43B);
        else continue;
        world_->set_frame(*jet, 0);
        jet->flags &= static_cast<std::uint16_t>(~0x1000);
    }
    // Status 0x1000 set by a running process of the item's class, which
    // alone clears it; saved while it ran, the bit stays with no process.
    // - A keypad (KEYPADNS, KEYPADEW) holds it while its KEYPAD script runs:
    //   the keypad, then after the code a wait and the door's TRIGGER. use()
    //   does nothing while it is set and the S selection skips it: the
    //   keypad could never be used again, its door stayed shut. That run is
    //   dropped: the code is entered again.
    // - A running timer (TIMER, event 0x20) and a rolling roller (ROLLB_NS,
    //   ROLLB_EW, event 0x21) loop while it is set; their start events and
    //   enterFastArea skip them while it is: dead for good, nothing could
    //   start them again. The loop is started again (the timer from the
    //   start of its delay), once the TRIGGER locks below are released.
    // - A floating platform (HOVER1, HOVER_EW, HOVER_NS) travels between its
    //   waypoints in HOVER's event 0x21, endless, which sets the bit; its
    //   enterFastArea starts that loop only when the bit is clear and QHi
    //   bit 0x20 is clear too (0x20, set in the map: another item starts
    //   it, through equip): mission 1's platform on the acid stopped for
    //   good after a load
    //   (issue #33). The loop starts again towards the waypoint in QHi's low
    //   nibble, the one the platform was heading for.
    // - A moving laser (BLASERNS, BLASEREW: BLASER fn 0x20 moves the lasers
    //   of a group, QLo, and sets the bit on each; BLASER1: its own fn 0x20)
    //   is started by its enterFastArea only while the bit is clear; its
    //   leaveFastArea clears it. Saved moving, the lasers stood still after a
    //   load (issue #41); walking far away and back started them again. The
    //   bit is cleared: the fast area rebuilt below starts them, as that walk.
    // - A wall gun (LAZERNS, LAZEREW) fires in its event 0x20, a loop that
    //   sets the bit and returns at once if it is already set; equip (a
    //   TRIGGER) starts it, equip 0 or leaveFastArea stop it and clear the
    //   bit. Saved firing, it never fired again (issue #41): the trigger
    //   that started it had been passed. The bit is cleared and the loop
    //   started again in the rebuilt fast area. (Started by equip with an
    //   argument above 1, the original stops it after 30 ticks; that stop
    //   is a process too, lost: it fires until it leaves the fast area.)
    //   Only the guns of frames 0..3: a damaged one (frame 4 and above,
    //   which equip ignores) keeps the bit with no loop in the original
    //   saves (SAVEGAME.13: 3573 and 8014, frame 6, no process of theirs
    //   among entries 100+), and the loop would make it fire again.
    // Not here: FFFLOOR / FFFLOOR2 (bit 0x1000 is the floor's lasting
    // state), ELEVAT (a ride also holds the items on the platform) and the
    // cameras (CAMERANS, CAMERAEW, CAMERACO: the bit marks an alarm given;
    // their enterFastArea starts their loop whatever the bit, and the loop
    // clears it once the player is out of their sight).
    const UsecodeFile& usecode = machine_->usecode();
    std::vector<std::pair<ObjId, std::uint16_t>> restarts;
    std::vector<ObjId> hovers;
    std::vector<ObjId> wall_guns;
    world_->for_each([&](const Item& i) {
        if (!(i.flags & 0x1000) || i.parent || !usecode.has_class(i.shape)) return;
        const std::string cls = usecode.class_name(i.shape);
        const bool laser = cls == "BLASERNS" || cls == "BLASEREW" || cls == "BLASER1";
        const bool wall_gun = (cls == "LAZERNS" || cls == "LAZEREW") && i.frame < 4;
        if (cls == "KEYPADNS" || cls == "KEYPADEW" || laser || wall_gun) {
            if (Item* item = world_->get(i.id)) item->flags &= static_cast<std::uint16_t>(~0x1000);
            if (wall_gun) wall_guns.push_back(i.id);
        } else if (cls == "TIMER") {
            restarts.emplace_back(i.id, std::uint16_t{0x20});
        } else if (cls == "ROLLB_NS" || cls == "ROLLB_EW") {
            restarts.emplace_back(i.id, std::uint16_t{0x21});
        } else if (cls == "HOVER1" || cls == "HOVER_EW" || cls == "HOVER_NS") {
            hovers.push_back(i.id);
        }
    });
    // Items saved while TRIGGER worked on them (its lock, status 0x1000, see
    // kTriggerDoorShapes) kept the lock with no process to release it: the
    // next TRIGGER waited for them forever, the keypad or switch did nothing
    // and the door stayed shut (issue #18, an autosave made just after a
    // keypad's code: door 618 and the 65 other items of its link, markers
    // without usecode). The locks are those of the doors DOOR moves and of
    // the linked items (quality low byte) without a usecode class: no
    // script of their own uses the bit; the one such item found with it in
    // the original saves, 0x4E1, has no link. The work is dropped, as the
    // other processes: the keypad, already unlocked, opens the door again.
    world_->for_each([this, &usecode](const Item& i) {
        if (!(i.flags & 0x1000) || i.parent) return;
        const bool door = std::find(std::begin(kTriggerDoorShapes), std::end(kTriggerDoorShapes), i.shape) !=
                          std::end(kTriggerDoorShapes);
        const bool linked_marker = !usecode.has_class(i.shape) && (i.quality & 0xFF) != 0;
        if (!door && !linked_marker) return;
        if (Item* locked = world_->get(i.id)) locked->flags &= static_cast<std::uint16_t>(~0x1000);
    });
    if (world_->hooks().start_event) {
        for (const auto& [id, event] : restarts) world_->hooks().start_event(id, event);
    }
    if (world_->hooks().call_class_event) {
        // HOVER1_0047's spawn: HOVER fn 0x21 with the platform's id.
        for (ObjId id : hovers) {
            const std::uint8_t args[] = {static_cast<std::uint8_t>(id), static_cast<std::uint8_t>(id >> 8)};
            world_->hooks().call_class_event("HOVER", 0x21, id, args);
        }
    }
    // The resistance's scenery guards (REB_GAR) keep their rest frame in
    // QLo: enterFastArea copies the current frame there, then the guard
    // either leaves (frame 32, empty) or moves forever, 7 frames up and back
    // down; leaveFastArea puts the rest frame back. Saved halfway through a
    // move (issue #33, item 673 of map 40: frame 31, rest 24), the fast area
    // rebuilt below took frame 31 for the rest frame: from then on he went
    // up through 32 (empty) and 33..38 (no such frames), blinking out at
    // each move. The guards saved in the fast area leave it first, as their
    // process ends: their rest frame back, they enter it again as on arrival.
    if (world_->hooks().start_event) {
        std::vector<ObjId> guards;
        world_->for_each([&](const Item& i) {
            if (!(i.flags & kItemFastArea) || i.parent || !usecode.has_class(i.shape)) return;
            if (usecode.class_name(i.shape) == "REB_GAR") guards.push_back(i.id);
        });
        for (ObjId id : guards) world_->hooks().start_event(id, 0x10);
    }
    world_->clear_fast_area();
    // The eggs' hatchers stand for the saved ones: an egg the player stands
    // in had hatched already (start_egg_hatcher, issue #26).
    restoring_fast_area_ = true;
    world_->set_camera(player->x, player->y, player->z);
    restoring_fast_area_ = false;
    if (world_->hooks().start_event) {
        for (ObjId id : wall_guns) {
            const Item* gun = world_->get(id);
            if (gun && (gun->flags & kItemFastArea)) world_->hooks().start_event(id, 0x20);
        }
    }
    // A spider bomb let loose (CRU_SPID, item 0x560) becomes the crawler
    // 0x584, steered by the player's facing in its thrower's event 0x20, a
    // loop whose process the load drops: saved on its way, it stood still
    // for good (No Regret issue #6, same class). The crawler gets status 0x80
    // from that loop, the only usecode that makes it. It turns back into the
    // item the loop starts from, which makes a new crawler at the same place:
    // its 500 steps start again and the release sound (91) plays again. Not
    // handled: a bomb still in its release (the end of use(), lost too),
    // lying as the item 0x560 as any other on the floor.
    if (world_->hooks().call_class_event) {
        std::vector<ObjId> spiders;
        world_->for_each([&](const Item& i) {
            if (i.shape == 0x584 && !i.parent && (i.flags & 0x80)) spiders.push_back(i.id);
        });
        for (ObjId id : spiders) {
            Item* crawler = world_->get(id);
            if (!crawler) continue;
            world_->set_shape(*crawler, 0x560);
            world_->set_frame(*crawler, 0);
            const std::uint8_t args[] = {static_cast<std::uint8_t>(id), static_cast<std::uint8_t>(id >> 8)};
            world_->hooks().call_class_event("CRU_SPID", 0x20, id, args);
        }
    }
    // An NPC saved while its death played (dead, last action 0x12 or 0x14,
    // short of the action's last frame): without its animation process it
    // would stay as it was, often still standing, and never become a body
    // (TEST11, docs/bugs.md). The death is finished at once: the action's
    // last frame, and its event calledFromAnim (0x0E), from which the NPC
    // classes start NPCDEATH. Replaying the animation would not do: out of
    // the fast area its steps are refused.
    for (ObjId id = 2; id < 256; ++id) {
        Item* npc = world_->get(id);
        if (!npc || (npc->z & 0xFF) == 254 || !world_->is_dead(id)) continue;
        const std::uint16_t last = world_->npc_word(id, npc::kLastAnim);
        if (last != 0x12 && last != 0x14) continue;
        const AnimAction* a = anims_.action(npc->shape, last);
        if (!a || a->frame_count() == 0) continue;
        const AnimFrame* end = a->frame(world_->npc_direction(id), a->frame_count() - 1);
        if (!end || npc->frame == end->frame || actor_busy(*kernel_, id)) continue;
        world_->set_frame(*npc, end->frame);
        if (end->mirrored) npc->flags |= 0x0020;
        else npc->flags &= static_cast<std::uint16_t>(~0x0020);
        world_->npc_record(id)[npc::kAnimFrame] = static_cast<std::uint8_t>(a->frame_count() - 1);
        if (end->event && world_->hooks().start_event) world_->hooks().start_event(id, ActorAnimProcess::kCalledFromAnimEvent);
    }
    // 1200:02BF: the music of the saved game, from its start.
    if (audio_) {
        const auto track = save.entry(70);
        const auto flags = save.entry(71);
        if (track.size() >= 2 && flags.size() >= 2) {
            audio_->music.restore(track[0] | track[1] << 8, flags[0] | flags[1] << 8);
        }
    }
    world_->state.status_bar_visible = true;
    apply_status_bar_mouse_range();
    // Game_start (1028:0000), a game loaded: the game palette, the colour
    // cycling resumed.
    world_->state.cycle_paused = false;
}

// @orig 1058:0115
void Game::save_game(int slot) {
    if (slot < 1 || slot > LoadScreen::kNames) throw std::runtime_error("no save slot " + std::to_string(slot));
    FlexWriter flex(1024);
    auto bytes = [](std::initializer_list<std::uint32_t> words, std::size_t width) {
        std::vector<std::uint8_t> out;
        for (std::uint32_t w : words) {
            for (std::size_t b = 0; b < width; ++b) out.push_back(static_cast<std::uint8_t>(w >> (8 * b)));
        }
        return out;
    };
    // Entry 9: the slot's name, 32 bytes (DS:7964); 90: the alert (DS:135C);
    // 91: Weasel's introduction played (DS:5ECF).
    std::vector<std::uint8_t> name(32, 0);
    const std::string& text = save_names_[static_cast<std::size_t>(slot - 1)];
    std::copy_n(text.begin(), std::min<std::size_t>(text.size(), 31), name.begin());
    flex.add(9, name);
    flex.add(90, bytes({world_->state.alert_active ? 1u : 0u}, 1));
    flex.add(91, bytes({weasel_intro_played_ ? 1u : 0u}, 1));
    // Saves store one pose and no animation process. Use a stock kneeling
    // pose after importing the roll so the save can still open in No Remorse.
    std::vector<Item> poses;
    auto npc_table = world_->npc_table();
    std::vector<std::uint8_t> saved_npcs(npc_table.begin(), npc_table.end());
    const auto save_posed = [&](const Item& item, std::uint16_t action, const AnimFrame& frame) {
        Item& posed = poses.emplace_back(item);
        posed.frame = frame.frame;
        posed.flags &= static_cast<std::uint16_t>(~kItemFlipped);
        if (frame.mirrored) posed.flags |= kItemFlipped;
        const auto r = std::span(saved_npcs).subspan(item.id * kNpcRecordSize, kNpcRecordSize);
        r[npc::kLastAnim] = static_cast<std::uint8_t>(action);
        r[npc::kLastAnim + 1] = static_cast<std::uint8_t>(action >> 8);
        r[npc::kFrameHigh] = static_cast<std::uint8_t>(frame.frame >> 8);
        r[npc::kAnimFrame] = 0;
        npc_table = saved_npcs;
    };
    // The same for the enemies that side step or kneel (enemy_moves.hpp):
    // saved in their combat stance, standing.
    for (ObjId id = 2; id < 256; ++id) {
        const Item* item = world_->get(id);
        if (!item || !is_enemy_move(world_->npc_word(id, npc::kLastAnim)) || world_->is_dead(id)) continue;
        constexpr auto stand = static_cast<std::uint16_t>(ActorAction::kCombatStand);
        const AnimAction* stance = anims_.action(item->shape, stand);
        const AnimFrame* frame = stance ? stance->frame(world_->npc_direction(id), 0) : nullptr;
        if (!frame) continue;
        saved_npcs[id * kNpcRecordSize + npc::kFlags13] &= static_cast<std::uint8_t>(~0x04);
        save_posed(*item, stand, *frame);
    }
    constexpr auto roll = NoRegretMoves::kFrontRoll;
    if (no_regret_moves_.installed() && world_->npc_word(1, npc::kLastAnim) == roll) {
        const auto* item = world_->get(1);
        const auto kneel = remap_action(*world_, 1, static_cast<std::uint16_t>(ActorAction::kKneelingPistol));
        const auto* stance = anims_.action(1, kneel);
        if (item && item->shape == 1 && stance) {
            if (const auto* frame = stance->frame(world_->npc_direction(1), 0)) save_posed(*item, kneel, *frame);
        }
    }
    flex.add(0, world_->saved_item_table(poses));
    flex.add(1, world_->saved_item_lists());
    flex.add(10, npc_table);
    // Entry 20 (NPC_10f0_390d): the player block, with the state of
    // SYSTEM.C's generator taken just before (random_get_seed, DS:7E12).
    const GameState& s = world_->state;
    std::array<std::uint8_t, 0x15> player = s.player_block;
    auto put = [&](std::size_t at, std::uint32_t v, std::size_t width) {
        for (std::size_t b = 0; b < width; ++b) player[at + b] = static_cast<std::uint8_t>(v >> (8 * b));
    };
    put(0x00, 1, 2);
    put(0x02, s.avatar_in_stasis ? 1 : 0, 2);
    put(0x04, s.random_state, 4);
    put(0x0B, s.difficulty, 2);
    put(0x0D, s.keycards, 4);
    put(0x11, s.battery, 2);
    flex.add(20, player);
    for (int part = 0; part < 3; ++part) flex.add(static_cast<std::size_t>(50 + part), world_->saved_tracker(part));
    // Entry 60 (FLAG_1410_02e7): the usecode globals, DS:65A8 bytes (the
    // size of UNKDS.DAT, 0x42).
    flex.add(60, std::span(machine_->globals()).first(kSavedGlobals));

    // Entries 70, 71 (STDINT_1200_0311): the music track and its flags.
    flex.add(70, bytes({static_cast<std::uint32_t>(audio_ ? audio_->music.current() : 0)}, 2));
    flex.add(71, bytes({static_cast<std::uint32_t>(audio_ ? audio_->music.flags() : 0)}, 2));
    const auto& dir = save_dir_;
    std::filesystem::create_directories(dir);
    flex.write(dir / ("SAVEGAME." + std::to_string(slot)));
}

// @orig none: port-only autosave
void Game::autosave() {
    if (!played_config().autosave || modal() || movie_ || !world_ || !world_->get(1) || world_->is_dead(1) ||
        world_->state.controlled_npc != 1) {
        return;
    }
    try {
        set_save_name(kAutoSave, tr("AUTOSAVE"));
        save_game(kAutoSave);
        autosave_icon_us_ = kAutosaveIconUs;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "autosave: %s\n", e.what());
    }
}

// @orig none: port-only autosave
void Game::request_autosave() {
    if (!played_config().autosave) return;
    autosave_pending_ = true;
    autosave_due_ = kernel_->ticks() + kAutosaveDelayTicks;
}

// @orig none: port-only autosave
void Game::wait_for_script_line(std::uint32_t lineage) {
    autosave_lineage_ = lineage;
    autosave_give_up_ = kernel_->ticks() + kAutosaveLineageTicks;
}

// @orig none: port-only autosave
void Game::draw_autosave_icon(Surface8& screen) {
    if (autosave_icon_us_ == 0) return;
    if (floppy_.empty()) {
        // The nearest colours of the game palette, but not the cycling ones (0..14).
        const Palette& palette = world_->state.game_palette;
        for (const std::uint32_t pixel : kFloppyPixels) {
            std::uint8_t best = kTransparentIndex;
            if ((pixel & 0xFF) != 0) {
                const int r = static_cast<int>(pixel >> 24), g = static_cast<int>(pixel >> 16 & 0xFF),
                          b = static_cast<int>(pixel >> 8 & 0xFF);
                int best_distance = 1 << 30;
                for (int i = 15; i < kTransparentIndex; ++i) {
                    const Rgb& c = palette.colors[static_cast<std::size_t>(i)];
                    const int dr = r - c.r, dg = g - c.g, db = b - c.b;
                    const int distance = dr * dr + dg * dg + db * db;
                    if (distance < best_distance) {
                        best_distance = distance;
                        best = static_cast<std::uint8_t>(i);
                    }
                }
            }
            floppy_.push_back(best);
        }
    }
    // Top right, each pixel of the icon doubled.
    const int x0 = kScreenWidth - kFloppyWidth * kFloppyScale - kFloppyMargin, y0 = kFloppyMargin;
    for (int y = 0; y < kFloppyHeight * kFloppyScale; ++y) {
        for (int x = 0; x < kFloppyWidth * kFloppyScale; ++x) {
            const std::uint8_t index = floppy_[static_cast<std::size_t>(y / kFloppyScale * kFloppyWidth + x / kFloppyScale)];
            if (index != kTransparentIndex) screen.row(y0 + y)[x0 + x] = index;
        }
    }
}

// @orig none: port addition (F3, the original game)
void Game::toggle_original_view() {
    original_view_ = !original_view_;
    if (original_view_) original_config_ = config_.without_enhancements();
    view_label_us_ = kViewLabelUs;
    view_label_ = original_view_ ? tr("ORIGINAL GAME") : tr("ENHANCED GAME");
}

// The label of the view just switched to, in the screen's top left
// corner, for a moment: the main menu's version font (it has its own
// colours, so it is drawn on a scratch surface), in the palette's nearest
// white over a black shadow.
// @orig none: port addition (F3, the original game)
void Game::draw_view_label(Surface8& screen) const {
    if (view_label_us_ == 0 || !world_) return;
    const std::string_view text = view_label_;
    const TextWriter writer(fonts_, kViewLabelFont);
    constexpr int kPad = 4, kAbove = 32, kHeight = 48;
    Surface8 scratch(writer.measure(text).width + 2 * kPad, kHeight);
    TextWriter(fonts_, kViewLabelFont).print(scratch, kPad, kAbove, text);
    // The nearest colours, but not the cycling ones (0..14).
    const auto nearest = [this](int r, int g, int b) {
        int best = 15, best_distance = 1 << 30;
        for (int i = 15; i < 255; ++i) {
            const Rgb& c = palette().colors[static_cast<std::size_t>(i)];
            const int distance = (r - c.r) * (r - c.r) + (g - c.g) * (g - c.g) + (b - c.b) * (b - c.b);
            if (distance < best_distance) best = i, best_distance = distance;
        }
        return static_cast<std::uint8_t>(best);
    };
    const std::uint8_t white = nearest(255, 255, 255), black = nearest(0, 0, 0);
    // Under the pictures of what was just picked up, which are drawn there too.
    int below = 0;
    const auto& picked = world_->state.pickups.entries();
    for (int i = 0; i < PickupList::kEntries && !sprites_suspended_; ++i) if (picked[static_cast<std::size_t>(i)].name) below = (i + 1) * PickupArea::kSpacing;
    const int x0 = kFloppyMargin - kPad, y0 = kFloppyMargin + 16 - kAbove + below;  // the capitals' top 8 px down
    for (const auto& [shift, colour] : {std::pair{1, black}, std::pair{0, white}}) {
        for (int sy = 0; sy < scratch.height; ++sy) {
            for (int sx = 0; sx < scratch.width; ++sx) {
                const int dx = x0 + sx + shift, dy = y0 + sy + shift;
                if (scratch.row(sy)[sx] && dx >= 0 && dy >= 0 && dx < screen.width && dy < screen.height)
                    screen.row(dy)[dx] = colour;
            }
        }
    }
}

// @orig none: save directory of the port (tests)
void Game::set_save_dir(const std::filesystem::path& dir) {
    save_dir_ = dir;
    save_names_ = LoadScreen::read_names(dir);
}

// @orig none: port addition (save names without a keyboard)
std::function<std::string()> Game::auto_save_name_function() const {
    if (!auto_save_names_) return {};
    return [] {
        const std::time_t now = std::time(nullptr);
        std::tm local{};
#ifdef _WIN32
        localtime_s(&local, &now);
#else
        localtime_r(&now, &local);
#endif
        return LoadScreen::dated_name(local);
    };
}

// @orig 1058:0528

void Game::set_save_name(int slot, const std::string& name) {
    if (slot < 1 || slot > LoadScreen::kNames) return;
    save_names_[static_cast<std::size_t>(slot - 1)] = name.substr(0, 31);
}

// @orig 1008:041A 1048:0429
void Game::save_named(int slot, const std::string& name) {
    // The save screen: the name is set, then the free space of the drive is
    // checked (GAMEPAL_1048_0429, 500000 bytes at least); without it, the
    // message DS:00A3 instead of the save.
    set_save_name(slot, name);
    std::error_code ec;
    const auto space = std::filesystem::space(save_dir_, ec);
    if (!ec && space.available < 500000) {
        show_message("ERROR:\n\nUnable to save game.\n\nPlease free up 5 Megs of drive space.");
        return;
    }
    save_or_report(slot);
}

// @orig none: a failed write is reported instead of ending the game
bool Game::save_or_report(int slot) {
    try {
        save_game(slot);
        return true;
    } catch (const std::exception& e) {
        show_message(std::string("ERROR:\n\nUnable to save game.\n\n") + e.what());
        return false;
    }
}


// @orig 1410:0051
void Game::set_globals(std::span<const std::uint8_t> bytes) {


    auto& globals = machine_->globals();
    std::fill(globals.begin(), globals.end(), std::uint8_t{0});
    std::copy_n(bytes.begin(), std::min(bytes.size(), globals.size()), globals.begin());
}

// @orig 1028:0000
void Game::new_game(int difficulty) {
    reset_world();
    // FLAG_1410_0051(0): the globals' initial values.
    {
        std::ifstream in(files_.find("USECODE/UNKDS.DAT"), std::ios::binary);
        const std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        set_globals(bytes);
    }
    // MusicProcess::I_stopMusic: the mission's scripts start its music.
    if (audio_) audio_->music.stop();
    GameState& s = world_->state;
    s.difficulty = static_cast<std::uint16_t>(difficulty >= 1 && difficulty <= 4 ? difficulty : 3);
    // The difficulty screen's choice (13D0:2975 / 29B3): the BA-40 needs
    // ammunition above level 1.
    dtable::set_difficulty(s.difficulty);
    // Game_start: the colour cycling stays paused until the mission's
    // scripts fade the game palette in.
    s.cycle_paused = true;

    // NPC_10f0_000c: item 1, shape 1, frame 0, NPC number 1, not on any map
    // yet; NPC_10f0_385c: 150 hit points, no keycard, no battery.
    Item player;
    player.id = 1;
    player.shape = 1;
    player.npc_number = 1;
    player.off_map = true;
    world_->add_with_id(std::move(player));
    world_->set_npc_word(1, 0x00, 150);
    s.keycards = 0;
    s.keycard_frames.fill(0);
    s.battery = 0;
    s.avatar_in_stasis = false;

    // The datalink, dropped at the player's feet then picked up, and a
    // container put in him.
    if (world_->create(0x4D4, 0)) {
        const Item& p = *world_->get(1);
        add_item_cru(*world_, world_->pop_to_coords(p.x, p.y, p.z), false);
    }
    if (world_->create(0x598, 0)) world_->pop_to_container(1);

    // CameraProcess::I_setCenterOn(1), then the first mission.
    s.camera_target = 1;
    start_teleport_to_egg(*kernel_, *world_, start_map_, start_egg_, true, true);
    s.status_bar_visible = true;
    apply_status_bar_mouse_range();
}

// @orig 11D8:31CF
void Game::update(std::uint32_t elapsed_us) {
    player_heading_elapsed_ = std::min(elapsed_us, 100000u) / 1000000.f;
    // The enhancements window edits config_ in place; F3 plays without its
    // enhancements (played_config).
    if (original_view_) original_config_ = config_.without_enhancements();
    const GameConfig& played = played_config();
    apply_voxel_config();
    no_regret_moves_.apply(anims_, weapon_overlay_, played.front_roll, played.crouched_steps);
    if (world_) {
        world_->set_no_regret_moves(no_regret_moves_.installed() && played.front_roll,
                                    no_regret_moves_.installed() && played.crouched_steps);
        world_->set_follow_player(played.follow_player);
        world_->set_precise_aim(played.precise_aim);
        world_->set_advanced_ai(played.advanced_ai);
        world_->set_fire_on_move(played.fire_on_move);
        world_->set_realistic_reach(played.realistic_reach);
        world_->set_smooth_falls(played.smooth_falls);
        world_->set_remains_loot(played.remains_loot);
        world_->set_minigun(played.minigun);
        // The minigun's barrels stop for a menu or a window (their sounds
        // would loop on).
        if (modal() && kernel_ && world_->state.minigun != 0) stop_minigun(*kernel_, *world_);
        world_->set_railgun(played.railgun);
        if (modal() && kernel_) stop_railgun(*kernel_, *world_);
        world_->set_fix_original_bugs(played.fix_original_bugs);
    }
    // Port addition: from 24 to 31 December, with the CHRISTMAS MODE option
    // on, the missions' tracks play the Christmas music (Music::set_christmas):
    // from the next track asked for, as in No Regret.
    if (audio_) audio_->music.set_christmas(christmas_ && played.christmas);
    // The right stick aims for whichever NPC is controlled (a robot taken over
    // too), with the fire key's conditions (CombatControl::handle_key): not
    // for a dead NPC, nor for the player held in stasis.
    const ObjId aim_npc = world_ ? world_->state.controlled_npc : 0;
    const bool spider = free_movement_ && spider_control_active();
    if (!spider && aim_stick_ && aim_npc != 0 && !modal() && !movie_ && !world_->is_dead(aim_npc) &&
        !(aim_npc == 1 && world_->state.avatar_in_stasis)) {
        aim_at_angle(*kernel_, *world_, anims_, aim_stick_deg_, played.draw_on_aim);
    } else if (!spider && world_) {
        drop_stick_crosshair(*world_);
        if (aim_npc != 0 && !modal() && !movie_ && !world_->is_dead(aim_npc) &&
            !(aim_npc == 1 && world_->state.avatar_in_stasis))
            finish_stick_turn(*kernel_, *world_, anims_);
    }
    // Outside the kernel slice: a key repeat can choose a save from within it.
    if (pending_load_) {
        const int slot = pending_load_;
        pending_load_ = 0;
        if (std::filesystem::exists(save_dir_ / ("SAVEGAME." + std::to_string(slot)))) {
            load_save(slot);
            keyboard_.restart_clock(kernel_->ticks());
        }
        if (pending_notice_) {
            // F4: the notice once the game is loaded, in the menu mode again.
            const std::uint16_t shape = pending_notice_;
            pending_notice_ = 0;
            enter_menu_mode();
            notify(shape);
        }
    }
    if (pending_new_game_) {
        const int difficulty = pending_new_game_;
        pending_new_game_ = 0;
        leave_no_limit();
        new_game(difficulty);
    }
    if (pending_no_limit_) {
        const int difficulty = pending_no_limit_;
        pending_no_limit_ = 0;
        no_limit_end_ = 0;
        if (!start_no_limit(difficulty)) open_menu(menu_no_game_);
    }
    if (no_limit() && !modal() && !movie_) watch_objective();
    if (no_limit_end_ && !modal() && !movie_) end_no_limit_mission();
    autosave_icon_us_ -= std::min(autosave_icon_us_, elapsed_us);
    view_label_us_ -= std::min(view_label_us_, elapsed_us);
    // Port addition: the rail gun's shots fade.
    if (modal() || movie_) rail_beams_.clear();
    else rail_beams_.advance(elapsed_us / 1e6);
    const bool can_steer = free_movement_ && !spider && !modal() && !movie_ && world_->state.controlled_npc == 1 &&
                           !world_->state.avatar_in_stasis && !world_->is_dead(1);
    const auto aim_heading = can_steer ? player_aim_heading() : std::nullopt;
    if (aim_heading || (world_->npc_direction(1) & 15) != relative_direction_) relative_heading_.reset();
    const auto steering = move_stick_heading_ ? move_stick_heading_ : relative_heading_;
    world_->set_player_steering(can_steer ? steering : std::nullopt);
    // Port addition (moving_fire.hpp): he advances with his gun out the way the
    // stick pushes, and aims there.
    if (auto& aim = world_->state.aim; can_steer && steering && aim.active && world_->fire_on_move() &&
                                       armed_advance(world_->npc_word(1, npc::kLastAnim))) {
        const double turns = *steering / 16.0 - 0.25;
        aim.angle = static_cast<int>(std::lround((turns - std::floor(turns)) * 360)) % 360;
        aim.crosshair_dirty = true;
    }
    std::optional<float> action_heading;
    if (can_steer) {
        const auto* anim = current_anim(*kernel_, 1);
        const auto rise = static_cast<std::uint16_t>(ActorAction::kRiseFromKneeling);
        if (anim && (anim->action() == rise || holstering(anim->action()))) {
            action_heading = player_heading_valid_ ? player_heading_ : float(world_->npc_direction(1));
        } else {
            action_heading = aim_heading ? aim_heading : steering;
        }
        if (!action_heading && (world_->npc_direction(1) & 15) == last_stick_direction_)
            action_heading = last_stick_heading_;
    }
    world_->set_player_action_heading(action_heading);
    if (movie_) {
        // The game is frozen while the movie plays (the original plays it
        // inside the intrinsic).
        update_laser(elapsed_us);
        update_movie(elapsed_us);
        mix_elapsed(elapsed_us);
        return;
    }
    dispatch_mouse();
    if (!modal()) world_->update_follow_camera(elapsed_us);
    const std::uint32_t before = kernel_->ticks();
    // Port: a frame spanning several ticks (slow drawing of a large view) gets
    // one pass per tick, up to 4, instead of the game slowing down.
    constexpr int kMaxPasses = 4;
    constexpr std::uint32_t kTickUs = (1'000'000 + Kernel::kTicksPerSecond - 1) / Kernel::kTicksPerSecond;
    std::uint32_t left = elapsed_us;
    for (int pass = 1;; ++pass) {
        const std::uint32_t to_tick = kernel_->us_to_next_tick();
        const bool more = pass < kMaxPasses && left >= to_tick + kTickUs;
        const std::uint32_t step = more ? to_tick : left;
        kernel_->advance_time(step);
        kernel_->run_slice();
        left -= step;
        if (!more || movie_ || kernel_->slice_interrupted()) break;
    }
    // Port addition: after the pass, so that the beam turns in the same frame
    // as the gun.
    update_laser(elapsed_us);
    // Port addition (advanced AI): the idle enemies look out for the player.
    if (const std::uint32_t now = kernel_->ticks();
        world_->advanced_ai() && !modal() && !movie_ && (now < spotted_tick_ || now >= spotted_tick_ + kSpotTicks)) {
        spotted_tick_ = now;
        spot_on_screen(*kernel_, *world_, anims_);
    }
    // The drawing of the view: one animation pass at most, whatever the
    // frame rate (issue #42).
    if (!movie_) animate_scenery();
    if (played_config().barrel_leaks) burn_in_fires();
    // Port addition: the glass debris fly and the piles follow them.
    if (config_.debris) glass_debris_.advance(*world_, kernel_->ticks());
    else if (!glass_debris_.empty()) glass_debris_.clear();
    // Port addition: the scenery's debris and the casings blasts threw fly.
    scenery_debris_.keep(config_.debris, config_.casings);
    if (config_.debris || config_.casings) scenery_debris_.advance(*world_, kernel_->ticks());
    if (config_.debris) scenery_debris_.watch(*world_, shapes_, kernel_->ticks());
    // Port addition (the Christmas mode): the bells ring while baubles fly,
    // the fireworks burn in the game's time.
    if (christmas_on()) {
        std::vector<ObjId> rockets;
        kernel_->for_each_process([&](const Process& p) {
            if (p.type() != ProjectileProcess::kType) return;
            const ObjId sprite = static_cast<const ProjectileProcess&>(p).sprite();
            if (const Item* item = world_->get(sprite); item && is_rocket_sprite(*item)) rockets.push_back(sprite);
        });
        christmas_rockets_.ring(*world_, audio_.get(), rockets);
        christmas_rockets_.advance((kernel_->ticks() - christmas_tick_) / double(Kernel::kTicksPerSecond));
    } else if (christmas_rockets_.active() || christmas_rockets_.ringing()) {
        christmas_rockets_.clear(audio_.get());
    }
    christmas_tick_ = kernel_->ticks();
    if (autosave_lineage_) {
        bool running = false;
        kernel_->for_each_process([&](const Process& p) { running |= p.lineage() == autosave_lineage_; });
        // The time limit counts once the player may act: a script can keep
        // him still for long (the camera view of a terminal, issue #47).
        if (modal() || !player_may_act(*world_)) {
            autosave_give_up_ = std::max(autosave_give_up_, kernel_->ticks() + kAutosaveLineageTicks);
        }
        if (!running || kernel_->ticks() >= autosave_give_up_) autosave_lineage_ = 0;
    }
    if (autosave_pending_ && kernel_->ticks() >= autosave_due_ && !autosave_lineage_ && !modal() &&
        player_may_act(*world_)) {
        autosave_pending_ = false;
        autosave();
    }
    if (end_credits_pending_ && !modal()) play_end_credits();
    if (!modal()) selection_tick(*world_);
    mix_elapsed(elapsed_us);
    if (menu_) {
        poll_online();
        menu_->update(kernel_->ticks());
        run_credits(before);
    }
    if (screen_) {
        // Weasel's shop closes itself at one of its steps.
        screen_->update(kernel_->ticks());
        if (screen_->closed()) close_screen();
        else if (const Palette* p = screen_->palette()) world_->state.screen_palette = *p;
    }
    apply_status_bar_mouse_range();
}

// The laser sight follows the aim, in the game only.
// @orig none: port addition (laser sight)
void Game::update_laser(std::uint32_t elapsed_us) {
    std::optional<LaserAim> laser;
    if (config_.laser_sight && !original_view_ && world_ && !modal() && !movie_ && !sprites_suspended_)
        // Under the voxel Silencer the gun turns smoothly, with his heading.
        laser = laser_aim(*world_, anims_,
                          voxel_was_visible_ && player_heading_valid_ && world_->state.controlled_npc == 1
                              ? std::optional<float>(player_heading_)
                              : std::nullopt);
    laser_sight_.set_colour(laser_colour(config_.laser_colour));
    laser_sight_.update(laser, elapsed_us / 1e6);
}

// Whether the beam is drawn: not while the player draws his gun (7, 0xC for
// the big ones: the aiming mode is on from the start) and it does not show yet.
// @orig none: port addition (laser sight)
bool Game::laser_shown() const {
    if (!laser_sight_.visible()) return false;
    if (gun_tip_ || world_->state.controlled_npc != 1) return true;
    const std::uint16_t action = world_->npc_word(1, npc::kLastAnim);
    return action != 7 && action != 0xC;
}

// @orig 1038:01B1
void Game::count_game_pass() {
    if (modal()) return;
    ++game_passes_;
    scenery_due_ = true;
}

// @orig 1188:1719
void Game::animate_scenery() {
    if (!scenery_due_ || modal()) return;
    scenery_due_ = false;
    animate_items(*world_, game_passes_, animated_at_, [this](std::uint16_t shape) {
        const Shape* s = shapes_.get(shape);
        return s ? static_cast<int>(s->frames().size()) : 0;
    });
    animated_at_ = game_passes_;
}

// @orig none: audio clock of the port
void Game::mix_elapsed(std::uint32_t elapsed_us) {
    if (!audio_ || audio_device_) return;
    mixed_us_ += elapsed_us;
    const std::uint64_t due = mixed_us_ * AsylumMixer::kMixRate / 1'000'000;
    const std::size_t count = static_cast<std::size_t>(due - mixed_samples_);
    mixed_samples_ = due;
    std::vector<std::int16_t> scratch;
    std::vector<std::int16_t>& out = capture_ ? captured_ : scratch;
    const std::size_t from = out.size();
    out.resize(from + count);
    audio_->mixer.mix(out.data() + from, count);
}

// @orig 1468:3F77 1468:4060 1468:4169
void Game::play_movie(const std::string& name, MovieKind kind) {
    if (movie_) return;
    Surface8 screen(kScreenWidth, kScreenHeight);
    render_view(screen, nullptr, true);
    start_movie(name, kind, std::move(screen));
}

// @orig 1468:03E3 1468:3ABC
void Game::start_movie(const std::string& name, MovieKind kind, Surface8 screen) {
    const std::string base = "FLICS/" + movie_base_name(name);
    const std::filesystem::path avi = files_.find(base + ".AVI");
    std::optional<AviMovie> movie;
    try {
        movie = AviMovie::load(avi);
    } catch (const std::exception&) {
        return;  // 1468:2F7C: no such movie, nothing happens
    }
    std::vector<MovieSubtitle> subtitles;
    if (config_.subtitles && kind != MovieKind::kOverlay) {
        subtitles = load_movie_subtitles(files_.find(base + ".TXT"), fonts_, MoviePlayer::kSubtitleFont);
    }
    movie_ = std::make_unique<MoviePlayer>(std::move(*movie), kind, std::move(subtitles), config_.big_video,
                                           std::move(screen), world_->state.screen_palette, gumps_, fonts_);
    // 1468:3ABC: the colour cycling pauses.
    world_->state.cycle_paused = true;
    movie_resumes_cycle_ = !world_->state.movie_keeps_cycle_paused;
    // Port addition (issue #24): the original stops a movie whenever one of
    // its keys is down (1468:2869), even the one that started it. Enter and
    // Space use a computer whose usecode plays an overlay (MVA03B in
    // mission 3) 2 frames later, the key still held, and the movie vanished
    // at once. A key held from before the movie counts only once released
    // and pressed again.
    for (std::size_t i = 0; i < kMovieStopKeys.size(); ++i) {
        movie_keys_held_at_start_[i] = keyboard_.down(kMovieStopKeys[i], false) != 0;
    }
    kernel_->interrupt_slice();
}

// @orig 1468:03E3 1468:2869
void Game::update_movie(std::uint32_t elapsed_us) {
    movie_->advance(elapsed_us, [this](std::uint8_t scancode) {
        const bool down = keyboard_.down(scancode, false) != 0;
        const auto key = std::find(kMovieStopKeys.begin(), kMovieStopKeys.end(), scancode);
        if (key == kMovieStopKeys.end()) return down;
        bool& stale = movie_keys_held_at_start_[static_cast<std::size_t>(key - kMovieStopKeys.begin())];
        if (!down) stale = false;
        return down && !stale;
    });
    if (movie_->take_playback_start() && audio_) {
        // 1468:03E3: dsfx_stop_all, music_pause (not for an overlay).
        audio_->stop_all();
        if (movie_->kind() != MovieKind::kOverlay) audio_->music.pause();
    }
    if (movie_->take_sound_start() && audio_) {
        movie_sounds_.push_back(movie_->sound());
        if (movie_sounds_.size() > 2) movie_sounds_.pop_front();
        const std::vector<std::int8_t>& pcm = movie_sounds_.back();
        audio_->mixer.play(0, SoundSample{pcm, 0, 0, AviMovie::kAudioRate}, AsylumMixer::kMaxVolume + 1, 0, false);
    }
    world_->state.screen_palette = movie_->palette();
    if (movie_->finished()) end_movie();
}

// @orig 1468:3D7A 1468:3C23
void Game::end_movie() {
    const bool shop_movie = weasel_movie_;
    // 1468:3D7A / 3C23.
    if (audio_) {
        audio_->mixer.stop(0);
        if (movie_->kind() != MovieKind::kOverlay) audio_->music.resume();
    }
    keyboard_.reset();
    if (movie_->kind() != MovieKind::kOverlay) world_->state.screen_palette = movie_->kept_palette();
    // Not under the start-up menu (open while the movies play): the cycling
    // would write the game's colours 1..14 over the menu palette.
    if (movie_resumes_cycle_ && !menu_) world_->state.cycle_paused = false;
    if (weasel_movie_) {
        // 13E0:0CD8: palette_write_hw(DS:058C), DS:6810 +0x40 cleared.
        weasel_movie_ = false;
        world_->state.screen_palette = world_->state.game_palette;
        world_->state.cycle_paused = false;
    }
    movie_.reset();
    // Port addition: a movie of the mission's course (not the shop's, nor the
    // start-up's under the menu) ends: autosave. Once the script that played
    // it has ended, its processes and those they started (Process::lineage),
    // as after a keypad: it often goes on after the movie (a TRIGGER opens
    // the way, a terminal keeps its busy bit 0x1000 until then); saved
    // before, the way stayed shut and the terminal dead (issue #47).
    if (!shop_movie && !menu_ && !end_credits_ && !end_credits_pending_) {
        request_autosave();
        if (movie_lineage_ && played_config().autosave) wait_for_script_line(movie_lineage_);
    }
    movie_lineage_ = 0;
    next_start_up_movie();
}

// @orig 1028:0000
void Game::next_start_up_movie() {
    // Game_start after the end credits: the movies of the start-up, one
    // after the other on a black screen (the credits leave it black); a
    // missing one is skipped. Then the menu gets its music: in the original
    // it only opens now (IRGUMP_13d0_0000), the port opened it before to
    // hold the credits.
    while (!movie_ && !next_movies_.empty()) {
        const std::string next = next_movies_.front();
        next_movies_.erase(next_movies_.begin());
        start_movie(next, MovieKind::kCutsceneNoFade, Surface8(kScreenWidth, kScreenHeight));
    }
    if (!movie_ && end_credits_) {
        end_credits_ = false;
        if (audio_) audio_->music.push(Music::kMenu);
    }
}

// @orig 1020:0C7F
void Game::save_config() {
    if (world_) world_->state.frameskip = config_.frameskip;
    // Port addition: the online check, once the player agreed to it.
    start_online_check();
    if (config_file_.empty()) return;
    try {
        config_.save(config_file_);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
    }
}

// @orig none: port addition, the window mode kept in CRUSADER.CFG (issue #40).
// Writes the file alone: save_config would also start the online check.
void Game::remember_fullscreen(bool on) {
    if (config_.fullscreen == on) return;
    config_.fullscreen = on;
    if (config_file_.empty()) return;
    try {
        config_.save(config_file_);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
    }
}

// The port's online news and update notice (news.hpp).

struct Game::OnlineState {
    std::mutex mutex;
    bool release_done = false, news_done = false;
    std::optional<std::string> release, news;
};

// The first launch's choice (EditionQuestion): the original game is every
// enhancement off, the bindings kept; the enhanced one keeps the fresh
// install's settings. Written at once, so it is asked only once.
// @orig none: port's first launch
void Game::choose_edition(bool original) {
    if (original) config_ = config_.without_enhancements();
    edition_pending_ = false;
    save_config();
}

// @orig none: port's online news
void Game::enable_online(UrlFetch fetch, std::function<void(const std::string&)> open_url, bool synchronous) {
    online_fetch_ = std::move(fetch);
    open_url_ = std::move(open_url);
    online_synchronous_ = synchronous;
    start_online_check();
}

// @orig none: port's online news
void Game::start_online_check() {
    if (!online_fetch_) return;
    // Each file once, when its option is on (the player may switch one on
    // after the other).
    const bool release = config_.check_updates == 1 && !release_asked_;
    const bool news = config_.check_news == 1 && !news_asked_;
    if (!release && !news) return;
    release_asked_ = release_asked_ || release;
    news_asked_ = news_asked_ || news;
    if (!online_state_) online_state_ = std::make_shared<OnlineState>();
    auto run = [state = online_state_, fetch = online_fetch_, release, news] {
        std::optional<std::string> release_json, news_json;
        if (release) release_json = fetch(kLatestReleaseUrl);
        if (news) news_json = fetch(kNewsUrl);
        const std::lock_guard lock(state->mutex);
        if (release) {
            state->release = std::move(release_json);
            state->release_done = true;
        }
        if (news) {
            state->news = std::move(news_json);
            state->news_done = true;
        }
    };
    if (online_synchronous_) {
        run();
        poll_online();
    } else {
        // Detached: a slow network never holds the game, nor its end.
        std::thread(std::move(run)).detach();
    }
}

// @orig none: port's online news
void Game::poll_online() {
    if (!online_state_) return;
    if (release_asked_ != release_received_ || news_asked_ != news_received_) {
        const std::unique_lock lock(online_state_->mutex, std::try_to_lock);
        if (lock.owns_lock()) {
            if (online_state_->release_done && !release_received_) {
                if (online_state_->release) latest_release_ = parse_latest_release(*online_state_->release);
                release_received_ = true;
            }
            if (online_state_->news_done && !news_received_) {
                if (online_state_->news) news_json_ = *online_state_->news;
                news_received_ = true;
            }
        }
    }
    // The news in the language of the port's texts, else the data's.
    const std::string language = !config_.language.empty()                  ? config_.language
                                 : text_language() == Language::English ? "en"
                                 : text_language() == Language::German  ? "de"
                                                                        : "fr";
    if (language == news_language_ || news_json_.empty()) return;
    news_language_ = language;
    news_ = select_news(news_json_, static_cast<std::int64_t>(std::time(nullptr)), parse_semver(port_version_),
                        language);
}

// @orig none: port's online news
bool Game::OnlineMenu::ask() const {
    return game_->online_fetch_ && (game_->config_.check_updates < 0 || game_->config_.check_news < 0);
}

// @orig none: port's online news
void Game::OnlineMenu::answer(bool check) {
    // The question asks for both.
    game_->config_.check_updates = game_->config_.check_news = check ? 1 : 0;
    game_->save_config();
}

// @orig none: port's online news
std::string Game::OnlineMenu::new_version() const {
    const auto& latest = game_->latest_release_;
    const auto current = parse_semver(game_->port_version_);
    if (game_->config_.check_updates != 1 || !latest || !current || latest->version <= *current) return {};
    return latest->version.text();
}

// @orig none: port's online news
void Game::OnlineMenu::open_release() {
    if (!game_->open_url_ || !game_->latest_release_) return;
    const std::string& url = game_->latest_release_->url;
    game_->open_url_(!url.empty() ? url
                                  : "https://github.com/sebsebseb1982/crusader-no-remorse-decomp/releases/latest");
}

// @orig none: port's self-update
void Game::enable_self_update(UpdateHooks hooks, std::filesystem::path install_dir, std::string exe_name,
                              const char* suffix, bool synchronous) {
    if (!suffix || !hooks.fetch || !hooks.download) return;
    self_update_ = SelfUpdate{std::move(hooks), std::move(install_dir), std::move(exe_name), suffix, synchronous};
    install_dir_ok_.reset();
}

// @orig none: port's self-update
bool Game::OnlineMenu::can_install() {
    Game& g = *game_;
    if (!g.self_update_ || !g.latest_release_ || new_version().empty()) return false;
    const SelfUpdate& u = *g.self_update_;
    if (!SelfUpdater(u.hooks, u.install_dir, u.exe_name, u.suffix).can_install(*g.latest_release_)) return false;
    if (!g.install_dir_ok_) g.install_dir_ok_ = install_dir_writable(u.install_dir);
    return *g.install_dir_ok_;
}

// @orig none: port's self-update
void Game::OnlineMenu::install() {
    Game& g = *game_;
    if (!can_install()) return;
    const SelfUpdate& u = *g.self_update_;
    // A new one for each try: a failed or cancelled one is over.
    g.updater_ = std::make_unique<SelfUpdater>(u.hooks, u.install_dir, u.exe_name, u.suffix);
    g.updater_->start(*g.latest_release_, u.synchronous);
}

// @orig none: port's self-update
void Game::OnlineMenu::cancel_install() {
    if (game_->updater_) game_->updater_->cancel();
}

// @orig none: port's self-update
UpdateStatus Game::OnlineMenu::install_status() const {
    return game_->updater_ ? game_->updater_->status() : UpdateStatus{};
}

// @orig none: port's self-update
void Game::OnlineMenu::restart() {
    game_->restart_ = true;
    game_->quit_ = true;
}

// @orig none: port's online news
const std::vector<NewsItem>& Game::OnlineMenu::news() const {
    static const std::vector<NewsItem> none;
    return game_->config_.check_news == 1 ? game_->news_ : none;
}

// @orig none: port's online news
NewsRead Game::OnlineMenu::news_read() const { return {game_->config_.news_read, game_->config_.news_seen}; }

// @orig none: port's online news
void Game::OnlineMenu::mark_news_read() {
    auto& seen = game_->config_.news_seen;
    bool changed = false;
    for (const NewsItem& item : game_->news_) {
        if (std::find(seen.begin(), seen.end(), item.id) != seen.end()) continue;
        seen.push_back(item.id);
        changed = true;
    }
    if (!changed) return;
    constexpr std::size_t kKept = 64;
    if (seen.size() > kKept) seen.erase(seen.begin(), seen.end() - kKept);
    game_->save_config();
}

// @orig 13F0:03F4 13F0:0290
void Game::run_credits(std::uint32_t ticks_before) {
    Credits* c = menu_->credits();
    if (!c) {
        // Stopped by a key: Credits_done all the same.
        if (credits_music_ && audio_) audio_->music.pop();
        credits_music_ = false;
        return;
    }
    // One pass of the credits loop per retrace, i.e. per 60 Hz tick. The
    // cursor is hidden and the mouse driver off meanwhile (IRGUMP case 4).
    cursor_.hide();
    for (std::uint32_t t = ticks_before; t < kernel_->ticks() && !c->finished(); ++t) c->frame(t + 1);
    // Credits_init / Credits_done: the credits' own music over the menu's.
    if (!credits_music_ && audio_) {
        credits_music_ = true;
        audio_->music.push(Music::kCredits);
    }
    world_->state.screen_palette = c->palette();
    if (c->finished()) {
        menu_->end_credits();
        if (credits_music_ && audio_) audio_->music.pop();
        credits_music_ = false;
        world_->state.screen_palette = menu_palette_;
        keyboard_.reset();
        cursor_.show();
        if (end_credits_) {
            // Game_start (1028:0000), while DS:08F6 (a mission on the command
            // line) is -1 and DS:0904 (play them until a click) is 0.
            next_movies_ = {"T01", "T02"};
            next_start_up_movie();
        }
    }
}

// @orig 1028:0000
void Game::start_up() {
    // As the end of play_end_credits, without the credits: the menu is open
    // first (no game), the movies play over it on a black screen, and its
    // music starts once they are over (next_start_up_movie).
    open_menu(true);
    end_credits_ = true;
    next_movies_ = {"T01", "T02"};
    next_start_up_movie();
}

// @orig 13E8:0000 1028:0000
void Game::play_end_credits() {
    // 13E8:0000: the music stopped and its stack emptied (music_reset), no
    // game any more (DS:5BEE), the cursor hidden, the screen black; then the
    // credits (Credits_run) and Game_start: the start-up movies and the menu,
    // where "back" and "save" do nothing. The menu is opened first here: it
    // holds the credits as for its button 4.
    end_credits_pending_ = false;
    if (audio_) {
        audio_->music.stop();
        audio_->music.reset();
    }
    open_menu(true);
    end_credits_ = true;
    menu_->show_credits();
}

// @orig 1138:0896 13E8:14B4
void Game::on_key(const GameKeyEvent& e) {
    // A movie only looks at the keys held (1468:2869).
    if (movie_) return;
    const std::uint16_t code = gump_key_code(e);
    if (message_) {
        message_->key(code);
        if (message_->closed()) close_message();
        return;
    }
    if (menu_) {
        if (code) menu_->key(code);
        follow_menu_screen();
        if (menu_->result()) close_menu();
        return;
    }
    if (screen_) {
        if (code) screen_->key(code);
        if (screen_->closed()) close_screen();
        else if (const Palette* p = screen_->palette()) world_->state.screen_palette = *p;
        return;
    }
    // CRUSADER_1138_0896: '=' and '-' (scancodes 0x0D, 0x0C) step the music
    // volume, up to 0x30.
    if (e.pressed && audio_ && (e.scancode == 0x0D || e.scancode == 0x0C)) {
        if (e.scancode == 0x0D && config_.music_volume < 0x30) ++config_.music_volume;
        if (e.scancode == 0x0C && config_.music_volume != 0) --config_.music_volume;
        audio_->mixer.set_music_volume(config_.music_volume);
    }
    // CRUSADER_1138_0896: Escape (scancode 1) without both Ctrl and Alt gives
    // the control back to the player when another NPC is controlled (a robot
    // taken from a camera monitor, or none once it died), instead of the menu.
    if (e.pressed && e.scancode == 0x01 && (e.flags & (kCtrl | kAlt)) != (kCtrl | kAlt) &&
        world_->state.controlled_npc != 1) {
        set_controlled_npc(*kernel_, *world_, anims_, 1);
        return;
    }
    // CRUSADER_1138_0896: Z (scancode 0x2C) puts the camera on the controlled
    // NPC, living and not the player in stasis; the item selection ends.
    if (e.pressed && e.scancode == 0x2C) {
        const ObjId npc = world_->state.controlled_npc;
        const Item* item = world_->get(npc);
        if (item && !world_->is_dead(npc) && !(npc == 1 && world_->state.avatar_in_stasis)) {
            if (world_->state.selection.active) cancel_selection(*world_);
            world_->move_camera_to(item->x, item->y, item->z, 0);
            return;
        }
    }
    // CRUSADER_1138_0896: F10, while the cheats are on (cheats.hpp).
    if (cheat_f10(*kernel_, *world_, npc_types_, e, data_version_ == "1.23")) return;
    // CRUSADER_1138_2B03, at the head of the Controller's keys: the typed
    // cheat code, which sees every key (Shift too).
    cheat_code_key(*world_, e);
    // Port addition (GameConfig::flashlight): with the 3D lighting, L (no
    // Ctrl or Alt: Ctrl+L is a cheat) switches the Silencer's lamp, the same
    // setting as the option. The original gives L nothing to do (nor the
    // original display, F3, which hides the lighting).
    if (config_.lighting && !original_view_ && e.scancode == 0x26 && !e.extended && !(e.flags & (kCtrl | kAlt))) {
        if (e.pressed && e.count <= 1) {
            config_.flashlight = !config_.flashlight;
            save_config();
        }
        return;
    }
    // Port addition (GameConfig::toggle_run): a Shift press flips running, and
    // the Controller sees Shift held exactly while it is on.
    GameKeyEvent ev = e;
    if (played_config().toggle_run) {
        if ((e.scancode == 0x2A || e.scancode == 0x36) && !e.extended) {
            if (e.pressed && e.count <= 1) run_toggled_ = !run_toggled_;
            return;
        }
        ev.flags = static_cast<std::uint16_t>((e.flags & ~(kLeftShift | kRightShift)) |
                                              (run_toggled_ ? kLeftShift : 0));
    } else {
        run_toggled_ = false;
    }
    mover_->set_keypad_diagonals_held(played_config().directional_move || move_stick_heading_.has_value());
    // Absolute keypad moves choose a new direction independently of a
    // previous relative mouse or arrow turn.
    if (free_movement_ && !move_stick_heading_ && ev.pressed && !ev.extended && !(ev.flags & (kCtrl | kAlt | kNumLock))) {
        switch (ev.scancode) {
            case 0x47: case 0x48: case 0x49: case 0x4B: case 0x4D: case 0x4F: case 0x50: case 0x51:
                relative_heading_.reset();
                last_stick_heading_.reset();
                world_->set_player_steering(std::nullopt);
                break;
        }
    }
    handle_control_key(ev);
    // WORLD_13e8_14b4 (World_on_key): Alt+X first, whatever the view is
    // doing (the item selection too). Escape opens the menu, except in
    // "stasis" (DS:5FFB, GameState::cru_stasis) and when DS:5FFC is not 1
    // (not decoded yet: assumed 1 during normal play); in the item selection
    // mode it ends it instead. Then, out of that mode, the function keys,
    // and the inventory keys.
    if (code == gump_key::kAltX) {
        function_key(code);
        return;
    }
    if (code == gump_key::kEscape && !world_->state.cru_stasis) {
        if (world_->state.selection.active) cancel_selection(*world_);
        else open_menu();
    }
    if (code && !world_->state.selection.active && function_key(code)) return;
    const bool hack_mover = world_->state.cheats.hack_mover;
    if (code && !world_->state.selection.active && cheat_command(*world_, code, data_version_ == "1.23")) {
        // H: the cursor shown (frame 0x24) with the hack mover, else hidden.
        if (world_->state.cheats.hack_mover != hack_mover) {
            if (hack_mover) {
                cursor_.hide();
            } else {
                cursor_.show();
                cursor_.reset(MouseCursor::kArrow);
            }
        }
        return;
    }
    if (code) player_command(*kernel_, *world_, anims_, code);
}

// @orig 13E8:10C3 13E8:0E7D
void Game::open_menu() {
    open_menu(false);
}

// @orig 13D0:0000
void Game::open_menu(bool no_game) {
    if (menu_) return;
    menu_no_game_ = no_game;
    // WORLD_13e8_0e7d and 10c3: the status bar goes, the cursor shows.
    world_->state.status_bar_visible = false;
    apply_status_bar_mouse_range();
    // IRGUMP_13d0_0000: running fades are stopped (Kernel_fail_processes,
    // type 0x206), the menu palette is written.
    kernel_->fail_processes(0, PaletteFaderProcess::kType, kernel_->level());
    world_->state.screen_palette = menu_palette_;
    // Paused after the fades fail: a failed fade resumes the colour cycling
    // (FADE_1440_0278), which would write the game's entries 1..14 over the
    // menu palette. The original's menu is modal (Gump_run_modal), so its
    // cycling never runs there.
    world_->state.cycle_paused = true;
    key_daemon_->set_rate(kMenuDaemonRate);
    keyboard_.set_repeat_delay(kMenuRepeatDelay);
    keyboard_.reset();
    cursor_.reset(MouseCursor::kMenuArrow);
    cursor_.show();
    // CRUSADER_VERSION may carry a leading "v" (release builds): the label adds its own.
    const std::string port_version =
        !port_version_.empty() && (port_version_[0] == 'v' || port_version_[0] == 'V') ? port_version_.substr(1) : port_version_;
    menu_ = std::make_unique<MainMenu>(
        MainMenu::Resources{&gumps_, &fonts_, &save_names_, &credits_data_, &config_, audio_.get(),
                            [this] { save_config(); },
                            port_version.empty() ? std::string() : tr("PORT V") + port_version,
                            std::string(tr("GAME DATA")) + " " +
                                (data_version_.empty() ? std::string(tr("UNKNOWN")) : "V" + data_version_) + " " +
                                (data_language_.empty() ? std::string(tr("UNKNOWN LANGUAGE")) : data_language_),
                            auto_save_name_function(),
                            christmas_ && (!audio_ || audio_->music.christmas_allowed()),
                            true,
                            online_fetch_ ? &online_menu_ : nullptr,
                            edition_pending_ ? std::function<void(bool)>([this](bool original) { choose_edition(original); })
                                             : std::function<void(bool)>()},
        menu_shared_, no_game);
    auto p = std::make_unique<ModalProcess>();
    menu_process_ = p.get();
    kernel_->add(std::move(p));
    kernel_->raise_level(*menu_process_);
    // At the end of the game, once the start-up movies are over (end_movie).
    if (audio_ && !no_game) audio_->music.push(Music::kMenu);
}

// @orig 13D0:03F5 13E8:0EF9
void Game::close_menu() {
    const int result = *menu_->result();
    const int load_slot = menu_->load_slot();
    const std::string save_name = menu_->save_name();
    const int new_game_difficulty = menu_->new_game_difficulty();
    const std::uint32_t no_limit_seed = menu_->no_limit_seed();
    menu_.reset();
    difficulty_shown_ = false;
    // IRGUMP_13d0_03f5: the game's music again.
    if (audio_) audio_->music.pop();
    cursor_.hide();
    key_daemon_->set_rate(Keyboard::kDaemonRate);
    keyboard_.set_repeat_delay(Keyboard::kRepeatDelay);
    keyboard_.reset();
    menu_process_->terminate();
    menu_process_ = nullptr;
    kernel_->drop_empty_levels();
    // WORLD_13e8_10c3 then 0ef9: the status bar comes back (shown whatever
    // its state before), the cursor returns to the arrow, hidden, the hack
    // mover off.
    cursor_.reset(MouseCursor::kArrow);
    cursor_.hide();
    world_->state.cheats.hack_mover = false;
    if (result == MainMenu::kQuit) {
        quit_ = true;
        return;
    }
    if (result == MainMenu::kLoad) pending_load_ = load_slot + 1;
    // World_game_menu, result 2: Game_save, then back to the game.
    if (result == MainMenu::kSave) save_named(load_slot + 1, save_name);
    if (result == MainMenu::kNewGame) pending_new_game_ = new_game_difficulty;
    if (result == MainMenu::kNoLimit) {
        pending_no_limit_ = new_game_difficulty;
        if (no_limit_seed) no_limit_next_seed_ = no_limit_seed;  // typed in the menu
    }
    world_->state.status_bar_visible = true;
    world_->state.screen_palette = world_->state.game_palette;  // palette_write_hw(DS:058C)
    world_->state.cycle_paused = false;                         // MainMenu_dtor (13D0:03F5)
    cursor_.pop();
    apply_status_bar_mouse_range();
}

// @orig 1358:0046 1328:1588
void Game::show_message(const std::string& text) {
    if (message_ || menu_) return;
    message_ = std::make_unique<MessageGump>(fonts_, text, kScreenWidth, kScreenHeight);
    // Gump_run_modal: only the display and the events, so the game stops.
    auto p = std::make_unique<ModalProcess>();
    message_process_ = p.get();
    kernel_->add(std::move(p));
    kernel_->raise_level(*message_process_);
    kernel_->interrupt_slice();
}

// @orig 1358:02C8
void Game::close_message() {
    message_.reset();
    message_process_->terminate();
    message_process_ = nullptr;
    kernel_->drop_empty_levels();
}

// @orig none: port addition (GameConfig::instant_quick_save)
void Game::load_at_once(int slot) {
    if (!std::filesystem::exists(save_dir_ / ("SAVEGAME." + std::to_string(slot)))) return;
    if (audio_) audio_->stop_all();
    // The hack mover, which shows the cursor, ends with the game left.
    if (world_->state.cheats.hack_mover) cursor_.hide();
    pending_load_ = slot;
}

// @orig 13E8:14B4
bool Game::function_key(std::uint16_t code) {
    const GameState& s = world_->state;
    // Port addition: the quick save and loads without their dialogs. No dialog
    // stops the repeats of the key held any more: only its press counts.
    const bool instant = played_config().instant_quick_save;
    if (instant && ((code == gump_key::kF4 && keyboard_.down(0x3E, false) > 1) ||
                    (code == gump_key::kF5 && keyboard_.down(0x3F, false) > 1) ||
                    (code == gump_key::kF6 && keyboard_.down(0x40, false) > 1)))
        return true;
    switch (code) {
    case gump_key::kAltX:
        // Quit? Yes: DS:6810 +0x40 = 1, a blocking fade to black (not
        // reproduced), then system_shutdown.
        ask(ShapeDialog::kQuitQuestion, 0x109, [this] { quit_ = true; });
        return true;
    case '?':
    case gump_key::kF1: {
        auto help = std::make_unique<HelpScreen>(
            gumps_, help_pictures_,
            [this](int n) {
                return static_cast<int>(random_range(world_->state.random_state, static_cast<std::uint16_t>(n)));
            },
            [this](int sfx) {
                if (audio_) audio_->play_sfx(sfx);
            });
        // 13E8:38E5: the menu mode, the palette faders stopped, the colour
        // cycling paused (DS:6810 +0x40), cursor 0x27.
        enter_menu_mode();
        kernel_->fail_processes(0, PaletteFaderProcess::kType, kernel_->level());
        world_->state.cycle_paused = true;
        cursor_.reset(HelpScreen::kCursor);
        cursor_.show();
        world_->state.screen_palette = *help->palette();
        open_screen(std::move(help), [this](const ModalGump&) {
            // 13E8:3AAE: the game palette, the colour cycling again.
            cursor_.hide();
            world_->state.screen_palette = world_->state.game_palette;
            world_->state.cycle_paused = false;
            leave_menu_mode();
        });
        return true;
    }
    case gump_key::kF2:
        // The options screen: MISC.PAL, cursor 0x25; closing it saves the
        // configuration (Options_dtor). The colour cycling is paused while
        // it is open (jumpToAllBlack, DS:6810 +0x40), else it would write
        // the game's entries 1..14 over MISC.PAL.
        enter_menu_mode();
        world_->state.cycle_paused = true;
        world_->state.screen_palette = menu_palette_;
        cursor_.reset(MouseCursor::kMenuArrow);
        cursor_.show();
        open_screen(std::make_unique<OptionsGump>(gumps_, config_, audio_.get(), menu_shared_.options_focus, fonts_,
                                                  [this] { preview_vibration(); }),
                    [this](const ModalGump&) {
                        save_config();
                        cursor_.reset(MouseCursor::kArrow);
                        cursor_.hide();
                        world_->state.screen_palette = world_->state.game_palette;
                        world_->state.cycle_paused = false;
                        leave_menu_mode();
                    });
        return true;
    case gump_key::kF4:
        // Load the quick save (slot 12, SAVEGAME.13)? Only while the player
        // is the controlled NPC.
        if (s.cru_stasis || s.controlled_npc != 1) return false;
        if (instant) {
            load_at_once(kQuickSave);
            return true;
        }
        ask(ShapeDialog::kQuickLoadQuestion, 0x107, [this] {
            if (audio_) audio_->stop_all();
            pending_load_ = kQuickSave;
            pending_notice_ = ShapeDialog::kQuickLoadNotice;
        });
        return true;
    case gump_key::kF6:
        // Port addition: load the autosave (slot 12, SAVEGAME.12), as F4 loads
        // the quick save. The question names it: the shape's words are "quick
        // load?" (issue #66).
        if (s.cru_stasis || s.controlled_npc != 1) return false;
        if (!std::filesystem::exists(save_dir_ / ("SAVEGAME." + std::to_string(kAutoSave)))) return false;
        if (instant) {
            load_at_once(kAutoSave);
            return true;
        }
        ask(ShapeDialog::kQuickLoadQuestion, 0x107, [this] {
            if (audio_) audio_->stop_all();
            pending_load_ = kAutoSave;
            pending_notice_ = ShapeDialog::kQuickLoadNotice;
        }, tr("LOAD AUTOSAVE?"));
        return true;
    case gump_key::kF5:
        // Quick save? Yes: slot 12 (DS:0C94 = 12) under the name it has,
        // then the notice.
        if (!player_may_act(*world_) || s.cru_stasis) return false;
        if (instant) {
            // The autosave's floppy disk instead of the notice.
            if (save_or_report(kQuickSave)) autosave_icon_us_ = kAutosaveIconUs;
            return true;
        }
        ask(ShapeDialog::kQuickSaveQuestion, 0x108, [this] {
            if (save_or_report(kQuickSave)) notify(ShapeDialog::kQuickSaveNotice);
            else leave_menu_mode();
        });

        return true;
    case gump_key::kF8: {
        // The load screen (1008:0088, mode 1): MISC.PAL, cursor 0x25 pushed,
        // the colour cycling paused as for F2.
        if (s.cru_stasis) return false;
        enter_menu_mode();
        world_->state.cycle_paused = true;
        world_->state.screen_palette = menu_palette_;
        cursor_.push(MouseCursor::kMenuArrow);
        cursor_.show();
        auto load = std::make_unique<LoadGump>(gumps_, fonts_, save_names_, menu_shared_.selected_slot);
        open_screen(std::move(load), [this](const ModalGump& screen) {
            if (screen.result()) pending_load_ = static_cast<const LoadGump&>(screen).slot() + 1;
            cursor_.reset(MouseCursor::kArrow);
            cursor_.hide();
            world_->state.screen_palette = world_->state.game_palette;
            world_->state.cycle_paused = false;
            leave_menu_mode();
        });
        return true;
    }
    case gump_key::kF9: {
        // The save screen (1008:0088, mode 0), as F8 but only while the
        // player may act; a name given saves the game (Game_save).
        if (!player_may_act(*world_) || s.cru_stasis) return false;
        enter_menu_mode();
        world_->state.cycle_paused = true;
        world_->state.screen_palette = menu_palette_;
        cursor_.push(MouseCursor::kMenuArrow);
        cursor_.show();
        auto save = std::make_unique<LoadGump>(gumps_, fonts_, save_names_, menu_shared_.selected_slot,
                                               LoadScreen::Mode::kSave);
        save->set_auto_name(auto_save_name_function());
        open_screen(std::move(save), [this](const ModalGump& screen) {
            cursor_.reset(MouseCursor::kArrow);
            cursor_.hide();
            world_->state.screen_palette = world_->state.game_palette;
            world_->state.cycle_paused = false;
            leave_menu_mode();
            if (screen.result()) {
                const auto& gump = static_cast<const LoadGump&>(screen);
                save_named(gump.slot() + 1, gump.name());
            }
        });
        return true;
    }
    default:
        // F7, Alt+F7, Ctrl+F7 (debugging displays) and H are not reproduced
        // (cheats.hpp); the other cheat keys are cheat_command's.
        return false;
    }
}

// @orig 13F8:0000
void Game::ask(std::uint16_t shape, int sfx, std::function<void()> yes, const std::string& caption) {
    enter_menu_mode();
    if (audio_) audio_->play_sfx(sfx);
    auto question = std::make_unique<ShapeDialog>(ShapeDialog::question(gumps_, shape));
    if (!caption.empty()) question->set_caption(fonts_, caption);
    open_screen(std::move(question),
                [this, yes = std::move(yes)](const ModalGump& screen) {
                    if (screen.result()) yes();
                    else leave_menu_mode();
                });
}

void Game::notify(std::uint16_t shape) {
    open_screen(std::make_unique<ShapeDialog>(ShapeDialog::notice(gumps_, shape)),
                [this](const ModalGump&) { leave_menu_mode(); });
}

// @orig 1328:1588
void Game::open_screen(std::unique_ptr<ModalGump> screen, std::function<void(const ModalGump&)> closed) {
    screen_ = std::move(screen);
    screen_closed_ = std::move(closed);
    // Gump_run_modal: only the display and the events, so the game stops.
    auto p = std::make_unique<ModalProcess>();
    screen_process_ = p.get();
    kernel_->add(std::move(p));
    kernel_->raise_level(*screen_process_);
    kernel_->interrupt_slice();
}

// @orig 1328:1588
void Game::close_screen() {
    const std::unique_ptr<ModalGump> screen = std::move(screen_);
    const auto closed = std::move(screen_closed_);
    screen_closed_ = nullptr;
    screen_process_->terminate();
    screen_process_ = nullptr;
    kernel_->drop_empty_levels();
    if (closed) closed(*screen);
}

// @orig 13A0:0005 13A0:0212
void Game::read_computer(const std::string& text) {
    if (modal() || movie_) return;
    enter_menu_mode();
    cursor_.hide();  // 13A0:0034
    auto gump = std::make_unique<ComputerGump>(gumps_, fonts_, text, [this](int sfx) {
        if (!audio_) return;
        audio_->stop_sfx(sfx);
        audio_->play_sfx(sfx);
    }, kScreenWidth, kScreenHeight);
    open_screen(std::move(gump), [this](const ModalGump&) {
        // 13A0:0212: the cursor back, the keyboard flushed.
        cursor_.show();
        keyboard_.reset();
        leave_menu_mode();
    });
}

// @orig 13C8:00FE 13C8:04EE
void Game::show_keypad(std::int16_t code, Pid pid) {
    if (modal() || movie_) return;
    enter_menu_mode();
    auto gump = std::make_unique<KeypadGump>(gumps_, code, [this](int sfx) {
        if (audio_) audio_->play_sfx(sfx);
    }, kScreenWidth, kScreenHeight);
    open_screen(std::move(gump), [this, pid, code](const ModalGump& screen) {
        // 13C8:04EE: the keyboard and the mouse clicks flushed.
        keyboard_.reset();
        leave_menu_mode();
        auto* p = dynamic_cast<UCProcess*>(kernel_->get(pid));
        if (p) p->set_call_result(static_cast<std::uint16_t>(screen.result()));
        // Port addition: the code matched, the door or chest is about to
        // open (autosave). Not at once: the KEYPAD script still holds the
        // keypad's busy bit (0x1000) and has yet to open the door (a wait,
        // then TRIGGER, whose processes slide the door while holding its
        // lock, 0x1000 too, after the KEYPAD script has ended); saved
        // before, the door stayed shut and the keypad dead (issue #18). The
        // autosave waits until every process of that script's line has
        // ended (Process::lineage), 10 s at most.
        if (code != 0 && static_cast<std::int16_t>(screen.result()) == code) {
            request_autosave();
            if (p) {
                p->set_lineage(machine_->new_lineage());
                wait_for_script_line(p->lineage());
            }
        }
    });
}

// @orig 13E0:0000 13E0:0435
void Game::show_weasel(int level) {
    if (modal() || movie_) return;
    std::vector<std::uint8_t> stuff;
    if (std::ifstream in{files_.find("STATIC/STUFF.DAT"), std::ios::binary}) {
        stuff.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    enter_menu_mode();
    WeaselGump::Hooks hooks;
    hooks.play_sfx = [this](int sfx) {
        if (audio_) audio_->play_sfx(sfx);
    };
    hooks.play_movie = [this](const std::string& name) { play_weasel_movie(name); };
    hooks.random = [this](int n) {
        return static_cast<int>(random_range(world_->state.random_state, static_cast<std::uint16_t>(n)));
    };
    // Port addition: the minigun and its belts (minigun.hpp), the rail gun
    // (railgun.hpp).
    const bool miniguns = played_config().minigun && minigun_art_.installed();
    const bool railguns = played_config().railgun && railgun_art_.installed();
    if (miniguns || railguns) {
        hooks.extra_items = [miniguns, railguns](int shop_level, int weapons_level) {
            std::vector<WeaselGump::Item> items;
            if (miniguns)
                for (const minigun::ShopItem& i : minigun::shop_items(shop_level, weapons_level))
                    items.push_back({i.shape, i.price});
            if (const int price = railguns ? railgun::price_at(shop_level) : -1; price >= 0)
                items.push_back({railgun::kWeapon, static_cast<std::uint16_t>(price)});
            return items;
        };
    }
    auto gump = std::make_unique<WeaselGump>(*world_, gumps_, fonts_, std::move(stuff),
                                             world_->state.cheats.enabled ? 0 : level, weasel_intro_played_,
                                             !config_.no_weasel, std::move(hooks), kScreenWidth, kScreenHeight);
    // The dtor (13E0:0435): WORLD_13e8_0ef9.
    open_screen(std::move(gump), [this](const ModalGump&) { leave_menu_mode(); });
}

// The cursor hidden, the movie played over the view and the shop (a
// cutscene); the palette and the colour cycling come back in end_movie.
// @orig 13E0:0CD8
void Game::play_weasel_movie(const std::string& name) {
    if (movie_) return;
    Surface8 screen(kScreenWidth, kScreenHeight);
    render_view(screen, nullptr, true);
    if (screen_) screen_->draw(screen);
    start_movie(name, MovieKind::kCutscene, std::move(screen));
    weasel_movie_ = movie_ != nullptr;
}

// @orig 13E8:0E7D
void Game::enter_menu_mode() {
    // 13E8:0E7D: the sounds stop, the screen sprites and the status bar go,
    // cursor 0x24 shown.
    if (audio_) audio_->stop_all();
    sprites_suspended_ = true;
    world_->state.status_bar_visible = false;
    apply_status_bar_mouse_range();
    cursor_.show();
    cursor_.reset(MouseCursor::kArrow);
}

// @orig 13E8:0EF9
void Game::leave_menu_mode() {
    // 13E8:0EF9: the screen sprites and the status bar back, the cursor
    // popped and hidden, the keys and clicks forgotten (Input_I_flush), the
    // "Crusader teleporting" flag cleared, the hack mover off.
    sprites_suspended_ = false;
    world_->state.status_bar_visible = true;
    apply_status_bar_mouse_range();
    cursor_.pop();
    cursor_.hide();
    keyboard_.reset();
    world_->state.cheats.hack_mover = false;
    world_->state.crusader_teleporting = false;
}

// @orig 13D0:25A2 13D0:082E
void Game::follow_menu_screen() {
    // IRGUMP_13d0_25a2: DIFF.PAL, cursor 0x26 with the mouse at (320, 400);
    // back in the menu (13D0:082E case 0): MISC.PAL and cursor 0x25 again.
    const bool shown = menu_ && menu_->difficulty_screen();
    if (shown == difficulty_shown_) return;
    difficulty_shown_ = shown;
    if (shown) {
        world_->state.screen_palette = difficulty_palette_;
        cursor_.push(DifficultyScreen::kCursor);
        cursor_.move_to(DifficultyScreen::kMouseX, DifficultyScreen::kMouseY);
    } else {
        world_->state.screen_palette = menu_palette_;
        cursor_.reset(MouseCursor::kMenuArrow);
    }
}

// @orig 11B8:0932 11B8:098F
void Game::apply_status_bar_mouse_range() {
    // StatusBar_show / hide: mouse range y <= 439 or 479, mouse at (320, 240).
    const bool shown = world_->state.status_bar_visible;
    if (shown == status_bar_shown_) return;
    status_bar_shown_ = shown;
    cursor_.set_bottom(shown ? 439 : 479);
    cursor_.move_to(320, 240);
}

// @orig 1360:045D
void Game::mouse_move(int x, int y) {
    cursor_.move_to(x, y);
    if (message_) message_->mouse_move(cursor_.x(), cursor_.y());
    else if (menu_) menu_->mouse_move(cursor_.x(), cursor_.y());
    else if (screen_) screen_->mouse_move(cursor_.x(), cursor_.y());
    else mouse_queue_.move(cursor_.x(), cursor_.y(), mouse_buttons_);
}

// @orig 1360:045D
void Game::mouse_button(int button, bool pressed, int x, int y) {
    if (button != 1 && button != 2) return;
    const std::uint16_t bit = button == 1 ? 1 : 2;
    mouse_buttons_ = static_cast<std::uint16_t>(pressed ? mouse_buttons_ | bit : mouse_buttons_ & ~bit);
    cursor_.move_to(x, y);
    if (!modal()) {
        if (pressed) mouse_queue_.press(button == 2, cursor_.x(), cursor_.y(), mouse_buttons_);
        else mouse_queue_.release(button == 2, cursor_.x(), cursor_.y(), mouse_buttons_);
        return;
    }
    // The port's menus and screens take the left button at once, without
    // the double-click delay of the queue.
    if (button != 1) return;
    if (message_) {
        if (pressed) message_->mouse_down(cursor_.x(), cursor_.y());
        else message_->mouse_up(cursor_.x(), cursor_.y());
        if (message_->closed()) close_message();
        return;
    }
    if (screen_) {
        if (pressed) screen_->mouse_down(cursor_.x(), cursor_.y());
        else screen_->mouse_up(cursor_.x(), cursor_.y());
        if (screen_->closed()) close_screen();
        else if (const Palette* p = screen_->palette()) world_->state.screen_palette = *p;
        return;
    }
    if (!menu_) return;
    if (pressed) {
        menu_->mouse_down(cursor_.x(), cursor_.y());
        follow_menu_screen();
    } else {
        menu_->mouse_up(cursor_.x(), cursor_.y());
        follow_menu_screen();
        if (menu_->result()) close_menu();
    }
}

// @orig 1328:0624; the mouse events, then the idle event when there were none
void Game::dispatch_mouse() {
    bool any = false;
    while (const auto e = mouse_queue_.next()) {
        // Queued in play, but a menu or a screen opened since: the original
        // gives them to it; the port's menus had theirs directly.
        if (!mouse_in_play()) continue;
        any = true;
        world_->state.mouse_turn.speed = config_.mouse_speed;
        if (world_mouse_->event(*e)) cursor_.move_to(WorldMouse::kCentreX, WorldMouse::kCentreY);
    }
    if (!any && mouse_in_play()) world_mouse_->idle();
}

namespace {

// Copies a w x h block between two surfaces (both clipped by the caller's choice of sizes).
void copy_block(const Surface8& src, int sx, int sy, Surface8& dst, int dx, int dy, int w, int h) {
    for (int y = 0; y < h; ++y) {
        std::copy_n(src.row(sy + y) + sx, w, dst.row(dy + y) + dx);
    }
}

}  // namespace

// @orig none: port-only native resolution
// Runs `draw` on the 640 x 480 block of `screen` whose top-left is (x0, y0);
// the screens, menus and status bar are laid out for that size.
template <typename Draw>
void Game::draw_window(Surface8& screen, int x0, int y0, Draw&& draw) {
    if (screen.width == kScreenWidth && screen.height == kScreenHeight) {
        draw(screen);
        return;
    }
    if (window_.width != kScreenWidth) window_ = Surface8(kScreenWidth, kScreenHeight);
    copy_block(screen, x0, y0, window_, 0, 0, kScreenWidth, kScreenHeight);
    draw(window_);
    copy_block(window_, 0, 0, screen, x0, y0, kScreenWidth, kScreenHeight);
}

namespace {

// The game's lighting: the scene stays readable (ambient), lamps, screens,
// flashes, explosions and the Silencer's lamp light it; the smoke as chosen
// (GameConfig::volumetric_smoke); the ambient light as chosen
// (GameConfig::ambient_light, percent), at the quality chosen
// (GameConfig::lighting_quality).
// @orig none: port lighting
LightingOptions lighting_options(const GameConfig& config) {
    LightingOptions o;
    o.quality = static_cast<LightingQuality>(std::clamp(config.lighting_quality, 0, 2));
    o.ambient = std::clamp(config.ambient_light, 0, 100) / 100.0f;
    o.smoke = config.volumetric_smoke;
    o.player_lamp = config.flashlight;
    return o;
}

}  // namespace

// @orig none: port lighting
void Game::set_lighting_gpu(LightingGpu* gpu) {
    lighting_gpu_ = gpu;
    if (lighting_) lighting_->set_gpu(gpu);
}

// @orig none: voxel rendering
void Game::load_voxel_silencer(const std::filesystem::path& path) {
    voxel_silencer_.load(path);
    config_.voxel_library_available = true;
    config_.voxel_silencer = true;
    apply_voxel_config();
}

// @orig none: voxel rendering. What the generator reads: the game's data,
// No Regret's if found (its forward roll), read in the generation's thread.
std::function<VoxelGeneratorInput()> Game::voxel_generator_input() const {
    return [anim = files_.find("STATIC/ANIM.DAT"), shapes = files_.find("STATIC/SHAPES.FLX"),
            palette = files_.find("STATIC/GAMEPAL.PAL"), regret = std::filesystem::path(config_.no_regret_path)] {
        return read_voxel_generator_input(anim, shapes, palette, regret);
    };
}

// @orig none: voxel rendering
int Game::generate_voxel_library_now() {
    const auto output = data_ / "voxels" / "Silencer.svx";
    VoxelGeneration generation(voxel_generator_input(), output);
    int shown = -1;
    while (!generation.finished()) {
        const int percent = int(generation.progress() * 100);
        if (percent != shown) std::fprintf(stderr, "Silencer voxel library: %d%%\n", shown = percent);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    if (!generation.succeeded()) {
        std::fprintf(stderr, "Silencer voxel library: %s\n", generation.error().c_str());
        return 1;
    }
    std::fprintf(stderr, "Silencer voxel library: %s\n", output.string().c_str());
    return 0;
}

// @orig none: voxel rendering. The library in use lacks No Regret's crouched
// steps (made before they had clips, or without No Regret) while No Regret
// is found: a new one would have them.
bool Game::voxel_library_outdated() const {
    return !voxel_library_refreshed_ && no_regret_moves_.installed() && voxel_silencer_.pose_count() != 0 &&
           voxel_silencer_.clip(kNoRegretStepClip + NoRegretMoves::kStepForward).empty();
}

// @orig none: voxel rendering. The option switched on without a library
// starts its generation, or with an outdated one (voxel_library_outdated);
// switched off, it cancels it.
void Game::update_voxel_generation() {
    if (voxel_generation_cancelled_ && voxel_generation_cancelled_->finished()) voxel_generation_cancelled_.reset();
    if (voxel_generation_) {
        if (!config_.voxel_silencer) {
            // Not waited for: the game goes on while its thread stops.
            voxel_generation_->cancel();
            voxel_generation_cancelled_ = std::move(voxel_generation_);
        } else if (voxel_generation_->finished()) {
            if (voxel_generation_->succeeded()) {
                config_.voxel_library_available = true;
                // An outdated library in use: the new one replaces it.
                if (voxel_silencer_.pose_count() != 0) {
                    try {
                        voxel_silencer_.load(data_ / "voxels" / "Silencer.svx");
                    } catch (const std::exception& e) {
                        std::fprintf(stderr, "Silencer voxel library: %s\n", e.what());
                    }
                }
            } else {
                std::fprintf(stderr, "Silencer voxel library: %s\n", voxel_generation_->error().c_str());
                // A refresh that fails keeps the library in use.
                if (voxel_silencer_.pose_count() == 0) {
                    config_.voxel_silencer = false;
                    config_.voxel_generation_failed = true;
                }
            }
            voxel_generation_.reset();
        }
    } else if (voxel_generation_allowed_ && config_.voxel_silencer && !voxel_generation_cancelled_ &&
               (!config_.voxel_library_available || voxel_library_outdated())) {
        // A library made before No Regret's crouched steps had clips (or
        // without No Regret found) is made again once, used until then.
        voxel_library_refreshed_ = true;
        config_.voxel_generation_failed = false;
        voxel_generation_ = std::make_unique<VoxelGeneration>(voxel_generator_input(), data_ / "voxels" / "Silencer.svx");
    }
    config_.voxel_generation = voxel_generation_ ? voxel_generation_->progress() : -1.0f;
}

// @orig none: voxel rendering
void Game::apply_voxel_config() {
    if (free_movement_ != played_config().analogue_movement) set_free_movement(played_config().analogue_movement);
    update_voxel_generation();
    const bool enabled = config_.voxel_silencer && config_.voxel_library_available;
    if (enabled == voxel_enabled_) return;
    if (enabled && voxel_silencer_.pose_count() == 0) {
        try {
            voxel_silencer_.load(data_ / "voxels" / "Silencer.svx");
        } catch (const std::exception& e) {
            std::fprintf(stderr, "Silencer voxel library: %s\n", e.what());
            config_.voxel_library_available = config_.voxel_silencer = false;
            return;
        }
    }
    voxel_enabled_ = enabled;
    if (!free_movement_) {
        player_heading_valid_ = false;
        last_stick_heading_.reset();
    }
}

// @orig none: voxel rendering
bool Game::draw_voxel_silencer(std::vector<DrawItem>& list) {
    const bool was_visible = std::exchange(voxel_was_visible_, false);
    world_->set_player_voxel_heading(std::nullopt);
    if (original_view_ || !voxel_enabled_ || world_->state.controlled_npc != 1 || world_->is_dead(1) || modal() || movie_)
        return false;
    const auto player = std::find_if(list.begin(), list.end(), [](const DrawItem& draw) {
        return draw.item->id == 1 && draw.item->shape == 1;
    });
    if (player == list.end()) return false;

    const auto record = world_->npc_record(1);
    if (record.empty()) return false;
    const int direction = world_->npc_direction(1) & 15;
    const std::uint16_t shown_frame = minigun_pose_.action ? minigun_pose_.frame : player->item->frame;
    const auto matches_pose = [&](const AnimAction& action, std::size_t index) {
        // A redirected walk updates the NPC direction before it draws the
        // next stride frame. The still-visible pose can face the old way.
        const int step = action.sixteen_directions() ? 1 : 2;
        for (int offset = 0; offset < 16; offset += step) {
            const auto* source = action.frame((direction + offset) & 15, index);
            if (source && source->frame == shown_frame && source->mirrored == player->mirrored)
                return true;
        }
        return false;
    };
    // The minigun turning without firing: its stance (hold_minigun_pose).
    const std::uint16_t action = minigun_pose_.action ? minigun_pose_.action : world_->npc_word(1, npc::kLastAnim);
    const auto stand = static_cast<std::uint16_t>(ActorAction::kStand);
    const auto walk = static_cast<std::uint16_t>(ActorAction::kWalk);
    // No Regret's crouched steps play under No Remorse's kneeling actions of
    // their numbers: their own clips, else none (the sprites).
    const auto clip_of = [&](std::uint16_t slot) {
        const bool step = slot != NoRegretMoves::kFrontRoll && is_no_regret_move(*world_, 1, slot);
        return voxel_silencer_.clip(step ? std::uint16_t(kNoRegretStepClip + slot) : slot);
    };
    const auto match_clip = [&](std::uint16_t slot, std::size_t current) {
        const auto clip = clip_of(slot);
        const auto* anim = anims_.action(1, slot);
        if (!anim || clip.empty()) return VoxelSilencer::kMissingPose;
        const auto match = [&](std::size_t i) {
            if (clip[i] == VoxelSilencer::kMissingPose || !matches_pose(*anim, i)) return false;
            voxel_action_ = slot;
            voxel_action_frame_ = i;
            return true;
        };
        if (current < clip.size() && match(current)) return clip[current];
        // A blocked step can advance the animation record without showing
        // that frame. Match the visible frame in the same clip instead.
        for (std::size_t i = 0; i < clip.size(); ++i) {
            if (match(i)) return clip[i];
        }
        return VoxelSilencer::kMissingPose;
    };
    const std::size_t index = minigun_pose_.action ? 0 : record[npc::kAnimFrame];
    auto pose = match_clip(action, index);
    if (pose == VoxelSilencer::kMissingPose && was_visible &&
        !clip_of(action).empty() &&
        shown_frame == voxel_source_frame_ && player->mirrored == voxel_source_mirrored_) {
        // During a handoff the preceding clip's last frame may still be visible.
        pose = voxel_previous_pose_;
    }
    if (pose == VoxelSilencer::kMissingPose) pose = match_clip(stand, 0);
    if (pose == VoxelSilencer::kMissingPose) return false;
    voxel_source_frame_ = shown_frame;
    voxel_source_mirrored_ = player->mirrored;
    voxel_previous_pose_ = pose;

    const float heading = player_heading_;
    const ShapeFrame& frame = voxel_silencer_.render(pose, heading, player->mirrored);
    player->frame = &frame;
    player->mirrored = false;
    player->left = player->sx - frame.xoff;
    player->top = player->sy - frame.yoff;
    player->right = player->left + frame.width;
    player->bottom = player->top + frame.height;
    voxel_was_visible_ = true;
    world_->set_player_voxel_heading(heading);
    ++voxel_draws_;
    if (action == walk) ++voxel_walk_draws_;
    return true;
}

namespace {

struct WeaponAnchor {
    float x, y;
    bool touches_body;
};

// @orig none: voxel rendering
WeaponAnchor weapon_anchor(const WeaponOverlay::Piece& piece, const ShapeFrame& gun,
                           const ShapeFrame& body, bool mirrored) {
    int sum_x = 0, sum_y = 0, weight = 0;
    int all_x = 0, all_y = 0, opaque = 0;
    const int body_xoff = mirrored ? body.width - 1 - body.xoff : body.xoff;
    for (int y = 0; y < gun.height; ++y) {
        for (int x = 0; x < gun.width; ++x) {
            if (gun.pixel(x, y) < 0) continue;
            // WPNOVLAY's anchor can lie outside the visible gun by dozens
            // of pixels. Use the painted grip where it meets the body.
            const int px = piece.dx - gun.xoff + x, py = piece.dy - gun.yoff + y;
            all_x += px;
            all_y += py;
            ++opaque;
            const int fx = mirrored ? body.width - 1 - (px + body_xoff) : px + body_xoff;
            const int fy = py + body.yoff;
            int contact = body.pixel(fx, fy) >= 0 ? 4 : 0;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx)
                    contact += body.pixel(fx + dx, fy + dy) >= 0;
            sum_x += px * contact;
            sum_y += py * contact;
            weight += contact;
        }
    }
    if (weight) return {float(sum_x) / weight, float(sum_y) / weight, true};
    if (opaque) return {float(all_x) / opaque, float(all_y) / opaque, false};
    return {float(piece.dx - gun.xoff), float(piece.dy - gun.yoff), false};
}

}  // namespace

// Port addition (the minigun): while the fire key is held, the shot action
// (8, kneeling 0x2A, as the big guns remap them) plays over and over, but
// its frames only turn the barrels (Game::fire_frame); the gun stands still
// until the first bullet. The Silencer then shows his combat stance
// (4, kneeling 0x2E, remapped), its first frame in his direction, rather
// than the shot's recoil: winding up, a trigger part of the way, no round.
// @orig none: port addition (the minigun)
Game::StillPose Game::minigun_still_pose() const {
    if (!kernel_ || !world_ || world_->state.controlled_npc != 1 || world_->is_dead(1) || !holds_minigun(*world_, 1))
        return {};
    const std::uint16_t action = world_->npc_word(1, npc::kLastAnim);
    const bool kneels = action == remap_action(*world_, 1, 0x2A);
    if (!kneels && action != remap_action(*world_, 1, 8)) return {};
    if (world_->state.minigun != 0)
        if (const auto* firer = dynamic_cast<const MinigunFirer*>(kernel_->get(world_->state.minigun)))
            if (firer->firing()) return {};
    const std::uint16_t stance = remap_action(*world_, 1, kneels ? 0x2E : 4);
    const AnimAction* header = anims_.action(1, stance);
    const AnimFrame* frame = header ? header->frame(world_->npc_direction(1), 0) : nullptr;
    if (!frame) return {};
    return {stance, frame->frame, frame->mirrored};
}

// The player's sprite in `list` shown in minigun_still_pose's stance.
// @orig none: port addition (the minigun)
void Game::hold_minigun_pose(std::vector<DrawItem>& list) {
    minigun_pose_ = minigun_still_pose();
    if (!minigun_pose_.action) return;
    const auto player = std::find_if(list.begin(), list.end(), [](const DrawItem& draw) {
        return draw.item->id == 1 && draw.item->shape == 1;
    });
    const Shape* shape = shapes_.get(1);
    if (player == list.end() || !shape || minigun_pose_.frame >= shape->frames().size()) {
        minigun_pose_ = {};
        return;
    }
    const ShapeFrame& frame = shape->frames()[minigun_pose_.frame];
    player->frame = &frame;
    player->mirrored = minigun_pose_.mirrored;
    player->left = player->mirrored ? player->sx + frame.xoff - (frame.width - 1) : player->sx - frame.xoff;
    player->top = player->sy - frame.yoff;
    player->right = player->left + frame.width;
    player->bottom = player->top + frame.height;
}

// Port addition (the minigun, the rail gun): `image` (the carried gun) drawn
// at (x, y). On the Silencer's far side (`behind`), his body hides it, except
// where the big gun's frame `shown`, drawn at (shown_x, shown_y), showed (his
// hands, what it leaves out).
// @orig none: port addition (the minigun)
void Game::draw_carried_gun(Surface8& surface, const DrawItem& player, const ShapeFrame& image, int x, int y,
                            bool behind, const ShapeFrame* shown, int shown_x, int shown_y) {
    const ShapeFrame* body = player.frame;
    for (int fy = 0; fy < image.height; ++fy) {
        const int sy = y - image.yoff + fy;
        if (sy < 0 || sy >= surface.height) continue;
        for (int fx = 0; fx < image.width; ++fx) {
            const int sx = x - image.xoff + fx;
            if (sx < 0 || sx >= surface.width) continue;
            const int colour = image.pixel(fx, fy);
            if (colour < 0) continue;
            if (behind && body &&
                body->pixel(player.mirrored ? player.sx + body->xoff - sx : sx - player.sx + body->xoff,
                            sy - player.sy + body->yoff) >= 0 &&
                !(shown && shown->pixel(sx - shown_x + shown->xoff, sy - shown_y + shown->yoff) >= 0))
                continue;
            surface.row(sy)[sx] = static_cast<std::uint8_t>(colour);
        }
    }
}

// @orig none: voxel rendering
void Game::draw_player_weapon(Surface8& surface, const DrawItem& player) {
    if (player.item->id != 1 || player.item->shape != 1) return;
    const auto record = world_->npc_record(1);
    if (record.empty()) return;
    // The minigun turning without firing: its stance (hold_minigun_pose).
    const auto action = voxel_was_visible_ ? voxel_action_
                        : minigun_pose_.action ? minigun_pose_.action
                                               : world_->npc_word(1, npc::kLastAnim);
    const bool holster = action == 0x0B || ((voxel_was_visible_ || free_movement_) && action == 0x10);
    if (!in_combat(*world_, 1) && !holster) return;
    const auto* weapon = world_->get(world_->active_weapon(1));
    const auto* header = anims_.action(1, action);
    if (!weapon || !header) return;
    const auto index = voxel_was_visible_  ? voxel_action_frame_
                       : minigun_pose_.action ? std::size_t{0}
                                              : std::size_t{record[npc::kAnimFrame]};
    // Port addition: the minigun's carry and the rail gun's -- one steady
    // pose per facing (HeldGun::carry_at, carry_frame), the same in every
    // action and frame, turning with the heading (smooth under the voxel
    // Silencer).
    const bool rail_gun = weapon->shape == railgun::kWeapon && railgun_art_.carry_ready();
    if (rail_gun || (weapon->shape == minigun::kWeapon && minigun_art_.carry_ready())) {
        const float facing = voxel_was_visible_ ? std::fmod(player_heading_ + 16.0f, 16.0f)
                                                : float(world_->npc_direction(1) & 15);
        // Kneeling (Actor::I_isKneeling), lower.
        const bool kneels = (record[npc::kFlags13] & 0x04) != 0;
        const auto carry = rail_gun ? railgun_art_.carry_at(facing, kneels) : minigun_art_.carry_at(facing, kneels);
        // While the barrels turn, their turn (kept once they stand still) and,
        // as each bullet goes out, the gun's kick. The rail gun's is its
        // shot's, its glow its charge.
        minigun::Kick kick;
        int rail_glow = 0;
        if (const RailCharger* charger = rail_gun && kernel_ ? railgun_charger(*kernel_, *world_) : nullptr) {
            kick.back = charger->kick();
            rail_glow = static_cast<int>(std::lround(charger->charge() * railgun::kGlowLevels));
        }
        if (kernel_ && world_->state.minigun != 0) {
            if (const auto* firer = dynamic_cast<const MinigunFirer*>(kernel_->get(world_->state.minigun))) {
                minigun_roll_ = firer->roll_phase();
                if (firer->kicking()) kick = minigun::kick(firer->shots());
            }
        }
        const auto* frame =
            rail_gun ? railgun_art_.carry_frame(carry.yaw, rail_glow)
                     : minigun_art_.carry_frame(
                           carry.yaw, kernel_ ? minigun::glow_level(minigun::heat_at(world_->state, kernel_->ticks())) : 0,
                           minigun_roll_);
        if (!frame) return;
        // On the far side, hidden by his body, except where the big gun's
        // frame of the action showed (at its own place).
        const ShapeFrame* shown = nullptr;
        int shown_x = 0, shown_y = 0;
        if (carry.behind) {
            const int dir = static_cast<int>(std::lround(facing)) & 15;
            const auto piece = weapon_overlay_.piece(weapon->shape, action, *header, dir, static_cast<int>(index));
            if (piece && !(piece->shape == 0 && piece->frame == 0))
                if (const Shape* shape = shapes_.get(piece->shape))
                    if (piece->frame < shape->frames().size()) {
                        shown = &shape->frames()[piece->frame];
                        shown_x = player.sx + piece->dx;
                        shown_y = player.sy + piece->dy;
                    }
        }
        // The kick: back along the barrels as drawn, and to one side.
        const int x = player.sx + carry.x +
                      static_cast<int>(std::lround(-carry.ax * kick.back - carry.ay * kick.side));
        const int y = player.sy + carry.y +
                      static_cast<int>(std::lround(-carry.ay * kick.back + carry.ax * kick.side));
        draw_carried_gun(surface, player, *frame, x, y, carry.behind, shown, shown_x, shown_y);
        gun_tip_ = drawn_gun_tip(*frame, x, y);
        return;
    }
    const auto piece_at = [&](int direction) {
        return weapon_overlay_.piece(weapon->shape, action, *header, direction, static_cast<int>(index));
    };
    const auto overlay = [&](const std::optional<WeaponOverlay::Piece>& piece) -> const ShapeFrame* {
        if (!piece || (piece->shape == 0 && piece->frame == 0)) return nullptr;
        const auto* shape = shapes_.get(piece->shape);
        if (!shape || piece->frame >= shape->frames().size()) return nullptr;
        const auto& frame = shape->frames()[piece->frame];
        return frame.width && frame.height ? &frame : nullptr;
    };
    if (!voxel_was_visible_) {
        const auto piece = piece_at(world_->npc_direction(1));
        if (const auto* frame = overlay(piece)) {
            frame->draw(surface, player.sx + piece->dx, player.sy + piece->dy);
            gun_tip_ = drawn_gun_tip(*frame, player.sx + piece->dx, player.sy + piece->dy);
        }
        return;
    }
    const int step = header->sixteen_directions() ? 1 : 2;
    const float direction = std::fmod(player_heading_ + 16.0f, 16.0f) / step;
    const int lower = static_cast<int>(direction), upper_dir = ((lower + 1) * step) & 15;
    const float fraction = direction - lower;
    const auto a = piece_at(lower * step), b = piece_at(upper_dir);
    const auto* fa = overlay(a);
    const auto* fb = overlay(b);
    const auto& chosen = fraction < .5f ? a : b;
    const auto* frame = fraction < .5f ? fa : fb;
    if (!frame) return;
    int dx = chosen->dx, dy = chosen->dy;
    const auto* body = shapes_.get(1);
    const auto* pa = header->frame(lower * step, index);
    const auto* pb = header->frame(upper_dir, index);
    if (fa && fb && body && pa && pb && pa->frame < body->frames().size() && pb->frame < body->frames().size()) {
        const auto left = weapon_anchor(*a, *fa, body->frames()[pa->frame], pa->mirrored);
        const auto right = weapon_anchor(*b, *fb, body->frames()[pb->frame], pb->mirrored);
        const auto& from = fraction < .5f ? left : right;
        const float x = std::lerp(left.x, right.x, fraction), y = std::lerp(left.y, right.y, fraction);
        dx += std::lround(x - from.x);
        dy += std::lround(y - from.y);
        if (from.touches_body) {
            // The reconstruction can move the glove slightly. Register the
            // selected artwork to its nearest point on the live silhouette.
            const int fx = std::lround(from.x + dx - chosen->dx) + player.frame->xoff;
            const int fy = std::lround(from.y + dy - chosen->dy) + player.frame->yoff;
            int best = 17, shift_x = 0, shift_y = 0;
            for (int sy = -4; sy <= 4; ++sy)
                for (int sx = -4; sx <= 4; ++sx) {
                    const int distance = sx * sx + sy * sy;
                    if (distance >= best || player.frame->pixel(fx + sx, fy + sy) < 0) continue;
                    best = distance;
                    shift_x = sx;
                    shift_y = sy;
                }
            dx += shift_x;
            dy += shift_y;
        }
    }
    frame->draw(surface, player.sx + dx, player.sy + dy);
    gun_tip_ = drawn_gun_tip(*frame, player.sx + dx, player.sy + dy);
}

// @orig none: voxel rendering
void Game::update_player_heading() {
    const float elapsed = std::exchange(player_heading_elapsed_, 0.0f);
    const int direction = world_->npc_direction(1) & 15;
    if (world_->state.controlled_npc != 1 || world_->npc_record(1).empty()) {
        player_heading_valid_ = false;
        last_stick_heading_.reset();
        return;
    }
    if (world_->is_dead(1)) {
        // A death can leave the aim reticle and combat stance set while the
        // fall plays. Keep the torch steady while the sprite animation plays.
        if (!player_heading_valid_) player_heading_ = float(direction);
        player_heading_valid_ = true;
        player_target_heading_ = player_turn_start_ = player_heading_;
        player_turn_time_ = 0.0f;
        last_stick_heading_.reset();
        return;
    }
    const std::uint16_t action = world_->npc_word(1, npc::kLastAnim);
    const bool standing = action == static_cast<std::uint16_t>(ActorAction::kStand);
    const bool forward = forward_locomotion(action);
    const bool kneeling_stance = action == 0x2E || action == 0x2F;
    const bool carries_heading = carries_player_heading(action);
    const auto* anim = (carries_heading || kneeling_stance) ? current_anim(*kernel_, 1) : nullptr;
    const bool roll_landing = kneeling_stance && anim &&
                              anim->action() == NoRegretMoves::kFrontRoll;
    const bool locked = carries_heading || roll_landing;
    const bool draw_transition = action == 0x07 || action == 0x0C;
    std::optional<float> desired;
    if (locked) {
        if (anim && (roll_landing || anim->action() == action)) desired = anim->locked_heading();
    } else {
        desired = player_aim_heading();
        if (const auto& steer = world_->player_steering(); !desired && steer && (forward || standing))
            desired = steer->heading;
    }
    if (desired) {
        last_stick_heading_ = desired;
        last_stick_direction_ = direction;
    } else if (direction != last_stick_direction_ || (!standing && !forward && !locked && !draw_transition) ||
               (!locked && !draw_transition && in_combat(*world_, 1))) {
        last_stick_heading_.reset();
    }
    const float target = last_stick_heading_.value_or(float(direction));
    if (!player_heading_valid_) {
        player_heading_valid_ = true;
        player_heading_ = player_target_heading_ = player_turn_start_ = target;
        player_turn_time_ = 0.0f;
    }
    if (last_stick_heading_) {
        const float turn = std::remainder(target - player_heading_, 16.0f);
        const float blend = std::abs(turn) < .01f ? 1.0f : 1.0f - std::exp(-28.0f * elapsed);
        player_heading_ = std::remainder(player_heading_ + turn * blend, 16.0f);
        player_turn_start_ = player_heading_;
        player_target_heading_ = target;
        player_turn_time_ = 0.0f;
    } else {
        if (target != player_target_heading_) {
            player_target_heading_ = target;
            player_turn_start_ = player_heading_;
            player_turn_time_ = 0.0f;
        }
        const float turn = std::remainder(target - player_turn_start_, 16.0f);
        const float duration = .07f + .0225f * std::abs(turn);
        player_turn_time_ = std::min(player_turn_time_ + elapsed, duration);
        const float progress = player_turn_time_ / duration;
        player_heading_ = std::remainder(player_turn_start_ + turn * progress * progress * (3.0f - 2.0f * progress),
                                         16.0f);
    }
}

// @orig none: port lighting
bool Game::render_lit(const Surface8& screen, std::vector<std::uint32_t>& argb, bool overlap) {
    if (!config_.lighting || original_view_ || !lighting_ || !lighting_->captured()) return false;
    argb.resize(screen.pixels.size());
    // Port addition: the fires of the leaking barrels' pools light the scene.
    std::vector<PointLight> extra;
    if (played_config().barrel_leaks) extra = barrel_leaks_.lights(*world_);
    // Port addition: the burning debris.
    if (config_.debris) {
        const std::vector<PointLight> fires = scenery_debris_.lights();
        extra.insert(extra.end(), fires.begin(), fires.end());
    }
    LightingOptions options = lighting_options(config_);
    if ((voxel_enabled_ || free_movement_) && player_heading_valid_) options.player_lamp_heading = player_heading_;
    options.christmas_rockets = christmas_on();
    // Port addition: the fireworks light what is round them.
    if (christmas_rockets_.active()) {
        const std::vector<PointLight> sparks = christmas_rockets_.lights();
        extra.insert(extra.end(), sparks.begin(), sparks.end());
    }
    // Port addition: the rail gun's shots and its charge.
    if (rail_beams_.active()) {
        const std::vector<PointLight> rails = rail_beams_.lights(1);
        extra.insert(extra.end(), rails.begin(), rails.end());
    }
    // Port addition: the Christmas trees light what is round them.
    if (christmas_on()) {
        const std::vector<PointLight> trees = christmas_trees_.lights(kernel_->ticks());
        extra.insert(extra.end(), trees.begin(), trees.end());
    }
    // Port addition: lamps under the rooms' ceilings (GameConfig::ceiling_lights).
    if (config_.ceiling_lights) add_ceiling_lights(ceiling_lights(world_->current_map()), options.ambient, extra);
    // Port addition: the laser sight's dot lights what is round it.
    if (config_.laser_sight && laser_shown()) {
        if (const auto dot = laser_sight_.dot()) {
            PointLight l;
            l.pos = {static_cast<float>(dot->x * 2), static_cast<float>(dot->y * 2),
                     static_cast<float>(dot->z * kLightZScale)};
            const auto k = static_cast<float>(dot->strength);
            // The dot lights what is round it in its own colour.
            const RGB tint = laser_point_rgb(laser_sight_.colour());
            l.color = Vec3{float(tint.r) * k / 100, float(tint.g) * k / 100, float(tint.b) * k / 100};
            l.radius = 150;
            l.owner = dot->on;
            extra.push_back(l);
        }
    }
    return lighting_->shade(*world_, screen, palette(), options, std::move(extra), argb.data(), overlap);
}

// @orig none: port addition (laser sight, Christmas mode, overlapped lighting)
FrameOverlays Game::frame_overlays(const Surface8& screen, bool lit) const {
    FrameOverlays o;
    o.width = screen.width;
    o.height = screen.height;
    o.final_layer = screen.pixels.data();
    o.palette = palette();
    if (!world_ || laser_world_layer_.size() != screen.pixels.size()) return o;
    const GameState& s = world_->state;
    o.view_left = s.view_left;
    o.view_top = s.view_top;
    o.world_layer = laser_world_layer_.data();
    if (config_.laser_sight && !original_view_ && laser_shown()) {
        o.laser = laser_sight_;
        // The volumetric smoke the lighting just showed, where the beam
        // crosses it (WorldLighting::smoke_over's density).
        if (lit && lighting_ && config_.volumetric_smoke) {
            const LaserSight::V3 &a = laser_sight_.from(), &b = laser_sight_.to();
            const Vec3 la{float(a.x * 2), float(a.y * 2), float(a.z * kLightZScale)};
            const Vec3 lb{float(b.x * 2), float(b.y * 2), float(b.z * kLightZScale)};
            const Vec3 ab{lb.x - la.x, lb.y - la.y, lb.z - la.z};
            const float ab2 = std::max(1.0f, ab.x * ab.x + ab.y * ab.y + ab.z * ab.z);
            for (const PuffState& puff : lighting_->puffs_shown()) {
                const Vec3 ac{puff.centre.x - la.x, puff.centre.y - la.y, puff.centre.z - la.z};
                const float t = std::clamp((ac.x * ab.x + ac.y * ab.y + ac.z * ab.z) / ab2, 0.0f, 1.0f);
                const float ex = ac.x - ab.x * t, ey = ac.y - ab.y * t, ez = ac.z - ab.z * t;
                if (ex * ex + ey * ey + ez * ez < puff.radius * puff.radius) o.laser_puffs.push_back(puff);
            }
        }
    }
    if (rail_beams_.active()) o.rails = rail_beams_;
    const bool snow = christmas_on() && christmas_snow_.active();
    if (christmas_rockets_.active() || snow) {
        o.christmas = true;
        if (snow) o.flakes = christmas_snow_.shown();
        o.bursts = christmas_rockets_.bursts();
        o.glitter = christmas_rockets_.glitter();
    }
    return o;
}

// @orig none: port addition (overlapped lighting)
void FrameOverlays::own() {
    const std::size_t n = static_cast<std::size_t>(width) * height;
    if (world_layer) own_world_.assign(world_layer, world_layer + n), world_layer = own_world_.data();
    if (final_layer) own_final_.assign(final_layer, final_layer + n), final_layer = own_final_.data();
}

// The final layer in true colour.
// @orig none: port addition (laser sight, Christmas mode)
void FrameOverlays::to_argb(std::vector<std::uint32_t>& argb) const {
    const std::size_t n = static_cast<std::size_t>(width) * height;
    argb.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        const Rgb& c = palette.colors[final_layer[i]];
        argb[i] = 0xFF000000u | std::uint32_t{c.r} << 16 | std::uint32_t{c.g} << 8 | c.b;
    }
}

// @orig none: port addition (laser sight)
bool FrameOverlays::draw_laser(std::vector<std::uint32_t>& argb, bool lit) const {
    if (!laser || !world_layer) return false;
    if (!lit) to_argb(argb);
    LaserSight::SmokeAt smoke;
    if (!laser_puffs.empty()) {
        smoke = [this](double x, double y, double z) {
            const Vec3 p{float(x * 2), float(y * 2), float(z * kLightZScale)};
            double sigma = 0;
            for (const PuffState& puff : laser_puffs) {
                const float dx = p.x - puff.centre.x, dy = p.y - puff.centre.y, dz = p.z - puff.centre.z;
                const float dist = std::sqrt(dx * dx + dy * dy + dz * dz) / puff.radius;
                if (dist >= 1) continue;
                const float u = std::clamp((dist - 0.35f) / 0.65f, 0.0f, 1.0f);
                const float shape = 1 - u * u * (3 - 2 * u);
                const float noise =
                    std::clamp((smoke_noise(p, puff.seed, puff.time, puff.feature) - 0.3f) * 1.8f, 0.0f, 1.0f);
                sigma += puff.density * shape * noise;
            }
            return sigma;
        };
    }
    laser->draw(argb.data(), width, height, view_left, view_top, world_layer, final_layer, smoke);
    return true;
}

// @orig none: port addition (Christmas snow, rockets)
bool FrameOverlays::draw_christmas(std::vector<std::uint32_t>& argb, bool ready) const {
    if (!christmas || !world_layer) return false;
    if (!ready) to_argb(argb);
    // The snow falls, the fireworks burst over it.
    if (!flakes.empty())
        ChristmasSnow::draw(flakes, argb.data(), width, height, view_left, view_top, world_layer, final_layer);
    ChristmasRockets::draw(bursts, glitter, argb.data(), width, height, view_left, view_top, world_layer,
                           final_layer);
    return true;
}

// @orig none: port addition (the rail gun)
bool FrameOverlays::draw_rails(std::vector<std::uint32_t>& argb, bool ready) const {
    if (!rails || !world_layer) return false;
    if (!ready) to_argb(argb);
    rails->draw(argb.data(), width, height, view_left, view_top, world_layer, final_layer);
    return true;
}

// @orig none: port addition (laser sight)
bool Game::render_laser(const Surface8& screen, std::vector<std::uint32_t>& argb, bool lit) {
    return frame_overlays(screen, lit).draw_laser(argb, lit);
}

// @orig none: port addition (Christmas rockets)
bool Game::render_christmas(const Surface8& screen, std::vector<std::uint32_t>& argb, bool ready) {
    return frame_overlays(screen, ready).draw_christmas(argb, ready);
}

// The muzzle of the player's weapon `weapon`, drawn with its anchor at (x, y)
// (view pixels): the weapon's pixel farthest in the direction the player
// faces, on the screen. In the world, the muzzle of the firing frame
// (Item::I_fireWeapon's start of a shot), moved at its height to show there:
// the shot's muzzle is rounded to 16 units, some 10 pixels off the barrel.
// @orig none: port lighting (smoke)
std::optional<Game::GunTip> Game::drawn_gun_tip(const ShapeFrame& weapon, int x, int y) const {
    const int dir = world_->npc_direction(1) & 0xF;
    const auto muzzle = shot_muzzle(*world_, anims_, 1, dir);
    const Item* player = world_->get(1);
    if (!muzzle || !player) return std::nullopt;
    // The direction on the screen (render.hpp: sx = (x - y) / 2, sy = (x + y) / 4).
    const int vx = (kDirectionDx[dir] - kDirectionDy[dir]) * 2, vy = kDirectionDx[dir] + kDirectionDy[dir];
    int best = 0, bx = -1, by = -1;
    for (int fy = 0; fy < weapon.height; ++fy) {
        for (int fx = 0; fx < weapon.width; ++fx) {
            if (weapon.pixel(fx, fy) < 0) continue;
            const int along = fx * vx + fy * vy;
            if (bx < 0 || along > best) best = along, bx = fx, by = fy;
        }
    }
    if (bx < 0) return std::nullopt;
    GunTip tip{x - weapon.xoff + bx, y - weapon.yoff + by, {}};
    const World::Point at = world_->location(*player);
    const World::Point m{at.x + muzzle->x, at.y + muzzle->y, at.z + muzzle->z};
    const GameState& s = world_->state;
    const int dsx = tip.sx - ((m.x - m.y) / 2 - s.view_left), dsy = tip.sy - ((m.x + m.y) / 4 - m.z - s.view_top);
    tip.at = {m.x + dsx + 2 * dsy, m.y + 2 * dsy - dsx, m.z};
    return tip;
}

// @orig 1188:19C1
void Game::render(Surface8& screen, RenderStats* stats) {
    if (lighting_) lighting_->forget();
    laser_world_layer_.clear();
    gun_tip_.reset();
    // A screen larger than 640 x 480 (native resolution) shows more of the
    // scene around the camera; everything else stays 640 x 480, centred.
    const bool large = screen.width >= kScreenWidth && screen.height >= kScreenHeight &&
                       (screen.width != kScreenWidth || screen.height != kScreenHeight);
    ui_x_ = large ? (screen.width - kScreenWidth) / 2 : 0;
    ui_y_ = large ? (screen.height - kScreenHeight) / 2 : 0;
    if (!large && (screen.width != kScreenWidth || screen.height != kScreenHeight)) {
        screen = Surface8(kScreenWidth, kScreenHeight);
    }
    if (movie_) {
        if (!large) {
            screen = movie_->screen();
        } else {
            screen.clear(0);
            copy_block(movie_->screen(), 0, 0, screen, ui_x_, ui_y_, kScreenWidth, kScreenHeight);
        }
        return;
    }
    if (menu_ || (screen_ && !screen_->over_view())) {
        if (large) screen.clear(0);
        draw_window(screen, ui_x_, ui_y_, [this](Surface8& s) {
            if (menu_) menu_->draw(s);
            else screen_->draw(s);
            cursor_.draw(s);
        });
        draw_view_label(screen);
        return;
    }
    render_view(screen, stats);
    draw_window(screen, ui_x_, ui_y_, [this](Surface8& s) {
        draw_autosave_icon(s);
        if (message_) message_->draw(s);
        if (screen_) screen_->draw(s);
        cursor_.draw(s);
    });
    draw_view_label(screen);
}

// @orig 1188:12F1
void Game::render_view(Surface8& screen, RenderStats* stats, bool keep_view) {
    // Port (native resolution): resizing the view moves the fast area's
    // edges. Under a modal screen (Weasel's shop) the items entering it would
    // start their usecode (event 0x0F) at the screen's raised kernel level;
    // an endless one (the booth's idle animation, type 0x21B) kept that level
    // up after the shop, and the game below never ran again: the Silencer
    // stayed in stasis (issue #13). Snapshots for a movie (640 x 480) and
    // frames drawn under a modal screen keep the view, and show its centre.
    const int view_w = world_->state.screen_right + 1, view_h = world_->state.screen_bottom + 1;
    if ((keep_view || modal() || movie_) && (screen.width != view_w || screen.height != view_h)) {
        Surface8 view(view_w, view_h);
        render_view(view, stats, true);
        screen.clear(0);
        const int w = std::min(view_w, screen.width), h = std::min(view_h, screen.height);
        copy_block(view, (view_w - w) / 2, (view_h - h) / 2, screen, (screen.width - w) / 2, (screen.height - h) / 2, w,
                   h);
        // The status bar, at the bottom of the large view, at the bottom of this one.
        if (screen.width >= kScreenWidth && screen.height >= kScreenHeight) {
            draw_window(screen, (screen.width - kScreenWidth) / 2, screen.height - kScreenHeight,
                        [this](Surface8& s) { status_bar_.draw(s, *world_); });
            draw_keycards(screen);
        }
        return;
    }
    screen.clear(0);
    world_->set_view_size(screen.width, screen.height);
    const GameState& s = world_->state;
    // Port addition: the pieces of the glass piles and of the scenery,
    // drawn among the items.
    DisplayExtras glass;
    // F3 (toggle_original_view): the display enhancements keep running, unseen.
    const bool enhanced = !original_view_;
    if (config_.debris && enhanced) glass_debris_.extras(glass);
    if ((config_.debris || config_.casings) && enhanced) scenery_debris_.extras(glass);
    // Port addition (the Christmas mode): little Christmas trees on the
    // desks and the furniture.
    const bool trees = christmas_on();
    if (trees) christmas_trees_.extras(*world_, View{s.view_left, s.view_top}, screen.width, screen.height,
                                       kernel_->ticks(), glass);
    auto list = build_display_list(*world_, shapes_, View{s.view_left, s.view_top}, screen.width, screen.height, stats,
                                   &glass);
    // Issue #37: with the volumetric steam (volumetric_smoke), the jets of
    // steam do not show their sprites (shaded badly by their box faces), only
    // the fog.
    if (config_.lighting && config_.volumetric_smoke && enhanced) WorldLighting::drop_jet_sprites(list);
    // Port addition (the Christmas mode): the rockets in flight are baubles,
    // the energy shots candy canes.
    if (christmas_on()) christmas_rockets_.dress(list, world_->state.game_palette, kernel_->ticks());
    if (voxel_enabled_ || free_movement_) update_player_heading();
    hold_minigun_pose(list);
    draw_voxel_silencer(list);

    // Port addition: the impact and blood marks and the casings on the
    // floor, over each item just drawn; the casings in flight after their
    // shooter. The landing sounds follow the display enhancements (F3: the
    // original's silence).
    if (config_.casings) casings_.advance(*world_, kernel_->ticks(), damage_marks_, enhanced);
    else casings_.clear();
    const bool casings = enhanced && config_.casings && !casings_.flying().empty();
    const bool kept_marks = config_.impact_marks || config_.blood_marks || config_.casings;
    const bool marks = enhanced && kept_marks;
    if (marks) {
        damage_marks_.prepare(*world_, world_->state.game_palette, config_.impact_marks, config_.blood_marks,
                              config_.casings);
    } else if (!kept_marks && damage_marks_.size() != 0) {
        damage_marks_.clear();
    }
    // Port addition: the leaking barrels, their pools and fires.
    const bool leaks = played_config().barrel_leaks;
    if (leaks) {
        barrel_leaks_.advance(*world_, kernel_->ticks());
        barrel_leaks_.prepare(*world_, world_->state.game_palette, list, s.view_left, s.view_top, screen.width,
                              screen.height);
        barrel_leaks_.draw_first(screen);
    } else {
        barrel_leaks_.clear();
    }
    // Port addition (the Christmas mode): it snows, and the snow settles on
    // the tops of what is drawn (christmas_snow.hpp).
    const bool snow = christmas_on();
    if (snow) christmas_snow_.prepare(*world_, list, kernel_->ticks(), s.view_left, s.view_top);
    else if (christmas_snow_.active() || christmas_snow_.cover_share() > 0) christmas_snow_.clear();
    // DLIST.C 11A0:05xx: right after item 1, in combat (or holstering,
    // last action 0xB), its weapon (WPNOVLAY.DAT), unmirrored, at the item's
    // screen place plus the offsets of the current action, direction, frame.
    const bool fires = config_.debris && enhanced;
    const auto after = [this, &list, marks, casings, leaks, fires, snow](Surface8& surface, const DrawItem& d) {
        if (snow) christmas_snow_.cover(surface, d);
        if (marks) damage_marks_.draw(surface, d);
        if (fires && d.item->id == 0) scenery_debris_.draw_fire(surface, d);
        if (leaks) barrel_leaks_.draw(surface, d, static_cast<std::size_t>(&d - list.data()));
        draw_player_weapon(surface, d);
        if (casings) casings_.draw(surface, d, damage_marks_);
    };
    draw_display_list(screen, list, &xform_, after);
    rail_beams_.set_charge(rail_charge());
    // Port addition: the laser sight leaves the gun's tip as just drawn.
    if (gun_tip_ && world_->state.controlled_npc == 1) laser_sight_.leave_from(gun_tip_->at);
    if (snow && !keep_view) christmas_snow_.fall(list, screen);
    if (leaks) barrel_leaks_.draw_last(screen);  // the burning drops in flight, the pools' mirror
    // Port addition: what the lighting needs of the world just drawn; what
    // comes over it below (aiming sprites, status bar) is shown unlit.
    if (config_.lighting && enhanced) {
        if (!lighting_) {
            lighting_ = std::make_unique<WorldLighting>(shapes_, xform_, &anims_);
            lighting_->set_gpu(lighting_gpu_);
        }
        lighting_->set_gun_tips(gun_tip_ ? std::vector<std::pair<ObjId, World::Point>>{{1, gun_tip_->at}}
                                         : std::vector<std::pair<ObjId, World::Point>>{});
        LightingOptions options = lighting_options(config_);
        options.christmas_rockets = christmas_on();
        lighting_->capture(*world_, list, screen, s.view_left, s.view_top, palette(), options, kernel_->ticks());
        if (leaks) {
            // The flames glow and smoke.
            lighting_->glow(barrel_leaks_.glowing());
            if (config_.volumetric_smoke) {
                for (const Vec3& at : barrel_leaks_.smoke_since(fire_smoke_tick_))
                    lighting_->add_puff(at, SmokePuff::kFire, 0.8f);
            }
        }
        // The Christmas trees' lights and stars glow.
        if (trees) lighting_->glow(christmas_trees_.glowing(list, screen.width, screen.height));
        // The burning debris glow, smoke, then smoulder.
        if (fires) {
            lighting_->glow(scenery_debris_.glowing());
            if (config_.volumetric_smoke) {
                for (const auto& [at, flames] : scenery_debris_.smoke_since(fire_smoke_tick_))
                    lighting_->add_puff(at, flames ? SmokePuff::kFire : SmokePuff::kSmoulder, flames ? 0.6f : 1.0f);
            }
        }
    }
    fire_smoke_tick_ = kernel_->ticks();
    // SPMGR.C: the screen sprites (aiming mode), over the scene, unless
    // suspended in the menu mode (DS:2D8F). Port addition (issue #46): the
    // laser sight replaces the crosshair and the target marker, not drawn
    // while it shows (its beam locks on the target itself); they stay
    // placed, the shots aim at the crosshair.
    const bool laser_only = config_.laser_sight && enhanced && laser_sight_.visible();
    const ScreenSprite* hidden_crosshair =
        laser_only ? world_->state.screen_sprites.get(world_->state.aim.crosshair) : nullptr;
    const ScreenSprite* hidden_marker = laser_only ? world_->state.screen_sprites.get(world_->state.aim.marker) : nullptr;
    for (const ScreenSprite& sprite : world_->state.screen_sprites.all()) {
        if (sprites_suspended_) break;
        if (sprite.shape == 0 || &sprite == hidden_crosshair || &sprite == hidden_marker) continue;
        const Shape* shape = shapes_.get(sprite.shape);
        if (!shape || sprite.frame >= shape->frames().size()) continue;
        shape->frames()[sprite.frame].draw(screen, ((sprite.x - sprite.y) >> 1) - s.view_left,
                                           ((sprite.x + sprite.y) >> 2) - sprite.z - s.view_top);
    }
    // SPMGR_11a8_05f6: the frame of the item selection, over the scene at
    // the item's centre (getCX, getCY, getCZ).
    if (const Item* selected = world_->get(selected_item(*world_)); selected && !sprites_suspended_) {
        const ShapeInfo* info = world_->shape_info(selected->shape);
        const int cx = static_cast<std::uint16_t>(selected->x - (info ? info->footpad_x : 0) * 8);
        const int cy = static_cast<std::uint16_t>(selected->y - (info ? info->footpad_y : 0) * 8);
        const int cz = (world_->location(*selected).z + (info ? info->footpad_z : 0) * 4) & 0xFF;
        const Shape* frame = shapes_.get(kSelectionFrameShape);
        if (frame && !frame->frames().empty()) {
            frame->frames()[0].draw(screen, ((cx - cy) >> 1) - s.view_left, ((cx + cy) >> 2) - cz - s.view_top);
        }
    }
    // Port addition: the picture the laser sight goes over, and the others of
    // FrameOverlays.
    if ((laser_only || rail_beams_.active() || christmas_rockets_.active() || (snow && christmas_snow_.active())) && !keep_view)
        laser_world_layer_ = screen.pixels;
    // The status bar is laid out for 640 pixels: centred at the bottom.
    draw_window(screen, ui_x_, screen.height - kScreenHeight,
                [this](Surface8& s) { status_bar_.draw(s, *world_); });
    draw_keycards(screen);
    // DISPLAY_1190_010f, not in the menu mode (DS:2CEE, set with DS:2D8F).
    if (!sprites_suspended_) pickup_area_.draw(screen, world_->state.pickups);
}

// @orig none: port addition (GameConfig::keycard_display, issue #73)
void Game::draw_keycards(Surface8& screen) {
    if (!played_config().keycard_display) return;
    world_->resolve_keycard_frames();
    status_bar_.draw_keycards(screen, *world_);
}

void Game::move_camera(std::int32_t dx, std::int32_t dy) {
    const GameState& s = world_->state;
    world_->set_camera(s.camera_x + dx, s.camera_y + dy, s.camera_z);
}

}  // namespace crusader

namespace crusader {

// @orig none: the files of a mod folder in place of those of the game
// (Crusader: No Limit). Only the maps and globs are read again: a generated
// level replaces nothing else.
void Game::use_mod(const std::filesystem::path& mod, const std::filesystem::path& save_dir) {
    if (mod != mod_) {
        files_ = DataFiles(data_, mod, files_.language());
        globs_ = FlexArchive::open(files_.find("STATIC/GLOB.FLX"));
        fixed_ = FlexArchive::open(files_.find("STATIC/FIXED.DAT"));
        mod_ = mod;
    }
    if (save_dir != save_dir_) set_save_dir(save_dir);
}

// @orig none: back to the game's own files, saves and first mission.
void Game::leave_no_limit() {
    if (!no_limit()) return;
    use_mod(campaign_.mod, campaign_.save_dir);
    start_map_ = campaign_.start_map;
    start_egg_ = campaign_.start_egg;
    no_limit_seed_ = 0;
}

// @orig none: what the first mission gives the player as it starts, given at
// the start of a No Limit mission (issue #52: the Silencer had no weapon).
// The first mission's MISS1EGG (class 0x90D), whose egg id is the arrival
// egg's (30), gives it at cachein, after the opening movie (from 0B69): the
// BA-40, its clips (0x33D, set to 25, which addItemCru sets back to 1 in a
// new slot), a blast pack, a battery, energy 2400 (setMana), an ionic
// shield, an energy cube, each created, popped to the player's feet and
// taken (addItemCru, not shown). A generated level
// keeps no MISS1EGG: it would play the movie.
void Game::give_no_limit_kit() {
    const Item* player = world_->get(1);
    if (!player) return;
    const std::int32_t x = player->x, y = player->y, z = player->z;  // creating may move the items
    auto give = [&](std::uint16_t shape, std::optional<std::uint16_t> quality = std::nullopt) {
        const ObjId id = world_->create(shape, 0);
        if (!id) return;
        if (quality) set_quality_and_combine(*world_, id, *quality);
        add_item_cru(*world_, world_->pop_to_coords(x, y, z), false);
    };
    give(0x32E);      // BA-40
    give(0x33D, 25);  // its clips
    give(0x39B);      // BLASTPAC
    give(0x3A2);      // battery
    world_->set_npc_word(1, 0x57, 0x960);
    give(0x52E);      // IONIC
    give(0x582);      // ENERGY
}

// What the player carries into the next No Limit mission: his weapons with
// what is left in them, their ammunition, his things and his credits; not the
// key cards, that open nothing there.
// @orig none: port addition (Crusader: No Limit)
Game::CarriedKit Game::carried_kit() const {
    CarriedKit kit;
    world_->for_each([&](const Item& i) {
        // (The datalink and the container of every new game.)
        if (i.parent == 1 && i.shape != 0x4D4 && i.shape != 0x598 && i.shape != 0x111) kit.items.push_back({i.shape, i.quality});
    });
    if (const Item* weapon = world_->get(world_->active_weapon(1))) kit.weapon = weapon->shape;
    kit.battery = world_->state.battery;
    kit.energy = world_->npc_word(1, 0x57);
    kit.shield = world_->npc_word(1, kNpcShieldLevel);
    return kit;
}

// @orig none: port addition (Crusader: No Limit)
void Game::give_kit(const CarriedKit& kit) {
    const Item* player = world_->get(1);
    if (!player) return;
    const std::int32_t x = player->x, y = player->y, z = player->z;  // creating may move the items
    for (const auto& [shape, quality] : kit.items) {
        const ObjId id = world_->create(shape, 0);
        if (!id) continue;
        set_quality_and_combine(*world_, id, quality);
        if (!add_item_cru(*world_, world_->pop_to_coords(x, y, z), false)) continue;
        if (const ObjId had = carried(*world_, shape)) set_quality_and_combine(*world_, had, quality);
    }
    for (int slot = 1; slot <= 5; ++slot) {
        const Item* weapon = world_->get(world_->npc_equip(1, slot));
        if (weapon && weapon->shape == kit.weapon) world_->set_npc_word(1, 0x15, static_cast<std::uint16_t>(slot));
    }
    world_->state.battery = kit.battery;
    world_->set_npc_word(1, kNpcShieldLevel, kit.shield);
    world_->set_npc_word(1, 0x57, std::max<std::uint16_t>(kit.energy, 0x960));  // the first mission's at least
}

// The kills, as VMAIL's board counts them (globals 0x0B to 0x1B, two bytes
// each): guards, soldiers, robots, not the workers.
// @orig none: port addition (Crusader: No Limit)
int Game::enemies_killed() const {
    int kills = 0;
    const auto& globals = machine_->globals();
    for (std::size_t at = 0x0B; at <= 0x1B; at += 2) kills += globals[at] | globals[at + 1] << 8;
    return kills;
}

// Told by the world alone: a machine that is gone, or broken, is destroyed; a
// card that is gone, found.
// @orig none: port addition (Crusader: No Limit)
int Game::objective_done(std::multiset<int>* left) const {
    using editor::gen::Objective;
    if (no_limit_level_.objective.kind == Objective::kEnemies) return enemies_killed();
    const auto& targets = no_limit_level_.objective.targets;
    std::vector<bool> whole(targets.size());
    world_->for_each([&](const Item& i) {
        for (std::size_t k = 0; k < targets.size(); ++k) {
            const Objective::Target& t = targets[k];
            if (t.shape == i.shape && t.x == i.x && t.y == i.y && t.z == i.z && i.frame < Objective::whole_frames(i.shape)) whole[k] = true;
        }
    });
    for (std::size_t k = 0; left && k < targets.size(); ++k) if (whole[k]) left->insert(targets[k].zone + 1);
    return static_cast<int>(std::count(whole.begin(), whole.end(), false));
}

// @orig none: port addition (Crusader: No Limit)
std::string Game::objective_text(int count) const {
    using editor::gen::Objective;
    const int kind = no_limit_level_.objective.kind;
    std::multiset<int> left;
    objective_done(&left);
    // "1, 3-5": the computer's lines are short.
    std::string zones;
    for (auto z = left.begin(); z != left.end();) {
        const int from = *z;
        int to = from;
        while (left.count(to + 1)) ++to;
        zones += (zones.empty() ? "" : ", ") + std::to_string(from) + (to > from + 1 ? "-" : to > from ? ", " : "") + (to > from ? std::to_string(to) : "");
        z = left.upper_bound(to);
    }
    if (kind == Objective::kEnemies) return std::string(tr("To kill:")) + "^" + std::to_string(count) + " " + tr("enemies");
    return std::string(kind == Objective::kCards ? tr("To find:") : tr("To destroy:")) + "^" + std::to_string(count) + " " +
           std::string(kind == Objective::kCards        ? tr("orange cards")
                       : kind == Objective::kComputers  ? tr("computers")
                       : kind == Objective::kConsoles   ? tr("control desks")
                       : kind == Objective::kGenerators ? tr("generators")
                                                        : tr("machines")) +
           "^" + tr("Zones:") + " " + zones;
}

// A title of the computer screen (20 columns), underlined.
// @orig none: port addition (Crusader: No Limit)
static std::string screen_title(const std::string& title) {
    return title + "^" + std::string(std::min<std::size_t>(title.size(), 19), '-') + "^^";
}

// The briefing as the mission begins, then a word as he comes into a zone, and
// at each machine destroyed.
// @orig none: port addition (Crusader: No Limit)
void Game::watch_objective() {
    if (kernel_->ticks() < no_limit_look_) return;
    no_limit_look_ = kernel_->ticks() + 15;
    const int count = no_limit_level_.objective.count, done = count ? objective_done() : 0;
    const std::string mission = std::string(tr("MISSION")) + " " + std::to_string(no_limit_level_.mission);
    if (no_limit_brief_) {
        no_limit_brief_ = false;
        no_limit_done_ = done;
        read_computer(screen_title(mission) + (count ? objective_text(count) + "^^" + tr("Then leave by the last teleporter.") : std::string(tr("Leave by the last teleporter."))));
        return;
    }
    const bool enemies = no_limit_level_.objective.kind == editor::gen::Objective::kEnemies, cards = no_limit_level_.objective.kind == editor::gen::Objective::kCards;
    // The zone, and what there is to do in it.
    const Item* player = world_->get(1);
    const int zone = player ? no_limit_level_.zone_at(player->x, player->y) : -1;
    const bool entered = zone >= 0 && zone != no_limit_zone_;
    if (entered) {
        view_label_ = std::string(tr("ZONE")) + " " + std::to_string(zone + 1) + " " + tr("OF") + " " + std::to_string(no_limit_level_.zones.size());
        std::multiset<int> left;
        objective_done(&left);
        if (done < count && enemies) view_label_ += "   " + std::string(tr("LEFT TO KILL:")) + " " + std::to_string(count - done);
        else if (done < count && left.count(zone + 1)) view_label_ += "   " + std::string(cards ? tr("TO FIND HERE:") : tr("TO DESTROY HERE:")) + " " + std::to_string(std::min<std::size_t>(left.count(zone + 1), static_cast<std::size_t>(count - done)));
        view_label_us_ = kObjectiveLabelUs;
    }
    no_limit_zone_ = zone;
    // (Of the enemies, every fifth, then the last ones. The word of a zone
    // just entered has the count already.)
    const auto step = [&](int n) { return n <= 0 ? 0 : enemies && n > 5 ? 5 + (n - 1) / 5 : n; };
    if (no_limit_done_ >= 0 && done > no_limit_done_ && no_limit_done_ < count && (!entered || done >= count) && step(count - done) != step(count - no_limit_done_)) {
        view_label_ = done >= count ? std::string(tr("OBJECTIVE COMPLETE")) : std::string(enemies ? tr("LEFT TO KILL:") : cards ? tr("LEFT TO FIND:") : tr("LEFT TO DESTROY:")) + " " + std::to_string(count - done);
        view_label_us_ = kObjectiveLabelUs;
    }
    no_limit_done_ = done;
}

// @orig none: port addition (Crusader: No Limit)
void Game::end_no_limit_mission() {
    if (no_limit_end_ == 4) {
        // Not before he has done what the mission asks for.
        no_limit_end_ = 0;
        read_computer(screen_title(tr("OBJECTIVE NOT MET")) + objective_text(no_limit_level_.objective.count - objective_done()));
    } else if (no_limit_end_ == 1) {
        const int kills = enemies_killed();
        const bool machines = !no_limit_level_.objective.targets.empty();
        const int destroyed = machines ? objective_done() : 0;
        const int pay = 500 + 40 * kills + 50 * destroyed;
        if (const ObjId had = carried(*world_, 0x4ED)) {
            set_quality_and_combine(*world_, had, static_cast<std::uint16_t>(std::min(60000, world_->get(had)->quality + pay)));
        } else if (const ObjId credits = world_->create(0x4ED, 0)) {
            const Item& p = *world_->get(1);
            const std::int32_t x = p.x, y = p.y, z = p.z;
            set_quality_and_combine(*world_, credits, static_cast<std::uint16_t>(pay));
            add_item_cru(*world_, world_->pop_to_coords(x, y, z), false);
        }
        no_limit_end_ = 2;
        read_computer(screen_title(tr("MISSION COMPLETE")) + tr("Seed:") + " " + std::to_string(no_limit_seed_) +
                      "^" + tr("Kills:") + " " + std::to_string(kills) + "^" + (machines ? std::string(no_limit_level_.objective.kind == editor::gen::Objective::kCards ? tr("Cards:") : tr("Machines:")) + " " + std::to_string(destroyed) + "^" : std::string()) + tr("Pay:") + " " + std::to_string(pay) + " cr.^^" +
                      tr("Weasel is waiting."));
    } else if (no_limit_end_ == 2) {
        // Each mission opens a level more of the shop, up to the last one.
        no_limit_end_ = 3;
        show_weasel(std::min(13, 2 + no_limit_level_.mission));
    } else {
        no_limit_end_ = 0;
        const CarriedKit kit = carried_kit();
        const int difficulty = world_->state.difficulty, next = no_limit_level_.mission + 1;
        no_limit_next_seed_ = 0;
        if (!start_no_limit(difficulty, next, &kit)) open_menu(menu_no_game_);
    }
}

// The seed that goes on from the mission of `dir` generated last, 0 when its run
// of seeds is over or when there is none.
// @orig none: port addition (Crusader: No Limit)
static std::uint32_t next_no_limit_seed(const std::filesystem::path& dir) {
    namespace gen = editor::gen;
    std::uint32_t last = 0;
    std::filesystem::file_time_type when{};
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(dir, error)) {
        const auto file = entry.path() / gen::kManifestFile;
        const auto time = std::filesystem::last_write_time(file, error);
        if (error || (last && time <= when)) continue;
        const auto manifest = gen::Manifest::read(entry.path());
        if (!manifest || manifest->version != gen::kGeneratorVersion || manifest->levels.size() != 1 ||
            manifest->levels.front().source_map != gen::kExpeditionSource) continue;
        last = manifest->levels.front().seed, when = time;
    }
    if (!last) return 0;
    // (One drawn already, or typed, is passed over.)
    for (++last; last % gen::kHandsOfPlaces; ++last)
        if (!std::filesystem::exists(dir / ("mission-" + std::to_string(last)), error)) return last;
    return 0;
}

// @orig none: Crusader: No Limit from the menu (port addition)
bool Game::start_no_limit(int difficulty, int mission, const CarriedKit* kit) {
    namespace gen = editor::gen;
    std::uint32_t seed = no_limit_next_seed_;
    no_limit_next_seed_ = 0;
    if (seed == 0) {
        // The seed after the last one played, as long as both share out the same
        // places (kHandsOfPlaces): none comes back. Then another run, at random;
        // short seeds, easy to give to someone else.
        seed = next_no_limit_seed(no_limit_dir_);
        if (seed == 0) {
            constexpr std::uint32_t kRun = gen::kHandsOfPlaces;
            std::random_device device;
            seed = kRun * (1 + (device() ^ static_cast<std::uint32_t>(std::time(nullptr))) % (999999u / kRun - 1));
        }
    }
    try {
        // Learnt from the game's own data, never a mod's (as the editor does).
        if (!no_limit_data_) no_limit_data_ = std::make_shared<const gen::GameData>(gen::GameData::load(data_));
        // A seed whose level fails its checks is dropped for the next one.
        std::string error;
        for (int attempt = 0; attempt < 20; ++attempt, ++seed) {
            // Large zones of the original maps, that the seed draws and joins
            // (editor/generator/expedition.hpp).
            const int source = gen::kExpeditionSource;
            const std::filesystem::path mod = no_limit_dir_ / ("mission-" + std::to_string(seed));
            gen::ManifestLevel level;
            if (std::filesystem::exists(mod)) {
                // Drawn before: the same seed gives the same level, already
                // there with its saves. Another folder of that name is left
                // alone.
                const auto manifest = gen::Manifest::read(mod);
                if (!manifest || manifest->version != gen::kGeneratorVersion || manifest->levels.size() != 1 ||
                    manifest->levels.front().seed != seed || manifest->levels.front().source_map != source ||
                    !std::filesystem::exists(mod / "STATIC/FIXED.DAT")) {
                    continue;
                }
                level = manifest->levels.front();
            } else {
                editor::Project project(data_, mod);
                std::vector<gen::GeneratedLevel> levels =
                    gen::generate_mission_levels(project, *no_limit_data_, seed, source, error, mission);
                if (levels.empty()) {
                    std::fprintf(stderr, "Crusader: No Limit: %s\n", error.c_str());
                    continue;
                }
                project.save();
                gen::record_levels(mod, levels);
                level = levels.front().entry;
            }
            if (!no_limit()) campaign_ = {mod_, save_dir_, start_map_, start_egg_};
            use_mod(mod, mod / "SAVEGAME");
            no_limit_seed_ = seed;
            start_map_ = level.map;
            start_egg_ = 0x1E;  // the generator's arrival egg
            std::printf("Crusader: No Limit, seed %u: map %d in %s\n", seed, start_map_,
                        mod.string().c_str());
            new_game(difficulty);
            no_limit_level_ = std::move(level);
            no_limit_zone_ = -1;
            no_limit_brief_ = true;
            no_limit_look_ = kernel_->ticks() + kBriefingTicks;
            request_autosave();  // what he comes with is not lost with him
            if (kit) give_kit(*kit);
            else give_no_limit_kit();
            return true;
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Crusader: No Limit: %s\n", e.what());
    }
    return false;
}

}  // namespace crusader
