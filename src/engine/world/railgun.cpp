#include "engine/world/railgun.hpp"

#include "core/dtable.hpp"
#include "engine/audio/audio.hpp"
#include "engine/kernel.hpp"
#include "engine/world/activity.hpp"
#include "engine/world/actor_anim.hpp"
#include "engine/world/aim_mode.hpp"
#include "engine/world/attack.hpp"
#include "engine/world/auto_firer.hpp"
#include "engine/world/christmas_rockets.hpp"
#include "engine/world/collision.hpp"
#include "engine/world/combat_control.hpp"
#include "engine/world/projectile.hpp"
#include "engine/world/sprite_process.hpp"
#include "engine/world/moving_fire.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <initializer_list>
#include <memory>
#include <span>
#include <utility>

namespace crusader {

// @orig none: port addition (the rail gun)
int railgun::price_at(int level) { return level == 0 ? 0 : level >= kWeaselLevel ? kPrice : -1; }

namespace {

using namespace gun_model;

// Sand-coloured plates over dark steel, as on the reference picture.
const Material kPlate{{176, 160, 134}, 0.35};
const Material kPlateDark{{136, 122, 102}, 0.25};
const Material kMark{{226, 220, 206}, 0.2};
const Material kSteel{{74, 75, 80}, 0.45};
const Material kDark{{50, 51, 56}, 0.35};
const Material kBlack{{33, 34, 38}, 0.2};
const Material kContact{{66, 70, 80}, 0.4, 0.9};  // the rails' inner faces: they glow with the charge
const Material kArc{{60, 80, 120}, 0.3, 1};        // the charge between them
const Material kSlot{{33, 34, 38}, 0.2, 0.8};      // the windows on the capacitors, that light up

// The reference picture's pixels: where its grip is (the model's origin along
// a), the gap between its rails (the origin along u), how many make a unit.
constexpr double kPictureGrip = 640, kPictureAxis = 224, kPictureUnit = 13.3;

// An outline given in those pixels (its muzzle to the left), `half` units
// thick on each side.
// @orig none: port addition (the rail gun)
Prim plate(std::initializer_list<std::pair<double, double>> pixels, double half, const Material& m, double bevel = 0) {
    std::vector<std::pair<double, double>> outline;
    for (const auto& [x, y] : pixels)
        outline.push_back({(kPictureGrip - x) / kPictureUnit, (kPictureAxis - y) / kPictureUnit});
    return prism(std::move(outline), -half, half, m, bevel);
}

// The rail gun: two long rails one over the other with a gap between, the
// upper one rising over the breech; the sand-coloured receiver and its dark
// inset; the dark stock with its thumb hole and the butt plate. `charged`:
// the arc shows between the rails.
// @orig none: port addition (the rail gun)
std::vector<Prim> railgun_model(bool charged) {
    std::vector<Prim> m;
    // The upper rail, its dark under side, its slot.
    m.push_back(plate({{62, 158}, {72, 152}, {440, 151}, {482, 148}, {545, 140}, {588, 138}, {618, 172}, {606, 196},
                       {62, 196}}, 2.6, kPlate, 0.6));
    m.push_back(plate({{60, 195}, {606, 195}, {606, 207}, {560, 214}, {60, 214}}, 2.3, kContact));
    m.push_back(plate({{100, 186}, {345, 186}, {345, 196}, {100, 196}}, 2.72, kPlateDark));
    m.push_back(plate({{358, 174}, {424, 174}, {424, 196}, {358, 196}}, 2.75, kSlot));
    m.push_back(plate({{495, 184}, {520, 154}, {548, 154}, {572, 184}}, 2.75, kSlot));
    m.push_back(plate({{448, 174}, {466, 174}, {466, 198}, {448, 198}}, 2.78, kMark));
    // The lower rail, its upper side, its dark streak, its nose.
    m.push_back(plate({{62, 236}, {460, 236}, {460, 272}, {430, 292}, {84, 292}, {64, 278}}, 2.4, kPlate, 0.6));
    m.push_back(plate({{60, 232}, {470, 232}, {470, 242}, {60, 242}}, 2.2, kContact));
    m.push_back(plate({{90, 268}, {330, 264}, {370, 280}, {432, 278}, {430, 292}, {84, 292}}, 2.55, kDark));
    m.push_back(plate({{60, 234}, {80, 234}, {80, 256}, {60, 256}}, 2.5, kBlack));
    // The breech behind the rails, the block under the receiver.
    m.push_back(plate({{470, 205}, {610, 200}, {610, 262}, {600, 272}, {560, 292}, {455, 290}, {455, 236}, {470, 232}},
                      2.5, kSteel, 0.4));
    m.push_back(plate({{490, 244}, {590, 244}, {590, 254}, {490, 254}}, 2.65, kSlot));
    // The receiver, its inset, the sight's rail on top.
    m.push_back(plate({{604, 178}, {625, 172}, {745, 186}, {765, 170}, {838, 170}, {852, 190}, {852, 300}, {800, 326},
                       {795, 262}, {700, 250}, {640, 238}, {604, 230}}, 3.2, kPlate, 0.6));
    m.push_back(plate({{732, 194}, {792, 194}, {792, 236}, {732, 242}}, 3.35, kBlack));
    m.push_back(plate({{622, 198}, {664, 194}, {692, 224}, {624, 224}}, 3.32, kPlateDark));
    m.push_back(plate({{628, 166}, {684, 170}, {690, 182}, {624, 178}}, 1.6, kDark));
    // The grip, the stock's lower edge behind its hole, the butt plate.
    m.push_back(plate({{598, 260}, {648, 258}, {642, 290}, {655, 320}, {678, 320}, {674, 352}, {650, 368}, {628, 366},
                       {622, 352}, {632, 330}, {600, 286}}, 1.6, kDark, 0.4));
    m.push_back(plate({{676, 318}, {692, 300}, {690, 256}, {800, 258}, {800, 328}, {706, 354}, {670, 354}}, 2.3, kSteel,
                      0.5));
    m.push_back(plate({{838, 172}, {858, 182}, {857, 224}, {850, 254}, {850, 190}}, 2.6, kBlack));
    // The trigger's guard.
    m.push_back(plate({{562, 288}, {600, 288}, {600, 296}, {562, 296}}, 0.8, kBlack));
    if (charged)
        m.push_back(cylinder_a((kPictureGrip - 470) / kPictureUnit, (kPictureGrip - 60) / kPictureUnit, 0, 0, 1.5, kArc,
                               kArc));
    return m;
}

// The model's length, and the rail gun's in the hands for the big gun's
// longest.
constexpr double kModelLength = (858 - 60) / kPictureUnit;
constexpr double kHeldLength = 1.2;
// Where the hand holds it: the top of the grip.
const V3 kCarryPin{0, (kPictureAxis - 270) / kPictureUnit, 0};

}  // namespace

// @orig none: port addition (the rail gun)
Image RailgunArt::picture(Picture which, const Palette& palette) {
    // On the floor, lying on its left side, the muzzle away to the right.
    if (which == kWeaponItem)
        return render(railgun_model(false), {{0, -1, 0}, {1, 0, 0}, {0, 0, 1}, 1.05}, kIsometric, true, palette);
    return render(railgun_model(false), {{1, 0, 0}, {0, 0, 1}, {0, 1, 0}, 0.95}, kSide, false, palette);
}

// @orig none: port addition (the rail gun)
bool RailgunArt::install(ShapeCache& shapes, ShapeCache& gumps, std::vector<ShapeInfo>& typeflags,
                         const Palette& palette) {
    if (installed_) return true;
    if (shapes.get(railgun::kWeapon) || !gumps.get(3) || typeflags.size() <= railgun::kWeapon) return false;
    std::array<ShapeFrame, kPictures> frames;
    for (std::size_t i = 0; i < kPictures; ++i) {
        const Image image = picture(static_cast<Picture>(i), palette);
        christmas_encode_frame(image.pixels, image.width, image.height, image.xoff, image.yoff, data_[i], frames[i]);
    }
    Shape weapon;
    weapon.append(frames[kWeaponItem]);
    shapes.add_shape(railgun::kWeapon, std::move(weapon));
    const int icon = gumps.append_frames(3, std::span<const ShapeFrame>(&frames[kWeaponIcon], 1));
    dtable::set_railgun_icon(static_cast<std::uint16_t>(icon));
    typeflags[railgun::kWeapon] = typeflags[railgun::kWeaponTemplate];
    installed_ = true;
    return true;
}

// @orig none: port addition (the rail gun)
bool RailgunArt::install_carry(ShapeCache& shapes, const WeaponOverlay& overlay, const AnimDat& anims,
                               const Palette& palette) {
    if (held_.ready()) return true;
    if (!held_.install(shapes, overlay, anims, palette)) return false;
    held_scale_ = kHeldLength * held_.big_gun_length() / kModelLength;
    held_palette_ = palette;
    drawn_.assign(static_cast<std::size_t>((railgun::kGlowLevels + 1) * HeldGun::kYawSteps), Drawn{});
    return true;
}

// @orig none: port addition (the rail gun)
const ShapeFrame* RailgunArt::carry_frame(int yaw_steps, int glow) {
    if (!held_.ready()) return nullptr;
    glow = std::clamp(glow, 0, railgun::kGlowLevels);
    const int yaw = ((yaw_steps % HeldGun::kYawSteps) + HeldGun::kYawSteps) % HeldGun::kYawSteps;
    Drawn& d = drawn_[static_cast<std::size_t>(glow * HeldGun::kYawSteps + yaw)];
    if (!d.drawn) {
        d.drawn = true;
        static const std::vector<Prim> idle = railgun_model(false), charged = railgun_model(true);
        const Image image = render(glow ? charged : idle, HeldGun::placement(yaw, held_scale_), kCarryView, false,
                                   held_palette_, &kCarryPin,
                                   {static_cast<double>(glow) / railgun::kGlowLevels, 0, 1, true});
        if (image.width > 0)
            christmas_encode_frame(image.pixels, image.width, image.height, image.xoff, image.yoff, d.data, d.frame);
    }
    return d.frame.width > 0 && d.frame.height > 0 ? &d.frame : nullptr;
}

namespace {

// Noise, -1..1, the same every time.
struct Noise {
    std::uint32_t state = 0x2545F491u;
    // @orig none: port addition (the rail gun)
    double operator()() {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return static_cast<double>(state & 0xFFFF) / 32767.5 - 1;
    }
};

// 8 bits, the loudest sample at `peak` (0..1).
// @orig none: port addition (the rail gun)
std::vector<std::int8_t> to_pcm(const std::vector<double>& v, double peak) {
    double loudest = 1e-9;
    for (const double s : v) loudest = std::max(loudest, std::abs(s));
    std::vector<std::int8_t> out;
    out.reserve(v.size());
    for (const double s : v) out.push_back(static_cast<std::int8_t>(std::lround(s / loudest * peak * 127)));
    return out;
}

// The pitch the capacitors end on, charged (hertz).
constexpr double kChargedPitch = 2200;

// A capacitor's whine: a thin tone, its octave and a beating neighbour.
// @orig none: port addition (the rail gun)
double whine(double phase) {
    return std::sin(phase) + 0.35 * std::sin(2 * phase) + 0.3 * std::sin(phase * 1.01) + 0.12 * std::sin(3 * phase);
}

// Rising over the whole charge, quickly at first as a capacitor fills, the
// converter ticking under it faster and faster.
// @orig none: port addition (the rail gun)
std::vector<std::int8_t> charge_sound() {
    const int n = RailgunSounds::kRate * railgun::kChargeTicks / 60;
    std::vector<double> v(static_cast<std::size_t>(n));
    Noise noise;
    double phase = 0, ticks = 0, tick = 0;
    for (int i = 0; i < n; ++i) {
        const double t = static_cast<double>(i) / n;
        const double filled = (1 - std::exp(-2.2 * t)) / (1 - std::exp(-2.2));
        phase += 2 * kPi * (160 * std::pow(kChargedPitch / 160, filled)) / RailgunSounds::kRate;
        ticks += (9 + 50 * t * t) / RailgunSounds::kRate;
        if (ticks >= 1) ticks -= 1, tick = 1;
        tick *= 0.985;
        const double level = std::min(1.0, t / 0.06) * (0.25 + 0.75 * t * t);
        v[static_cast<std::size_t>(i)] = level * whine(phase) + tick * noise() * (0.35 + 0.2 * t);
    }
    return to_pcm(v, 0.42);
}

// A fifth of a second that loops: whole periods of every tone in it.
// @orig none: port addition (the rail gun)
std::vector<std::int8_t> hum_sound() {
    const int n = RailgunSounds::kRate / 5;
    std::vector<double> v(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        const double t = 2 * kPi * i / RailgunSounds::kRate;
        v[static_cast<std::size_t>(i)] = (std::sin(kChargedPitch * t) + 0.35 * std::sin(2 * kChargedPitch * t) +
                                          0.3 * std::sin((kChargedPitch + 20) * t) + 0.5 * std::sin(100 * t)) *
                                         (1 + 0.25 * std::sin(50 * t));
    }
    return to_pcm(v, 0.36);
}

// The shot: a crack, a deep blow, a falling zap, then sparks dying out.
// @orig none: port addition (the rail gun)
std::vector<std::int8_t> fire_sound() {
    const int n = RailgunSounds::kRate * 13 / 10;
    std::vector<double> v(static_cast<std::size_t>(n));
    Noise noise;
    double boom = 0, zap = 0, low = 0, spark = 0;
    for (int i = 0; i < n; ++i) {
        const double t = static_cast<double>(i) / RailgunSounds::kRate;
        const double hiss = noise();
        low += 0.22 * (hiss - low);
        boom += 2 * kPi * (42 + 150 * std::exp(-t * 22)) / RailgunSounds::kRate;
        zap += 2 * kPi * (240 + 3400 * std::exp(-t * 9)) / RailgunSounds::kRate;
        // Fewer and fewer pops.
        if (noise() > 0.997 + 0.002 * t) spark = 0.5 + 0.5 * std::abs(noise());
        spark *= 0.988;
        // A soft knee: loud, rather than one crack and a faint blow.
        v[static_cast<std::size_t>(i)] =
            std::tanh(1.8 * hiss * std::exp(-t * 85) + 2.1 * std::sin(boom) * std::exp(-t * 7) +
                      0.85 * std::sin(zap + 2.5 * std::sin(zap * 0.37)) * std::exp(-t * 6.5) +
                      1.5 * low * std::exp(-t * 5) + 0.55 * spark * hiss * std::exp(-t * 2));
    }
    constexpr int kFade = 1000;
    for (int i = 0; i < kFade; ++i) v[static_cast<std::size_t>(n - 1 - i)] *= static_cast<double>(i) / kFade;
    return to_pcm(v, 1);
}

// Let go: the whine falls back.
// @orig none: port addition (the rail gun)
std::vector<std::int8_t> discharge_sound() {
    const int n = RailgunSounds::kRate * 6 / 10;
    std::vector<double> v(static_cast<std::size_t>(n));
    double phase = 0;
    for (int i = 0; i < n; ++i) {
        const double t = static_cast<double>(i) / n;
        phase += 2 * kPi * (110 + 1300 * std::pow(1 - t, 2.5)) / RailgunSounds::kRate;
        v[static_cast<std::size_t>(i)] = whine(phase) * (1 - t) * std::min(1.0, t / 0.02);
    }
    return to_pcm(v, 0.34);
}

}  // namespace

// @orig none: port addition (the rail gun)
RailgunSounds::RailgunSounds() : pcm_{charge_sound(), hum_sound(), fire_sound(), discharge_sound()} {}

// @orig none: port addition (the rail gun)
SoundSample RailgunSounds::sample(std::size_t i, bool loop) const {
    const std::vector<std::int8_t>& pcm = pcm_[i];
    return SoundSample{std::span<const std::int8_t>(pcm), 0, loop ? static_cast<std::uint32_t>(pcm.size()) : 0u,
                       static_cast<std::uint16_t>(kRate)};
}

namespace {

// The end of the line from `from` along (dx, dy, dz): where the live area or
// the world's height stops.
// @orig none: port addition (the rail gun)
World::Point line_end(const World& world, const World::Point& from, double dx, double dy, double dz) {
    constexpr double kStep = 16;
    const double length = std::max(std::abs(dx), std::abs(dy));
    const FastArea& area = world.fast_area();
    const ShapeInfo* shot = world.shape_info(kProjectileShape);
    // The sweep wants the shot's whole box in the area.
    const int margin = shot ? 16 * std::max(shot->footpad_x, shot->footpad_y) : 0;
    World::Point end = from;
    for (int i = 1; i < 1024; ++i) {
        const double k = i * kStep / length;
        const World::Point p{from.x + static_cast<std::int32_t>(std::lround(dx * k)),
                             from.y + static_cast<std::int32_t>(std::lround(dy * k)),
                             from.z + static_cast<std::int32_t>(std::lround(dz * k))};
        if (p.z < 0 || p.z > 250 || !area.contains(p.x, p.y) || !area.contains(p.x - margin, p.y - margin) ||
            !area.contains(p.x - margin, p.y) || !area.contains(p.x, p.y - margin))
            break;
        end = p;
    }
    return end;
}

// What the shot does not break stops it when it is a wall: fixed and higher
// than a man; a floor or a ceiling it comes to, too.
// @orig none: port addition (the rail gun)
bool is_wall(const World& world, const Item& item) {
    const ShapeInfo* info = world.shape_info(item.shape);
    if (!info || !info->is(ShapeInfo::kFixed)) return false;
    return info->footpad_z * 8 >= railgun::kWallHeight || info->is(ShapeInfo::kLand) || info->is(ShapeInfo::kRoof);
}

// Broken by damage (ITEMDAM's flag) or for any other reason.
// @orig none: port addition (the rail gun)
bool is_broken(const Item& item) { return (item.flags & (0x0100 | kItemBroken)) != 0; }

}  // namespace

// @orig none: port addition (the rail gun)
RailShot fire_railgun(Kernel& kernel, World& world, const AnimDat& anims, ObjId shooter, int dx, int dy, int dz,
                      int dir) {
    RailShot shot;
    const Item* self = world.get(shooter);
    if (!self) return shot;
    const World::Point place = world.location(*self);
    const World::Point from{place.x + dx, place.y + dy, std::clamp(place.z + dz, 0, 250)};
    shot.from = shot.to = from;
    dir &= 0xF;
    const bool controlled = shooter == world.state.controlled_npc;
    if (world.hooks().shot_fired) world.hooks().shot_fired(shooter, from.x, from.y, from.z, dir, railgun::kFireType);
    if (world.advanced_ai() && controlled) hear_shot(kernel, world, anims);

    // Where to, as Item::I_fireWeapon aims: the target in the direction
    // faced, else the crosshair, else straight on. No spread.
    const AnimAction* action = anims.action(self->shape, shot_action(world, shooter));
    const ObjId target =
        controlled ? find_target(world, shooter, dir, action && action->sixteen_directions(), &anims) : ObjId{0};
    const bool no_aiming = fires_without_aiming(world, shooter);  // port addition (moving_fire.hpp)
    if (controlled && !world.state.aim.active && !no_aiming) enter_aim_mode(kernel, world, anims);
    World::Point to{from.x + kDirectionDx[dir] * 0x100, from.y + kDirectionDy[dir] * 0x100, from.z};
    if (const Item* aimed = target ? world.get(target) : nullptr) {
        to = aim_point(world, shooter, target);
        // Level when that still hits it: what stands behind is in line too.
        const int low = aimed->z & 0xFF, high = low + world.footpad_z(*aimed) * 8;
        if (from.z >= low + 4 && from.z <= high - 4) to.z = from.z;
    } else if (controlled && world.state.aim.active) {
        if (const auto cross = crosshair_aim(world, from.z)) to = {cross->x, cross->y, from.z};
    } else if (no_aiming) {
        if (const auto there = moving_aim(world, from, dir)) to = *there;
    }
    double vx = to.x - from.x, vy = to.y - from.y, vz = to.z - from.z;
    if (std::max(std::abs(vx), std::abs(vy)) < 8) vx = kDirectionDx[dir], vy = kDirectionDy[dir], vz = 0;
    shot.to = line_end(world, from, vx, vy, vz);

    // Everything solid on the line, in order: first what the muzzle is in.
    struct Met {
        ObjId id;
        World::Point at;
        int distance;
    };
    std::vector<Met> met;
    ObjId inside = 0;
    if (!position_free(world, kProjectileShape, from, &inside, shooter) && inside != 0)
        met.push_back({inside, from, -1});
    const SweepResult line = sweep(world, kProjectileShape, shooter, from, shot.to, kSweepNoGround);
    for (const SweepHit& hit : line.hits) {
        if (!hit.blocking || hit.item == inside) continue;
        met.push_back({hit.item, {from.x + hit.dx, from.y + hit.dy, from.z + hit.dz},
                       std::max(std::abs(hit.dx), std::abs(hit.dy))});
    }
    std::stable_sort(met.begin(), met.end(), [](const Met& a, const Met& b) { return a.distance < b.distance; });

    for (const Met& m : met) {
        const Item* item = world.get(m.id);
        if (!item || (item->z & 0xFF) == 0xFE) continue;  // gone with something before it
        const World::Point& at = m.at;
        if (is_npc_id(m.id)) {
            if (world.is_dead(m.id)) continue;
            const WoundWatch wound = watch_wound(world, m.id);
            for (int i = 0; i < railgun::kMaxHits && world.get(m.id) && !world.is_dead(m.id); ++i)
                apply_damage(kernel, world, anims, m.id, shooter, dir, railgun::kDamage, railgun::kFireType, &at);
            report_wound(world, wound, railgun::kFireType, from, shooter);
            shot.killed += !world.get(m.id) || world.is_dead(m.id);
            shot.pierced.push_back(at);
            continue;
        }
        const std::uint16_t shape = item->shape;
        const bool was_broken = is_broken(*item);
        if (world.hooks().item_hit)
            world.hooks().item_hit({m.id, railgun::kItemFireType, false, from.x, from.y, from.z, at.x, at.y, at.z});
        apply_damage(kernel, world, anims, m.id, shooter, dir, railgun::kDamage, railgun::kItemFireType, &at);
        item = world.get(m.id);
        const bool broken = !item || item->shape != shape || (!was_broken && is_broken(*item));
        shot.broken += broken;
        if (broken || !is_wall(world, *item)) {
            shot.pierced.push_back(at);
            continue;
        }
        shot.to = at;
        shot.wall = m.id;
        if (world.hooks().shot_landed) world.hooks().shot_landed(m.id, at.x, at.y, at.z, railgun::kItemFireType);
        impact_sprite(kernel, world, railgun::kFireType, at);
        break;
    }
    return shot;
}

// @orig none: port addition (the rail gun)
bool holds_railgun(const World& world, ObjId npc) {
    const Item* weapon = world.get(world.active_weapon(npc));
    return weapon && weapon->shape == railgun::kWeapon;
}

// @orig none: port addition (the rail gun)
RailCharger::RailCharger(World& world, const AnimDat& anims, const RailgunSounds* sounds, Fire fire)
    : world_(world), anims_(anims), sounds_(sounds), fire_(std::move(fire)) {
    set_type(kType);
    set_rate(60);
}

// @orig none: port addition (the rail gun)
void RailCharger::tick() {
    const ObjId npc = world_.state.controlled_npc;
    if (npc != 1 || !holds_railgun(world_, npc) || world_.is_dead(npc)) {
        terminate();
        return;
    }
    const bool held = world_.state.fire_held && !world_.state.avatar_in_stasis && in_combat_stance(world_, npc) &&
                      CombatControl::rounds(world_, npc) > 0;
    if (recover_ > 0) {
        if (--recover_ == 0 && !held) terminate();
        return;
    }
    if (!held) {
        terminate();
        return;
    }
    if (charge_ == 0 && sounds_) voice(sounds_->charge(), false);
    charge_ = std::min(railgun::kChargeTicks, charge_ + 1);
    if (Audio* audio = world_.audio(); audio && voice_ >= 0)
        audio->voices.set_volume(voice_, SoundSources::volume_for(world_, 1));
    if (charge_ < railgun::kChargeTicks) return;
    // Charged: a controller's trigger part of the way holds the shot, and so
    // does a move under way, but one he fires during (moving_fire.hpp).
    if (!world_.state.fire_partial && !running_armed(world_) && (!actor_busy(kernel(), npc) || fires_moving(kernel(), world_))) {
        shoot(npc);
    } else if (!humming_ && sounds_) {
        voice(sounds_->hum(), true);
        humming_ = true;
    }
}

// @orig none: port addition (the rail gun)
void RailCharger::shoot(ObjId npc) {
    const AnimFrame* frame = firing_frame(world_, anims_);
    if (!frame) {
        terminate();
        return;
    }
    silence();
    charge_ = 0;
    recover_ = railgun::kRecoverTicks;
    ++shots_;
    const int energy = world_.npc_mana(npc) - dtable::energy_per_shot(railgun::kWeapon);
    world_.set_npc_word(npc, 0x57, static_cast<std::uint16_t>(std::max(0, energy)));
    if (Audio* audio = world_.audio(); audio && sounds_)
        audio->voices.play_sample(sounds_->fire(), kFireTag, SoundSources::volume_for(world_, 1), 0, false);
    // The recoil: his shot action, whose own firing frame fires nothing
    // (Game::fire_frame).
    const bool kneeling = (world_.npc_record(npc)[npc::kFlags13] & 0x04) != 0;
    if (!actor_busy(kernel(), npc)) do_anim(kernel(), world_, anims_, npc, kneeling ? 0x2A : 8, kDirCurrent);
    fire_(npc, frame->muzzle_a, frame->muzzle_b, frame->muzzle_z);
    wake_npcs_on_screen(kernel(), world_, anims_);
}

// @orig none: port addition (the rail gun)
void RailCharger::voice(const SoundSample& sample, bool loop) {
    silence();
    if (Audio* audio = world_.audio())
        voice_ = audio->voices.play_sample(sample, kChargeTag, SoundSources::volume_for(world_, 1), 0, loop);
}

// @orig none: port addition (the rail gun)
void RailCharger::silence() {
    if (Audio* audio = world_.audio(); audio && voice_ >= 0) audio->voices.stop(voice_);
    voice_ = -1;
    humming_ = false;
}

// @orig none: port addition (the rail gun)
void RailCharger::on_terminate() {
    silence();
    // Let go with some charge: it falls back, as loud as it was high.
    if (Audio* audio = world_.audio(); audio && sounds_ && charge_ > 10)
        audio->voices.play_sample(sounds_->discharge(), kFireTag,
                                  static_cast<int>(SoundSources::volume_for(world_, 1) * std::sqrt(charge())), 0,
                                  false);
    if (world_.state.railgun == pid()) world_.state.railgun = 0;
}

// @orig none: port addition (the rail gun)
const RailCharger* railgun_charger(Kernel& kernel, const World& world) {
    if (world.state.railgun == 0) return nullptr;
    const auto* charger = dynamic_cast<const RailCharger*>(kernel.get(world.state.railgun));
    return charger && !charger->terminated() ? charger : nullptr;
}

// @orig none: port addition (the rail gun)
void charge_railgun(Kernel& kernel, World& world, const AnimDat& anims, const RailgunSounds* sounds,
                    RailCharger::Fire fire) {
    if (railgun_charger(kernel, world)) return;
    world.state.railgun = kernel.add(std::make_unique<RailCharger>(world, anims, sounds, std::move(fire)));
}

// @orig none: port addition (the rail gun)
void stop_railgun(Kernel& kernel, World& world) {
    if (world.state.railgun == 0) return;
    if (Process* p = kernel.get(world.state.railgun)) p->terminate();
    world.state.railgun = 0;
}

}  // namespace crusader
