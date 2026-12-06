#include "engine/world/debris_physics.hpp"

#include "engine/world/collision.hpp"
#include "engine/world/glass_debris.hpp"
#include "engine/world/projectile.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace crusader::debris {

namespace {

// Scenery a piece may lie on: drawn, on the map, not an NPC, a shot, a pile
// of glass or a see-through shape.
// @orig none: port-only debris
bool can_bear(const World& world, const Item& item) {
    if (is_npc_id(item.id) || item.parent != 0 || item.off_map || item.sprite_only) return false;
    if (item.flags & (kItemInvisible | kItemContained | kItemEthereal)) return false;
    if (item.shape == kProjectileShape || is_glass_pile(item.shape)) return false;
    const ShapeInfo* info = world.shape_info(item.shape);
    return info && !info->is(ShapeInfo::kEditor) && !info->is(ShapeInfo::kTranslucent) &&
           !info->is(ShapeInfo::kNpc);
}

// @orig none: port-only debris
bool inside_from(const Body& b, double x, double y, double z) {
    return b.from_x1 > b.from_x0 && x > b.from_x0 && x <= b.from_x1 && y > b.from_y0 && y <= b.from_y1 &&
           z >= b.from_z0 && z < b.from_z1;
}

// Something solid at (x, y, z), but in the box the piece was thrown out of.
// @orig none: port-only debris
bool solid_at(const World& world, const Body& b, double x, double y, double z) {
    if (z < 0) return true;
    if (inside_from(b, x, y, z)) return false;
    const World::Point p{static_cast<std::int32_t>(std::lround(x)), static_cast<std::int32_t>(std::lround(y)),
                         static_cast<std::int32_t>(std::lround(z))};
    return !box_free(world, 1, 1, 1, 1, p);
}

// The floor under the piece, at most 200 below it; false over nothing.
// @orig none: port-only debris
bool find_ground(const World& world, Body& b) {
    std::int32_t top = 0;
    const Item* floor = floor_under(world, b.x, b.y, b.z, 200, top);
    b.gx = b.x;
    b.gy = b.y;
    b.ground_known = floor != nullptr;
    if (floor) b.ground = top;
    return floor != nullptr;
}

}  // namespace

// @orig none: port-only debris
std::uint32_t mix(std::uint32_t v) {
    v += 0x9E3779B9u;
    v = (v ^ (v >> 16)) * 0x85EBCA6Bu;
    v = (v ^ (v >> 13)) * 0xC2B2AE35u;
    return v ^ (v >> 16);
}

// @orig none: port-only debris
Footprint footprint(const World& world, const Item& item) {
    const ShapeInfo* info = world.shape_info(item.shape);
    if (!info) return {};
    Footprint f{info->footpad_x * 16, info->footpad_y * 16, info->footpad_z * 8};
    if (item.flags & kItemFlipped) std::swap(f.w, f.d);
    return f;
}

// @orig none: port-only debris
const Item* floor_under(const World& world, double x, double y, double z, int below, std::int32_t& top) {
    const auto ix = static_cast<std::int32_t>(std::lround(x)), iy = static_cast<std::int32_t>(std::lround(y));
    const Item* floor = nullptr;
    for (ObjId id : world.rect_search(ix - 256, iy - 256, ix + 256, iy + 256)) {
        const Item* item = world.get(id);
        if (!item || !can_bear(world, *item)) continue;
        const Footprint f = footprint(world, *item);
        if (ix <= item->x - f.w || ix > item->x || iy <= item->y - f.d || iy > item->y) continue;
        const std::int32_t t = (item->z & 0xFF) + f.h;
        if (t > z + 4 || t < z - below) continue;
        if (!floor || t > top) {
            floor = item;
            top = t;
        }
    }
    return floor;
}

// @orig none: port-only debris
void launch(Body& b, double vx, double vy, double vz) {
    const double h = std::hypot(vx, vy);
    if (h > kMaxSpeed) {
        vx *= kMaxSpeed / h;
        vy *= kMaxSpeed / h;
    }
    b.vx = vx;
    b.vy = vy;
    b.vz = vz;
    b.resting = false;
    b.age = 0;
}

// @orig none: port-only debris
void step(const World& world, Body& p, const Material& m, const std::function<double()>& unit) {
    ++p.age;
    if (!p.ground_known || std::abs(p.x - p.gx) + std::abs(p.y - p.gy) > 6) {
        if (!find_ground(world, p)) {
            // Over nothing: it is lost below.
            p.ground = -1000;
            p.ground_known = true;
        }
    }
    const bool airborne = p.z > p.ground + 0.01 || p.vz > 0;
    if (airborne) {
        p.vz -= m.gravity;
        p.vx *= m.drag;
        p.vy *= m.drag;
        if (m.flutter > 0) {
            // Paper and leaves sway as they fall.
            p.vx += (unit() - 0.5) * m.flutter;
            p.vy += (unit() - 0.5) * m.flutter;
        }
        if (p.spin > 0 && p.age % p.spin == 0) p.mirrored = !p.mirrored;
    } else {
        // Sliding on the floor.
        const double v = std::hypot(p.vx, p.vy);
        const double left = std::max(0.0, v * m.slide_drag - m.slide_brake);
        if (left < 0.05) {
            p.vx = p.vy = 0;
            p.resting = true;
            return;
        }
        p.vx *= left / v;
        p.vy *= left / v;
    }
    const double nx = p.x + p.vx, ny = p.y + p.vy;
    const double nz = std::max(p.z + p.vz, static_cast<double>(p.ground));
    const double probe = std::max(nz, static_cast<double>(p.ground) + 2);
    // Something solid in the way: it bounces back off it.
    if (solid_at(world, p, nx, ny, probe)) {
        const bool block_x = solid_at(world, p, nx, p.y, probe), block_y = solid_at(world, p, p.x, ny, probe);
        if (block_x || !block_y) p.vx = -p.vx * 0.3;
        if (block_y || !block_x) p.vy = -p.vy * 0.3;
    } else {
        p.x = nx;
        p.y = ny;
    }
    if (p.z + p.vz <= p.ground && airborne) {
        // Down on the floor: a bounce, or it slides on.
        p.z = p.ground;
        if (p.vz < -1.0) {
            p.vz = -p.vz * m.bounce * (0.6 + 0.8 * unit());
            p.vx *= 0.6;
            p.vy *= 0.6;
            p.mirrored = !p.mirrored;
        } else {
            p.vz = 0;
        }
    } else {
        p.z = nz;
    }
    if (p.z < -200 || p.age > kMaxFlight) {
        p.z = std::max(p.z, static_cast<double>(p.ground));
        p.vx = p.vy = p.vz = 0;
        p.resting = true;
    }
}

// @orig none: port-only debris
void make_frame(Art& art, int w, int h, const std::vector<int>& grid, int ax, int ay) {
    art.data.clear();
    art.pixels = 0;
    // Uncompressed runs: (transparent, length, colours...) per line, and a
    // last transparent run to the width.
    std::vector<std::uint32_t> lines;
    for (int y = 0; y < h; ++y) {
        lines.push_back(static_cast<std::uint32_t>(art.data.size()));
        int x = 0;
        while (x < w) {
            int skip = 0;
            while (x + skip < w && grid[static_cast<std::size_t>(y) * w + x + skip] < 0) ++skip;
            art.data.push_back(static_cast<std::uint8_t>(skip));
            x += skip;
            if (x >= w) break;
            int len = 0;
            while (x + len < w && grid[static_cast<std::size_t>(y) * w + x + len] >= 0) ++len;
            art.data.push_back(static_cast<std::uint8_t>(len));
            for (int k = 0; k < len; ++k)
                art.data.push_back(static_cast<std::uint8_t>(grid[static_cast<std::size_t>(y) * w + x + k]));
            art.pixels += len;
            x += len;
            if (x >= w) art.data.push_back(0);
        }
    }
    art.frame.width = w;
    art.frame.height = h;
    art.frame.xoff = ax;
    art.frame.yoff = ay;
    art.frame.compressed = false;
    art.frame.rle = std::span<const std::uint8_t>(art.data);
    art.frame.lines = std::move(lines);
}

// @orig none: port-only debris
std::size_t cut_frame(const ShapeFrame& frame, std::uint16_t shape, std::uint16_t frame_no, std::uint32_t seed,
                      int cw, int ch, std::deque<Art>& out) {
    if (frame.width <= 0 || frame.height <= 0 || cw <= 0 || ch <= 0) return 0;
    struct Px {
        int x, y;
        std::uint8_t c;
    };
    std::vector<Px> px;
    for (int y = 0; y < frame.height; ++y)
        for (int x = 0; x < frame.width; ++x)
            if (const int c = frame.pixel(x, y); c >= 0) px.push_back({x, y, static_cast<std::uint8_t>(c)});
    if (px.empty()) return 0;
    const auto rnd = [&](int n) {
        seed = mix(seed);
        return static_cast<int>(seed % static_cast<std::uint32_t>(n));
    };
    // The pixels of each cell, and one of them a seed where it has 3 or more.
    const int cols = (frame.width + cw - 1) / cw, rows = (frame.height + ch - 1) / ch;
    std::vector<std::vector<const Px*>> cells(static_cast<std::size_t>(cols) * rows);
    for (const Px& p : px) cells[static_cast<std::size_t>(p.y / ch) * cols + p.x / cw].push_back(&p);
    std::vector<std::pair<double, double>> seeds;
    std::vector<int> seed_of_cell(cells.size(), -1);
    for (int cy = 0; cy < rows; ++cy) {
        for (int cx = 0; cx < cols; ++cx) {
            const auto& in = cells[static_cast<std::size_t>(cy) * cols + cx];
            if (in.size() < 3) continue;
            const Px* s = in[static_cast<std::size_t>(rnd(static_cast<int>(in.size())))];
            seed_of_cell[static_cast<std::size_t>(cy) * cols + cx] = static_cast<int>(seeds.size());
            seeds.emplace_back(s->x, s->y);
        }
    }
    if (seeds.empty()) seeds.emplace_back(px[0].x, px[0].y);
    const auto dist = [&](const Px& p, std::size_t k) {
        const double dx = p.x - seeds[k].first, dy = (p.y - seeds[k].second) * 1.3;
        return dx * dx + dy * dy;
    };
    // Small frames: every seed; large ones: the seeds of the cells around
    // (all of them when none is there).
    const bool every = px.size() * seeds.size() < 4'000'000;
    std::vector<std::vector<const Px*>> groups(seeds.size());
    for (const Px& p : px) {
        std::size_t best = 0;
        double best_d = std::numeric_limits<double>::max();
        bool found = false;
        if (!every) {
            const int pcx = p.x / cw, pcy = p.y / ch;
            for (int cy = std::max(0, pcy - 2); cy <= std::min(rows - 1, pcy + 2); ++cy)
                for (int cx = std::max(0, pcx - 2); cx <= std::min(cols - 1, pcx + 2); ++cx) {
                    const int k = seed_of_cell[static_cast<std::size_t>(cy) * cols + cx];
                    if (k < 0) continue;
                    const double d = dist(p, static_cast<std::size_t>(k));
                    if (d < best_d) {
                        best_d = d;
                        best = static_cast<std::size_t>(k);
                        found = true;
                    }
                }
        }
        if (!found) {
            for (std::size_t k = 0; k < seeds.size(); ++k) {
                const double d = dist(p, k);
                if (d < best_d) {
                    best_d = d;
                    best = k;
                }
            }
        }
        groups[best].push_back(&p);
    }
    std::size_t made = 0;
    for (const auto& g : groups) {
        if (g.empty()) continue;
        int x0 = frame.width, y0 = frame.height, x1 = -1, y1 = -1;
        double mx = 0, my = 0;
        for (const Px* p : g) {
            x0 = std::min(x0, p->x);
            y0 = std::min(y0, p->y);
            x1 = std::max(x1, p->x);
            y1 = std::max(y1, p->y);
            mx += p->x;
            my += p->y;
        }
        mx /= static_cast<double>(g.size());
        my /= static_cast<double>(g.size());
        const int w = x1 - x0 + 1, h = y1 - y0 + 1;
        std::vector<int> grid(static_cast<std::size_t>(w) * h, -1);
        for (const Px* p : g) grid[static_cast<std::size_t>(p->y - y0) * w + (p->x - x0)] = p->c;
        Art& a = out.emplace_back();
        a.shape = shape;
        a.source_frame = frame_no;
        const int ax = static_cast<int>(std::lround(mx)), ay = static_cast<int>(std::lround(my));
        make_frame(a, w, h, grid, ax - x0, ay - y0);
        // On the floor plane of the source: screen (dx, dy) from its anchor.
        a.dx = ax - frame.xoff;
        a.dy = ay - frame.yoff;
        a.ox = a.dx + 2.0 * a.dy;
        a.oy = 2.0 * a.dy - a.dx;
        ++made;
    }
    return made;
}

}  // namespace crusader::debris
