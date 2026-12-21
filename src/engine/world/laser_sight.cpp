#include "engine/world/laser_sight.hpp"

#include "engine/world/actor_anim.hpp"
#include "engine/world/aim_mode.hpp"
#include "engine/world/attack.hpp"
#include "engine/world/collision.hpp"
#include "engine/world/projectile.hpp"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace crusader {

namespace {

constexpr double kPi = 3.14159265358979;
constexpr int kReach = 0x400;  // find_target's range, the beam's without a target

double smoothstep(double a, double b, double v) {
    const double t = std::clamp((v - a) / (b - a), 0.0, 1.0);
    return t * t * (3 - 2 * t);
}

// A value in 0..1 for (i, n), the same every time.
// @orig none: port addition (laser sight)
double hash01(int i, long long n) {
    std::uint32_t h = static_cast<std::uint32_t>(i) * 0x9E3779B1u ^ static_cast<std::uint32_t>(n) * 0x85EBCA77u;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    return (h & 0xFFFF) / 65535.0;
}

// The beam's colour, the beam and its dot taking it: the core's colour in
// clear air, the glow's and the haze's further out.
// @orig none: port addition (laser sight)
RGB laser_rgb(LaserColour colour) {
    switch (colour) {
    case LaserColour::kBlue: return RGB{50, 110, 255};
    case LaserColour::kGreen: return RGB{25, 255, 55};
    case LaserColour::kRed: break;
    }
    return RGB{255, 40, 30};
}

// The picture the beam is added to: pixels of the status bar, the windows and
// the cursor (where the final 8-bit picture differs from the world's) are
// left alone.
struct Canvas {
    std::uint32_t* argb;
    int w, h;
    const std::uint8_t* world_layer;
    const std::uint8_t* final_layer;
    LaserColour colour = LaserColour::kRed;

    // @orig none: port addition (laser sight)
    void add(int x, int y, double r, double g, double b) const {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        const std::size_t i = static_cast<std::size_t>(y) * w + x;
        if (world_layer && final_layer && world_layer[i] != final_layer[i]) return;
        const std::uint32_t c = argb[i];
        const auto channel = [](std::uint32_t v, double add) {
            return static_cast<std::uint32_t>(std::clamp(v + add + 0.5, 0.0, 255.0));
        };
        argb[i] = (c & 0xFF000000u) | channel((c >> 16) & 0xFF, r) << 16 | channel((c >> 8) & 0xFF, g) << 8 |
                  channel(c & 0xFF, b);
    }
};

// A glowing point: a white-hot centre in a halo of the beam's colour, `size`
// 1 for the dot.
// @orig none: port addition (laser sight)
void glow_dot(const Canvas& c, double cx, double cy, double size, double alpha) {
    if (alpha <= 0.004) return;
    const double reach = 6 * size;
    const double core = 1.0 * size * size, halo_radius = 8.0 * size * size;
    // What the halo carries besides the white centre: the beam's colour.
    const RGB halo = laser_rgb(c.colour);
    for (int y = static_cast<int>(std::floor(cy - reach)); y <= static_cast<int>(std::ceil(cy + reach)); ++y) {
        for (int x = static_cast<int>(std::floor(cx - reach)); x <= static_cast<int>(std::ceil(cx + reach)); ++x) {
            const double dx = x + 0.5 - cx, dy = y + 0.5 - cy, d2 = dx * dx + dy * dy;
            if (d2 > reach * reach) continue;
            const double k = std::exp(-d2 / core), ring = std::exp(-d2 / halo_radius);
            c.add(x, y, alpha * (k * 255 + ring * halo.r), alpha * (k * 225 + ring * halo.g),
                  alpha * (k * 215 + ring * halo.b));
        }
    }
}

// Clear air: how much of the beam shows (as through a little haze).
constexpr double kClearAir = 0.13;
// Smoke: extinction (per lighting-space unit) to how lit it shows, 1 - e^-k s.
constexpr double kSmokeGain = 400.0;

// `smoke` (0..1, evenly along the beam) at `u` (0..1).
// @orig none: port addition (laser sight)
double smoke_along(const std::vector<double>& smoke, double u) {
    if (smoke.empty()) return 0;
    const double at = std::clamp(u, 0.0, 1.0) * static_cast<double>(smoke.size() - 1);
    const auto i = static_cast<std::size_t>(at);
    if (i + 1 >= smoke.size()) return smoke.back();
    const double f = at - static_cast<double>(i);
    return smoke[i] * (1 - f) + smoke[i + 1] * f;
}

// The beam from a to b (screen pixels): a hot core in a glow of the beam's
// colour, faint in clear air, shining where it crosses smoke (`smoke`, 0..1
// evenly from a to b), its glow spread there and pulses running in it.
// `fade_end`: it fades out towards b.
// @orig none: port addition (laser sight)
void beam(const Canvas& c, double ax, double ay, double bx, double by, double time, double alpha, double boost,
          bool fade_end, const std::vector<double>& smoke) {
    const double dx = bx - ax, dy = by - ay, len = std::hypot(dx, dy);
    if (len < 0.5 || alpha <= 0.004) return;
    const double ux = dx / len, uy = dy / len;
    constexpr double kReachPx = 9.0;
    // Along the major axis, the band of pixels within kReachPx of the line.
    const bool x_major = std::abs(dx) >= std::abs(dy);
    const double slope = x_major ? dy / dx : dx / dy;
    const double span = kReachPx * (1 + std::abs(slope));
    const double m0 = (x_major ? std::min(ax, bx) : std::min(ay, by)) - kReachPx;
    const double m1 = (x_major ? std::max(ax, bx) : std::max(ay, by)) + kReachPx;
    const int limit = x_major ? c.w : c.h;
    for (int m = std::max(0, static_cast<int>(std::floor(m0))); m <= std::min(limit - 1, static_cast<int>(std::ceil(m1)));
         ++m) {
        const double centre = x_major ? ay + (m + 0.5 - ax) * slope : ax + (m + 0.5 - ay) * slope;
        for (int k = static_cast<int>(std::floor(centre - span)); k <= static_cast<int>(std::ceil(centre + span)); ++k) {
            const int px = x_major ? m : k, py = x_major ? k : m;
            const double qx = px + 0.5 - ax, qy = py + 0.5 - ay;
            const double s = qx * ux + qy * uy;  // along the beam
            const double sc = std::clamp(s, 0.0, len);
            const double ex = qx - ux * sc, ey = qy - uy * sc, d2 = ex * ex + ey * ey;
            if (d2 > kReachPx * kReachPx) continue;
            double along = smoothstep(-1.0, 4.0, s);  // out of the muzzle
            if (fade_end) along *= 1 - smoothstep(len * 0.5, len, s);
            if (along <= 0) continue;
            const double thick = smoke_along(smoke, sc / len);
            const double shows = kClearAir + (1 - kClearAir) * thick;
            const double pulse = 1 - thick * (0.22 - 0.22 * std::sin(s * 0.21 - time * 16.0));
            const double core = std::exp(-d2 / 0.45) * boost * shows;
            const double glow = std::exp(-d2 / 5.0) * pulse * shows * (0.5 + 1.4 * thick);
            // In smoke, the light it spreads round it.
            const double haze = std::exp(-d2 / 20.0) * thick;
            const double a = alpha * along;
            // The core: the beam's own colour in clear air, white-hot where the
            // smoke lights it; the glow and the haze carry the colour further
            // out. Every channel is added, never taken off: dimming the two
            // others to tint the beam left it white, the same for the three.
            const RGB tint = laser_rgb(c.colour);
            const auto lit = [&](double channel) {
                return core * (channel + (255 - channel) * thick) + (glow + haze * 0.4) * channel;
            };
            c.add(px, py, a * lit(tint.r), a * lit(tint.g), a * lit(tint.b));
        }
    }
}

}  // namespace

// @orig none: port addition (laser sight)
std::optional<LaserAim> laser_aim(const World& world, const AnimDat& anims, std::optional<float> heading) {
    const ObjId id = world.state.controlled_npc;
    // Out of the mode, the crosshair the stick keeps shown in a side step
    // (aim_at_angle, issue #61): the beam stays with it, else the crosshair it
    // hides came back for the whole step.
    const GameState::Aim& aim = world.state.aim;
    if (!aim.active && !world.state.screen_sprites.get(aim.crosshair)) return std::nullopt;
    if (id == 0 || world.is_dead(id)) return std::nullopt;
    const Item* npc = world.get(id);
    if (!npc) return std::nullopt;
    const int dir = world.npc_direction(id) & 0xF;
    const auto muzzle = shot_muzzle(world, anims, id, dir);
    if (!muzzle) return std::nullopt;
    // Item::I_fireWeapon: the shot starts at the NPC's place plus the muzzle.
    const World::Point at = world.location(*npc);
    LaserAim out;
    out.from = {at.x + muzzle->x, at.y + muzzle->y, at.z + muzzle->z};
    // Its target, as the shot finds it (16 directions when the last action
    // has them).
    const auto record = world.npc_record(id);
    const std::uint16_t last =
        record.empty() ? 0 : static_cast<std::uint16_t>(record[npc::kLastAnim] | record[npc::kLastAnim + 1] << 8);
    const AnimAction* action = anims.action(npc->shape, last);
    out.target = find_target(world, id, dir, action && action->sixteen_directions(), &anims);
    // Where the gun points (heading 0 is -y, clockwise), and whether `p`, from
    // the NPC's centre, is that way.
    const double gun = (heading.value_or(static_cast<float>(dir)) * 22.5 - 90.0) * kPi / 180.0;
    const ShapeInfo* info = world.shape_info(npc->shape);
    const std::int32_t mid_x = at.x - (info ? info->footpad_x : 0) * 8, mid_y = at.y - (info ? info->footpad_y : 0) * 8;
    const auto ahead = [&](const World::Point& p) {
        const double px = static_cast<std::int16_t>(p.x - mid_x), py = static_cast<std::int16_t>(p.y - mid_y);
        const double off = std::remainder(std::atan2(py, px) - gun, 2 * kPi);
        return std::hypot(px, py) < 1 || std::abs(off) <= kOffGun * kPi / 8;
    };
    if (out.target != 0) {
        out.to = aim_point(world, id, out.target);
        if (ahead(out.to)) return out;
        out.target = 0;
    }
    // None: towards the crosshair at the muzzle's height, as the shot flies,
    // up to what stops it; straight on when the gun does not point there.
    const auto cross = crosshair_aim(world, out.from.z);
    if (!cross) return std::nullopt;
    double dx = static_cast<std::int16_t>(cross->x - out.from.x);
    double dy = static_cast<std::int16_t>(cross->y - out.from.y);
    if (!ahead(*cross)) dx = kReach * std::cos(gun), dy = kReach * std::sin(gun);
    const double len = std::hypot(dx, dy);
    if (len < 1) return std::nullopt;
    const World::Point end{out.from.x + static_cast<std::int32_t>(std::lround(dx / len * kReach)),
                           out.from.y + static_cast<std::int32_t>(std::lround(dy / len * kReach)), out.from.z};
    const SweepResult path = sweep(world, kProjectileShape, id, out.from, end, kSweepNoGround);
    out.to = {out.from.x + path.done.x, out.from.y + path.done.y, out.from.z};
    out.stopped = path.blocker != 0;
    return out;
}

// @orig none: port addition (laser sight)
void LaserSight::update(const std::optional<LaserAim>& aim, double dt) {
    dt = std::clamp(dt, 0.0, 0.1);
    time_ += dt;
    if (!aim) {
        alpha_ = std::max(0.0, alpha_ - dt / 0.15);
        if (alpha_ == 0) started_ = false;
        return;
    }
    const V3 from{static_cast<double>(aim->from.x), static_cast<double>(aim->from.y), static_cast<double>(aim->from.z)};
    const V3 to{static_cast<double>(aim->to.x), static_cast<double>(aim->to.y), static_cast<double>(aim->to.z)};
    // Appearing, or carried far (a teleport): the beam shoots out of the muzzle.
    const double jump = std::hypot(to.x - to_.x, to.y - to_.y);
    if (!started_ || jump > 3 * kReach) {
        to_ = from;
        to_vel_ = {};
        target_ = 0;
        lock_time_ = 0;
        started_ = true;
    }
    from_ = from;
    alpha_ = std::min(1.0, alpha_ + dt / 0.12);
    if (aim->target != target_) {
        target_ = aim->target;
        lock_time_ = 0;
    } else {
        lock_time_ += dt;
    }
    stopped_ = aim->stopped;
    // The end follows a spring: a quick swing with a little overshoot onto a
    // target (the lock), smooth without one.
    const bool locked = target_ != 0;
    const double omega = locked ? 34.0 : 40.0, zeta = locked ? 0.55 : 1.0;
    const int steps = std::max(1, static_cast<int>(std::ceil(dt * 240)));
    const double h = dt / steps;
    for (int i = 0; i < steps; ++i) {
        const auto step = [&](double& x, double& v, double goal) {
            v += (omega * omega * (goal - x) - 2 * zeta * omega * v) * h;
            x += v * h;
        };
        step(to_.x, to_vel_.x, to.x);
        step(to_.y, to_vel_.y, to.y);
        step(to_.z, to_vel_.z, to.z);
    }
    // The gun turned at once by more than a direction or so (a sprite has no
    // turn between): so does the beam, instead of lagging behind the barrel or
    // sweeping through him.
    const double gx = to.x - from.x, gy = to.y - from.y, bx = to_.x - from.x, by = to_.y - from.y;
    const double goal = std::hypot(gx, gy), now = std::hypot(bx, by);
    if (goal > 1 && now > 1 && gx * bx + gy * by < 0.87 * goal * now) {
        to_ = to;
        to_vel_ = {};
    }
}

// @orig none: port addition (laser sight)
void LaserSight::leave_from(const World::Point& tip) {
    const V3 p{static_cast<double>(tip.x), static_cast<double>(tip.y), static_cast<double>(tip.z)};
    if ((to_.x - p.x) * (to_.x - from_.x) + (to_.y - p.y) * (to_.y - from_.y) > 0) from_ = p;
}

// @orig none: port addition (laser sight)
std::optional<LaserSight::Dot> LaserSight::dot() const {
    if (alpha_ <= 0 || (target_ == 0 && !stopped_)) return std::nullopt;
    // A little back towards the muzzle, off the wall or the body.
    const double dx = from_.x - to_.x, dy = from_.y - to_.y, len = std::hypot(dx, dy);
    const double back = len > 1 ? std::min(8.0, len) / len : 0;
    return Dot{to_.x + dx * back, to_.y + dy * back, to_.z, alpha_ * (target_ != 0 ? 1.0 : 0.7), target_};
}

// @orig none: port addition (laser sight)
void LaserSight::draw(std::uint32_t* argb, int width, int height, int view_left, int view_top,
                      const std::uint8_t* world_layer, const std::uint8_t* final_layer, const SmokeAt& smoke) const {
    if (alpha_ <= 0 || !argb) return;
    const Canvas c{argb, width, height, world_layer, final_layer, colour_};
    // render.hpp: sx = (x - y) / 2, sy = (x + y) / 4 - z, usecode units.
    const auto sx = [&](const V3& p) { return (p.x - p.y) / 2 - view_left; };
    const auto sy = [&](const V3& p) { return (p.x + p.y) / 4 - p.z - view_top; };
    const double ax = sx(from_), ay = sy(from_), bx = sx(to_), by = sy(to_);
    const bool locked = target_ != 0;
    const bool fade_end = !locked && !stopped_;
    const double flicker = 0.94 + 0.06 * std::sin(time_ * 53.0) * std::sin(time_ * 31.0);
    const double a = alpha_ * flicker * (locked ? 1.0 : 0.8);
    // A flash along the beam as it locks on.
    const double boost = 1.0 + (locked ? 0.8 * std::exp(-lock_time_ * 12.0) : 0.0);
    const double len = std::hypot(bx - ax, by - ay);
    // The smoke along the beam, every 2 pixels or so.
    std::vector<double> thick;
    if (smoke && len > 1) {
        const int n = std::clamp(static_cast<int>(len / 2), 8, 256);
        thick.resize(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) {
            const double u = static_cast<double>(i) / (n - 1);
            const double sigma = smoke(from_.x + (to_.x - from_.x) * u, from_.y + (to_.y - from_.y) * u,
                                       from_.z + (to_.z - from_.z) * u);
            thick[static_cast<std::size_t>(i)] = 1 - std::exp(-std::max(0.0, sigma) * kSmokeGain);
        }
    }
    beam(c, ax, ay, bx, by, time_, a, boost, fade_end, thick);

    // Motes twinkling in the beam, where smoke lights them.
    if (len > 12) {
        const double nx = -(by - ay) / len, ny = (bx - ax) / len;
        for (int i = 0; i < 7; ++i) {
            const double period = 0.7 + 0.11 * i;
            const double phase = time_ / period + i * 0.37;
            const auto cycle = static_cast<long long>(std::floor(phase));
            const double f = phase - static_cast<double>(cycle);
            const double u = 0.08 + 0.84 * hash01(i, cycle);
            const double side = (hash01(i + 17, cycle) - 0.5) * 3.0;
            double b = std::sin(kPi * f);
            b = b * b * 0.6;
            if (fade_end) b *= 1 - smoothstep(0.5, 1.0, u);
            b *= smoke_along(thick, u);
            glow_dot(c, ax + (bx - ax) * u + nx * side, ay + (by - ay) * u + ny * side, 0.5, b * a);
        }
    }

    if (locked) {
        // The dot on the target (no ring round it: it read as a second
        // crosshair).
        glow_dot(c, bx, by, 0.8 + 0.15 * std::sin(time_ * 10.0), 0.85 * alpha_);
    } else if (stopped_) {
        glow_dot(c, bx, by, 0.75, alpha_ * (0.7 + 0.1 * std::sin(time_ * 23.0)));
    }
}

}  // namespace crusader
