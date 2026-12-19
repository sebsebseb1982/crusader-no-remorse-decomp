#include "engine/world/hunt.hpp"

#include "engine/usecode/world_intrinsics.hpp"
#include "engine/world/actor_anim.hpp"
#include "engine/world/attack.hpp"
#include "engine/world/collision.hpp"
#include "engine/world/enemy_moves.hpp"
#include "engine/world/pathfind.hpp"
#include "engine/world/projectile.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <memory>
#include <utility>

namespace crusader {

namespace {

constexpr int kMaxPlaces = 600;         // of a search to a goal
constexpr int kMaxExplored = 220;       // of a search for a place to look at
constexpr int kAroundGrain = 6;          // a coarser search of the places around
constexpr int kMaxCoverPlaces = 170;    // of a search for cover or a place to shoot from
constexpr int kMaxRetreatPlaces = 260;
constexpr int kMaxLines = 150;          // lines of fire looked at for it
constexpr int kLinesPerSlice = 6;
constexpr int kCoverCost = 0x180;       // the farthest cover: about five half strides
constexpr int kFallBack = 0x140;        // farther from the target is not better
constexpr int kTooNear = 0xA0;          // to the target, for a cover
constexpr int kPlacesPerSlice = 24;     // looked at in a slice, so that no frame waits for a search
constexpr int kStopDistance = 0x40;     // the original's (1110:141B)
constexpr int kSameFloor = 16;          // z units
constexpr int kTurnCost = 24;           // a way with fewer turns is walked faster
constexpr int kDrift = 0x18;            // from the planned place before planning again
constexpr int kMaxPlans = 3;
constexpr int kExploreRadius = 0x400;   // around where the target was last known

constexpr int kMaxFlankPlaces = 340;
constexpr int kMaxCrowdedPlaces = 850;  // of a search to a goal, off the ways of the others
constexpr int kCrowdGrain = 6;
constexpr int kCrowdCost = 40;          // of a half stride on the way of another: about as much again
constexpr int kCrowdFree = 0xA0;        // around the goal, where all the ways meet
constexpr int kGroupRadius = 0x500;
constexpr int kElbowRoom = 0x50;        // between two enemies under cover or firing
constexpr int kFlankFar = 0x240;        // from the target, at the most

constexpr int kDangerCost = 0x800;      // of a trap crossed, for want of another way

// What hurts whoever walks there, by its usecode class: 2 never walked on (the
// pools DEATHFL1..5, the pits PIT and LIFTPIT, the electric floors FFFLOOR and
// FFFLOOR2), 1 walked through when there is no other way (the shock traps
// SHOCK* and WSHOCK*, the laser barriers BLASER* and LASERI, the mines, the
// flames and the steam), else 0.
// @orig none: port addition (advanced AI)
int danger_of(std::uint16_t shape) {
    switch (shape) {
    case 0x150: case 0x227: case 0x228: case 0x59E: case 0x5A2: case 0x364: case 0x2DE: case 0x135: case 0x1C8:
        return 2;
    case 0x1C2: case 0x1C9: case 0x44D: case 0x44E: case 0x459: case 0x45A: case 0x2C3: case 0x2C4: case 0x443:
    case 0x1D5: case 0x29E: case 0x29F: case 0x39A: case 0x43B: case 0x50A: case 0x516: case 0x4FA: case 0x511:
        return 1;
    default: return 0;
    }
}

int distance_xy(const World::Point& a, const World::Point& b) {
    return std::max(std::abs(a.x - b.x), std::abs(a.y - b.y));
}

// As the original's path finder (1118:08E4).
std::uint16_t walk_action(const World& world, ObjId npc) { return in_combat(world, npc) ? 0x24 : 1; }

// Places this close are the same for a search, on the same step of a stair.
std::uint64_t cell(const World::Point& p, int grain) {
    return static_cast<std::uint64_t>(p.x >> grain) << 32 | static_cast<std::uint64_t>((p.y >> grain) & 0xFFFFFF) << 8 |
           static_cast<std::uint64_t>((p.z & 0xFF) >> 3);
}

std::uint64_t crowd_cell(int x, int y) {
    return static_cast<std::uint64_t>(x >> kCrowdGrain) << 32 | static_cast<std::uint32_t>(y >> kCrowdGrain);
}

// The cosine, in hundredths, of the angle between `a` and `b` seen from `from`.
// @orig none: port addition (advanced AI)
int cosine(const World::Point& from, const World::Point& a, const World::Point& b) {
    const double ax = a.x - from.x, ay = a.y - from.y, bx = b.x - from.x, by = b.y - from.y;
    const double length = std::sqrt((ax * ax + ay * ay) * (bx * bx + by * by));
    return length < 1 ? 100 : static_cast<int>(100 * (ax * bx + ay * by) / length);
}

}  // namespace

// @orig none: port addition (advanced AI)
std::vector<const AttackProcess*> hunters_around(const Kernel& kernel, const World& world, ObjId npc) {
    std::vector<const AttackProcess*> out;
    const Item* self = world.get(npc);
    if (!self) return out;
    const World::Point here = world.location(*self);
    kernel.for_each_process([&](const Process& p) {
        if (p.type() != AttackProcess::kType || p.owner() == npc) return;
        const auto* attack = dynamic_cast<const AttackProcess*>(&p);
        const Item* other = world.get(p.owner());
        if (!attack || !attack->hunting().started || !other || (other->z & 0xFF) == 0xFE || world.is_dead(p.owner()) ||
            distance_xy(here, world.location(*other)) > kGroupRadius || !attack->hunts() ||
            world.npc_word(p.owner(), npc::kTarget) != world.npc_word(npc, npc::kTarget))
            return;
        out.push_back(attack);
    });
    return out;
}

// @orig none: port addition (advanced AI)
bool same_side(const World::Point& target, const World::Point& a, const World::Point& b) {
    return cosine(target, a, b) > 70;
}

// @orig none: port addition (advanced AI)
RouteSearch::RouteSearch(const World& world, const AnimDat& anims, ObjId npc, std::uint16_t action, World::Point goal,
                         int stop_distance, int max_places, ObjId target, int grain)
    : world_(world),
      anims_(anims),
      npc_(npc),
      action_(action),
      goal_(goal),
      stop_distance_(stop_distance),
      max_places_(max_places),
      grain_(grain),
      target_(target) {
    const Item* self = world.get(npc);
    const auto record = world.npc_record(npc);
    if (!self || record.empty()) {
        over_ = true;
        return;
    }
    places_.push_back({{self->x, self->y, self->z & 0xFF}, -1, -1, 0, !(record[npc::kAnimFlags] & 0x04)});
    if (const ShapeInfo* info = world.shape_info(self->shape)) {
        half_x_ = info->footpad_x * 16;
        half_y_ = info->footpad_y * 16;
    }
    find_dangers();
    seen_.insert(cell(places_[0].at, grain_));
    nearest_left_ = remaining(places_[0].at);
    push(0);
}

// @orig none: port addition (advanced AI)
void RouteSearch::find_dangers() {
    constexpr int kMargin = 8;
    world_.for_each([&](const Item& i) {
        const int danger = danger_of(i.shape);
        if (danger == 0 || i.parent || !(i.flags & kItemFastArea) || (i.flags & kItemEthereal)) return;
        const ShapeInfo* info = world_.shape_info(i.shape);
        if (!info) return;
        int w = info->footpad_x * 16, d = info->footpad_y * 16;
        if (i.flags & 0x0020) std::swap(w, d);
        const int z = i.z & 0xFF;
        dangers_.push_back({i.x - w - kMargin, i.y - d - kMargin, z - 24, i.x + kMargin, i.y + kMargin,
                            z + info->footpad_z * 8 + 8, danger == 2});
    });
}

// @orig none: port addition (advanced AI)
int RouteSearch::danger_at(const World::Point& p) const {
    int cost = 0;
    for (const Danger& d : dangers_) {
        if (p.x <= d.x0 || p.x - half_x_ >= d.x1 || p.y <= d.y0 || p.y - half_y_ >= d.y1 || p.z < d.z0 || p.z > d.z1)
            continue;
        if (d.deadly) return -1;
        cost = kDangerCost;
    }
    return cost;
}

// @orig none: port addition (advanced AI)
void RouteSearch::keep_off(const std::vector<World::Point>& ways) {
    constexpr int kCell = 1 << kCrowdGrain;
    for (const World::Point& p : ways) {
        if (distance_xy(p, goal_) <= kCrowdFree) continue;
        for (int dx = -kCell; dx <= kCell; dx += kCell)
            for (int dy = -kCell; dy <= kCell; dy += kCell) crowded_.insert(crowd_cell(p.x + dx, p.y + dy));
    }
}

int RouteSearch::remaining(const World::Point& p) const {
    if (stop_distance_ < 0) return 0;  // no goal: the places around, nearest first
    return distance_xy(p, goal_);
}

bool RouteSearch::there(const World::Point& p) const {
    return stop_distance_ >= 0 && distance_xy(p, goal_) <= stop_distance_ &&
           std::abs((p.z & 0xFF) - (goal_.z & 0xFF)) <= kSameFloor;
}

void RouteSearch::push(int place) {
    const Place& p = places_[static_cast<std::size_t>(place)];
    open_.emplace_back(p.cost + remaining(p.at), place);
    std::push_heap(open_.begin(), open_.end(), std::greater<>());
}

// @orig none: port addition (advanced AI)
bool RouteSearch::advance(int places) {
    for (; places > 0 && !over_; --places) {
        if (open_.empty() || looked_at_ >= max_places_) {
            over_ = true;
            break;
        }
        std::pop_heap(open_.begin(), open_.end(), std::greater<>());
        const int from = open_.back().second;
        open_.pop_back();
        ++looked_at_;
        const Place here = places_[static_cast<std::size_t>(from)];  // a copy: places_ grows below
        if (there(here.at)) {
            reached_ = from;
            over_ = true;
            break;
        }
        for (int dir = 0; dir < 16; dir += 2) {
            const ActionTest step = test_action(world_, anims_, npc_, action_, dir, here.at, target_, here.second_half);
            const bool touched = target_ != 0 && step.reached;
            if (!step.ok && !touched) continue;
            const World::Point at{step.end.x, step.end.y, step.end.z & 0xFF};
            if (!touched && !seen_.insert(cell(at, grain_)).second) continue;
            int danger = dangers_.empty() ? 0 : danger_at(at);
            if (danger < 0) continue;
            if (!crowded_.empty() && crowded_.count(crowd_cell(at.x, at.y))) danger += kCrowdCost;
            const int turn = here.dir >= 0 && here.dir != dir ? kTurnCost : 0;
            places_.push_back({at, from, dir, here.cost + distance_xy(here.at, at) + turn + danger, !here.second_half});
            const int index = static_cast<int>(places_.size()) - 1;
            const int left = remaining(at) + 4 * std::abs(at.z - (goal_.z & 0xFF));
            if (left < nearest_left_) {
                nearest_left_ = left;
                nearest_ = index;
            }
            if (touched) {
                reached_ = index;
                over_ = true;
                break;
            }
            push(index);
        }
    }
    return over_;
}

// @orig none: port addition (advanced AI)
std::vector<RouteSearch::Step> RouteSearch::route_to(int place) const {
    std::vector<Step> steps;
    if (places_.empty()) return steps;
    for (int i = place; places_[static_cast<std::size_t>(i)].parent >= 0;) {
        const Place& p = places_[static_cast<std::size_t>(i)];
        steps.push_back({p.dir, places_[static_cast<std::size_t>(p.parent)].at, p.at});
        i = p.parent;
    }
    std::reverse(steps.begin(), steps.end());
    return steps;
}

// @orig none: port addition (advanced AI)
bool sees_target(const World& world, const AnimDat& anims, ObjId npc, ObjId target) {
    const Item* self = world.get(npc);
    const Item* other = world.get(target);
    if (!self || !other || !world.is_partly_in_combat_zone(*self)) return false;
    const int dir = closest_direction_in_range(self->x, self->y, other->x, other->y, 16, 0, 15);
    return fire_distance(world, anims, npc, target, dir) != 0;
}

HuntWalk::HuntWalk(World& world, const AnimDat& anims, ObjId npc, Order order)
    : world_(world), anims_(anims), order_(std::move(order)) {
    set_owner(npc);
    set_type(PathfinderProcess::kType);
}

// @orig none: port addition (advanced AI)
void HuntWalk::plan() {
    const std::uint16_t action = walk_action(world_, owner());
    if (order_.aim == Aim::Reach) {
        std::vector<World::Point> ways;
        for (const AttackProcess* other : hunters_around(kernel(), world_, owner())) {
            const Hunt& h = other->hunting();
            ways.push_back(world_.location(*world_.get(other->owner())));
            if (!h.way.empty() && kernel().ticks() <= h.way_at + Hunt::kWayTicks)
                ways.insert(ways.end(), h.way.begin(), h.way.end());
        }
        search_.emplace(world_, anims_, owner(), action, order_.goal, kStopDistance,
                        ways.empty() ? kMaxPlaces : kMaxCrowdedPlaces);
        search_->keep_off(ways);
    } else {
        const int places = order_.aim == Aim::Explore   ? kMaxExplored
                           : order_.aim == Aim::Retreat ? kMaxRetreatPlaces
                           : order_.aim == Aim::Flank   ? kMaxFlankPlaces
                                                        : kMaxCoverPlaces;
        search_.emplace(world_, anims_, owner(), action, order_.goal, -1, places, 0, kAroundGrain);
    }
    candidates_.clear();
    tried_ = 0;
    sorted_ = false;
    chosen_ = -1;
    route_.clear();
    next_ = 0;
    planned_ = false;
}

// The place farthest from those searched, rather the way the target went and
// rather near: about one step of the way costs as much as a quarter of it saves.
// @orig none: port addition (advanced AI)
int HuntWalk::best_place_to_search() const {
    const auto& places = search_->places();
    const int heading = std::max(std::abs(order_.heading_x), std::abs(order_.heading_y));
    int best = 0, best_score = 0;
    for (std::size_t i = 1; i < places.size(); ++i) {
        const World::Point& p = places[i].at;
        if (distance_xy(p, order_.goal) > kExploreRadius) continue;
        int far = 0x200;
        for (const World::Point& s : order_.searched) {
            const bool floor = std::abs((s.z & 0xFF) - (p.z & 0xFF)) <= kSameFloor * 2;
            far = std::min(far, distance_xy(p, s) + (floor ? 0 : 0x100));
        }
        if (far < 0x80) continue;
        int score = 4 * far - places[i].cost;
        if (heading > 0)
            score += 2 * std::clamp(((p.x - order_.goal.x) * order_.heading_x + (p.y - order_.goal.y) * order_.heading_y) /
                                        heading, -0x200, 0x200);
        if (best == 0 || score > best_score) {
            best = static_cast<int>(i);
            best_score = score;
        }
    }
    return best;
}

// Whether a target standing at the goal and the NPC standing at `at` have a
// line of fire: the sweep of a projectile, as fire_distance's. To shoot from
// there, from its muzzle; to hide there, neither from its muzzle (beside it,
// past the edge of a wall) nor from its chest.
// @orig none: port addition (advanced AI)
bool in_line_of_fire(const World& world, const AnimDat& anims, ObjId npc, const World::Point& at,
                     const World::Point& target_at, bool kneeling, bool to_shoot) {
    const ObjId target = world.npc_word(npc, npc::kTarget);
    const Item* self = world.get(npc);
    const Item* other = world.get(target);
    const ShapeInfo* info = self ? world.shape_info(self->shape) : nullptr;
    if (!info || !other) return true;
    const auto clear = [&](const World::Point& from, const World::Point& to) {
        const SweepResult line = sweep(world, kProjectileShape, npc, from, to, kSweepNoGround);
        return line.blocker == 0 || line.blocker == target;
    };
    // On its knees, all of it is lower, the gun too.
    const int drop = kneeling ? kKneelingDrop : 0;
    const World::Point chest{at.x - info->footpad_x * 8, at.y - info->footpad_y * 8,
                             std::min(0xFF, (at.z & 0xFF) + (info->footpad_z * 8 - drop) * 5 / 8)};
    const World::Point aimed = aim_point(world, npc, target), stands = world.location(*other);
    const World::Point aim{target_at.x + aimed.x - stands.x, target_at.y + aimed.y - stands.y,
                           (target_at.z + aimed.z - stands.z) & 0xFF};
    const int dir = closest_direction_in_range(at.x, at.y, target_at.x, target_at.y, 16, 0, 15);
    const auto muzzle = shot_muzzle(world, anims, npc, dir);
    if (!muzzle || !to_shoot) {
        if (clear(chest, aim)) return true;
        if (!muzzle) return false;
    }
    // The muzzle is that of the NPC as it is now.
    const int lower = drop - (world.enemy_kneels(npc) ? kKneelingDrop : 0);
    const World::Point gun{at.x + muzzle->x, at.y + muzzle->y, ((at.z & 0xFF) + muzzle->z - lower) & 0xFF};
    return position_free(world, kProjectileShape, gun) && clear(gun, aim);
}

// @orig none: port addition (advanced AI)
bool HuntWalk::exposed(const World::Point& at) const {
    return in_line_of_fire(world_, anims_, owner(), at, order_.goal, false,
                           order_.aim == Aim::Expose || order_.aim == Aim::Flank);
}

// @orig none: port addition (advanced AI)
bool HuntWalk::hidden(const World::Point& at) const {
    if (!exposed(at)) return true;
    const Item* self = world_.get(owner());
    return self && can_kneel(anims_, self->shape) &&
           !in_line_of_fire(world_, anims_, owner(), at, order_.goal, true, false);
}

// @orig none: port addition (advanced AI)
void HuntWalk::look_at_others() {
    others_.clear();
    firing_.clear();
    const std::uint32_t now = kernel().ticks();
    for (const AttackProcess* other : hunters_around(kernel(), world_, owner())) {
        const Hunt& h = other->hunting();
        const World::Point at = world_.location(*world_.get(other->owner()));
        others_.push_back(h.walking && !h.way.empty() ? h.way.back() : at);
        if (h.pins(now)) firing_.push_back(at);
    }
}

// @orig none: port addition (advanced AI)
void HuntWalk::sort_candidates() {
    const auto& places = search_->places();
    if (places.empty()) return;
    look_at_others();
    const int now = distance_xy(places[0].at, order_.goal);
    std::vector<std::pair<int, int>> scored;
    for (std::size_t i = 1; i < places.size(); ++i) {
        const World::Point& p = places[i].at;
        const int far = distance_xy(p, order_.goal), cost = places[i].cost;
        int score = cost;
        if (order_.aim == Aim::Cover) {
            if (far < kTooNear || cost > kCoverCost) continue;
            score += 2 * std::max(0, now - far);
        } else if (order_.aim == Aim::Retreat) {
            if (far < now) continue;
            score -= 2 * std::min(far - now, kFallBack);
        } else if (order_.aim == Aim::Flank) {
            if (far < kTooNear || far > kFlankFar || std::abs((p.z & 0xFF) - (order_.goal.z & 0xFF)) * 2 >= far) continue;
            int nearest = -100;
            for (const World::Point& f : firing_) nearest = std::max(nearest, cosine(order_.goal, p, f));
            if (nearest > 35) continue;  // about 70 degrees at least
            score += 2 * std::max(0, nearest);
        } else {
            // Not too steep to shoot from (AttackProcess::run); some luck, so
            // that it does not always come out at the same place.
            if (std::abs((p.z & 0xFF) - (order_.goal.z & 0xFF)) * 2 >= far) continue;
            score += 2 * std::max(0, kTooNear - far) + random_range(world_.state.random_state, 0x60);
            for (const World::Point& f : firing_) score += std::max(0, cosine(order_.goal, p, f));
        }
        for (const World::Point& o : others_)
            if (distance_xy(p, o) < kElbowRoom) score += 0x100;
        scored.emplace_back(score, static_cast<int>(i));
    }
    std::sort(scored.begin(), scored.end());
    if (scored.size() > static_cast<std::size_t>(kMaxLines)) scored.resize(kMaxLines);
    for (const auto& s : scored) candidates_.push_back(s.second);
}

// @orig none: port addition (advanced AI)
bool HuntWalk::find_candidate() {
    if (!sorted_) {
        sorted_ = true;
        sort_candidates();
    }
    for (int k = 0; k < kLinesPerSlice && tried_ < candidates_.size(); ++k, ++tried_) {
        const int place = candidates_[tried_];
        const World::Point& at = search_->places()[static_cast<std::size_t>(place)].at;
        if (order_.aim == Aim::Expose || order_.aim == Aim::Flank ? exposed(at) : hidden(at)) {
            chosen_ = place;
            return true;
        }
    }
    return tried_ >= candidates_.size();
}

// @orig none: port addition (advanced AI)
void HuntWalk::run() {
    Kernel& k = kernel();
    const ObjId npc = owner();
    const Item* self = world_.get(npc);
    if (!self || !(self->flags & kItemFastArea) || actor_busy(k, npc)) return;
    if (!search_) plan();
    if (!search_->over() && !search_->advance(kPlacesPerSlice)) return;
    if (!planned_) {
        if (order_.aim == Aim::Explore) chosen_ = best_place_to_search();
        else if (order_.aim != Aim::Reach && !find_candidate()) return;
        planned_ = true;
        if (order_.aim == Aim::Reach) route_ = search_->route();
        else if (chosen_ > 0) route_ = search_->route_to(chosen_);
        // Nothing to walk to: it is as near as it can go, or there is no such place.
        if (route_.empty() && order_.aim != Aim::Reach) {
            terminate(kBlocked);
            return;
        }
        if (auto* attack = dynamic_cast<AttackProcess*>(k.find_process(npc, AttackProcess::kType))) {
            std::vector<World::Point> way;
            for (const RouteSearch::Step& s : route_) way.push_back(s.to);
            attack->note_way(std::move(way));
        }
    }
    // As the original, in combat: it stops as soon as it can shoot, once it
    // made a step (a fight on two floors calls for walks with the target in sight).
    const ObjId target = world_.npc_word(npc, npc::kTarget);
    if (order_.stop_on_sight && steps_ > 0 && in_combat(world_, npc) && target != 0 && sees_target(world_, anims_, npc, target)) {
        terminate(kSaw);
        return;
    }
    // A drawn weapon is holstered for the walk, as the original does, once
    // there is somewhere to go.
    if (next_ < route_.size() && in_combat(world_, npc) && weapon_drawn(world_, npc)) {
        const Pid holster = do_anim(k, world_, anims_, npc, 0xB, kDirCurrent, 10000, false);
        if (holster != 0) {
            wait_for(holster);
            return;
        }
    }
    if (next_ >= route_.size()) {
        terminate(kArrived);
        return;
    }
    if (order_.max_steps != 0 && steps_ >= order_.max_steps) {
        terminate(kStopped);
        return;
    }
    const World::Point at{self->x, self->y, self->z & 0xFF};
    const RouteSearch::Step& step = route_[next_];
    const std::uint16_t action = walk_action(world_, npc);
    // Pushed off the way, or something came to stand in it (a door, another
    // NPC): another way is searched from here.
    const ActionTest real = test_action(world_, anims_, npc, action, step.dir, at);
    if (distance_xy(at, step.from) > kDrift || !real.ok || search_->deadly(real.end)) {
        if (plans_ >= kMaxPlans) {
            terminate(kBlocked);
            return;
        }
        ++plans_;
        plan();
        return;
    }
    turn_to(k, world_, anims_, npc, step.dir, false, true);
    const Pid walk = do_anim(k, world_, anims_, npc, action, step.dir, 10000, false);
    if (walk == 0) {
        terminate(kBlocked);
        return;
    }
    wait_for(walk);
    ++next_;
    ++steps_;
}

// The end of the original's path finder (1118:072E), without its turn.
// @orig none: port addition (advanced AI)
void HuntWalk::on_terminate() {
    const ObjId npc = owner();
    auto r = world_.npc_record(npc);
    if (r.empty()) return;
    r[npc::kCombatFlags] &= static_cast<std::uint8_t>(~0x20);
    const Item* self = world_.get(npc);
    if (!self || (self->z & 0xFF) == 0xFE || world_.is_dead(npc) || kernel().failing_all()) return;
    const bool armed = in_combat(world_, npc) && weapon_drawn(world_, npc);
    do_anim(kernel(), world_, anims_, npc, armed ? 4 : 0, kDirCurrent, 0, false);
}

// @orig none: port addition (advanced AI), as walk_to (pathfind.cpp)
Pid hunt_walk(Kernel& kernel, World& world, const AnimDat& anims, ObjId npc, HuntWalk::Order order) {
    auto r = world.npc_record(npc);
    if (r.empty()) return 0;
    if (r[npc::kCombatFlags] & 0x20) kernel.fail_processes(npc, PathfinderProcess::kType, 1);
    r[npc::kCombatFlags] |= 0x20;
    return kernel.add(std::make_unique<HuntWalk>(world, anims, npc, std::move(order)));
}

// @orig none: port addition (advanced AI)
void Hunt::learn(const World::Point& at, std::uint32_t now) {
    known = at;
    if (sample_at == 0) {
        sample = at;
        sample_at = now;
    } else if (now >= sample_at + 30) {
        heading_x = at.x - sample.x;
        heading_y = at.y - sample.y;
        sample = at;
        sample_at = now;
    }
}

}  // namespace crusader
