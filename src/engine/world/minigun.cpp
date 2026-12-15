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

constexpr double kPi = 3.14159265358979323846;

struct V3 {
    double x = 0, y = 0, z = 0;
};
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator*(V3 a, double k) { return {a.x * k, a.y * k, a.z * k}; }
double dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 unit(V3 a) {
    const double n = std::sqrt(dot(a, a));
    return n > 0 ? a * (1 / n) : a;
}

struct Colour {
    double r = 0, g = 0, b = 0;
};

struct Material {
    Colour colour;
    double shine = 0.3;  // strength of the highlight
    double heats = 0;    // how much it glows with the barrels' heat (0..1)
};

// The model, in its own axes: a along the barrels (towards the muzzle), u up,
// s to its right.
struct Prim {
    enum Kind { kCylinder, kBox } kind = kBox;
    // Cylinder: from `from`, `length` along `dir` (a unit vector), radius r;
    // its two ends drawn with `cap`.
    V3 from, dir;
    double length = 0, radius = 0;
    Material cap;
    // Box: from lo to hi.
    V3 lo, hi;
    Material material;
};

// @orig none: port addition (the minigun)
Prim cylinder_a(double a0, double a1, double u, double s, double radius, Material m, Material cap) {
    Prim p;
    p.kind = Prim::kCylinder;
    p.from = {a0, u, s};
    p.dir = {1, 0, 0};
    p.length = a1 - a0;
    p.radius = radius;
    p.material = m;
    p.cap = cap;
    return p;
}

// @orig none: port addition (the minigun)
Prim cylinder(V3 from, V3 dir, double length, double radius, Material m, Material cap) {
    Prim p;
    p.kind = Prim::kCylinder;
    p.from = from;
    p.dir = unit(dir);
    p.length = length;
    p.radius = radius;
    p.material = m;
    p.cap = cap;
    return p;
}

// @orig none: port addition (the minigun)
Prim box(V3 lo, V3 hi, Material m) {
    Prim p;
    p.kind = Prim::kBox;
    p.lo = lo;
    p.hi = hi;
    p.material = m;
    return p;
}

// Calls `f(point, normal, material)` for points on the surface of `p`, about
// `step` apart.
// @orig none: port addition (the minigun)
template <typename F>
void sample(const Prim& p, double step, F&& f) {
    if (p.kind == Prim::kBox) {
        const V3 lo = p.lo, hi = p.hi;
        const auto face = [&](int axis, double at, double sign) {
            const int u = (axis + 1) % 3, v = (axis + 2) % 3;
            const double l[3] = {lo.x, lo.y, lo.z}, h[3] = {hi.x, hi.y, hi.z};
            for (double a = l[u]; a <= h[u] + 1e-9; a += step) {
                for (double b = l[v]; b <= h[v] + 1e-9; b += step) {
                    double c[3];
                    c[axis] = at;
                    c[u] = a;
                    c[v] = b;
                    double n[3] = {0, 0, 0};
                    n[axis] = sign;
                    f(V3{c[0], c[1], c[2]}, V3{n[0], n[1], n[2]}, p.material);
                }
            }
        };
        face(0, lo.x, -1), face(0, hi.x, 1);
        face(1, lo.y, -1), face(1, hi.y, 1);
        face(2, lo.z, -1), face(2, hi.z, 1);
        return;
    }
    // Two unit vectors square to the axis.
    const V3 d = p.dir;
    const V3 other = std::abs(d.x) < 0.9 ? V3{1, 0, 0} : V3{0, 1, 0};
    V3 e1 = unit(other - d * dot(other, d));
    const V3 e2{d.y * e1.z - d.z * e1.y, d.z * e1.x - d.x * e1.z, d.x * e1.y - d.y * e1.x};
    const int around = std::max(8, static_cast<int>(2 * kPi * p.radius / step));
    for (double t = 0; t <= p.length + 1e-9; t += step) {
        for (int k = 0; k < around; ++k) {
            const double th = 2 * kPi * k / around;
            const V3 n = e1 * std::cos(th) + e2 * std::sin(th);
            f(p.from + d * t + n * p.radius, n, p.material);
        }
    }
    for (double r = 0; r <= p.radius + 1e-9; r += step) {
        const int n = std::max(1, static_cast<int>(2 * kPi * r / step));
        for (int k = 0; k < n; ++k) {
            const double th = 2 * kPi * k / n;
            const V3 off = (e1 * std::cos(th) + e2 * std::sin(th)) * r;
            f(p.from + off, d * -1, p.cap);
            f(p.from + d * p.length + off, d, p.cap);
        }
    }
}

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

// Where the model goes: its axes (a, u, s) in the world's, and the scale.
struct Placement {
    V3 a, u, s;
    double scale = 1;
};

// A view: screen x and y along two axes, the viewer along a third, the light.
struct View {
    V3 sx, sy, toward_viewer, light;
};

// The isometric view of the world (2:1): x and y go down to the right and to
// the left, z up; the light comes from the top left.
const View kIsometric{{0.7071, -0.7071, 0}, {0.3536, 0.3536, -0.8660}, {0.6124, 0.6124, 0.5},
                      {-0.22, 0.65, 0.72}};
// The carry's view: the world's own projection (render.cpp's
// project_x = (x - y) >> 2, project_y = ((x + y) >> 3) - z) in true
// proportions -- a footpad unit is 32 world units across and 8 high
// (render.hpp), so a z unit is as long as 4 across: screen right along
// (1, -1, 0), screen down along (1, 1, -2) / 2, both 1 / sqrt 8 of a pixel a
// unit. Its ground directions show as the world's (the floor's 2:1), unlike
// a view that would flatten the floor; the viewer is along (1, 1, 1), which
// that projection sends to a point.
const View kCarryView{{0.7071, -0.7071, 0}, {0.3536, 0.3536, -0.7071}, {0.5774, 0.5774, 0.5774},
                      {-0.22, 0.65, 0.72}};
// The icons: the right side of the weapon, its muzzle to the right.
const View kSide{{1, 0, 0}, {0, 0, -1}, {0, 1, 0}, {-0.45, 0.55, 0.7}};

// Renders `model`; world items have their anchor at the corner of their box
// nearest to the viewer at the bottom, icons in their middle, and with `pin`
// (a point of the model) the anchor is there.
// @orig none: port addition (the minigun)
// `glow` (0..1): the barrels' heat, which makes their front shine by itself
// (from a dull red to a bright orange).
MinigunArt::Image render(const std::vector<Prim>& model, const Placement& at, const View& view, bool item,
                         const Palette& palette, const V3* pin = nullptr, double glow = 0) {
    // The minigun in the hands (`pin`) is small and drawn many times: a smaller
    // canvas, and samples less close (still several a pixel).
    const int kSize = pin ? 128 : 256, kOrigin = kSize / 2;
    const double step = (pin ? 0.35 : 0.22) / at.scale;
    const auto place = [&](V3 p) { return (at.a * p.x + at.u * p.y + at.s * p.z) * at.scale; };
    const auto turn = [&](V3 n) { return at.a * n.x + at.u * n.y + at.s * n.z; };
    // The box of the placed model: the anchor of a world item.
    V3 lo{1e9, 1e9, 1e9}, hi{-1e9, -1e9, -1e9};
    for (const Prim& p : pin ? std::vector<Prim>{} : model) {
        sample(p, step * 2, [&](V3 q, V3, const Material&) {
            const V3 w = place(q);
            lo = {std::min(lo.x, w.x), std::min(lo.y, w.y), std::min(lo.z, w.z)};
            hi = {std::max(hi.x, w.x), std::max(hi.y, w.y), std::max(hi.z, w.z)};
        });
    }
    const V3 shift = pin ? place(*pin) * -1 : item ? V3{-hi.x, -hi.y, -lo.z} : (lo + hi) * -0.5;
    const V3 light = unit(view.light);
    const V3 half = unit(light + view.toward_viewer);
    std::vector<double> depth(kSize * kSize, -1e18);
    std::vector<Colour> colour(kSize * kSize);
    for (const Prim& p : model) {
        sample(p, step, [&](V3 q, V3 n, const Material& m) {
            const V3 w = place(q) + shift;
            const V3 normal = unit(turn(n));
            if (dot(normal, view.toward_viewer) < -0.05) return;
            const int px = static_cast<int>(std::floor(dot(w, view.sx))) + kOrigin;
            const int py = static_cast<int>(std::floor(dot(w, view.sy))) + kOrigin;
            if (px < 0 || py < 0 || px >= kSize || py >= kSize) return;
            const double d = dot(w, view.toward_viewer);
            const std::size_t i = static_cast<std::size_t>(py) * kSize + px;
            if (d <= depth[i]) return;
            depth[i] = d;
            const double diffuse = std::max(0.0, dot(normal, light));
            const double h = std::max(0.0, dot(normal, half)), h2 = h * h, h4 = h2 * h2, h8 = h4 * h4;
            const double highlight = m.shine * h8 * h8 * h2 * 150;  // to the 18th
            const double k = 0.36 + 0.78 * diffuse;
            colour[i] = {m.colour.r * k + highlight, m.colour.g * k + highlight, m.colour.b * k + highlight};
            // The heat: the barrels' front glows (the rotor's end of them
            // keeps cooler), lit by itself.
            if (glow > 0 && m.heats > 0) {
                const double t = glow * m.heats * std::clamp((q.x - kGlowRear) / (kGlowFront - kGlowRear), 0.0, 1.0);
                if (t > 0) {
                    const Colour hot{110 + 145 * t, 28 + 120 * t * std::sqrt(t), 8 + 40 * t * t * t};
                    const double mix = std::min(1.0, 0.25 + 0.95 * t);
                    colour[i] = {colour[i].r * (1 - mix) + hot.r * mix + highlight * 0.3 * mix,
                                 colour[i].g * (1 - mix) + hot.g * mix + highlight * 0.3 * mix,
                                 colour[i].b * (1 - mix) + hot.b * mix};
                }
            }
        });
    }
    // The outline: a pixel on the edge, or in front of a much deeper one, darker.
    const auto set = [&](int x, int y) {
        return x >= 0 && y >= 0 && x < kSize && y < kSize && depth[static_cast<std::size_t>(y) * kSize + x] > -1e17;
    };
    int x0 = kSize, y0 = kSize, x1 = -1, y1 = -1;
    std::vector<Colour> shaded = colour;
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            if (!set(x, y)) continue;
            x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x), y1 = std::max(y1, y);
            const std::size_t i = static_cast<std::size_t>(y) * kSize + x;
            double k = 1;
            const int dx[] = {1, -1, 0, 0}, dy[] = {0, 0, 1, -1};
            for (int j = 0; j < 4; ++j) {
                const int nx = x + dx[j], ny = y + dy[j];
                if (!set(nx, ny)) k = std::min(k, 0.5);
                else if (depth[static_cast<std::size_t>(ny) * kSize + nx] < depth[i] - 4) k = std::min(k, 0.72);
            }
            shaded[i] = {colour[i].r * k, colour[i].g * k, colour[i].b * k};
        }
    }
    MinigunArt::Image out;
    if (x1 < 0) return out;
    out.width = x1 - x0 + 1;
    out.height = y1 - y0 + 1;
    if (item || pin) {
        out.xoff = kOrigin - x0;
        out.yoff = kOrigin - y0;
    } else {
        out.xoff = out.width / 2;
        out.yoff = out.height / 2;
    }
    out.pixels.assign(static_cast<std::size_t>(out.width) * out.height, -1);
    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            if (!set(x, y)) continue;
            const Colour& c = shaded[static_cast<std::size_t>(y) * kSize + x];
            out.pixels[static_cast<std::size_t>(y - y0) * out.width + (x - x0)] = christmas_nearest_colour(
                palette, std::clamp(c.r, 0.0, 255.0), std::clamp(c.g, 0.0, 255.0), std::clamp(c.b, 0.0, 255.0));
        }
    }
    return out;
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

// The gun of a frame of the big guns' overlay, as it shows: the middle of its
// pixels (from the frame's anchor), the axis they spread along, their length
// along it and how much longer than wide they are (0: round, 1: a line).
// The muzzle flash of the shooting frames (yellow, orange, a dark red rim) is
// left out; not the smoke, grey as the gun: its rear end (`rear`, as `front`
// along the axis from the middle) is the one to go by.
struct DrawnGun {
    double cx = 0, cy = 0, ex = 1, ey = 0, front = 0, rear = 0, length = 0, elongation = 0;
    bool empty = true;
};

// @orig none: port addition (the minigun)
bool flash_colour(const Rgb& c) {
    return (c.r >= 90 && c.b * 3 <= c.r && c.g * 5 >= c.r) || (c.r > 240 && c.g > 240);
}

// Its dark red rim, when it touches the flash.
// @orig none: port addition (the minigun)
bool flash_rim_colour(const Rgb& c) { return c.r >= 30 && c.b * 2 <= c.r && c.g <= c.r; }

// @orig none: port addition (the minigun)
DrawnGun measure_gun(const ShapeFrame& frame, const Palette& palette) {
    DrawnGun g;
    double n = 0, sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0;
    // The flash: its colours, and the rim's that touch them.
    const int w = frame.width, h = frame.height;
    std::vector<int> colour(static_cast<std::size_t>(std::max(0, w * h)), -1);
    std::vector<char> flash(colour.size(), 0);
    std::vector<int> todo;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const int c = frame.pixel(x, y);
            const std::size_t i = static_cast<std::size_t>(y * w + x);
            colour[i] = c;
            if (c >= 0 && flash_colour(palette.colors[static_cast<std::size_t>(c)])) {
                flash[i] = 1;
                todo.push_back(y * w + x);
            }
        }
    }
    while (!todo.empty()) {
        const int i = todo.back();
        todo.pop_back();
        const int x = i % w, y = i / w;
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                const int nx = x + dx, ny = y + dy;
                if (nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
                const std::size_t j = static_cast<std::size_t>(ny * w + nx);
                if (flash[j] || colour[j] < 0 || !flash_rim_colour(palette.colors[static_cast<std::size_t>(colour[j])]))
                    continue;
                flash[j] = 1;
                todo.push_back(ny * w + nx);
            }
        }
    }
    const auto gun_pixel = [&](int x, int y) {
        const std::size_t i = static_cast<std::size_t>(y * w + x);
        return colour[i] >= 0 && !flash[i];
    };
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const int c = colour[static_cast<std::size_t>(y * w + x)];
            if (c < 0) continue;
            if (!gun_pixel(x, y)) continue;
            const double px = x - frame.xoff, py = y - frame.yoff;
            n += 1, sx += px, sy += py, sxx += px * px, syy += py * py, sxy += px * py;
        }
    }
    if (n < 1) return g;
    g.empty = false;
    g.cx = sx / n, g.cy = sy / n;
    const double cxx = sxx / n - g.cx * g.cx, cyy = syy / n - g.cy * g.cy, cxy = sxy / n - g.cx * g.cy;
    const double angle = 0.5 * std::atan2(2 * cxy, cxx - cyy);
    g.ex = std::cos(angle), g.ey = std::sin(angle);
    const double mid = (cxx + cyy) / 2, spread = std::sqrt(std::max(0.0, (cxx - cyy) * (cxx - cyy) / 4 + cxy * cxy));
    const double l1 = mid + spread, l2 = mid - spread;
    g.elongation = l1 > 1e-9 ? std::clamp(1 - l2 / l1, 0.0, 1.0) : 0;
    double lo = 1e9, hi = -1e9;
    for (int y = 0; y < frame.height; ++y) {
        for (int x = 0; x < frame.width; ++x) {
            if (!gun_pixel(x, y)) continue;
            const double t = (x - frame.xoff - g.cx) * g.ex + (y - frame.yoff - g.cy) * g.ey;
            lo = std::min(lo, t), hi = std::max(hi, t);
        }
    }
    g.length = hi - lo + 1;
    g.front = hi;
    g.rear = lo;
    // The axis towards the muzzle is decided by the caller.
    if (g.ex < 0 || (g.ex == 0 && g.ey < 0)) g.ex = -g.ex, g.ey = -g.ey, g.front = -lo, g.rear = -hi;
    return g;
}

// The model's length (from its rear cap to its muzzles), the length of the
// minigun in the hands for the big gun's longest (kHeldLength times), and
// where the Silencer's rear hand holds the big gun: kGripBack of its length
// behind its muzzle.
constexpr double kModelLength = 51.5;
constexpr double kHeldLength = 0.9;
constexpr double kGripBack = 0.6;
// The carry: the hand at the carrying handle, the big gun under the forearm
// at his hip, as a heavy gun is carried -- not held out by its grip as a
// pistol. The place of the big gun's hand is that of the drum under the
// handle (the middle of the handle's foot), not of its bar: held by the bar,
// the gun hung a handle lower than the big gun, down to his knees kneeling.
const V3 kCarryPin{5, 5.5, 0};
// The carry's pitch: the muzzle a little down, as a heavy gun is held.
constexpr double kCarryPitch = -4 * kPi / 180;
// The renders' yaws: steps of 2.5 degrees.
constexpr double kYawStep = 2 * kPi / MinigunArt::kYawSteps;
// The combat stances the carry follows, standing and kneeling: 4 and 0x2E as
// a big gun remaps them (remap_action, 1130:2105), the numbers WPNOVLAY.DAT
// knows them by -- the overlay has no entry for 4 or 0x2E themselves.
constexpr int kBigGunStance = 0x25, kBigGunKneeling = 0x2F;

// The world's direction of facing `dir` (kDirectionDx/Dy, which are not 22.5
// degrees apart: direction 1 is (1, -2)), clockwise from -y, in radians.
// @orig none: port addition (the minigun)
double direction_yaw(int dir) {
    dir &= 15;
    return std::atan2(double(kDirectionDx[dir]), double(-kDirectionDy[dir]));
}

// The yaw of a facing 0..16 (the voxel Silencer's heading turns smoothly):
// between those of the two directions, in 0..2 pi.
// @orig none: port addition (the minigun)
double facing_yaw(float facing) {
    const int i = static_cast<int>(std::floor(facing));
    const double t = facing - i;
    const double a = direction_yaw(i);
    double b = direction_yaw(i + 1);
    if (b < a) b += 2 * kPi;
    const double y = std::fmod(a + (b - a) * t + 2 * kPi, 2 * kPi);
    return y;
}

// The carried gun's axis towards the muzzle at `yaw`.
// @orig none: port addition (the minigun)
V3 carry_axis(double yaw) {
    return {std::cos(kCarryPitch) * std::sin(yaw), -std::cos(kCarryPitch) * std::cos(yaw), std::sin(kCarryPitch)};
}

// Held at his right hip: on the far side when that is away from the viewer
// (facing up or left on the screen), where his body hides most of it.
// @orig none: port addition (the minigun)
bool carry_hidden(double yaw) {
    const V3 forward{std::sin(yaw), -std::cos(yaw), 0};
    const V3 right{std::cos(yaw), std::sin(yaw), 0};
    return dot(right * 0.35 + forward * 0.5, kCarryView.toward_viewer) < -0.05;
}

}  // namespace

// @orig none: port addition (the minigun)
bool MinigunArt::install_carry(ShapeCache& shapes, const WeaponOverlay& overlay, const AnimDat& anims,
                               const Palette& palette) {
    if (!carry_.empty()) return true;
    const Shape* big = shapes.get(minigun::kBigGunOverlay);
    if (!big || big->frames().empty()) return false;
    const std::size_t count = big->frames().size();
    // The minigun's length: the big gun's longest on the screen (the 90th
    // percentile of the frames showing a long gun).
    std::vector<double> lengths;
    for (const ShapeFrame& frame : big->frames()) {
        const DrawnGun g = measure_gun(frame, palette);
        if (!g.empty && g.elongation > 0.75) lengths.push_back(g.length);
    }
    double longest = 30;
    if (!lengths.empty()) {
        std::sort(lengths.begin(), lengths.end());
        longest = lengths[lengths.size() * 9 / 10];
    }
    held_scale_ = kHeldLength * longest / kModelLength;
    held_palette_ = palette;
    carry_drawn_.assign(static_cast<std::size_t>(minigun::kRollPhases * (minigun::kGlowLevels + 1) * kYawSteps),
                        Drawn{});
    // The hand's place in a frame of the big gun shown in direction `dir`,
    // from the frame's anchor: the gun's rear end (its pixels furthest from
    // the muzzle along the direction on the screen; the muzzle flash left
    // out), the rear hand a little ahead of it. Facing away, the big gun's
    // frames show little more than that rear end, at his hip: his body hides
    // the rest.
    std::map<std::pair<std::size_t, int>, std::optional<std::array<double, 2>>> hands;
    const auto hand_of = [&](std::size_t f, int dir) -> std::optional<std::array<double, 2>> {
        const auto key = std::make_pair(f, dir);
        if (const auto it = hands.find(key); it != hands.end()) return it->second;
        const double yaw = direction_yaw(dir);
        const V3 forward{std::sin(yaw), -std::cos(yaw), 0};
        const double fx = dot(forward, kCarryView.sx), fy = dot(forward, kCarryView.sy);
        const double shown = std::max(std::hypot(fx, fy), 1e-9), sx = fx / shown, sy = fy / shown;
        const ShapeFrame& frame = big->frames()[f];
        double rear = 1e18;
        for (int pass = 0; pass < 2; ++pass) {
            double n = 0, x = 0, y = 0;
            for (int py = 0; py < frame.height; ++py) {
                for (int px = 0; px < frame.width; ++px) {
                    const int c = frame.pixel(px, py);
                    if (c < 0) continue;
                    const Rgb& rgb = palette.colors[static_cast<std::size_t>(c)];
                    if (flash_colour(rgb) || flash_rim_colour(rgb)) continue;
                    const double ax = px - frame.xoff, ay = py - frame.yoff, along = ax * sx + ay * sy;
                    if (pass == 0) rear = std::min(rear, along);
                    else if (along <= rear + 1.5) n += 1, x += ax, y += ay;
                }
            }
            if (pass == 1 && n > 0) {
                const double ahead = (1 - kGripBack) * longest * shown;
                return hands[key] = std::array<double, 2>{x / n + sx * ahead, y / n + sy * ahead};
            }
            if (rear > 1e17) break;
        }
        return hands[key] = std::nullopt;
    };
    // The hand's place per direction: that of the combat stance (the pose
    // the carry shows most, and the one shown while the barrels wind up);
    // a direction it does not show takes the average of all the actions
    // showing it, else its nearest neighbour's. The same in every action, so
    // the carry does not move with the action's frames. Kneeling, that of
    // the kneeling stance, else standing's.
    std::array<CarryDir, 16> stand{}, any{}, kneel{};
    for (int action = 0; action < 256; ++action) {
        const AnimAction* header = overlay.has(static_cast<std::uint16_t>(action))
                                       ? anims.action(1, static_cast<std::uint16_t>(action))
                                       : nullptr;
        if (!header) continue;
        const int step = header->sixteen_directions() ? 1 : 2;
        for (int dir = 0; dir < 16; dir += step) {
            for (std::size_t i = 0; i < header->frame_count(); ++i) {
                const auto piece = overlay.piece(minigun::kWeaponTemplate, static_cast<std::uint16_t>(action), *header,
                                                 dir, static_cast<int>(i));
                if (!piece || piece->shape != minigun::kBigGunOverlay || piece->frame >= count) continue;
                const auto hand = hand_of(piece->frame, dir);
                if (!hand) continue;
                // From the frame's anchor to the actor's.
                const double hx = (*hand)[0] + piece->dx, hy = (*hand)[1] + piece->dy;
                CarryDir* pose = action == kBigGunStance     ? &stand[static_cast<std::size_t>(dir)]
                                 : action == kBigGunKneeling ? &kneel[static_cast<std::size_t>(dir)]
                                                             : nullptr;
                for (CarryDir* c : {pose == &kneel[static_cast<std::size_t>(dir)] ? nullptr : &any[static_cast<std::size_t>(dir)], pose}) {
                    if (!c) continue;
                    c->x += hx, c->y += hy, ++c->votes;
                }
            }
        }
    }
    // The averages, a direction without any taking its nearest neighbour's;
    // empty when no direction has one.
    const auto places = [](const std::array<CarryDir, 16>& first, const std::array<CarryDir, 16>* then) {
        std::vector<CarryDir> out(16);
        for (std::size_t d = 0; d < 16; ++d) {
            const CarryDir& from = first[d].votes || !then ? first[d] : (*then)[d];
            if (from.votes) out[d] = {from.x / from.votes, from.y / from.votes, from.votes};
        }
        if (std::none_of(out.begin(), out.end(), [](const CarryDir& c) { return c.votes > 0; })) return std::vector<CarryDir>{};
        const std::vector<CarryDir> found = out;
        for (std::size_t d = 0; d < 16; ++d) {
            for (std::size_t k = 1; !found[d].votes && k <= 8; ++k) {
                const std::size_t a = (d + k) & 15, b = (d + 16 - k) & 15;
                if (found[a].votes || found[b].votes) {
                    out[d] = found[a].votes ? found[a] : found[b];
                    break;
                }
            }
        }
        return out;
    };
    carry_ = places(stand, &any);
    if (carry_.empty()) return false;
    kneel_ = places(kneel, nullptr);
    if (kneel_.empty()) kneel_ = carry_;
    return true;
}

// @orig none: port addition (the minigun)
MinigunArt::Carry MinigunArt::carry_at(float facing, bool kneeling) const {
    Carry c;
    if (carry_.empty()) return c;
    const std::vector<CarryDir>& places = kneeling && !kneel_.empty() ? kneel_ : carry_;
    const float f = std::fmod(std::fmod(facing, 16.0f) + 16.0f, 16.0f);
    const int i = static_cast<int>(f) & 15, j = (i + 1) & 15;
    const float t = f - std::floor(f);
    const double yaw = facing_yaw(f);
    c.yaw = static_cast<int>(std::lround(yaw / kYawStep)) % kYawSteps;
    if (c.yaw < 0) c.yaw += kYawSteps;
    const CarryDir& a = places[static_cast<std::size_t>(i)];
    const CarryDir& b = places[static_cast<std::size_t>(j)];
    c.x = static_cast<int>(std::lround(a.x * (1 - t) + b.x * t));
    c.y = static_cast<int>(std::lround(a.y * (1 - t) + b.y * t));
    c.behind = carry_hidden(yaw);
    const V3 axis = carry_axis(yaw);
    const double ax = dot(axis, kCarryView.sx), ay = dot(axis, kCarryView.sy), n = std::hypot(ax, ay);
    if (n > 1e-9) c.ax = ax / n, c.ay = ay / n;
    return c;
}

// @orig none: port addition (the minigun)
const ShapeFrame* MinigunArt::carry_frame(int yaw_steps, int glow, int roll) {
    if (carry_.empty()) return nullptr;
    glow = std::clamp(glow, 0, minigun::kGlowLevels);
    roll = ((roll % minigun::kRollPhases) + minigun::kRollPhases) % minigun::kRollPhases;
    const int yaw = ((yaw_steps % kYawSteps) + kYawSteps) % kYawSteps;
    Drawn& d = carry_drawn_[static_cast<std::size_t>((roll * (minigun::kGlowLevels + 1) + glow) * kYawSteps + yaw)];
    if (!d.drawn) {
        d.drawn = true;
        const V3 a = carry_axis(yaw * kYawStep);
        const V3 u = unit(V3{0, 0, 1} - a * a.z);
        const V3 s{u.y * a.z - u.z * a.y, u.z * a.x - u.x * a.z, u.x * a.y - u.y * a.x};
        // The six barrels look the same again after 60 degrees.
        static const std::array<std::vector<Prim>, minigun::kRollPhases> models = [] {
            std::array<std::vector<Prim>, minigun::kRollPhases> m;
            for (int r = 0; r < minigun::kRollPhases; ++r) m[static_cast<std::size_t>(r)] = minigun_model(r * kPi / 3 / minigun::kRollPhases, kCarryBeltDrop);
            return m;
        }();
        const std::vector<Prim>& model = models[static_cast<std::size_t>(roll)];
        const Image image = render(model, {a, u, s, held_scale_}, kCarryView, false, held_palette_, &kCarryPin,
                                   static_cast<double>(glow) / minigun::kGlowLevels);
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
              in_combat_stance(world_, npc);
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
