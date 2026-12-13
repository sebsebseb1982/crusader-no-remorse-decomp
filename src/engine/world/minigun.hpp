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
// a window stops them at once. Its sounds are an M134's (MinigunSounds,
// assets/sounds/minigun/SOURCE.txt).
//
// In the Silencer's hands (MinigunArt::install_held, held_frame): one frame
// for each frame of the big guns' overlay shape (kBigGunOverlay), drawn from
// the model in the direction of the gun of that frame, held where it was;
// the overlay's offsets (WPNOVLAY.DAT, class 3) are those of the big guns.
//
// Its barrels heat up (GameState::minigun_heat): kHeatPerShotTick a tick of
// fire, kCoolPerTick a tick otherwise, even once the firer has ended (heat_at
// counts the kernel's ticks since). Past kGlowFrom (about 2 s of fire) they
// glow, from a dull red to a bright orange at kMaxHeat (5.6 s), in kGlowLevels
// steps: their front, the muzzles' bores and the front clamp; they are cold
// again within 5.4 s.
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
constexpr std::uint16_t kHeld = 0x5F2;  // the overlay's shape in his hands: MinigunArt::held_frame, not SHAPES.FLX's
constexpr std::uint16_t kBigGunOverlay = 0x36E;  // overlay class 3's shape, which kHeld follows
constexpr std::uint16_t kWeaponTemplate = 0x38B;  // AC-88: the typeflags of a big gun
constexpr std::uint16_t kBeltTemplate = 0x33F;    // RP-22 clip
constexpr int kFireType = 1;
constexpr int kSpinUpTicks = 44;    // 0.74 s, as long as its winding up sounds
constexpr int kSpinDownTicks = 90;  // 1.5 s from full speed, as its winding down
constexpr int kShotsPerSecond = 20;
constexpr int kShotTicks = 60 / kShotsPerSecond;
constexpr int kMaxBelts = 20;
// The belts go in an ammunition slot (6..10) as the clips; when the five are
// taken (the five clips of the game), in this one, which the game leaves empty.
constexpr int kBeltSlot = 26;
// Weasel's shop (WeaselGump::Hooks::extra_items): from this level, prices.
constexpr int kWeaselLevel = 8;
constexpr std::uint16_t kPrice = 6000;
constexpr std::uint16_t kBeltPrice = 400;
// The barrels' heat (see above), in ticks of the kernel (60 a second).
constexpr int kMaxHeat = 1000;
constexpr int kHeatPerShotTick = 3;
constexpr int kCoolPerTick = 2;
constexpr int kGlowFrom = 350;
constexpr int kGlowLevels = 6;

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

    // Studies each frame of kBigGunOverlay (with those added by No Regret's
    // moves: after them): the minigun's direction and place in it, close to
    // the gun of that frame and to the direction the Silencer faces in the
    // actions showing it (`overlay`, `anims`). False without that shape.
    bool install_held(ShapeCache& shapes, const WeaponOverlay& overlay, const AnimDat& anims,
                      const Palette& palette);
    bool held_installed() const { return !held_.empty(); }
    // The minigun in place of that frame of kBigGunOverlay (same anchor),
    // its barrels glowing at `glow` (minigun::glow_level), drawn the first
    // time it is asked for (about a millisecond); null when the frame shows
    // no gun.
    const ShapeFrame* held_frame(std::uint16_t frame, int glow = 0);
    // The frame's gun is on the far side of the Silencer: his body hides it,
    // except where the big gun's frame showed (its own frame drawn there).
    bool held_behind(std::uint16_t frame) const { return frame < held_.size() && held_[frame].behind; }

private:
    struct Drawn {
        bool drawn = false;
        ShapeFrame frame;
        std::vector<std::uint8_t> data;
    };
    struct Held {
        int yaw = -1, pitch = 0;  // in steps of 2.5 degrees; yaw -1: no gun
        int x = 0, y = 0;         // the rear hand, from the frame's anchor
        bool behind = false;
        std::array<Drawn, minigun::kGlowLevels + 1> glowing;  // by glow level
    };
    std::array<std::vector<std::uint8_t>, kPictures> data_;
    bool installed_ = false;
    std::vector<Held> held_;
    double held_scale_ = 1;
    Palette held_palette_;
    std::map<std::array<int, 3>, Image> turned_;  // the renders, by yaw, pitch and glow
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
