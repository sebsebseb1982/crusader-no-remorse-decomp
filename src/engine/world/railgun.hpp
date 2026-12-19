#pragma once
// The RG-1 rail gun (port addition, GameConfig::railgun, "RAIL GUN" on the
// BONUS page of the enhancements window, on by default; F3's original game
// goes without it). The original has nothing like it.
//
// A weapon of its own: shape kWeapon, a number that SHAPES.FLX leaves empty in
// every version, drawn by the port (RailgunArt) in the game's palette, with
// its icon added to GUMPS.FLX shape 3 and the typeflags of the AC-88
// (kWeaponTemplate). Its record is dtable::kRailgunRecord. It has no
// ammunition: a shot takes dtable::kRailgunEnergy of the player's energy, the
// one his shields live on. The Silencer holds it as the big guns (overlay
// class 3), in one steady carry (held_gun.hpp).
//
// Firing (RailCharger): the fire key held in the combat stance charges it for
// kChargeTicks (2 s), its rails glowing bluer and bluer; charged, it fires,
// then charges again after kRecoverTicks if the key is still held. Released
// before, the charge is lost and no energy is spent. With the fire on a
// controller's trigger pressed only part of the way (GameState::fire_partial),
// it charges and keeps its charge: pressed to the end, it fires. Changing
// weapons, dying, leaving the combat stance, a menu or a window ends it.
//
// The shot (fire_railgun) is not a projectile: at once, a straight line
// through everything, from the muzzle to the edge of the live area (off the
// screen), level when the target's height allows it.
//  - Every NPC on the line dies, whatever its hit points (kMaxHits hits of
//    kDamage). Fire type kFireType, the EM-4's: humans turn white and fall
//    to dust (shape 0x59C, the original's). Vargas' shield stops its hit as
//    it does any other.
//  - Every item on the line takes kDamage of kItemFireType (the grenade
//    launcher's, which breaks the most): broken, the shot goes on.
//  - What does not break but is not a wall (not fixed, or lower than
//    kWallHeight) is pierced. A wall stops the shot, which scorches it.
// What it looks like is in rail_beam.hpp.
//
// How to get it: Weasel sells it from kWeaselLevel (free with the rest when
// cheating); F10 (cheats) gives it with the minigun, before the weapons of
// its table.

#include "core/anim_dat.hpp"
#include "core/palette.hpp"
#include "core/shape.hpp"
#include "core/sound_flex.hpp"
#include "core/typeflags.hpp"
#include "core/weapon_overlay.hpp"
#include "engine/process.hpp"
#include "engine/world/held_gun.hpp"
#include "engine/world/render.hpp"
#include "engine/world/world.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

namespace crusader {

class Kernel;

namespace railgun {

constexpr std::uint16_t kWeapon = 0x5F2;
constexpr std::uint16_t kWeaponTemplate = 0x38B;  // AC-88: the typeflags of a big gun
constexpr int kFireType = 0xF;
constexpr int kItemFireType = 4;
constexpr int kDamage = 250;  // the most apply_damage deals at once
constexpr int kMaxHits = 4;   // the toughest NPC has 800 hit points
constexpr int kChargeTicks = 120;
constexpr int kRecoverTicks = 40;
constexpr int kWallHeight = 48;  // usecode units; a man is 40 high
constexpr int kGlowLevels = 6;
// Weasel's shop (WeaselGump::Hooks::extra_items): from this level, its price.
constexpr int kWeaselLevel = 10;
constexpr std::uint16_t kPrice = 8000;

// Weasel's price for it at `level` (0: cheating, free), -1 when not sold there.
int price_at(int level);

}  // namespace railgun

// The pictures of the rail gun, made from a small 3D model (gun_model.hpp).
class RailgunArt {
public:
    enum Picture { kWeaponItem, kWeaponIcon, kPictures };
    static gun_model::Image picture(Picture which, const Palette& palette);

    // Adds the shape (if SHAPES.FLX has none there), its typeflags (copied
    // from the template) and the icon (dtable::set_railgun_icon). False when
    // the shape is already in the data or the icons are missing.
    bool install(ShapeCache& shapes, ShapeCache& gumps, std::vector<ShapeInfo>& typeflags, const Palette& palette);
    bool installed() const { return installed_; }
    // In the Silencer's hands (HeldGun::install).
    bool install_carry(ShapeCache& shapes, const WeaponOverlay& overlay, const AnimDat& anims, const Palette& palette);
    bool carry_ready() const { return held_.ready(); }
    HeldGun::Carry carry_at(float facing, bool kneeling = false) const { return held_.carry_at(facing, kneeling); }
    // Carried at that yaw (HeldGun::kYawSteps), its rails glowing at `glow`
    // (0..railgun::kGlowLevels), drawn the first time it is asked for; the
    // grip at the frame's anchor. Null without a render.
    const ShapeFrame* carry_frame(int yaw_steps, int glow = 0);

private:
    struct Drawn {
        bool drawn = false;
        ShapeFrame frame;
        std::vector<std::uint8_t> data;
    };
    std::array<std::vector<std::uint8_t>, kPictures> data_;
    bool installed_ = false;
    HeldGun held_;
    std::vector<Drawn> drawn_;  // by glow level and yaw
    double held_scale_ = 1;
    Palette held_palette_;
};

// Its sounds, made by the port at start-up: 8-bit mono at kRate. The voices
// keep a reference to them: they live as long as this.
class RailgunSounds {
public:
    static constexpr int kRate = 22050;
    RailgunSounds();
    SoundSample charge() const { return sample(0); }     // the capacitors charging, kChargeTicks long
    SoundSample hum() const { return sample(1, true); }  // charged, a loop
    SoundSample fire() const { return sample(2); }       // the shot
    SoundSample discharge() const { return sample(3); }  // let go before the shot

private:
    SoundSample sample(std::size_t i, bool loop = false) const;
    std::array<std::vector<std::int8_t>, 4> pcm_;
};

// Where a shot went: from the muzzle to where it stopped, the points where it
// went through something, and the wall that stopped it (0: none).
struct RailShot {
    World::Point from{}, to{};
    std::vector<World::Point> pierced;
    int killed = 0, broken = 0;
    ObjId wall = 0;
};

// The shot of `shooter` from its muzzle (the offset of the firing frame, in
// usecode units) in direction `dir` (0..15): see above.
RailShot fire_railgun(Kernel& kernel, World& world, const AnimDat& anims, ObjId shooter, int dx, int dy, int dz,
                      int dir);

// The charge of the player's rail gun, started by the fire key
// (WorldHooks::charge_railgun), its pid in GameState::railgun.
class RailCharger : public TimedProcess {
public:
    static constexpr std::uint16_t kType = 0x7F01;  // the port's own
    static constexpr int kChargeTag = 0x7103, kFireTag = 0x7104;
    // Fires from the muzzle offset of the firing frame.
    using Fire = std::function<void(ObjId actor, int muzzle_a, int muzzle_b, int muzzle_z)>;

    RailCharger(World& world, const AnimDat& anims, const RailgunSounds* sounds, Fire fire);

    double charge() const { return static_cast<double>(charge_) / railgun::kChargeTicks; }  // 0..1
    int shots() const { return shots_; }
    // How far the last shot still pushes the gun back (pixels).
    int kick() const { return recover_ * 6 / railgun::kRecoverTicks; }

protected:
    void tick() override;
    void on_terminate() override;

private:
    void shoot(ObjId npc);
    void voice(const SoundSample& sample, bool loop);
    void silence();

    World& world_;
    const AnimDat& anims_;
    const RailgunSounds* sounds_;
    Fire fire_;
    int charge_ = 0;   // ticks
    int recover_ = 0;  // ticks to the next charge
    int shots_ = 0;
    bool humming_ = false;
    std::int32_t voice_ = -1;
};

// The player's active weapon is the rail gun.
bool holds_railgun(const World& world, ObjId npc);
// Starts charging it, if it is not.
void charge_railgun(Kernel& kernel, World& world, const AnimDat& anims, const RailgunSounds* sounds,
                    RailCharger::Fire fire);
// Ends the charge at once, if any.
void stop_railgun(Kernel& kernel, World& world);
// The charger running, null when none.
const RailCharger* railgun_charger(Kernel& kernel, const World& world);

}  // namespace crusader
