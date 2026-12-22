#include "engine/world/reach.hpp"

#include "engine/world/collision.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>

namespace crusader {

namespace {

struct Vec {
    double x, y, z;
};

// An item's box, half a unit around the whole coordinates it holds: two walls
// side by side leave no gap, and a line at whole coordinates never runs along
// a face.
struct Box {
    Vec lo, hi;
};

// @orig none: port addition (realistic reach)
Box box_of(const World& world, const Item& item) {
    const ShapeInfo* info = world.shape_info(item.shape);
    int w = info ? info->footpad_x * 16 : 0, d = info ? info->footpad_y * 16 : 0;
    if (item.flags & 0x0020) std::swap(w, d);
    const double x = static_cast<std::uint16_t>(item.x), y = static_cast<std::uint16_t>(item.y), z = item.z & 0xFF;
    const int h = world.footpad_z(item) * 8;
    return {{x - std::max(w, 1) + 0.5, y - std::max(d, 1) + 0.5, z - 0.5},
            {x + 0.5, y + 0.5, z + std::max(h, 1) - 0.5}};
}

// Where the line from `a` to `b` enters the box, 0 at `a` and 1 at `b`; more
// than 1 when it does not meet it.
// @orig none: port addition (realistic reach)
double entry(const Box& box, const Vec& a, const Vec& b) {
    double from = 0, to = 1;
    const auto clip = [&](double lo, double hi, double start, double end) {
        const double run = end - start;
        if (run == 0) return start >= lo && start <= hi;
        double t0 = (lo - start) / run, t1 = (hi - start) / run;
        if (t0 > t1) std::swap(t0, t1);
        from = std::max(from, t0);
        to = std::min(to, t1);
        return from <= to;
    };
    const bool meets =
        clip(box.lo.x, box.hi.x, a.x, b.x) && clip(box.lo.y, box.hi.y, a.y, b.y) && clip(box.lo.z, box.hi.z, a.z, b.z);
    return meets ? from : 2;
}

// Black floors and blocks hide what lies between the rooms: nobody walks there.
bool black(std::uint16_t shape) { return shape == 0x0F || shape == 0x03; }

// The heights at which `who` can stand with his footprint's corner at (x, y),
// from `low` to `high`.
// @orig none: port addition (realistic reach)
std::vector<int> floors(const World& world, const Item& who, int x, int y, int low, int high) {
    const ShapeInfo* info = world.shape_info(who.shape);
    const int w = info ? info->footpad_x * 16 : 0, d = info ? info->footpad_y * 16 : 0;
    std::vector<int> found;
    for (ObjId id : world.rect_search(x - w, y - d, x + 0x100, y + 0x100)) {
        const Item& item = *world.get(id);
        const ShapeInfo* shape = world.shape_info(item.shape);
        if (!shape || !shape->is(ShapeInfo::kSolid) || is_npc_id(id) || black(item.shape)) continue;
        const Box box = box_of(world, item);
        const int top = (item.z & 0xFF) + shape->footpad_z * 8;
        if (top < low || top > high || x - w + 0.5 > box.hi.x || y - d + 0.5 > box.hi.y || box.lo.x > x || box.lo.y > y)
            continue;
        if (std::ranges::find(found, top) == found.end() && position_free(world, who.shape, {x, y, top}, nullptr, who.id))
            found.push_back(top);
    }
    return found;
}

struct Place {
    std::uint16_t shape, x, y;
    std::uint8_t z;
};

// Switches, card readers, panels, computers... and keycards of the game's
// maps with a clear way only from where the player does not get (behind the
// scenery, a closed part of the map), found by a survey of every map: he uses
// them through the wall, which may be the only way on.
constexpr Place kThroughWalls[] = {
#include "engine/world/reach_places.inc"
};

}  // namespace

// @orig none: port addition (realistic reach)
bool usable_through_walls(const World& world, ObjId who, ObjId id) {
    const Item* body = world.get(who);
    const Item* item = world.get(id);
    if (!body || !item) return false;
    const auto listed = [&](const Place& p) {
        return p.shape == item->shape && p.x == static_cast<std::uint16_t>(item->x) &&
               p.y == static_cast<std::uint16_t>(item->y) && p.z == (item->z & 0xFF);
    };
    if (std::ranges::any_of(kThroughWalls, listed)) return true;
    // Every 16 units around the item, as far as the selection goes.
    constexpr int kFar = 112, kStep = 16;
    const Box goal = box_of(world, *item);
    const ShapeInfo* info = world.shape_info(body->shape);
    const int x0 = static_cast<int>((goal.lo.x + goal.hi.x) / 2) + (info ? info->footpad_x : 0) * 8;
    const int y0 = static_cast<int>((goal.lo.y + goal.hi.y) / 2) + (info ? info->footpad_y : 0) * 8;
    const int z = item->z & 0xFF;
    for (int y = y0 - kFar; y <= y0 + kFar; y += kStep) {
        for (int x = x0 - kFar; x <= x0 + kFar; x += kStep) {
            for (int floor : floors(world, *body, x, y, z - 0x4F, z + 0x17))
                if (within_reach(world, who, {x, y, floor}, id)) return false;
        }
    }
    return true;
}

// @orig none: port addition (realistic reach)
bool within_reach(const World& world, ObjId who, const World::Point& feet, ObjId item) {
    const Item* body = world.get(who);
    const Item* target = world.get(item);
    if (!body || !target) return false;
    const Box goal = box_of(world, *target);
    const ShapeInfo* info = world.shape_info(body->shape);
    const int height = (info ? info->footpad_z : 0) * 8;
    const double x = feet.x - (info ? info->footpad_x : 0) * 8, y = feet.y - (info ? info->footpad_y : 0) * 8;

    // The solid items around the two; a footprint is 0x100 at most.
    const int x0 = static_cast<int>(std::min(x, goal.lo.x)), x1 = static_cast<int>(std::max(x, goal.hi.x)) + 0x100;
    const int y0 = static_cast<int>(std::min(y, goal.lo.y)), y1 = static_cast<int>(std::max(y, goal.hi.y)) + 0x100;
    std::vector<Box> solid;
    for (ObjId id : world.rect_search(x0, y0, x1, y1)) {
        if (id == who || id == item || is_npc_id(id)) continue;
        const Item* other = world.get(id);
        const ShapeInfo* shape = other ? world.shape_info(other->shape) : nullptr;
        if (!shape || other->sprite_only || !shape->is(ShapeInfo::kSolid)) continue;
        solid.push_back(box_of(world, *other));
    }

    // To the middle of the item and to its nearest edge, at mid-height and at
    // its top.
    const Vec middle{std::round((goal.lo.x + goal.hi.x) / 2), std::round((goal.lo.y + goal.hi.y) / 2),
                     std::round((goal.lo.z + goal.hi.z) / 2)};
    const Vec near{std::clamp(x, goal.lo.x + 0.5, goal.hi.x - 0.5), std::clamp(y, goal.lo.y + 0.5, goal.hi.y - 0.5),
                   goal.hi.z - 0.5};
    const std::array ends{middle, Vec{middle.x, middle.y, near.z}, Vec{near.x, near.y, middle.z}, near};
    for (const int up : {height * 5 / 8, height - 4}) {
        const Vec from{x, y, static_cast<double>((feet.z & 0xFF) + up)};
        for (const Vec& to : ends) {
            const double at = entry(goal, from, to);
            if (std::ranges::none_of(solid, [&](const Box& b) { return entry(b, from, to) < at; })) return true;
        }
    }
    return false;
}

// @orig none: port addition (realistic reach)
bool within_reach(const World& world, ObjId who, ObjId item) {
    const Item* body = world.get(who);
    return body && within_reach(world, who, World::Point{body->x, body->y, body->z}, item);
}

}  // namespace crusader
