#include "engine/world/held_gun.hpp"

#include "engine/world/actor_anim.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>

namespace crusader {

using gun_model::dot;
using gun_model::kCarryView;
using gun_model::kPi;
using gun_model::V3;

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

// Where the Silencer's rear hand holds the big gun: this much of its length
// behind its muzzle.
constexpr double kGripBack = 0.6;
// The carry's pitch: the muzzle a little down, as a heavy gun is held.
constexpr double kCarryPitch = -4 * kPi / 180;
// The renders' yaws: steps of 2.5 degrees.
constexpr double kYawStep = 2 * kPi / HeldGun::kYawSteps;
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
bool HeldGun::install(ShapeCache& shapes, const WeaponOverlay& overlay, const AnimDat& anims, const Palette& palette) {
    if (!carry_.empty()) return true;
    const Shape* big = shapes.get(kBigGunOverlay);
    if (!big || big->frames().empty()) return false;
    const std::size_t count = big->frames().size();
    // The big gun's longest on the screen (the 90th
    // percentile of the frames showing a long gun).
    std::vector<double> lengths;
    for (const ShapeFrame& frame : big->frames()) {
        const DrawnGun g = measure_gun(frame, palette);
        if (!g.empty && g.elongation > 0.75) lengths.push_back(g.length);
    }
    if (!lengths.empty()) {
        std::sort(lengths.begin(), lengths.end());
        longest_ = lengths[lengths.size() * 9 / 10];
    }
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
                const double ahead = (1 - kGripBack) * longest_ * shown;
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
                const auto piece = overlay.piece(kBigGun, static_cast<std::uint16_t>(action), *header,
                                                 dir, static_cast<int>(i));
                if (!piece || piece->shape != kBigGunOverlay || piece->frame >= count) continue;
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
HeldGun::Carry HeldGun::carry_at(float facing, bool kneeling) const {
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
gun_model::Placement HeldGun::placement(int yaw_steps, double scale) {
    const V3 a = carry_axis(yaw_steps * kYawStep);
    const V3 u = gun_model::unit(V3{0, 0, 1} - a * a.z);
    const V3 s{u.y * a.z - u.z * a.y, u.z * a.x - u.x * a.z, u.x * a.y - u.y * a.x};
    return {a, u, s, scale};
}

}  // namespace crusader
