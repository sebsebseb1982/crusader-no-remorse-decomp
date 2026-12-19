#include "engine/world/rail_beam.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace crusader {

namespace {

constexpr double kPi = 3.14159265358979323846;

// The helix, in usecode units (z counted twice: a z unit is as long as two
// of x or y, held_gun.hpp): how far from the beam, how long a turn.
constexpr double kHelixRadius = 19;
constexpr double kHelixTurn = 92;
// The time the strands take to unwind from the muzzle to the end (seconds).
constexpr double kUnwind = 0.10;

using V3 = RailBeams::V3;

// A value in 0..1 for (a, b), the same every time.
// @orig none: port addition (the rail gun)
double hash01(std::uint32_t a, std::uint32_t b) {
    std::uint32_t h = a * 0x9E3779B1u ^ b * 0x85EBCA77u;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    h *= 0x297A2D39u;
    h ^= h >> 15;
    return (h & 0xFFFF) / 65535.0;
}

// The picture the shot is added to: pixels of the status bar, the windows and
// the cursor (where the final 8-bit picture differs from the world's) are
// left alone.
struct Canvas {
    std::uint32_t* argb;
    int w, h;
    int view_left, view_top;
    const std::uint8_t* world_layer;
    const std::uint8_t* final_layer;

    // @orig none: port addition (the rail gun)
    void add(int x, int y, double r, double g, double b) const {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x);
        if (world_layer && final_layer && world_layer[i] != final_layer[i]) return;
        const std::uint32_t c = argb[i];
        const auto channel = [](std::uint32_t v, double more) {
            return static_cast<std::uint32_t>(std::clamp(v + more + 0.5, 0.0, 255.0));
        };
        argb[i] = (c & 0xFF000000u) | channel((c >> 16) & 0xFF, r) << 16 | channel((c >> 8) & 0xFF, g) << 8 |
                  channel(c & 0xFF, b);
    }
    // render.hpp: sx = (x - y) / 2, sy = (x + y) / 4 - z, usecode units.
    double sx(const V3& p) const { return (p.x - p.y) / 2 - view_left; }
    double sy(const V3& p) const { return (p.x + p.y) / 4 - p.z - view_top; }
};

// A glowing point: white in its middle (as `white` says), blue around,
// `radius` pixels wide.
// @orig none: port addition (the rail gun)
void glow(const Canvas& c, double cx, double cy, double radius, double strength, double white) {
    if (strength <= 0.004 || cx < -3 * radius || cy < -3 * radius || cx > c.w + 3 * radius || cy > c.h + 3 * radius)
        return;
    const double reach = 2.4 * radius, spread = radius * radius;
    for (int y = static_cast<int>(std::floor(cy - reach)); y <= static_cast<int>(std::ceil(cy + reach)); ++y) {
        for (int x = static_cast<int>(std::floor(cx - reach)); x <= static_cast<int>(std::ceil(cx + reach)); ++x) {
            const double dx = x + 0.5 - cx, dy = y + 0.5 - cy, d2 = dx * dx + dy * dy;
            if (d2 > reach * reach) continue;
            const double k = strength * std::exp(-d2 / spread), core = k * k * white;
            c.add(x, y, 50 * k + 200 * core, 125 * k + 130 * core, 255 * k);
        }
    }
}

// The part of the picture a distortion reads, as it was: the pixels it moves
// are written over the canvas's.
class Before {
public:
    // @orig none: port addition (the rail gun)
    Before(const Canvas& c, double left, double top, double right, double bottom)
        : c_(c),
          x0_(static_cast<int>(std::clamp(std::floor(left), 0.0, double(c.w)))),
          y0_(static_cast<int>(std::clamp(std::floor(top), 0.0, double(c.h)))),
          x1_(static_cast<int>(std::clamp(std::ceil(right), 0.0, double(c.w)))),
          y1_(static_cast<int>(std::clamp(std::ceil(bottom), 0.0, double(c.h)))) {
        if (x1_ <= x0_ || y1_ <= y0_) return;
        pixels_.reserve(static_cast<std::size_t>(x1_ - x0_) * static_cast<std::size_t>(y1_ - y0_));
        for (int y = y0_; y < y1_; ++y) {
            const std::uint32_t* row = c.argb + at(x0_, y);
            pixels_.insert(pixels_.end(), row, row + (x1_ - x0_));
        }
    }
    int x0() const { return x0_; }
    int y0() const { return y0_; }
    int x1() const { return x1_; }
    int y1() const { return y1_; }

    // The canvas's pixel (x, y) shows what was (dx, dy) away from it, between
    // pixels. Not over the status bar, a window or the cursor, nor from them.
    // @orig none: port addition (the rail gun)
    void move(int x, int y, double dx, double dy) const {
        if (covered(x, y)) return;
        const double fx = std::clamp(x + dx, double(x0_), double(x1_ - 1));
        const double fy = std::clamp(y + dy, double(y0_), double(y1_ - 1));
        const int ix = static_cast<int>(fx), iy = static_cast<int>(fy);
        const int jx = std::min(ix + 1, x1_ - 1), jy = std::min(iy + 1, y1_ - 1);
        if (covered(ix, iy) || covered(jx, iy) || covered(ix, jy) || covered(jx, jy)) return;
        // In 256ths, red and blue together.
        const auto kx = static_cast<std::uint32_t>((fx - ix) * 256), ky = static_cast<std::uint32_t>((fy - iy) * 256);
        const auto mixed = [](std::uint32_t p, std::uint32_t q, std::uint32_t k) {
            const std::uint32_t rb = ((p & 0xFF00FFu) * (256 - k) + (q & 0xFF00FFu) * k) >> 8 & 0xFF00FFu;
            const std::uint32_t g = ((p & 0x00FF00u) * (256 - k) + (q & 0x00FF00u) * k) >> 8 & 0x00FF00u;
            return rb | g;
        };
        const std::uint32_t a = pixel(ix, iy);
        const std::uint32_t out = (a & 0xFF000000u) | mixed(mixed(a, pixel(jx, iy), kx),
                                                            mixed(pixel(ix, jy), pixel(jx, jy), kx), ky);
        c_.argb[at(x, y)] = out;
    }

private:
    std::size_t at(int x, int y) const {
        return static_cast<std::size_t>(y) * static_cast<std::size_t>(c_.w) + static_cast<std::size_t>(x);
    }
    std::uint32_t pixel(int x, int y) const {
        return pixels_[static_cast<std::size_t>(y - y0_) * static_cast<std::size_t>(x1_ - x0_) +
                       static_cast<std::size_t>(x - x0_)];
    }
    bool covered(int x, int y) const {
        return c_.world_layer && c_.final_layer && c_.world_layer[at(x, y)] != c_.final_layer[at(x, y)];
    }

    const Canvas& c_;
    int x0_, y0_, x1_, y1_;
    std::vector<std::uint32_t> pixels_;
};

// The air round the shot bends what is seen through it: a shock wave leaves
// the beam, pushing the picture outwards as it passes, and the air the beam
// heated shimmers along it.
// @orig none: port addition (the rail gun)
void distort_beam(const Canvas& c, const RailBeams::Beam& beam) {
    if (beam.age >= RailBeams::kDistortionLife) return;
    const double ax = c.sx(beam.from), ay = c.sy(beam.from), dx = c.sx(beam.to) - ax, dy = c.sy(beam.to) - ay;
    const double length = std::hypot(dx, dy);
    if (length < 1) return;
    const double ux = dx / length, uy = dy / length;
    constexpr double kReach = RailBeams::kDistortionReach;
    const Before before(c, std::min(ax, ax + dx) - kReach, std::min(ay, ay + dy) - kReach,
                        std::max(ax, ax + dx) + kReach, std::max(ay, ay + dy) + kReach);
    // What depends only on the place along the beam, or only on the distance
    // to it, worked out once, every half pixel.
    struct Along {
        double front, out, across, sway_sin, sway_cos;  // out < 0: not there yet
    };
    const double ending = std::clamp((RailBeams::kDistortionLife - beam.age) / 0.25, 0.0, 1.0);
    std::vector<Along> along(static_cast<std::size_t>(2 * length) + 2);
    for (std::size_t i = 0; i < along.size(); ++i) {
        const double s = i / 2.0, t = beam.age - kUnwind * s / length;  // this point's own age
        if (t < 0) {
            along[i].out = -1;
            continue;
        }
        // Away from the beam, as the wave passes at `front`; the hot air,
        // close to the beam, across it and along it.
        const double heat = 3.2 * std::exp(-t / 0.40) * ending, sway = s / 8.0 + 16 * t;
        along[i] = {5 + (kReach - 20) * (1 - std::exp(-t / 0.26)), 9 * std::exp(-t / 0.30) * ending,
                    heat * std::sin(s / 5.5 - 21 * t + 0.9 * std::sin(s / 17 + 9 * t)), 0.6 * heat * std::sin(sway),
                    0.6 * heat * std::cos(sway)};
    }
    struct Away {
        double edge, heat, sway_sin, sway_cos;
    };
    std::array<Away, static_cast<std::size_t>(2 * kReach) + 2> away;
    for (std::size_t i = 0; i < away.size(); ++i) {
        const double d = i / 2.0;
        away[i] = {std::clamp((kReach - d) / 12, 0.0, 1.0), std::exp(-d * d / 420), std::sin(d / 4), std::cos(d / 4)};
    }
    constexpr double kWaveWidth = 10;
    std::array<double, 64> wave;  // the wave's shape, every half pixel from its front
    for (std::size_t i = 0; i < wave.size(); ++i) wave[i] = std::exp(-std::pow(i / 2.0 / kWaveWidth, 2));

    for (int y = before.y0(); y < before.y1(); ++y) {
        // The stretch of this row within kReach of the beam's line.
        int from = before.x0(), to = before.x1();
        if (std::abs(uy) > 0.02) {
            const double middle = ax + (y + 0.5 - ay) * ux / uy, half = kReach / std::abs(uy);
            from = std::max(from, static_cast<int>(std::floor(std::max(middle - half, -1.0))));
            to = std::min(to, static_cast<int>(std::ceil(std::min(middle + half, double(c.w)))));
        }
        for (int x = from; x < to; ++x) {
            const double qx = x + 0.5 - ax, qy = y + 0.5 - ay;
            const double s = std::clamp(qx * ux + qy * uy, 0.0, length);
            const double ox = qx - s * ux, oy = qy - s * uy, d2 = ox * ox + oy * oy;
            if (d2 >= kReach * kReach) continue;
            const Along& a = along[static_cast<std::size_t>(2 * s + 0.5)];
            if (a.out < 0) continue;
            const double d = std::sqrt(d2);
            const Away& w = away[static_cast<std::size_t>(2 * d + 0.5)];
            const auto off = static_cast<std::size_t>(2 * std::abs(d - a.front) + 0.5);
            const double out = off < wave.size() ? a.out * wave[off] * w.edge : 0.0;
            const double heat = w.heat * w.edge;
            if (out < 0.05 && heat < 0.02) continue;
            const double across = heat * a.across;
            const double sway = heat * (a.sway_sin * w.sway_cos + a.sway_cos * w.sway_sin);
            const double nx = d > 0.01 ? ox / d : -uy, ny = d > 0.01 ? oy / d : ux;
            const double mx = -nx * out - uy * across + ux * sway, my = -ny * out + ux * across + uy * sway;
            if (std::abs(mx) + std::abs(my) < 0.08) continue;
            before.move(x, y, mx, my);
        }
    }
}

// The charge draws the picture round the muzzle in, more and more, in a swirl.
// @orig none: port addition (the rail gun)
void distort_charge(const Canvas& c, const RailBeams::Charge& charge, double time) {
    const double cx = c.sx(charge.at), cy = c.sy(charge.at), level = charge.level;
    const double radius = 10 + 18 * level, pull = 5.5 * level * level * (0.85 + 0.15 * std::sin(time * 23));
    if (pull < 0.1) return;
    const Before before(c, cx - radius - 8, cy - radius - 8, cx + radius + 8, cy + radius + 8);
    for (int y = before.y0(); y < before.y1(); ++y) {
        for (int x = before.x0(); x < before.x1(); ++x) {
            const double ox = x + 0.5 - cx, oy = y + 0.5 - cy, d = std::hypot(ox, oy);
            if (d >= radius || d < 0.5) continue;
            const double k = std::sin(kPi * d / radius), nx = ox / d, ny = oy / d;
            before.move(x, y, pull * k * (nx - 0.6 * ny), pull * k * (ny + 0.6 * nx));
        }
    }
}

// The beam itself at `age`.
// @orig none: port addition (the rail gun)
void draw_core(const Canvas& c, const RailBeams::Beam& beam) {
    const double flash = beam.age < 0.05 ? 1.2 : std::exp(-(beam.age - 0.05) / 0.10);
    const double halo = std::exp(-beam.age / 0.22);
    if (halo < 0.01) return;
    const double ax = c.sx(beam.from), ay = c.sy(beam.from), dx = c.sx(beam.to) - ax, dy = c.sy(beam.to) - ay;
    const double length = std::hypot(dx, dy);
    if (length < 1) return;
    const double ux = dx / length, uy = dy / length;
    constexpr int kReach = 18;
    // The light by the square of the distance to the line, every quarter.
    struct Light {
        double r, g, b;
    };
    std::array<Light, 4 * kReach * kReach + 2> light;
    for (std::size_t i = 0; i < light.size(); ++i) {
        const double d2 = i / 4.0, core = flash * std::exp(-d2 / 1.6);
        const double blue = halo * (0.85 * std::exp(-d2 / 10.0) + 0.20 * std::exp(-d2 / 90.0));
        light[i] = {235 * core + 35 * blue, 245 * core + 115 * blue, 255 * core + 255 * blue};
    }
    // Along the major axis, the band of pixels within kReach of the line.
    const bool x_major = std::abs(dx) >= std::abs(dy);
    const double slope = x_major ? dy / dx : dx / dy, span = kReach * std::hypot(1.0, slope);
    const double first = x_major ? std::min(ax, ax + dx) : std::min(ay, ay + dy);
    const double last = x_major ? std::max(ax, ax + dx) : std::max(ay, ay + dy);
    const int limit = x_major ? c.w : c.h;
    for (int m = std::max(0, static_cast<int>(std::floor(first - 4)));
         m <= std::min(limit - 1, static_cast<int>(std::ceil(last + 4))); ++m) {
        const double centre = x_major ? ay + (m + 0.5 - ax) * slope : ax + (m + 0.5 - ay) * slope;
        for (int k = static_cast<int>(std::floor(centre - span)); k <= static_cast<int>(std::ceil(centre + span)); ++k) {
            const int px = x_major ? m : k, py = x_major ? k : m;
            const double qx = px + 0.5 - ax, qy = py + 0.5 - ay;
            const double s = qx * ux + qy * uy, off = std::abs(qx * uy - qy * ux);
            const double beyond = s < 0 ? -s : s > length ? s - length : 0;
            const double d2 = off * off + beyond * beyond;
            if (d2 > kReach * kReach) continue;
            const Light& l = light[static_cast<std::size_t>(4 * d2 + 0.5)];
            c.add(px, py, l.r, l.g, l.b);
        }
    }
}

// The two strands wound round the beam.
// @orig none: port addition (the rail gun)
void draw_helix(const Canvas& c, const RailBeams::Beam& beam) {
    // The beam's axis, with z counted twice, and two directions square to it.
    const double dx = beam.to.x - beam.from.x, dy = beam.to.y - beam.from.y, dz = 2 * (beam.to.z - beam.from.z);
    const double length = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (length < 8) return;
    const double ax = dx / length, ay = dy / length, az = dz / length;
    const double flat = std::max(1e-6, std::hypot(ax, ay));
    const V3 side{-ay / flat, ax / flat, 0};
    const V3 up{-az * side.y, az * side.x, ax * side.y - ay * side.x};
    const double step = 1.6;
    const int points = static_cast<int>(length / step);
    for (int strand = 0; strand < 2; ++strand) {
        for (int i = 0; i < points; ++i) {
            const double s = i * step;
            const double t = beam.age - kUnwind * s / length;  // this point's own age
            if (t < 0) break;
            const double life = 1 - t / (RailBeams::kHelixLife - kUnwind);
            if (life <= 0) continue;
            // Skipped early when far from the view.
            const V3 on{beam.from.x + dx * s / length, beam.from.y + dy * s / length,
                        beam.from.z + dz * s / length / 2};
            const double bx = c.sx(on), by = c.sy(on);
            if (bx < -60 || by < -60 || bx > c.w + 60 || by > c.h + 60) continue;
            const auto key = static_cast<std::uint32_t>(i * 2 + strand);
            const double chance = hash01(beam.seed, key);
            // As it dies, it comes apart: points go out one by one, the
            // others drift away.
            if (chance > life * 2.2) continue;
            const double open = 1 - std::exp(-t / 0.05);
            const double radius = kHelixRadius * (strand ? 0.72 : 1.0) * (0.25 + 0.75 * open) + 9 * t +
                                  16 * t * t * (hash01(beam.seed + 1, key) - 0.3);
            const double angle = 2 * kPi * s / kHelixTurn + strand * kPi - 7 * t +
                                 0.9 * t * t * (hash01(beam.seed + 2, key) - 0.5);
            const double u = radius * std::cos(angle), v = radius * std::sin(angle);
            const V3 off{side.x * u + up.x * v, side.y * u + up.y * v, up.z * v};
            // Towards the viewer, (1, 1, 1): in front of the beam or behind.
            const double front = 0.5 + 0.5 * std::clamp((off.x + off.y + off.z) / (1.73 * radius), -1.0, 1.0);
            const double bright = std::pow(life, 1.1) * (0.38 + 0.62 * front) * (strand ? 0.6 : 1.0);
            const V3 p{on.x + off.x, on.y + off.y, on.z + off.z / 2};
            const double spark = chance > 0.965 ? 1.5 : 1.0;
            glow(c, c.sx(p), c.sy(p), spark * (1.1 + 0.6 * front), 0.75 * spark * bright,
                 front * std::max(0.0, 1.2 - 2.4 * t));
        }
    }
}

// The flashes, at the muzzle, the things gone through, the wall.
// @orig none: port addition (the rail gun)
void draw_flashes(const Canvas& c, const RailBeams::Beam& beam) {
    const double k = std::exp(-beam.age / 0.09);
    if (k < 0.01) return;
    glow(c, c.sx(beam.from), c.sy(beam.from), 8 + 30 * beam.age, 1.1 * k, 1);
    for (const V3& at : beam.flashes) glow(c, c.sx(at), c.sy(at), 10 + 60 * beam.age, 0.95 * k, 1);
}

// The charge at the muzzle: its glow, sparks drawn in.
// @orig none: port addition (the rail gun)
void draw_charge(const Canvas& c, const RailBeams::Charge& charge, double time) {
    const double cx = c.sx(charge.at), cy = c.sy(charge.at), level = charge.level;
    const double flicker = 0.88 + 0.12 * std::sin(time * 47) * std::sin(time * 31);
    glow(c, cx, cy, 2 + 4.5 * level * level, (0.15 + 0.75 * level) * flicker, level);
    const int sparks = 3 + static_cast<int>(9 * level);
    for (int i = 0; i < sparks; ++i) {
        const double turn = time / (0.55 - 0.25 * level) + hash01(7, static_cast<std::uint32_t>(i));
        const double cycle = std::floor(turn), f = turn - cycle;
        const auto key = static_cast<std::uint32_t>(static_cast<long long>(cycle) * 16 + i);
        const double angle = 2 * kPi * hash01(11, key) + 1.6 * f;
        const double away = (10 + 12 * hash01(13, key)) * (1 - f) * (1 - f);
        glow(c, cx + away * std::cos(angle), cy + away * 0.7 * std::sin(angle), 0.9, 0.75 * f * (0.4 + 0.6 * level), 0.6);
    }
}

// @orig none: port addition (the rail gun)
V3 point(const World::Point& p) {
    return {static_cast<double>(p.x), static_cast<double>(p.y), static_cast<double>(p.z)};
}

// A light of the rail gun's blue at `at`.
// @orig none: port addition (the rail gun)
PointLight blue_light(const V3& at, double strength, double radius, ObjId shooter) {
    PointLight l;
    l.pos = {static_cast<float>(at.x * 2), static_cast<float>(at.y * 2), static_cast<float>(at.z * kLightZScale)};
    const auto k = static_cast<float>(strength);
    l.color = Vec3{0.30f * k, 0.58f * k, 1.0f * k};
    l.radius = static_cast<float>(radius);
    l.owner = shooter;
    return l;
}

}  // namespace

// @orig none: port addition (the rail gun)
void RailBeams::add(const World::Point& from, const World::Point& to, const std::vector<World::Point>& flashes) {
    Beam beam;
    beam.from = point(from);
    beam.to = point(to);
    for (const World::Point& p : flashes) beam.flashes.push_back(point(p));
    beam.seed = next_seed_ += 16;
    beams_.push_back(std::move(beam));
}

// @orig none: port addition (the rail gun)
void RailBeams::advance(double dt) {
    time_ += dt;
    for (Beam& b : beams_) b.age += dt;
    std::erase_if(beams_, [](const Beam& b) { return b.age >= kHelixLife; });
}

// @orig none: port addition (the rail gun)
void RailBeams::clear() {
    beams_.clear();
    charge_.reset();
}

// @orig none: port addition (the rail gun)
void RailBeams::draw(std::uint32_t* argb, int width, int height, int view_left, int view_top,
                     const std::uint8_t* world_layer, const std::uint8_t* final_layer) const {
    if (!argb) return;
    const Canvas c{argb, width, height, view_left, view_top, world_layer, final_layer};
    // The picture behind first, then the lights over it.
    for (const Beam& b : beams_) distort_beam(c, b);
    if (charge_) distort_charge(c, *charge_, time_);
    for (const Beam& b : beams_) {
        draw_core(c, b);
        draw_helix(c, b);
        draw_flashes(c, b);
    }
    if (charge_) draw_charge(c, *charge_, time_);
}

// @orig none: port addition (the rail gun)
std::vector<PointLight> RailBeams::lights(ObjId shooter) const {
    std::vector<PointLight> out;
    if (charge_ && charge_->level > 0.05)
        out.push_back(blue_light(charge_->at, 1.1 * charge_->level, 160 + 200 * charge_->level, shooter));
    for (const Beam& b : beams_) {
        const double strength = 2.0 * std::exp(-b.age / 0.20);
        if (strength < 0.03) continue;
        // A few lights along it: enough for the line to show on the floor.
        constexpr double kApart = 170;  // usecode units
        const double dx = b.to.x - b.from.x, dy = b.to.y - b.from.y;
        const int n = std::clamp(static_cast<int>(std::hypot(dx, dy) / kApart) + 1, 2, 7);
        for (int i = 0; i < n; ++i) {
            const double k = std::min(i * kApart / std::max(1.0, std::hypot(dx, dy)), 1.0);
            out.push_back(blue_light({b.from.x + dx * k, b.from.y + dy * k, b.from.z + (b.to.z - b.from.z) * k},
                                     strength, 480, shooter));
        }
    }
    return out;
}

}  // namespace crusader
