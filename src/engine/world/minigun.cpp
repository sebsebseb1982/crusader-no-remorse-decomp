#include "engine/world/minigun.hpp"

#include "core/dtable.hpp"
#include "engine/audio/audio.hpp"
#include "engine/audio/minigun_sounds.hpp"
#include "engine/kernel.hpp"
#include "engine/world/actor_anim.hpp"
#include "engine/world/attack.hpp"
#include "engine/world/auto_firer.hpp"
#include "engine/world/christmas_rockets.hpp"
#include "engine/world/combat_control.hpp"
#include "engine/world/moving_fire.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>

namespace crusader {

namespace minigun {

// @orig none: port addition (the minigun)
std::vector<ShopItem> shop_items(int level, int weapons_level) {
    // The ammunition keeps its prices when cheating (level 0), as the game's.
    if (level == 1) {
        if (weapons_level != 0 && weapons_level < kWeaselLevel) return {};
        return {{kBelt, kBeltPrice}};
    }
    if (level == 0) return {{kWeapon, 0}};
    if (level < kWeaselLevel) return {};
    return {{kWeapon, kPrice}};
}

// @orig none: port addition (the minigun)
Kick kick(int shots) {
    std::uint32_t h = static_cast<std::uint32_t>(shots) * 2654435761u;
    h ^= h >> 15;
    h *= 0x2c1b3c6du;
    h ^= h >> 12;
    return {1 + static_cast<int>(h & 1), static_cast<int>((h >> 1) % 3) - 1};
}

// @orig none: port addition (the minigun)
int heat_at(const GameState& state, std::uint32_t now) {
    // A kernel started again since (a game loaded): long cold.
    if (state.minigun_heat <= 0 || now < state.minigun_heat_at) return 0;
    const std::uint32_t cooled = (now - state.minigun_heat_at) * static_cast<std::uint32_t>(kCoolPerTick);
    return cooled >= static_cast<std::uint32_t>(state.minigun_heat) ? 0 : state.minigun_heat - static_cast<int>(cooled);
}

// @orig none: port addition (the minigun)
void heat(GameState& state, std::uint32_t now, bool firing) {
    const int h = firing && now == state.minigun_heat_at + 1 ? state.minigun_heat : heat_at(state, now);
    state.minigun_heat = firing ? std::min(kMaxHeat, h + kHeatPerShotTick) : h;
    state.minigun_heat_at = now;
}

// @orig none: port addition (the minigun)
int glow_level(int heat) {
    if (heat <= kGlowFrom) return 0;
    return 1 + std::min(kGlowLevels - 1, (heat - kGlowFrom - 1) * kGlowLevels / (kMaxHeat - kGlowFrom));
}

}  // namespace minigun

namespace {

using namespace gun_model;

// Gun metal: dark steels, from the polished barrels to the black grip.
const Material kSteel{{118, 122, 130}, 0.7, 1};
const Material kBore{{20, 21, 24}, 0.1, 1};
const Material kClamp{{84, 88, 96}, 0.5, 0.8};
const Material kRotor{{70, 74, 82}, 0.45};
const Material kGunmetal{{58, 62, 70}, 0.45};
const Material kBand{{92, 97, 108}, 0.65};
const Material kDark{{40, 43, 49}, 0.3};
const Material kGrip{{34, 36, 41}, 0.15};
// The pouch's leather and the battery's green, as on the reference picture.
const Material kLeather{{122, 80, 52}, 0.2};
const Material kLeatherDark{{96, 62, 40}, 0.15};
// The belt's rounds, dull: a hint of brass in the grey.
const Material kBrass{{150, 140, 112}, 0.55};
const Material kCopper{{128, 116, 100}, 0.45};
// The rounds of the belt on the gun, bright: they show against its dark steel.
const Material kRound{{236, 192, 96}, 0.6};
const Material kRoundTip{{204, 124, 72}, 0.5};
const Material kOlive{{80, 90, 54}, 0.15};
const Material kOliveDark{{62, 70, 42}, 0.15};
const Material kBattery{{64, 92, 56}, 0.45};

// Along the barrels (the model's a): from where they start to glow to where
// they glow most.
constexpr double kGlowRear = 19, kGlowFront = 31;
// How low the belt hangs under the axis: in the pictures; in his hands, where
// the world's projection halves what hangs down, lower so that it shows.
constexpr double kIconBeltDrop = 14.8, kCarryBeltDrop = 21;

// The MG-6, short and stocky: six barrels round a spindle, held by a clamp
// and the double clamp of the muzzles; the rotor's head; the thick receiver
// with two polished bands, the motor's drum across its top, the carrying
// handle over the drum, a leather pouch behind it; the battery on its right,
// the belt of rounds hanging in a U under it; the rear housing and its tall
// spade grip. The barrels turned by `roll` (radians) round the axis; the
// belt's lowest round `belt_drop` under the axis.
// @orig none: port addition (the minigun)
std::vector<Prim> minigun_model(double roll = 0, double belt_drop = kIconBeltDrop) {
    std::vector<Prim> m;
    for (int k = 0; k < 6; ++k) {
        const double th = kPi / 6 + k * kPi / 3 + roll;
        m.push_back(cylinder_a(17, 38, 2.6 * std::cos(th), 2.6 * std::sin(th), 1.15, kSteel, kBore));
    }
    m.push_back(cylinder_a(17, 36, 0, 0, 1.1, kDark, kDark));
    m.push_back(cylinder_a(35, 36.6, 0, 0, 4.3, kClamp, kClamp));
    m.push_back(cylinder_a(32, 33.6, 0, 0, 4.3, kClamp, kClamp));
    m.push_back(cylinder_a(25, 27, 0, 0, 4.3, kClamp, kClamp));
    // The rotor's head, then the receiver's front, stepping out to it.
    m.push_back(cylinder_a(15, 17.5, 0, 0, 4.7, kRotor, kRotor));
    m.push_back(cylinder_a(12, 15, 0, 0, 5.8, kRotor, kRotor));
    m.push_back(cylinder_a(-6, 12, 0, 0, 6.8, kGunmetal, kGunmetal));
    m.push_back(cylinder_a(0, 1.5, 0, 0, 7.0, kBand, kBand));
    m.push_back(cylinder_a(8, 9.2, 0, 0, 7.0, kBand, kBand));
    // The motor's drum, across the top, its round faces to the sides.
    m.push_back(cylinder({5, 7.2, -3.4}, {0, 0, 1}, 6.8, 4.0, kGunmetal, kRotor));
    // The carrying handle: two posts and a bar over the drum.
    m.push_back(cylinder({0, 5.5, 0}, {0, 1, 0}, 7.3, 0.65, kDark, kDark));
    m.push_back(cylinder({10, 5.5, 0}, {0, 1, 0}, 7.3, 0.65, kDark, kDark));
    m.push_back(cylinder({-0.6, 12.8, 0}, {1, 0, 0}, 11.2, 0.75, kDark, kDark));
    // The leather pouch, behind the drum, its flap.
    m.push_back(box({-5, 5.5, -2.8}, {0.5, 9.4, 2.8}, kLeather));
    m.push_back(box({-5.3, 8.6, -3.1}, {0.8, 9.9, 3.1}, kLeatherDark));
    // The battery on the right, held by two straps.
    m.push_back(cylinder_a(-5, 6, -3, 7.4, 2.4, kBattery, kOliveDark));
    m.push_back(cylinder_a(-3, -2.3, -3, 7.4, 2.6, kDark, kDark));
    m.push_back(cylinder_a(3.3, 4, -3, 7.4, 2.6, kDark, kDark));
    m.push_back(box({-4, -2, 4.6}, {5, -1, 5.6}, kDark));
    // The belt of rounds: out of the feed under the front, hanging in a U
    // under the whole gun back to the rear housing, so that it shows from
    // every side; the rounds across it, bright brass, their links dark.
    m.push_back(box({4, -7.2, -5.6}, {9.5, -2, 0.6}, kDark));
    constexpr int kRounds = 15;
    for (int k = 0; k < kRounds; ++k) {
        const double th = kPi * k / (kRounds - 1);
        const double a = -1.5 + 9.8 * std::cos(th), u = -5.6 - (belt_drop - 5.6) * std::sin(th);
        m.push_back(cylinder({a, u, 0.2}, {0, 0, -1}, 5, 1.25, kRound, kRound));
        m.push_back(cylinder({a, u, -4.8}, {0, 0, -1}, 1.4, 0.7, kRoundTip, kRoundTip));
        m.push_back(box({a - 1.35, u - 0.5, -1.3}, {a + 1.35, u + 0.5, -0.5}, kDark));
        m.push_back(box({a - 1.35, u - 0.5, -3.6}, {a + 1.35, u + 0.5, -2.8}, kDark));
    }
    // The rear housing, the spade grip rising from it, bent forward on top.
    m.push_back(box({-13, -4.5, -4}, {-6, 4.5, 4}, kDark));
    m.push_back(box({-12.5, 4.5, -1.5}, {-9.5, 13.5, 1.5}, kGrip));
    m.push_back(box({-13.5, 12.5, -1.8}, {-8, 15.5, 1.8}, kGrip));
    return m;
}

// A belt: an olive drab can with its lid and latch, the rounds of the belt
// sticking out of it.
// @orig none: port addition (the minigun)
std::vector<Prim> belt_model() {
    std::vector<Prim> m;
    m.push_back(box({0, 0, 0}, {8, 12, 8}, kOlive));
    m.push_back(box({-0.3, -0.3, 8}, {8.3, 12.3, 9.4}, kOliveDark));
    m.push_back(box({8, 5, 4.5}, {8.7, 7, 7}, kClamp));
    m.push_back(box({3.3, 1.2, 9.4}, {4.7, 10.8, 10.4}, kDark));
    for (int k = 0; k < 5; ++k) {
        const double y = 2 + 2 * k;
        m.push_back(cylinder({4, y, 10.4}, {0, 0, 1}, 3.4, 0.8, kBrass, kBrass));
        m.push_back(cylinder({4, y, 13.8}, {0, 0, 1}, 1.0, 0.5, kCopper, kCopper));
    }
    return m;
}

}  // namespace

// @orig none: port addition (the minigun)
MinigunArt::Image MinigunArt::picture(Picture which, const Palette& palette) {
    switch (which) {
    case kWeaponItem:
        // Lying on its left side, the muzzle away to the right.
        return render(minigun_model(), {{0, -1, 0}, {1, 0, 0}, {0, 0, 1}, 1.1}, kIsometric, true, palette);
    case kWeaponIcon:
        return render(minigun_model(), {{1, 0, 0}, {0, 0, 1}, {0, 1, 0}, 0.9}, kSide, false, palette);
    case kBeltItem:
        return render(belt_model(), {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 1.0}, kIsometric, true, palette);
    case kBeltIcon:
    default:
        return render(belt_model(), {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 1.25}, kIsometric, false, palette);
    }
}

// @orig none: port addition (the minigun)
bool MinigunArt::install(ShapeCache& shapes, ShapeCache& gumps, std::vector<ShapeInfo>& typeflags,
                         const Palette& palette) {
    if (installed_) return true;
    if (shapes.get(minigun::kWeapon) || shapes.get(minigun::kBelt) || !gumps.get(3) || !gumps.get(5)) return false;
    if (typeflags.size() <= std::max(minigun::kWeapon, minigun::kBelt)) return false;
    std::array<ShapeFrame, kPictures> frames;
    for (int i = 0; i < kPictures; ++i) {
        const Image image = picture(static_cast<Picture>(i), palette);
        christmas_encode_frame(image.pixels, image.width, image.height, image.xoff, image.yoff,
                               data_[static_cast<std::size_t>(i)], frames[static_cast<std::size_t>(i)]);
    }
    Shape weapon, belt;
    weapon.append(frames[kWeaponItem]);
    belt.append(frames[kBeltItem]);
    shapes.add_shape(minigun::kWeapon, std::move(weapon));
    shapes.add_shape(minigun::kBelt, std::move(belt));
    const int weapon_icon = gumps.append_frames(3, std::span<const ShapeFrame>(&frames[kWeaponIcon], 1));
    const int belt_icon = gumps.append_frames(5, std::span<const ShapeFrame>(&frames[kBeltIcon], 1));
    dtable::set_minigun_icons(static_cast<std::uint16_t>(weapon_icon), static_cast<std::uint16_t>(belt_icon));
    typeflags[minigun::kWeapon] = typeflags[minigun::kWeaponTemplate];
    typeflags[minigun::kBelt] = typeflags[minigun::kBeltTemplate];
    installed_ = true;
    return true;
}

namespace {

// The model's length (from its rear cap to its muzzles) and the length of the
// minigun in the hands for the big gun's longest.
constexpr double kModelLength = 51.5;
constexpr double kHeldLength = 0.9;
// The carry: the hand at the carrying handle, the big gun under the forearm
// at his hip, as a heavy gun is carried -- not held out by its grip as a
// pistol. The place of the big gun's hand is that of the drum under the
// handle (the middle of the handle's foot), not of its bar: held by the bar,
// the gun hung a handle lower than the big gun, down to his knees kneeling.
const V3 kCarryPin{5, 5.5, 0};

}  // namespace

// @orig none: port addition (the minigun)
bool MinigunArt::install_carry(ShapeCache& shapes, const WeaponOverlay& overlay, const AnimDat& anims,
                               const Palette& palette) {
    if (held_.ready()) return true;
    if (!held_.install(shapes, overlay, anims, palette)) return false;
    held_scale_ = kHeldLength * held_.big_gun_length() / kModelLength;
    held_palette_ = palette;
    carry_drawn_.assign(static_cast<std::size_t>(minigun::kRollPhases * (minigun::kGlowLevels + 1) * kYawSteps),
                        Drawn{});
    return true;
}

// @orig none: port addition (the minigun)
const ShapeFrame* MinigunArt::carry_frame(int yaw_steps, int glow, int roll) {
    if (!held_.ready()) return nullptr;
    glow = std::clamp(glow, 0, minigun::kGlowLevels);
    roll = ((roll % minigun::kRollPhases) + minigun::kRollPhases) % minigun::kRollPhases;
    const int yaw = ((yaw_steps % kYawSteps) + kYawSteps) % kYawSteps;
    Drawn& d = carry_drawn_[static_cast<std::size_t>((roll * (minigun::kGlowLevels + 1) + glow) * kYawSteps + yaw)];
    if (!d.drawn) {
        d.drawn = true;
        // The six barrels look the same again after 60 degrees.
        static const std::array<std::vector<Prim>, minigun::kRollPhases> models = [] {
            std::array<std::vector<Prim>, minigun::kRollPhases> m;
            for (int r = 0; r < minigun::kRollPhases; ++r) m[static_cast<std::size_t>(r)] = minigun_model(r * kPi / 3 / minigun::kRollPhases, kCarryBeltDrop);
            return m;
        }();
        const std::vector<Prim>& model = models[static_cast<std::size_t>(roll)];
        const Image image = render(model, HeldGun::placement(yaw, held_scale_), kCarryView, false, held_palette_,
                                   &kCarryPin, {static_cast<double>(glow) / minigun::kGlowLevels, kGlowRear, kGlowFront});
        // No flash: the minigun's shot frame fires nothing (MinigunFirer). The
        // carrying handle (the pin) at the frame's anchor: drawn at the hand.
        if (image.width > 0)
            christmas_encode_frame(image.pixels, image.width, image.height, image.xoff, image.yoff, d.data, d.frame);
    }
    return d.frame.width > 0 && d.frame.height > 0 ? &d.frame : nullptr;
}


namespace {

// @orig none: port addition (the minigun)
SoundSample sample_of(const std::int8_t* pcm, std::size_t length, bool loop) {
    return SoundSample{std::span<const std::int8_t>(pcm, length), 0,
                       loop ? static_cast<std::uint32_t>(length) : 0u,
                       static_cast<std::uint16_t>(kMinigunSoundRate)};
}

}  // namespace

// @orig none: port addition (the minigun)
MinigunSounds::MinigunSounds()
    : samples_{sample_of(kMinigunWindup, kMinigunWindupLength, false),
               sample_of(kMinigunSpinLoop, kMinigunSpinLoopLength, true),
               sample_of(kMinigunStartup, kMinigunStartupLength, false),
               sample_of(kMinigunFireLoop, kMinigunFireLoopLength, true),
               sample_of(kMinigunShutdown, kMinigunShutdownLength, false),
               sample_of(kMinigunWindDown, kMinigunWindDownLength, false)} {}

// @orig none: port addition (the minigun)
bool holds_minigun(const World& world, ObjId npc) {
    const Item* weapon = world.get(world.active_weapon(npc));
    return weapon && weapon->shape == minigun::kWeapon;
}

// @orig none: port addition (the minigun)
MinigunFirer::MinigunFirer(World& world, const AnimDat& anims, const MinigunSounds* sounds, Fire fire)
    : world_(world), anims_(anims), sounds_(sounds), fire_(std::move(fire)) {
    set_type(kType);
    set_rate(60);
}

// @orig none: port addition (the minigun)
void MinigunFirer::tick() {
    const ObjId npc = world_.state.controlled_npc;
    if (npc != 1 || !holds_minigun(world_, npc) || world_.is_dead(npc)) {
        terminate();
        return;
    }
    const bool held = world_.state.fire_held && !world_.state.avatar_in_stasis;
    if (held) speed_ = std::min(kFullSpeed, speed_ + (kFullSpeed + minigun::kSpinUpTicks - 1) / minigun::kSpinUpTicks);
    else speed_ = std::max(0, speed_ - (kFullSpeed + minigun::kSpinDownTicks - 1) / minigun::kSpinDownTicks);
    // The barrels turn with their speed: a step of their turn a tick at full speed.
    roll_ = std::fmod(roll_ + static_cast<double>(speed_) / kFullSpeed, minigun::kRollPhases);
    if (speed_ == 0 && !held) {
        terminate();
        return;
    }
    // A controller's trigger pressed part of the way only turns the barrels.
    firing_ = held && !world_.state.fire_partial && speed_ >= kFullSpeed && CombatControl::rounds(world_, npc) > 0 &&
              in_combat_stance(world_, npc) && !running_armed(world_);
    if (!firing_) {
        wait_ = 0;
    } else if (wait_ > 0) {
        --wait_;
    }
    if (firing_ && wait_ == 0) {
        if (const AnimFrame* f = firing_frame(world_, anims_)) {
            if (Item* weapon = world_.get(world_.active_weapon(npc))) weapon->quality = static_cast<std::uint16_t>(weapon->quality - 1);
            fire_(npc, f->muzzle_a, f->muzzle_b, f->muzzle_z);
            ++shots_;
            wait_ = minigun::kShotTicks;
        }
    }
    // The barrels heat while they fire (the ticks of bullets and between).
    minigun::heat(world_.state, kernel().ticks(), firing_);
    sounds(world_.audio(), held);
}

// @orig none: port addition (the minigun)
void MinigunFirer::sounds(Audio* audio, bool held) {
    if (!audio || !sounds_) return;
    SoundManager& voices = audio->voices;
    const int volume = SoundSources::volume_for(world_, 1);
    // Firing: the first shots, then the fire's loop (the barrels turn in it).
    if (firing_) {
        fired_ = true;
        if (burst_ == Burst::kNone) {
            burst_voice_ = voices.play_sample(sounds_->start(), kBurstTag, volume, 0, false);
            burst_ = Burst::kStart;
        } else if (!voices.is_playing(burst_voice_)) {
            burst_voice_ = voices.play_sample(sounds_->fire(), kBurstTag, volume, 0, true);
            burst_ = Burst::kLoop;
        } else {
            voices.set_volume(burst_voice_, volume);
        }
    } else if (burst_ != Burst::kNone) {
        if (burst_voice_ >= 0) voices.stop(burst_voice_);
        burst_voice_ = -1;
        burst_ = Burst::kNone;
    }
    // The motor: winding up, turning without firing (no round, reloading),
    // silent under the fire, winding down (the shutdown after shots).
    Motor want = Motor::kStill;
    if (held) want = speed_ < kFullSpeed ? Motor::kUp : firing_ ? Motor::kStill : Motor::kTurning;
    else if (speed_ > 0) want = Motor::kDown;
    if (want != motor_) {
        if (motor_voice_ >= 0) voices.stop(motor_voice_);
        motor_voice_ = -1;
        switch (want) {
        case Motor::kUp:
            fired_ = false;
            motor_voice_ = voices.play_sample(sounds_->wind_up(), kMotorTag, volume, 0, false);
            break;
        case Motor::kTurning:
            // Turning without firing (no round, a trigger let up part of the
            // way): released from there, they only wind down.
            fired_ = false;
            motor_voice_ = voices.play_sample(sounds_->spin(), kMotorTag, volume, 0, true);
            break;
        case Motor::kDown:
            down_from_ = speed_;
            motor_voice_ = voices.play_sample(fired_ ? sounds_->shutdown() : sounds_->wind_down(), kMotorTag,
                                              volume, 0, false);
            break;
        case Motor::kStill: break;
        }
        motor_ = want;
    } else if (motor_voice_ >= 0) {
        // Winding down from below full speed (released while winding up), the
        // sound, made for full speed, fades out with the barrels.
        double k = 1.0;
        if (want == Motor::kDown && down_from_ < kFullSpeed && down_from_ > 0)
            k = std::sqrt(static_cast<double>(speed_) / down_from_);
        voices.set_volume(motor_voice_, static_cast<int>(volume * k));
    }
}

// @orig none: port addition (the minigun)
void MinigunFirer::stop_sounds(Audio* audio) {
    if (audio) {
        if (motor_voice_ >= 0) audio->voices.stop(motor_voice_);
        if (burst_voice_ >= 0) audio->voices.stop(burst_voice_);
    }
    motor_voice_ = burst_voice_ = -1;
    motor_ = Motor::kStill;
    burst_ = Burst::kNone;
    firing_ = false;
}

// @orig none: port addition (the minigun)
void MinigunFirer::on_terminate() {
    stop_sounds(world_.audio());
    if (world_.state.minigun == pid()) world_.state.minigun = 0;
}

// @orig none: port addition (the minigun)
void spin_minigun(Kernel& kernel, World& world, const AnimDat& anims, const MinigunSounds* sounds,
                  MinigunFirer::Fire fire) {
    if (world.state.minigun != 0) {
        if (const Process* p = kernel.get(world.state.minigun); p && !p->terminated()) return;
    }
    world.state.minigun = kernel.add(std::make_unique<MinigunFirer>(world, anims, sounds, std::move(fire)));
}

// @orig none: port addition (the minigun)
void stop_minigun(Kernel& kernel, World& world) {
    if (world.state.minigun == 0) return;
    if (Process* p = kernel.get(world.state.minigun)) p->terminate();
    world.state.minigun = 0;
}

}  // namespace crusader