#include "engine/world/minigun.hpp"

#include "core/dtable.hpp"
#include "engine/audio/audio.hpp"
#include "engine/audio/minigun_sounds.hpp"
#include "engine/kernel.hpp"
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

// Gun metal: blue-grey steels, from the polished barrels to the dark grip.
const Material kSteel{{150, 156, 166}, 0.75, 1};
const Material kBore{{24, 25, 29}, 0.1, 1};
const Material kClamp{{108, 113, 123}, 0.55, 0.8};
const Material kRotor{{84, 89, 98}, 0.5};
const Material kGunmetal{{62, 67, 76}, 0.45};
const Material kBand{{96, 101, 112}, 0.7};
const Material kDark{{42, 45, 51}, 0.3};
const Material kGrip{{36, 38, 43}, 0.15};
// The belt's rounds, dull: a hint of brass in the grey.
const Material kBrass{{150, 140, 112}, 0.55};
const Material kCopper{{128, 116, 100}, 0.45};
const Material kOlive{{80, 90, 54}, 0.15};
const Material kOliveDark{{62, 70, 42}, 0.15};

// Along the barrels (the model's a): from where they start to glow to where
// they glow most.
constexpr double kGlowRear = 26, kGlowFront = 46;

// The MG-6: six barrels held by two clamps, the rotor, the motor's housing
// with a polished band, the carrying handle, the grip and the belt's feed on its
// right with rounds in it.
// @orig none: port addition (the minigun)
std::vector<Prim> minigun_model() {
    std::vector<Prim> m;
    for (int k = 0; k < 6; ++k) {
        const double th = kPi / 6 + k * kPi / 3;
        m.push_back(cylinder_a(22, 64, 3.1 * std::cos(th), 3.1 * std::sin(th), 1.15, kSteel, kBore));
    }
    m.push_back(cylinder_a(58, 61, 0, 0, 4.8, kClamp, kClamp));
    m.push_back(cylinder_a(40, 42.5, 0, 0, 4.8, kClamp, kClamp));
    m.push_back(cylinder_a(16, 22, 0, 0, 5.4, kRotor, kRotor));
    m.push_back(cylinder_a(-2, 16, 0, 0, 6.6, kGunmetal, kGunmetal));
    m.push_back(cylinder_a(10, 12.5, 0, 0, 6.75, kBand, kBand));
    m.push_back(cylinder_a(-6, -2, 0, 0, 5.2, kDark, kDark));
    m.push_back(box({0, 6, -0.9}, {2, 10, 0.9}, kDark));
    m.push_back(box({12, 6, -0.9}, {14, 10, 0.9}, kDark));
    m.push_back(box({-1, 9.5, -1.1}, {15, 11.5, 1.1}, kDark));
    m.push_back(box({-5, -14, -1.8}, {0, -5, 1.8}, kGrip));
    m.push_back(box({0, -8, -0.8}, {5, -7, 0.8}, kDark));
    // The feed: a chute on the right, the belt's rounds hanging out of it.
    m.push_back(box({1, -6.5, 4.5}, {13, -1, 8.5}, kDark));
    for (int k = 0; k < 6; ++k) {
        const double a = 2.2 + 2 * k;
        m.push_back(cylinder({a, -6.5, 6.8}, {0, -1, 0}, 4.2, 0.85, kBrass, kBrass));
        m.push_back(cylinder({a, -10.7, 6.8}, {0, -1, 0}, 1.0, 0.5, kCopper, kCopper));
    }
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
        return render(minigun_model(), {{0, -1, 0}, {1, 0, 0}, {0, 0, 1}, 0.88}, kIsometric, true, palette);
    case kWeaponIcon:
        return render(minigun_model(), {{1, 0, 0}, {0, 0, 1}, {0, 1, 0}, 0.8}, kSide, false, palette);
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
// minigun in the hands for the big gun's longest (kHeldLength times), and the
// point of the model at the Silencer's rear hand, kGripBack of the big gun's
// length behind its muzzle.
constexpr double kModelLength = 70;
constexpr double kHeldLength = 1.0;
constexpr double kGripBack = 0.6;
const V3 kHeldPin{-2.5, -8, 0};

}  // namespace

// @orig none: port addition (the minigun)
bool MinigunArt::install_held(ShapeCache& shapes, const WeaponOverlay& overlay, const AnimDat& anims,
                              const Palette& palette) {
    if (!held_.empty()) return true;
    const Shape* big = shapes.get(minigun::kBigGunOverlay);
    if (!big || big->frames().empty()) return false;
    const std::size_t count = big->frames().size();
    // The direction the Silencer faces in each frame: the one of most of the
    // actions' frames showing it. And where the muzzle is, from the frame's
    // anchor, when the action fires (its firing frame's muzzle offsets).
    std::vector<std::array<int, 16>> votes(count, std::array<int, 16>{});
    struct Muzzle {
        double x = 0, y = 0;
        bool known = false, firing = false;
    };
    std::vector<Muzzle> muzzles(count);
    for (int action = 0; action < 256; ++action) {
        const AnimAction* header = overlay.has(static_cast<std::uint16_t>(action))
                                       ? anims.action(1, static_cast<std::uint16_t>(action))
                                       : nullptr;
        if (!header) continue;
        const int step = header->sixteen_directions() ? 1 : 2;
        for (int dir = 0; dir < 16; dir += step) {
            std::optional<std::size_t> fires;
            int mx = 0, my = 0;
            for (std::size_t i = 0; i < header->frame_count() && !fires; ++i) {
                const AnimFrame* frame = header->frame(dir, i);
                if (!frame || !frame->fires_weapon()) continue;
                fires = i;
                // On the screen (render.cpp's projection), from the Silencer's anchor.
                const int x = frame->muzzle_a * 16, y = frame->muzzle_b * 16, z = frame->muzzle_z * 8;
                mx = (x - y) / 4, my = (x + y) / 8 - z;
            }
            for (std::size_t i = 0; i < header->frame_count(); ++i) {
                const auto piece = overlay.piece(minigun::kWeaponTemplate, static_cast<std::uint16_t>(action), *header,
                                                 dir, static_cast<int>(i));
                if (!piece || piece->shape != minigun::kBigGunOverlay || piece->frame >= count) continue;
                ++votes[piece->frame][static_cast<std::size_t>(dir)];
                Muzzle& m = muzzles[piece->frame];
                if (fires && (!m.known || (!m.firing && i == *fires)))
                    m = {double(mx - piece->dx), double(my - piece->dy), true, i == *fires};
            }
        }
    }
    std::vector<DrawnGun> guns(count);
    std::vector<double> lengths;
    for (std::size_t f = 0; f < count; ++f) {
        guns[f] = measure_gun(big->frames()[f], palette);
        if (!guns[f].empty && guns[f].elongation > 0.75) lengths.push_back(guns[f].length);
    }
    double longest = 30;
    if (!lengths.empty()) {
        std::sort(lengths.begin(), lengths.end());
        longest = lengths[lengths.size() * 9 / 10];
    }
    const double scale = kHeldLength * longest / kModelLength;
    const auto& view = kIsometric;
    held_.assign(count, Held{});
    constexpr double kDeg = kPi / 180;
    // The directions tried (turned from the facing, raised), in steps of 2.5
    // degrees, by yaw then pitch: their direction on the screen and length.
    constexpr int kTurns = 24, kPitches = 28;
    struct Shown {
        double x, y, length;
    };
    std::vector<Shown> shown_at(144 * (2 * kPitches + 1));
    for (int yaw = 0; yaw < 144; ++yaw) {
        for (int pitch = -kPitches; pitch <= kPitches; ++pitch) {
            const double y = yaw * 2.5 * kDeg, p = pitch * 2.5 * kDeg;
            const V3 d{std::cos(p) * std::sin(y), -std::cos(p) * std::cos(y), std::sin(p)};
            const double vx = dot(d, view.sx), vy = dot(d, view.sy), length = std::max(std::hypot(vx, vy), 1e-9);
            shown_at[static_cast<std::size_t>(yaw * (2 * kPitches + 1) + pitch + kPitches)] = {vx / length,
                                                                                               vy / length, length};
        }
    }
    const auto shown_of = [&](int yaw, int pitch) -> const Shown& {
        return shown_at[static_cast<std::size_t>(((yaw % 144 + 144) % 144) * (2 * kPitches + 1) + pitch + kPitches)];
    };
    for (std::size_t f = 0; f < count; ++f) {
        const auto& v = votes[f];
        const auto most = std::max_element(v.begin(), v.end());
        DrawnGun g = guns[f];
        if (*most == 0 || g.empty) continue;
        const int dir = static_cast<int>(most - v.begin());
        const double facing = dir * kPi / 8;
        const V3 forward{std::sin(facing), -std::cos(facing), 0};
        // The axis towards the muzzle: the side the Silencer faces.
        if (g.ex * dot(forward, view.sx) + g.ey * dot(forward, view.sy) < 0) {
            std::swap(g.front, g.rear);
            g.front = -g.front, g.rear = -g.rear;
            g.ex = -g.ex, g.ey = -g.ey;
        }
        const double seen = std::min(1.0, g.length / longest);
        // Held at his right hip: on the far side when that is away from the
        // viewer, where his body hides most of the big gun: what shows of it
        // does not tell its direction.
        const V3 right{std::cos(facing), std::sin(facing), 0};
        const bool behind = dot(right * 0.35 + forward * 0.5, view.toward_viewer) < -0.05;
        const double trust = behind ? 0 : g.elongation;
        // The gun's direction: close to the facing and level, turned so that
        // it shows along the frame's axis and about as long.
        int best_turn = 0, best_pitch = 0;
        double best = 1e18;
        for (int turn = -kTurns; turn <= kTurns; turn += 2) {
            for (int pitch = -kPitches; pitch <= kPitches; pitch += 2) {
                const Shown& s = shown_of(dir * 9 + turn, pitch);
                // The angle off the frame's axis, squared (2 (1 - cos)), in 0.25 radians.
                const double a2 = 2 * (1 - (s.x * g.ex + s.y * g.ey)) / (0.25 * 0.25);
                const double l = (s.length - seen) / 0.3, t = turn * 2.5 / 45, q = pitch * 2.5 / 35;
                const double score = trust * (a2 + 0.5 * l * l) + t * t + q * q;
                if (score < best) best = score, best_turn = turn, best_pitch = pitch;
            }
        }
        const int yaw_steps = ((dir * 9 + best_turn) % 144 + 144) % 144;
        // The rear hand: ahead of the big gun's rear end, or, hidden behind
        // him, behind its muzzle (where the shots leave).
        const Shown& s = shown_of(yaw_steps, best_pitch);
        const double length = longest * s.length;
        double hx = g.cx + g.ex * g.rear + s.x * (1 - kGripBack) * length;
        double hy = g.cy + g.ey * g.rear + s.y * (1 - kGripBack) * length;
        if (behind && muzzles[f].known)
            hx = muzzles[f].x - s.x * kGripBack * length, hy = muzzles[f].y - s.y * kGripBack * length;
        Held& h = held_[f];
        h.yaw = yaw_steps;
        h.pitch = best_pitch;
        h.x = static_cast<int>(std::lround(hx));
        h.y = static_cast<int>(std::lround(hy));
        h.behind = behind;
    }
    held_scale_ = scale;
    held_palette_ = palette;
    return true;
}

// @orig none: port addition (the minigun)
const ShapeFrame* MinigunArt::held_frame(std::uint16_t frame, int glow) {
    if (frame >= held_.size() || held_[frame].yaw < 0) return nullptr;
    Held& h = held_[frame];
    glow = std::clamp(glow, 0, minigun::kGlowLevels);
    Drawn& d = h.glowing[static_cast<std::size_t>(glow)];
    if (!d.drawn) {
        d.drawn = true;
        // Drawn once for each of its directions (several frames share them).
        auto it = turned_.find({h.yaw, h.pitch, glow});
        if (it == turned_.end()) {
            constexpr double kStep = 2.5 * kPi / 180;
            const double yaw = h.yaw * kStep, p = h.pitch * kStep;
            const V3 a{std::cos(p) * std::sin(yaw), -std::cos(p) * std::cos(yaw), std::sin(p)};
            const V3 u = unit(V3{0, 0, 1} - a * a.z);
            const V3 s{u.y * a.z - u.z * a.y, u.z * a.x - u.x * a.z, u.x * a.y - u.y * a.x};
            static const std::vector<Prim> model = minigun_model();
            it = turned_.emplace(std::array<int, 3>{h.yaw, h.pitch, glow},
                                 render(model, {a, u, s, held_scale_}, kIsometric, false, held_palette_, &kHeldPin,
                                        static_cast<double>(glow) / minigun::kGlowLevels))
                     .first;
        }
        // No flash: the minigun's shot frame fires nothing (MinigunFirer).
        const Image& image = it->second;
        if (image.width > 0)
            christmas_encode_frame(image.pixels, image.width, image.height, image.xoff - h.x, image.yoff - h.y,
                                   d.data, d.frame);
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
    if (speed_ == 0 && !held) {
        terminate();
        return;
    }
    firing_ = held && speed_ >= kFullSpeed && CombatControl::rounds(world_, npc) > 0 && in_combat_stance(world_, npc);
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
        case Motor::kTurning: motor_voice_ = voices.play_sample(sounds_->spin(), kMotorTag, volume, 0, true); break;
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
