#include "engine/world/gun_model.hpp"

#include "engine/world/christmas_rockets.hpp"

#include <algorithm>
#include <cmath>

namespace crusader::gun_model {

// @orig none: port addition (the minigun)
V3 unit(V3 a) {
    const double n = std::sqrt(dot(a, a));
    return n > 0 ? a * (1 / n) : a;
}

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

// @orig none: port addition (the rail gun)
Prim prism(std::vector<std::pair<double, double>> outline, double s0, double s1, Material m, double bevel) {
    Prim p;
    p.kind = Prim::kPrism;
    // Counter-clockwise, so that its edges' normals point outwards.
    double area = 0;
    for (std::size_t i = 0; i < outline.size(); ++i) {
        const auto& [a0, u0] = outline[i];
        const auto& [a1, u1] = outline[(i + 1) % outline.size()];
        area += a0 * u1 - a1 * u0;
    }
    if (area < 0) std::reverse(outline.begin(), outline.end());
    p.outline = std::move(outline);
    p.lo.z = s0;
    p.hi.z = s1;
    p.material = m;
    p.bevel = bevel;
    return p;
}

namespace {

// Calls `f` as sample does, for an extruded outline.
// @orig none: port addition (the rail gun)
template <typename F>
void sample_prism(const Prim& p, double step, F&& f) {
    struct Edge {
        double a, u, da, du, length;  // from (a, u), along the unit (da, du)
    };
    std::vector<Edge> edges;
    double a0 = 1e9, a1 = -1e9, u0 = 1e9, u1 = -1e9;
    for (std::size_t i = 0; i < p.outline.size(); ++i) {
        const auto& [a, u] = p.outline[i];
        const auto& [b, v] = p.outline[(i + 1) % p.outline.size()];
        a0 = std::min(a0, a), a1 = std::max(a1, a), u0 = std::min(u0, u), u1 = std::max(u1, u);
        const double length = std::hypot(b - a, v - u);
        if (length > 1e-9) edges.push_back({a, u, (b - a) / length, (v - u) / length, length});
    }
    // The sides, square to the edges: outwards is to their right.
    for (const Edge& e : edges) {
        for (double t = 0; t <= e.length + 1e-9; t += step)
            for (double s = p.lo.z; s <= p.hi.z + 1e-9; s += step)
                f(V3{e.a + e.da * t, e.u + e.du * t, s}, V3{e.du, -e.da, 0}, p.material);
    }
    // The two faces.
    for (double a = a0; a <= a1 + 1e-9; a += step) {
        for (double u = u0; u <= u1 + 1e-9; u += step) {
            bool inside = false;
            double nearest = 1e9, na = 0, nu = 0;
            for (const Edge& e : edges) {
                const double v = e.u + e.du * e.length;
                if ((e.u > u) != (v > u) && a < e.a + (u - e.u) / e.du * e.da) inside = !inside;
                const double t = std::clamp((a - e.a) * e.da + (u - e.u) * e.du, 0.0, e.length);
                const double d = std::hypot(a - e.a - e.da * t, u - e.u - e.du * t);
                if (d < nearest) nearest = d, na = e.du, nu = -e.da;
            }
            if (!inside) continue;
            const double tilt = nearest < p.bevel ? 0.9 : 0;
            f(V3{a, u, p.lo.z}, V3{na * tilt, nu * tilt, -1}, p.material);
            f(V3{a, u, p.hi.z}, V3{na * tilt, nu * tilt, 1}, p.material);
        }
    }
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
    if (p.kind == Prim::kPrism) {
        sample_prism(p, step, f);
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

}  // namespace

// @orig none: port addition (the minigun)
Image render(const std::vector<Prim>& model, const Placement& at, const View& view, bool item, const Palette& palette,
             const V3* pin, const Glow& glow) {
    // A gun in the hands (`pin`) is small and drawn many times: a smaller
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
            if (glow.level <= 0 || m.heats <= 0) return;
            Colour hot;
            double mix = 0, sheen = 0;
            if (glow.charge) {
                // The rail gun's charge: from a deep blue to a white one.
                const double t = glow.level * m.heats;
                hot = {30 + 150 * t * t, 70 + 170 * t, 170 + 85 * t};
                mix = std::min(1.0, 0.35 + 0.75 * t);
            } else {
                // The heat: the barrels' front glows (the rotor's end of them
                // keeps cooler), lit by itself.
                const double t =
                    glow.level * m.heats * std::clamp((q.x - glow.rear) / (glow.front - glow.rear), 0.0, 1.0);
                if (t <= 0) return;
                hot = {110 + 145 * t, 28 + 120 * t * std::sqrt(t), 8 + 40 * t * t * t};
                mix = std::min(1.0, 0.25 + 0.95 * t);
                sheen = highlight * 0.3 * mix;
            }
            colour[i] = {colour[i].r * (1 - mix) + hot.r * mix + sheen,
                         colour[i].g * (1 - mix) + hot.g * mix + sheen, colour[i].b * (1 - mix) + hot.b * mix};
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
    Image out;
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

}  // namespace crusader::gun_model
