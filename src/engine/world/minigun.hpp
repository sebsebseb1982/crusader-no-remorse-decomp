#pragma once
// The MG-6 minigun (port addition, GameConfig::minigun, "MINIGUN" on the GAME
// page of the enhancements window, on by default; F3's original game goes
// without it). The original has nothing like it.
//
// A weapon of its own: shape kWeapon and its belts kBelt, two numbers that
// SHAPES.FLX leaves empty in every version, drawn by the port (MinigunArt) in
// the game's palette, with their icons added to GUMPS.FLX shapes 3 and 5 and
// the typeflags of the AC-88 (kWeaponTemplate) and of the RP-22 clips
// (kBeltTemplate). Its record is the weapon table's first free one
// (dtable::kMinigunRecord): fire type 1 (the RP rifles' bullets: 18 to 25
// damage, the casings, impact marks and flashes of a bullet), the belts as
// ammunition type 6 (200 rounds a belt, 20 belts at most). The Silencer holds
// it as the big guns (overlay class 3).
//
// Firing (MinigunFirer): the shot action's firing frame of the player with
// the minigun fires nothing; it starts the barrels turning. They need
// kSpinUpTicks (0.74 s) of the fire key held to reach their speed; from then
// on, while the key is held, kShotsPerSecond bullets leave the muzzle of that
// frame in the Silencer's direction, each one taking a round, with the
// aiming's spread of the other guns. Released, the barrels slow down over
// kSpinDownTicks (1.5 s): held again meanwhile, they pick up from their
// speed. No round left, they keep turning while the key is held, and the shot
// action reloads a belt as with any gun. Changing weapons, dying, a menu or
// a window stops them at once. With the fire on a controller's trigger
// pressed only part of the way (GameState::fire_partial), the barrels turn
// but fire nothing: pressed to the end, it fires. Its sounds are an M134's (MinigunSounds,
// assets/sounds/minigun/SOURCE.txt).
//
// In the Silencer's hands (MinigunArt::install_carry, carry_at, carry_frame):
// one steady carry, the same for every action and frame (a heavy gun is
// carried, not waved: it does not move with the firing). Its barrels point
// the way he faces -- the world's direction (kDirectionDx/Dy), a little down
// -- drawn with the world's own projection in true proportions, so they show
// along the line the shots take. It is carried under the arm: his hand on its
// carrying handle, the gun hanging under the forearm at his hip, not held out
// by its grip as a pistol. The hand's place, per direction, is that of the big
// guns' overlay frames (kBigGunOverlay, WPNOVLAY.DAT class 3) in the combat
// stance: a little ahead of the big gun's rear end (which is all those frames
// show of it on his far side, at his hip); kneeling, of the kneeling stances
// and shots. Under the voxel Silencer the yaw
// and the place follow his heading smoothly. While they spin, the barrels
// turn in the drawing (kRollPhases), and as each bullet goes out the gun
// kicks (kick). No burst is drawn at the muzzle: with the 3D lighting, its
// shots light a flash.
//
// Its barrels heat up (GameState::minigun_heat): kHeatPerShotTick a tick of
// fire, kCoolPerTick a tick otherwise, even once the firer has ended (heat_at
// counts the kernel's ticks since). Past kGlowFrom (about 4 s of fire) they
// glow, from a dull red to a bright orange at kMaxHeat (11.1 s), in
// kGlowLevels steps: their front, the muzzles' bores and the front clamp;
// they are cold again within 10.8 s.
//
// How to get it: Weasel sells it from kWeaselLevel (6000 credits; free with
// the rest when cheating) and its belts with the ammunition (400 each, from
// that level); F10 (cheats) gives it first, loaded, then the weapons of its
// table, and 20 belts.

#include "core/anim_dat.hpp"
#include "core/palette.hpp"
#include "core/shape.hpp"
#include "core/sound_flex.hpp"
#include "core/typeflags.hpp"
#include "core/weapon_overlay.hpp"
#include "engine/process.hpp"
#include "engine/world/render.hpp"
#include "engine/world/world.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <vector>

namespace crusader {

class Audio;
class Kernel;

namespace minigun {

constexpr std::uint16_t kWeapon = 0x5F0;
constexpr std::uint16_t kBelt = 0x5F1;
constexpr std::uint16_t kBigGunOverlay = 0x36E;  // overlay class 3's shape, which the carry follows
constexpr std::uint16_t kWeaponTemplate = 0x38B;  // AC-88: the typeflags of a big gun
constexpr std::uint16_t kBeltTemplate = 0x33F;    // RP-22 clip
constexpr int kFireType = 1;
constexpr int kSpinUpTicks = 44;    // 0.74 s, as long as its winding up sounds
constexpr int kSpinDownTicks = 90;  // 1.5 s from full speed, as its winding down
constexpr int kShotsPerSecond = 20;
constexpr int kShotTicks = 60 / kShotsPerSecond;
constexpr int kMaxBelts = 20;
// The barrels' turn, drawn in kRollPhases steps of the 60 degrees after
// which the six of them look the same (MinigunFirer::roll_phase,
// MinigunArt::carry_frame): at full speed a step a tick, so the eye follows
// them round.
constexpr int kRollPhases = 4;
// The belts go in an ammunition slot (6..10) as the clips; when the five are
// taken (the five clips of the game), in this one, which the game leaves empty.
constexpr int kBeltSlot = 26;
// Weasel's shop (WeaselGump::Hooks::extra_items): from this level, prices.
constexpr int kWeaselLevel = 8;
constexpr std::uint16_t kPrice = 6000;
constexpr std::uint16_t kBeltPrice = 400;
// The barrels' heat (see above), in ticks of the kernel (60 a second).
constexpr int kMaxHeat = 2000;
constexpr int kHeatPerShotTick = 3;
constexpr int kCoolPerTick = 2;
constexpr int kGlowFrom = 700;
constexpr int kGlowLevels = 6;

// The gun's kick as a bullet goes out (screen pixels): back along the
// barrels and to one side, a little different for each of the `shots`.
struct Kick {
    int back = 0, side = 0;
};
Kick kick(int shots);

// The heat at kernel tick `now`, cooled since it was last set.
int heat_at(const GameState& state, std::uint32_t now);
// Sets it at `now`: cooled, and heated when the barrels fire.
void heat(GameState& state, std::uint32_t now, bool firing);
// The glow of a heat: 0 (none) .. kGlowLevels.
int glow_level(int heat);

// What Weasel adds to the items of `level` (1: the ammunition, whose weapons'
// level is `weapons_level`; 0: everything free, when cheating).
struct ShopItem {
    std::uint16_t shape = 0;
    std::uint16_t price = 0;
};
std::vector<ShopItem> shop_items(int level, int weapons_level);

}  // namespace minigun

// The pictures of the minigun and its belts, made from a small 3D model lit
// from the top left and put in the game's palette.
class MinigunArt {
public:
    enum Picture { kWeaponItem, kWeaponIcon, kBeltItem, kBeltIcon, kPictures };

    struct Image {
        int width = 0, height = 0, xoff = 0, yoff = 0;
        std::vector<int> pixels;  // palette indices, -1 transparent
    };
    static Image picture(Picture which, const Palette& palette);

    // Adds the two shapes (if SHAPES.FLX has none there), their typeflags
    // (copied from the templates) and the two icons, and sets the icons in
    // the weapon tables (dtable::set_minigun_icons). False when the shapes
    // are already in the data or the icon shapes are missing.
    bool install(ShapeCache& shapes, ShapeCache& gumps, std::vector<ShapeInfo>& typeflags, const Palette& palette);
    bool installed() const { return installed_; }

    // Studies the big guns' overlay frames (with those added by No Regret's
    // moves: after them) to find where the Silencer's hand holds the gun in
    // each of the eight directions (`overlay`, `anims`). False without that
    // shape.
    bool install_carry(ShapeCache& shapes, const WeaponOverlay& overlay, const AnimDat& anims,
                       const Palette& palette);
    bool carry_ready() const { return !carry_.empty(); }

    // The carry for a facing (0..16, the Silencer's heading, as the rendering
    // uses it), standing or `kneeling`: the yaw to draw at (steps of 2.5
    // degrees), the grip's place from the actor's anchor, and whether his
    // body hides the gun (he faces away from the viewer).
    struct Carry {
        int yaw = 0;
        int x = 0, y = 0;
        bool behind = false;
        double ax = 1, ay = 0;  // the barrels' direction on the screen (unit)
    };
    Carry carry_at(float facing, bool kneeling = false) const;
    // The yaws the carry is drawn at: a full turn in steps of 2.5 degrees.
    static constexpr int kYawSteps = 144;
    // The minigun carried at that yaw, its barrels glowing at `glow`
    // (minigun::glow_level) and turned to `roll` (0..minigun::kRollPhases - 1),
    // drawn the first time it is asked for (about a millisecond); the grip at
    // the frame's anchor. Null without a render.
    const ShapeFrame* carry_frame(int yaw_steps, int glow = 0, int roll = 0);

private:
    struct Drawn {
        bool drawn = false;
        ShapeFrame frame;
        std::vector<std::uint8_t> data;
    };
    // The hand's place per direction (0..15), from the actor's anchor.
    struct CarryDir {
        double x = 0, y = 0;
        int votes = 0;
    };
    std::array<std::vector<std::uint8_t>, kPictures> data_;
    bool installed_ = false;
    std::vector<CarryDir> carry_;
    std::vector<CarryDir> kneel_;  // kneeling
    // The renders, by roll, glow level and yaw (0..kYawSteps - 1).
    std::vector<Drawn> carry_drawn_;
    double held_scale_ = 1;
    Palette held_palette_;
};

// The minigun's sounds, those of an M134 (assets/sounds/minigun, made into
// minigun_sounds_data.cpp by scripts/gen_minigun_sounds.py): 8-bit mono at
// kMinigunSoundRate. The voices keep a reference to them: they live as long
// as this.
class MinigunSounds {
public:
    MinigunSounds();
    const SoundSample& wind_up() const { return samples_[0]; }    // the barrels starting
    const SoundSample& spin() const { return samples_[1]; }       // turning, a loop
    const SoundSample& start() const { return samples_[2]; }      // the first shots
    const SoundSample& fire() const { return samples_[3]; }       // firing, a loop
    const SoundSample& shutdown() const { return samples_[4]; }   // the last shots, winding down
    const SoundSample& wind_down() const { return samples_[5]; }  // winding down, not firing

private:
    std::array<SoundSample, 6> samples_;
};

// The barrels of the player's minigun (port addition, see above), started by
// the firing frame of his shot action (Game::fire_frame), its pid in
// GameState::minigun. It runs every tick and ends once they stand still.
class MinigunFirer : public TimedProcess {
public:
    static constexpr std::uint16_t kType = 0x7F00;  // the port's own
    static constexpr int kFullSpeed = 1000;
    static constexpr int kMotorTag = 0x7101, kBurstTag = 0x7102;
    // Fires a bullet from the muzzle offset of a firing frame (Game::fire_frame).
    using Fire = std::function<void(ObjId actor, int muzzle_a, int muzzle_b, int muzzle_z)>;

    MinigunFirer(World& world, const AnimDat& anims, const MinigunSounds* sounds, Fire fire);

    int speed() const { return speed_; }  // 0 .. kFullSpeed
    bool firing() const { return firing_; }
    int shots() const { return shots_; }
    // A bullet went out within the last two ticks: the gun kicks.
    bool kicking() const { return firing_ && wait_ >= minigun::kShotTicks - 1; }
    // The barrels' turn (0..minigun::kRollPhases - 1): a step a tick at full
    // speed, slower as they wind up or down.
    int roll_phase() const { return static_cast<int>(roll_) % minigun::kRollPhases; }

protected:
    void tick() override;
    void on_terminate() override;

private:
    enum class Motor { kStill, kUp, kTurning, kDown };
    enum class Burst { kNone, kStart, kLoop };
    void sounds(Audio* audio, bool held);
    void stop_sounds(Audio* audio);

    World& world_;
    const AnimDat& anims_;
    const MinigunSounds* sounds_;
    Fire fire_;
    int speed_ = 0;
    int wait_ = 0;  // ticks to the next bullet
    int shots_ = 0;
    double roll_ = 0;  // in steps of the barrels' turn
    bool firing_ = false;
    bool fired_ = false;  // since the key was last held: winding down is the shutdown
    int down_from_ = 0;   // the speed winding down started at
    Motor motor_ = Motor::kStill;
    Burst burst_ = Burst::kNone;
    std::int32_t motor_voice_ = -1;
    std::int32_t burst_voice_ = -1;
};

// The player's active weapon is the minigun.
bool holds_minigun(const World& world, ObjId npc);
// Starts the barrels turning if they are not (the firing frame of the shot
// action), or keeps them turning.
void spin_minigun(Kernel& kernel, World& world, const AnimDat& anims, const MinigunSounds* sounds,
                  MinigunFirer::Fire fire);
// Stops them at once, if they turn.
void stop_minigun(Kernel& kernel, World& world);

}  // namespace crusader
