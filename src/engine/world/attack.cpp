#include "engine/world/attack.hpp"

#include "core/dtable.hpp"
#include "engine/audio/audio.hpp"
#include "engine/usecode/world_intrinsics.hpp"
#include "engine/world/actor_anim.hpp"
#include "engine/world/aim_mode.hpp"
#include "engine/world/activity.hpp"
#include "engine/world/collision.hpp"
#include "engine/world/enemy_moves.hpp"
#include "engine/world/pathfind.hpp"
#include "engine/world/projectile.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <utility>

namespace crusader {

namespace {

constexpr std::uint16_t kTypesEndedBySetActivity[] = {0x204, ActorAnimProcess::kType, 0x258, 0x257,
                                                      0x255, AttackProcess::kType,    0x25F, 0x25E};

// 0..n-1: random_range(n) (SYSTEM.C 12D8:04FF), and the C library's
// rand() * n / 0x8000 (core/random.hpp), each where the original uses it.
int rnd(World& w, int n) { return random_range(w.state.random_state, static_cast<std::uint16_t>(n)); }
int crt_rnd(World& w, int n) { return crt_rand_below(w.state.crt_rand_state, n); }

std::uint16_t word_at(std::span<const std::uint8_t> r, std::size_t at) {
    return static_cast<std::uint16_t>(r[at] | r[at + 1] << 8);
}

void set_word(std::span<std::uint8_t> r, std::size_t at, std::uint16_t v) {
    r[at] = static_cast<std::uint8_t>(v);
    r[at + 1] = static_cast<std::uint8_t>(v >> 8);
}

bool kneeling(const World& w, ObjId id) {
    const auto r = w.npc_record(id);
    return !r.empty() && (r[npc::kFlags13] & 0x04);
}

// NPC_10f0_3b57: no weapon, or a weapon that keeps the actions.
bool weapon_keeps_actions(const World& w, ObjId id) {
    const Item* weapon = w.get(w.active_weapon(id));
    return !weapon || dtable::weapon(weapon->shape).keeps_actions();
}

// @orig none: record +0x69, part of NPC_10f0_1f9a
std::uint32_t last_hit(const World& w, ObjId id) {
    const auto r = w.npc_record(id);
    if (r.empty()) return 0;
    return r[npc::kLastHit] | r[npc::kLastHit + 1] << 8 | r[npc::kLastHit + 2] << 16 |
           static_cast<std::uint32_t>(r[npc::kLastHit + 3]) << 24;
}

// NPC_10f0_1f9a: hit within the last 120 ticks.
// @orig 10F0:1F9A
bool recently_hit(const World& w, ObjId id, std::uint32_t now) {
    const std::uint32_t hit = last_hit(w, id);
    return hit != 0 && now <= hit + 120;
}

// Directions of the action's animation: 16, or 8 (header byte 3 bit 6).
int action_directions(const World& w, const AnimDat& anims, ObjId id, std::uint16_t action) {
    const Item* item = w.get(id);
    const AnimAction* a = item ? anims.action(item->shape, action) : nullptr;
    return a && a->sixteen_directions() ? 16 : 8;
}

int chebyshev3(const Item& a, const Item& b) {
    return std::max({std::abs(static_cast<std::int16_t>(a.x - b.x)), std::abs(static_cast<std::int16_t>(a.y - b.y)),
                     std::abs((a.z & 0xFF) - (b.z & 0xFF))});
}

int chebyshev(const World::Point& a, const World::Point& b) {
    return std::max(std::abs(a.x - b.x), std::abs(a.y - b.y));
}

}  // namespace

bool in_combat(const World& world, ObjId id) {
    const auto r = world.npc_record(id);
    return !r.empty() && (r[npc::kCombatFlags] & 0x08);
}

bool weapon_drawn(const World& world, ObjId id) {
    const auto r = world.npc_record(id);
    return !r.empty() && (r[npc::kStance] & 0x02);
}

// @orig 10F0:1F40
bool in_combat_stance(const World& world, ObjId id) {
    const auto r = world.npc_record(id);
    const std::uint16_t a = r.empty() ? 0 : static_cast<std::uint16_t>(r[npc::kLastAnim] | r[npc::kLastAnim + 1] << 8);
    return a != 1 && a != 0 && a != 0x3A && a != 0xB && a != 0x10;
}

bool controlled_npc_still(const World& world, std::uint32_t now) {
    return world.state.player_moved_at == 0 || now >= world.state.player_moved_at + world.state.player_move_window;
}

// @orig 1138:2C02
void set_controlled_npc(Kernel& kernel, World& world, const AnimDat& anims, ObjId npc) {
    const ObjId old = world.state.controlled_npc;
    if (old == npc) return;
    world.state.aim.angle = 1000;
    // DS:2864: a shape without action 1 (ANIMCACH_1178_0944) never aims.
    if (const Item* next = world.get(npc); npc != 0 && next) world.state.aim.no_stand = !anims.action(next->shape, 1);
    if (old != 0) {
        if (world.get(old) && !world.is_dead(old) && in_combat(world, old)) clear_in_combat(kernel, world, anims, old);
        leave_aim_mode(kernel, world);
    }
    world.state.controlled_npc = npc;
    world.state.camera_target = npc;
    // Port: the smooth follow would pull the view back to the old NPC.
    world.stop_following();
    const Item* item = world.get(npc);
    if (npc == 0 || !item) return;
    if (npc != 1) {
        kernel.fail_processes(npc, Kernel::kAnyType, 1);
        if (in_combat(world, npc)) clear_in_combat(kernel, world, anims, npc);
    }
    world.set_camera(item->x, item->y, item->z & 0xFF);
}

// @orig 10F0:31A9
void clear_in_combat(Kernel& kernel, World& world, const AnimDat& anims, ObjId id) {
    auto r = world.npc_record(id);
    if (r.empty()) return;
    r[npc::kCombatFlags] &= static_cast<std::uint8_t>(~0x08);
    const Item* item = world.get(id);
    const bool here = item && (item->flags & kItemFastArea) && id != world.state.controlled_npc;
    if (!here) return;
    if (r[npc::kStance] & 0x02) do_anim(kernel, world, anims, id, 0xB, kDirCurrent, 10000, false);
    kernel.fail_processes(id, AttackProcess::kType, 1);
}

// @orig 10F0:2D02
void set_activity(Kernel& kernel, World& world, const AnimDat& anims, ObjId id, std::uint16_t activity) {
    auto r = world.npc_record(id);
    if (r.empty() || world.is_dead(id) || (r[npc::kStance] & 0x01)) return;
    if (id == world.state.controlled_npc) return;
    if (activity >= 0x70 && activity <= 0x72) activity = word_at(r, npc::kDefaultActivity + 2 * (activity - 0x70));
    if (world.state.difficulty == 4 && rnd(world, 2) == 0) {
        if (activity == 5) activity = 10;
        else if (activity == 9) activity = 11;
    }
    const std::uint16_t current = word_at(r, npc::kActivity);
    if (activity == 0 || current == activity) return;
    if (in_combat(world, id) && activity != 0xC) return;
    set_word(r, npc::kPreviousActivity, current);
    set_word(r, npc::kActivity, activity);
    if (in_combat(world, id)) clear_in_combat(kernel, world, anims, id);
    const Item* item = world.get(id);
    if (!item || !(item->flags & kItemFastArea)) return;
    for (std::uint16_t type : kTypesEndedBySetActivity) kernel.fail_processes(id, type, 1);

    switch (activity) {
    case 5: case 9: case 10: case 0xB: case 0xC: {
        r[npc::kCombatFlags] |= 0x08;  // NPC_10f0_3183
        auto process = std::make_unique<AttackProcess>(world, anims, id);
        AttackProcess& attack = *process;
        if (current == 8) attack.set_from_activity_8();
        if (activity == 0xC) attack.set_timed(kernel.ticks(), crt_rnd(world, 10));
        const Pid pid = kernel.add(std::move(process));
        // Constructor (ATTACK_1110_0000), the parts needing the kernel.
        if (word_at(r, npc::kTarget) != world.state.controlled_npc && world.state.controlled_npc == 1)
            set_target(kernel, world, anims, id, 1);
        r[npc::kLongBurst] = 0;
        if (anims.action(item->shape, 0)) {
            set_pose(world, anims, id, 0);
            r[npc::kStance] &= static_cast<std::uint8_t>(~0x02);
        }
        Pid anim = 0;
        if (activity == 9 || activity == 0xB) {
            r[npc::kStance] |= 0x02;
            attack.set_stationary();
            anim = do_anim(kernel, world, anims, id, 7, kDirCurrent, 10000, false);
        } else {
            r[npc::kStance] &= static_cast<std::uint8_t>(~0x02);
            anim = do_anim(kernel, world, anims, id, 0, kDirCurrent, 10000, false);
        }
        if (anim != 0 && kernel.get(pid)) kernel.get(pid)->wait_for(anim);
        if (activity == 10 || activity == 0xB) attack.set_cautious();
        break;
    }
    default:
        start_activity_process(kernel, world, anims, id, activity);  // TYPE_1108_*
        break;
    }
}

// @orig 10F0:1E71
void set_target(Kernel& kernel, World& world, const AnimDat& anims, ObjId id, ObjId target) {
    auto r = world.npc_record(id);
    if (r.empty() || world.is_dead(id) || id == 1 || id == world.state.controlled_npc) return;
    if (!in_combat(world, id)) {
        kernel.fail_processes(id, AttackProcess::kType, 1);
        set_activity(kernel, world, anims, id, 5);
    }
    set_word(r, npc::kTarget, target);
}

// The NPC part of Item_I_enterFastArea (ITEM.C 2CA8).
// @orig 10A8:2B30
void restart_activity(Kernel& kernel, World& world, const AnimDat& anims, ObjId id) {
    auto r = world.npc_record(id);
    const Item* item = world.get(id);
    if (r.empty() || !item) return;
    const std::uint16_t activity = word_at(r, npc::kActivity);
    set_word(r, npc::kPreviousActivity, 0);
    set_word(r, npc::kActivity, 0);
    if (anims.action(item->shape, 0)) set_pose(world, anims, id, 0);
    r[npc::kStance] &= static_cast<std::uint8_t>(~0x02);
    r[npc::kCombatFlags] &= static_cast<std::uint8_t>(~0x08);
    set_activity(kernel, world, anims, id, activity);
}

// @orig 1150:009C
Pid turn_to(Kernel& kernel, World& world, const AnimDat& anims, ObjId id, int dir, bool always, bool relaxed) {
    const Item* item = world.get(id);
    if (!item) return 0;
    int current = world.npc_direction(id) & 0xF;
    const int left = (current - 1) & 0xF, right = (current + 1) & 0xF;
    std::uint16_t action = 0;
    if (kneeling(world, id)) {
        action = world.enemy_kneels(id) ? EnemyMoves::kKneel : std::uint16_t{0x2E};
    } else if (!in_combat(world, id) || relaxed) {
        const auto r = world.npc_record(id);
        action = !r.empty() && (r[npc::kStance] & 0x01) ? 0x3C : 0;
    } else if (id == 1) {
        const Item* weapon = world.get(world.active_weapon(id));
        action = weapon && dtable::weapon(weapon->shape).keeps_actions() ? 4 : 0x25;
    } else {
        action = 4;
    }
    const bool sixteen = action_directions(world, anims, id, action) == 16;
    dir &= 0xF;
    if (!sixteen) {
        if (current & 1) current = (current + 1) & 0xF;
        if (dir & 1) dir = (dir + 1) & 0xF;
    }
    Pid last = 0;
    if (current == dir || (!always && (dir == left || dir == right))) return last;
    const int down = current > dir ? current - dir : current + 16 - dir;  // turning anticlockwise
    const int up = 16 - down;
    const bool clockwise = up < down;
    const int steps = (clockwise ? up : down) + 1;
    for (int i = 0; i < steps; i += sixteen ? 1 : 2) {
        const int d = clockwise ? (current + i) & 0xF : (current - i) & 0xF;
        last = do_anim(kernel, world, anims, id, action, d, 10000, false);
    }
    return last;
}

// Item::I_fireDistance's shot action: 8, 0xD for the Silencer with a weapon
// that remaps its actions, 0x2A / 0x2B kneeling.
// @orig 1130:1755
std::uint16_t shot_action(const World& world, ObjId shooter) {
    if (world.enemy_kneels(shooter)) return 8;  // port addition (enemy_moves.hpp): its muzzle, lowered
    if (kneeling(world, shooter)) return weapon_keeps_actions(world, shooter) ? 0x2A : 0x2B;
    if (shooter == 1) return weapon_keeps_actions(world, shooter) ? 8 : 0xD;
    return 8;
}

// @orig none: port addition (laser sight)
std::optional<World::Point> shot_muzzle(const World& world, const AnimDat& anims, ObjId shooter, int dir) {
    const Item* from = world.get(shooter);
    if (!from || !is_npc_id(shooter)) return std::nullopt;
    const AnimAction* a = anims.action(from->shape, shot_action(world, shooter));
    for (std::size_t i = 0; a && i < a->frame_count(); ++i) {
        const AnimFrame* f = a->frame(dir & 0xF, i);
        if (f && f->fires_weapon())
            return World::Point{f->muzzle_a * 16, f->muzzle_b * 16,
                                f->muzzle_z * 8 - (world.enemy_kneels(shooter) ? kKneelingDrop : 0)};
    }
    return std::nullopt;
}

// @orig 1130:1755
int fire_distance(const World& world, const AnimDat& anims, ObjId shooter, ObjId target, int dir, int dx, int dy,
                  int dz, bool* muzzle_found) {
    if (muzzle_found) *muzzle_found = false;
    const Item* from = world.get(shooter);
    if (!from) return 0;
    std::array<World::Point, 2> offsets{World::Point{dx, dy, dz}, {}};
    int tries = 1;
    if (is_npc_id(shooter)) {
        const AnimAction* a = anims.action(from->shape, shot_action(world, shooter));
        int found = 0;
        for (std::size_t i = 0; a && i < a->frame_count() && found < 2; ++i) {
            const AnimFrame* f = a->frame(dir & 0xF, i);
            if (!f || !f->fires_weapon()) continue;
            offsets[found++] = {f->muzzle_a * 16, f->muzzle_b * 16,
                                f->muzzle_z * 8 - (world.enemy_kneels(shooter) ? kKneelingDrop : 0)};
        }
        if (found == 0) return 0;
        tries = found;
    }
    if (muzzle_found) *muzzle_found = true;
    for (int i = 0; i < tries; ++i) {
        const World::Point start{from->x + offsets[i].x, from->y + offsets[i].y, ((from->z & 0xFF) + offsets[i].z) & 0xFF};
        const World::Point aim = aim_point(world, shooter, target);
        const auto distance = [&] {
            return std::max(std::abs(static_cast<std::int16_t>(start.x - aim.x)),
                            std::abs(static_cast<std::int16_t>(start.y - aim.y))) >> 4;
        };
        ObjId here = 0;
        if (!position_free(world, kProjectileShape, start, &here)) {
            if (here == target) return distance();
            continue;
        }
        const SweepResult path = sweep(world, kProjectileShape, shooter, start, aim, kSweepNoGround);
        if (path.blocker == 0 || path.blocker == target) return distance();
    }
    return 0;
}

// @orig 1110:0000
AttackProcess::AttackProcess(World& world, const AnimDat& anims, ObjId id) : world_(world), anims_(anims) {
    set_owner(id);
    set_type(kType);
    // Delays (ATTACK_1110_0000): by weapon and difficulty.
    if (const Item* weapon = world.get(world.active_weapon(id))) {
        const std::uint16_t s = weapon->shape;
        if (s == 0x386 || s == 0x388 || s == 0x38E) {
            first_delay_ = 0x3C;
            const Item* self = world.get(id);
            shot_delay_ = world.state.difficulty == 1   ? 0x78
                          : world.state.difficulty == 2 ? 0x5A
                          : self && self->shape == 0x3AC ? 0x0F
                                                          : 0x3C;
        } else {
            first_delay_ = 0x1E;
            shot_delay_ = world.state.difficulty == 1   ? first_delay_
                          : world.state.difficulty == 2 ? 0x14
                          : world.state.difficulty == 3 ? 0x0F
                                                        : 0;
        }
    }
}

void AttackProcess::set_timed(std::uint32_t now, int seconds_minus_8) {
    timed_ = true;
    timeout_ = now + static_cast<std::uint32_t>(seconds_minus_8 + 8) * 60;
}

// @orig 1110:03AA
bool AttackProcess::recently_started(std::uint32_t now) {
    const std::uint32_t limit = double_time_ ? 240 : 120;
    if (started_ != 0) {
        reference_ = started_;
        if (now <= started_ + limit) return true;
    }
    started_ = 0;
    double_time_ = false;
    return false;
}

// @orig 1110:0334
bool AttackProcess::bark_timer(std::uint32_t now) {
    if (bark_time_ == 0 || now >= bark_time_ + 0x1E0) {
        bark_time_ = now;
        return true;
    }
    return false;
}

void AttackProcess::note_sighting(std::uint32_t now) {
    seen_ = now;
    sighted_ = true;
}

bool AttackProcess::sighting_old(std::uint32_t now) const {
    return now >= seen_ + (double_time_ ? 120u : 60u);
}

// @orig 1110:13B7
bool AttackProcess::can_hit(int dir, std::uint32_t now) {
    if (recently_started(now)) return true;
    if (sighted_) return true;
    const auto r = world_.npc_record(owner());
    return fire_distance(world_, anims_, owner(), r.empty() ? 0 : word_at(r, npc::kTarget), dir) != 0;
}

// @orig 1110:141B
void AttackProcess::approach() {
    // ATTACK_1110_141b: walk towards the target (at most 12 steps, stopping
    // within 0x40), waited for.
    double_time_ = false;
    sighted_ = false;
    moved_ = true;
    if (hunt_.started && hunts()) {
        if (const Item* self = world_.get(owner())) chase(world_.location(*self));
        return;
    }
    const ObjId target = world_.npc_word(owner(), npc::kTarget);
    const Pid pid = walk_to(kernel(), world_, anims_, owner(), target, {}, 0xC, 0x40, false);
    if (pid != 0) wait_for(pid);
}

// @orig none: port addition (advanced AI)
bool AttackProcess::hunts() const {
    if (!world_.advanced_ai() || stationary_ || timed_) return false;
    const Item* self = world_.get(owner());
    return self && anims_.action(self->shape, 0x24) && anims_.action(self->shape, 0x24)->looping() &&
           anims_.action(self->shape, 0x24)->frame_count() > 1;  // else it has no walk (turrets)
}

// @orig none: port addition (advanced AI)
void AttackProcess::hear(std::uint32_t now, const World::Point& from) {
    const Item* self = world_.get(owner());
    if (!self || !hunts()) return;
    Hunt& h = hunt_;
    const bool idle = !h.started || h.stage == Hunt::Stage::Search || h.stage == Hunt::Stage::Return ||
                      h.stage == Hunt::Stage::Watch;
    if (!h.started) {
        // It did not see anybody: it only knows where the noise came from.
        h.started = true;
        h.home = world_.location(*self);
    }
    h.learn(from, now);
    if (!idle) return;  // it fights or chases already, or stays under cover
    h.stage = Hunt::Stage::Chase;
    h.blocked = 0;
    h.went = false;
    h.startled = h.fresh = true;
    // The walk of its search or its way back is dropped.
    if (h.walking) {
        h.walking = false;
        kernel().fail_processes(owner(), PathfinderProcess::kType, 1);
    }
}

// @orig none: port addition (advanced AI)
void AttackProcess::note_way(std::vector<World::Point> way) {
    hunt_.way = std::move(way);
    hunt_.way_at = kernel().ticks();
}

// With the target in sight for a while, it tells the others where it is, and
// calls the armed NPCs around that do not fight yet, as a shot of the player
// would (rouse): those that would not fight are left alone.
// @orig none: port addition (advanced AI)
void AttackProcess::shout(std::uint32_t now, const World::Point& here) {
    Hunt& h = hunt_;
    if (now < h.sight_since + Hunt::kShoutTicks || now < h.next_shout) return;
    h.next_shout = now + Hunt::kShoutAgain;
    Kernel& k = kernel();
    for (ObjId id = 2; id < 0x100; ++id) {
        const Item* other = world_.get(id);
        if (!other || id == owner() || id == world_.state.controlled_npc || (other->z & 0xFF) == 0xFE || world_.is_dead(id))
            continue;
        const int away = chebyshev(here, world_.location(*other));
        if (away > Hunt::kShoutRadius) continue;
        if (auto* attack = dynamic_cast<AttackProcess*>(k.find_process(id, AttackProcess::kType))) {
            attack->hear(now, hunt_.known);
            continue;
        }
        if (away <= Hunt::kCallRadius && world_.is_partly_in_combat_zone(*other) &&
            std::abs((here.z & 0xFF) - (other->z & 0xFF)) <= 0x40)
            rouse(k, world_, anims_, id, true);
    }
}

// After a burst, with another enemy firing from the same side, whether it goes
// round the target. One at a time, and not when badly wounded.
// @orig none: port addition (advanced AI)
bool AttackProcess::wants_flank(std::uint32_t now, const World::Point& here) {
    Hunt& h = hunt_;
    const Item* self = world_.get(owner());
    if (!self || !takes_full_bullet_damage(self->shape)) return false;  // a robot
    if (now < h.next_flank || last_shot_ <= h.flank_decided || world_.npc_hp(owner()) * 3 <= h.full_hp) return false;
    h.flank_decided = now;
    bool beside = false;
    for (const AttackProcess* other : hunters_around(kernel(), world_, owner())) {
        const Hunt& o = other->hunting();
        if (o.stage == Hunt::Stage::Flank) return false;
        beside = beside ||
                 (o.pins(now) && same_side(h.known, here, world_.location(*world_.get(other->owner()))));
    }
    return beside && rnd(world_, 100) < 25 + 10 * std::clamp<int>(world_.state.difficulty, 1, 4);
}

// @orig none: port addition (advanced AI)
void AttackProcess::walk_hunting(HuntWalk::Order order) {
    moved_ = true;
    const Pid pid = hunt_walk(kernel(), world_, anims_, owner(), std::move(order));
    if (pid == 0) return;
    hunt_.walking = true;
    wait_for(pid);
}

// Walks to where the target was last known, a few steps at a time.
// @orig none: port addition (advanced AI)
void AttackProcess::chase(const World::Point& here) {
    // It is there already, or as near as it can go (a target on a ledge).
    if (chebyshev(here, hunt_.known) <= 0x50 || (hunt_.went && chebyshev(hunt_.goal, hunt_.known) <= 0x40)) {
        hunt_.went = false;
        if (hunt_.seen_at == kernel().ticks()) {
            // In sight, but too steep a shot (run): it steps back.
            walk_hunting({HuntWalk::Aim::Explore, hunt_.known, Hunt::kChaseSteps, {hunt_.known, here}, 0, 0, false});
        } else {
            sleep(30);
        }
        return;
    }
    hunt_.goal = hunt_.known;
    walk_hunting({HuntWalk::Aim::Reach, hunt_.known, Hunt::kChaseSteps, {}, 0, 0});
}

// After each burst and each hit it took, whether it goes under cover. Far from
// the target it does as soon as it sees him, then after two bursts or more.
// @orig none: port addition (advanced AI)
bool AttackProcess::wants_cover(std::uint32_t now, const World::Point& here) {
    Hunt& h = hunt_;
    const ObjId id = owner();
    const Item* self = world_.get(id);
    if (!self || !takes_full_bullet_damage(self->shape)) return false;  // a robot
    const std::uint32_t hit = last_hit(world_, id);
    const bool hurt = hit > h.decided_at, fired = last_shot_ > h.decided_at;
    const bool fresh = std::exchange(h.fresh, false);
    if (last_shot_ > h.burst_seen) ++h.bursts;
    h.burst_seen = last_shot_;
    if (!hurt && !fired && !fresh) return false;
    if (!h.fell_back && world_.npc_hp(id) * 3 <= h.full_hp) {
        h.decided_at = now;
        return true;
    }
    const bool far = chebyshev(here, h.known) > Hunt::kFarAway && now >= h.no_cover_until &&
                     (fresh || h.bursts >= Hunt::kFarBursts);
    if (far && fresh) {
        h.decided_at = now;
        return true;
    }
    if (!hurt && !fired) return false;
    // Not before it fired since the last time: it is there to fight.
    if (!(far && fired) && (now < h.next_cover || last_shot_ <= h.next_cover)) return false;
    h.decided_at = now;
    // One of the group fights when the others hide.
    int hiding = 0, fighting = 0;
    for (const AttackProcess* other : hunters_around(kernel(), world_, id)) {
        hiding += other->hunting().hiding();
        fighting += other->hunting().pins(now);
    }
    if (hiding > 0 && hiding >= fighting) return false;
    const int chance = std::max(far ? Hunt::kFarCoverChance : 0,
                                10 + 10 * std::clamp<int>(world_.state.difficulty, 1, 4) + (hurt ? 35 : 0));
    return rnd(world_, 100) < chance;
}

// @orig none: port addition (advanced AI)
void AttackProcess::go_under_cover() {
    walk_hunting({hunt_.retreating ? HuntWalk::Aim::Retreat : HuntWalk::Aim::Cover, hunt_.known, 0, {}, 0, 0, false});
}

// What it can do on the spot, its weapon drawn and aimed, after a burst, a hit
// or a shot that comes its way. Out of the line of fire first: kneeling behind
// something low, or a step or two aside; then in the open.
// @orig none: port addition (advanced AI)
AttackProcess::Dodges AttackProcess::find_dodges(std::uint32_t now, const World::Point& here) {
    Dodges out;
    Hunt& h = hunt_;
    const ObjId id = owner();
    const Item* self = world_.get(id);
    if (!self || !can_kneel(anims_, self->shape) || !weapon_drawn(world_, id) || kneeling(world_, id)) return out;
    const bool fired = last_shot_ > h.dodge_decided, hurt = last_hit(world_, id) > h.dodge_decided;
    const bool aimed_at = h.under_fire > h.dodge_decided;
    if (!fired && (now < h.next_dodge || (!hurt && !aimed_at))) return out;
    const int dir = closest_direction_in_range(here.x, here.y, h.known.x, h.known.y, 16, 0, 15);
    const int off = std::abs(dir - (world_.npc_direction(id) & 0xF));
    if (std::min(off, 16 - off) > 2) return out;  // it turns to him first
    h.dodge_decided = now;

    const bool low = !in_line_of_fire(world_, anims_, id, here, h.known, true, false);
    Dodge open;
    const RouteSearch floor(world_, anims_, id, EnemyMoves::kStepRight, here, -1, 0);
    const int first = rnd(world_, 2) == 0 ? 1 : -1;
    for (const int side : {first, -first}) {
        World::Point at = here;
        for (int strides = 1; strides <= 2 && !out.hidden; ++strides) {
            const std::uint16_t action =
                side > 0 ? (strides == 1 ? EnemyMoves::kStepRight : EnemyMoves::kStepRightOn)
                         : (strides == 1 ? EnemyMoves::kStepLeft : EnemyMoves::kStepLeftOn);
            const ActionTest step = test_action(world_, anims_, id, action, dir, at);
            if (!step.ok || floor.dangerous(step.end)) break;
            at = step.end;
            if (!in_line_of_fire(world_, anims_, id, at, h.known, false, false)) out.hidden = {false, side, strides};
            else if (!open && in_line_of_fire(world_, anims_, id, at, h.known, false, true))
                open = {false, side, strides};
        }
    }
    if (low) out.hidden = {true, 0, 0};
    // No need to go elsewhere for cover then, most of the time.
    if (out.hidden && rnd(world_, 100) >= Hunt::kHiddenDodgeChance) {
        out.hidden = {};
        out.stays = rnd(world_, 100) < Hunt::kStayChance;
    }
    const int chance = 10 + 8 * std::clamp<int>(world_.state.difficulty, 1, 4) + (hurt ? 20 : 0) + (aimed_at ? 15 : 0);
    if (now >= h.next_dodge && rnd(world_, 100) < chance) {
        // Kneeling in the open is for those that are far enough to be missed.
        const bool far = chebyshev(here, h.known) > 0xA0;
        if (open && (!far || rnd(world_, 100) < 65)) out.open = open;
        else if (far) out.open = {true, 0, 0};
    }
    return out;
}

// @orig none: port addition (advanced AI)
void AttackProcess::start_dodge(std::uint32_t now, const Dodge& dodge, bool hidden) {
    Hunt& h = hunt_;
    h.blocked = 0;
    h.hidden_at = now;
    h.hide_until = now + (hidden ? Hunt::kLowTicks + static_cast<std::uint32_t>(rnd(world_, Hunt::kLowMore))
                                 : Hunt::kDuckTicks + static_cast<std::uint32_t>(rnd(world_, Hunt::kDuckMore)));
    if (dodge.kneel) {
        h.stage = Hunt::Stage::Low;
        ++h.kneels;
        const Pid pid = do_anim(kernel(), world_, anims_, owner(), EnemyMoves::kKneelDown, kDirCurrent, 10000, false);
        if (pid != 0) wait_for(pid);
        return;
    }
    h.stage = Hunt::Stage::Aside;
    h.side = dodge.side;
    h.aside_hidden = hidden;
    if (const Item* self = world_.get(owner())) h.aside_from = world_.location(*self);
    h.aside_dir = closest_direction_in_range(h.aside_from.x, h.aside_from.y, h.known.x, h.known.y, 16, 0, 15);
    ++h.side_steps;
    const std::uint16_t step = dodge.side > 0 ? EnemyMoves::kStepRight : EnemyMoves::kStepLeft;
    const std::uint16_t on = dodge.side > 0 ? EnemyMoves::kStepRightOn : EnemyMoves::kStepLeftOn;
    if (dodge.strides == 1) step_aside(h.aside_dir, {step});
    else step_aside(h.aside_dir, {step, on});
}

// @orig none: port addition (advanced AI)
void AttackProcess::step_aside(int dir, std::initializer_list<std::uint16_t> strides) {
    const ObjId id = owner();
    Pid last = 0;
    for (const std::uint16_t action : strides) last = do_anim(kernel(), world_, anims_, id, action, dir, 10000, false);
    if (last == 0) return;
    hunt_.stepping = true;
    do_anim(kernel(), world_, anims_, id, 4, dir, 10000, false);
    wait_for(last);
}

// Back from where it hid, to shoot. The two strides of a walk are not as long,
// nor the two sides: those that take it where it has a line of fire, or else
// nearest to where it came from. It goes back along the same line, unless the
// target has moved much.
// @orig none: port addition (advanced AI)
void AttackProcess::step_back() {
    const ObjId id = owner();
    const Item* self = world_.get(id);
    if (!self) return;
    const World::Point here = world_.location(*self);
    int dir = closest_direction_in_range(here.x, here.y, hunt_.known.x, hunt_.known.y, 16, 0, 15);
    const int off = std::abs(dir - hunt_.aside_dir);
    if (std::min(off, 16 - off) <= 2) dir = hunt_.aside_dir;
    const std::uint16_t step = hunt_.side > 0 ? EnemyMoves::kStepLeft : EnemyMoves::kStepRight;
    const std::uint16_t on = hunt_.side > 0 ? EnemyMoves::kStepLeftOn : EnemyMoves::kStepRightOn;
    const RouteSearch floor(world_, anims_, id, step, here, -1, 0);
    const ActionTest first = test_action(world_, anims_, id, step, dir, here);
    const ActionTest other = test_action(world_, anims_, id, on, dir, here);
    const ActionTest both = first.ok ? test_action(world_, anims_, id, on, dir, first.end) : ActionTest{};
    int best = 0, best_cost = 0;
    const ActionTest* ways[] = {&first, &other, &both};
    for (int k = 0; k < 3; ++k) {
        const World::Point end = ways[k]->end;
        if (!ways[k]->ok || floor.dangerous(end)) continue;
        const int cost = 1 + chebyshev(end, hunt_.aside_from) +
                         (in_line_of_fire(world_, anims_, id, end, hunt_.known, false, true) ? 0 : 0x1000);
        if (best == 0 || cost < best_cost) best = k + 1, best_cost = cost;
    }
    if (best == 1) step_aside(dir, {step});
    else if (best == 2) step_aside(dir, {on});
    else if (best == 3) step_aside(dir, {step, on});
}

// @orig none: port addition (advanced AI)
void AttackProcess::rise() {
    const Pid pid = do_anim(kernel(), world_, anims_, owner(), EnemyMoves::kRise, kDirCurrent, 10000, false);
    if (pid != 0) wait_for(pid);
}

// Going under cover, waiting there, coming out. False: that is over, or the
// target is in sight, and the fight goes on.
// @orig none: port addition (advanced AI)
bool AttackProcess::cover_round(std::uint32_t now, const World::Point& here, bool woke, std::uint32_t result,
                                bool sees) {
    Hunt& h = hunt_;
    const ObjId id = owner();
    const auto over = [&](std::uint32_t wait) {
        h.stage = Hunt::Stage::Chase;
        h.blocked = 0;
        h.bursts = 0;
        h.next_cover = now + wait;
        h.decided_at = now;
        // Time to draw its weapon and shoot.
        h.next_dodge = now + 2 * Hunt::kDodgeAgain + static_cast<std::uint32_t>(rnd(world_, Hunt::kDodgeMore));
        return false;
    };
    // After a dodge, it shoots: not the next one before.
    const auto fight = [&] {
        h.stage = Hunt::Stage::Chase;
        h.dodge_decided = now;
        h.next_dodge = now + Hunt::kDodgeAgain + static_cast<std::uint32_t>(rnd(world_, Hunt::kDodgeMore));
        moved_ = true;
        return false;
    };
    const bool hit = last_hit(world_, id) > h.hidden_at;
    switch (h.stage) {
    case Hunt::Stage::Cover: {
        // A hit ends a walk, as in the original: all the more reason to go.
        if (woke && wake_failed() && ++h.cover_tries < Hunt::kCoverTries) {
            go_under_cover();
            return true;
        }
        // Nowhere to hide around here: not again for a while.
        if (!woke || result != HuntWalk::kArrived) {
            h.no_cover_until = now + 600;
            return over(600);
        }
        ++h.covers;
        h.stage = Hunt::Stage::Hide;
        h.hidden_at = now;
        h.hide_until = now + (h.retreating ? Hunt::kAmbushTicks + rnd(world_, Hunt::kAmbushMore)
                                     : Hunt::kHideTicks + rnd(world_, Hunt::kHideMore));
        const int dir = direction_8(here.x, here.y, h.known.x, h.known.y);
        const Pid turned = turn_to(kernel(), world_, anims_, id, dir, true, !weapon_drawn(world_, id));
        if (turned != 0) wait_for(turned);
        // Behind something low: on its knees.
        const Item* self = world_.get(id);
        if (self && can_kneel(anims_, self->shape) && in_line_of_fire(world_, anims_, id, here, h.known, false, false) &&
            !in_line_of_fire(world_, anims_, id, here, h.known, true, false)) {
            ++h.kneels;
            const Pid down = do_anim(kernel(), world_, anims_, id, EnemyMoves::kKneelDown, dir, 10000, false);
            if (down != 0) wait_for(down);
        }
        return true;
    }
    case Hunt::Stage::Hide:
        // Found: it fights from where it is.
        if (!sees && !hit && now < h.hide_until) {
            sleep(10);
            return true;
        }
        if (kneeling(world_, id)) {
            // It only has to stand up to see him.
            rise();
            over(240 + rnd(world_, 240));
            return true;
        }
        if (sees || hit) return over(120);
        h.stage = Hunt::Stage::Peek;
        walk_hunting({HuntWalk::Aim::Expose, h.known, 0, {}, 0, 0});
        return true;
    case Hunt::Stage::Flank:
        // A hit ends the walk: it goes on, a few times.
        if (woke && wake_failed() && ++h.flank_tries < Hunt::kCoverTries) {
            walk_hunting({HuntWalk::Aim::Flank, h.known, 0, {}, 0, 0, false});
            return true;
        }
        h.flanks += woke && result == HuntWalk::kArrived;
        h.next_flank = now + Hunt::kFlankAgain;
        return over(240);
    case Hunt::Stage::Low:
        // Up again when hit, when the target is on it, or to shoot.
        if (kneeling(world_, id) && !hit && now < h.hide_until && chebyshev(here, h.known) > 0x80) {
            sleep(std::min<std::uint32_t>(10, h.hide_until - now));
            return true;
        }
        fight();
        if (!kneeling(world_, id)) return false;  // something made it stand up
        rise();
        return true;
    case Hunt::Stage::Aside: {
        const bool stepped = std::exchange(h.stepping, false);
        if (sees || (stepped && wake_failed())) return fight();  // found there
        if (h.aside_hidden) {
            if (!hit && now < h.hide_until) {
                sleep(std::min<std::uint32_t>(10, h.hide_until - now));
                return true;
            }
            h.aside_hidden = false;
            step_back();
            if (h.stepping) return true;
        }
        // Not in sight from there: it walks out.
        h.stage = Hunt::Stage::Peek;
        walk_hunting({HuntWalk::Aim::Expose, h.known, 0, {}, 0, 0});
        return true;
    }
    default:  // Peek: in sight, it shoots; else it goes and looks
        return over(240 + rnd(world_, 240));
    }
}

// @orig none: port addition (advanced AI)
bool AttackProcess::hunt(std::uint32_t now, const Item& self, const Item& target) {
    Hunt& h = hunt_;
    Kernel& k = kernel();
    const ObjId id = owner();
    const World::Point here = world_.location(self), at = world_.location(target);
    if (!h.started) {
        // What started the fight told it where the target is.
        h.started = true;
        h.home = here;
        h.learn(at, now);
        h.seen_at = now;
    }
    const bool woke = h.walking;
    const std::uint32_t result = woke ? wake_result() : std::uint32_t{HuntWalk::kStopped};
    h.walking = false;
    if (woke) {
        h.blocked = result == HuntWalk::kBlocked ? h.blocked + 1 : 0;
        h.went = h.stage == Hunt::Stage::Chase && result == HuntWalk::kArrived;
    }
    const auto enter = [&](Hunt::Stage stage) {
        h.stage = stage;
        h.blocked = 0;
    };

    h.full_hp = std::max<int>(h.full_hp, world_.npc_hp(id));

    // Keeping watch, it only sees in front of it, as a guard does.
    const bool sees = h.stage == Hunt::Stage::Watch ? sees_controlled(world_, anims_, id)
                                                    : sees_target(world_, anims_, id, target.id);
    if (!sees) h.sight_since = 0;
    else if (h.sight_since == 0) h.sight_since = now;
    if (h.stage >= Hunt::Stage::Cover) {
        if (sees) {
            h.learn(at, now);
            h.seen_at = now;
        }
        if (cover_round(now, here, woke, result, sees)) return true;
    }
    if (sees || recently_hit(world_, id, now)) {
        if (h.stage != Hunt::Stage::Chase) {
            enter(Hunt::Stage::Chase);
            h.fresh = true;
        }
        h.learn(at, now);
        h.startled = false;
        if (sees) {
            h.seen_at = now;
            shout(now, here);
            if (wants_flank(now, here)) {
                h.flank_tries = 0;
                enter(Hunt::Stage::Flank);
                walk_hunting({HuntWalk::Aim::Flank, h.known, 0, {}, 0, 0, false});
                return true;
            }
            // Badly wounded, it falls back first (wants_cover).
            const bool spent = !h.fell_back && world_.npc_hp(id) * 3 <= h.full_hp;
            const Dodges dodges = spent ? Dodges{} : find_dodges(now, here);
            if (dodges.hidden) {
                h.bursts = 0;
                h.decided_at = now;
                start_dodge(now, dodges.hidden, true);
                return true;
            }
            if (!dodges.stays && wants_cover(now, here)) {
                h.retreating = !h.fell_back && world_.npc_hp(id) * 3 <= h.full_hp;
                h.fell_back = h.fell_back || h.retreating;
                h.cover_tries = 0;
                enter(Hunt::Stage::Cover);
                go_under_cover();
                return true;
            }
            if (dodges.open) {
                start_dodge(now, dodges.open, false);
                return true;
            }
            if (woke && result == HuntWalk::kSaw) force_sight();
            return false;
        }
    } else if (h.stage == Hunt::Stage::Chase && h.seen_at != 0 && now < h.seen_at + Hunt::kScentTicks) {
        h.learn(at, now);
    }
    // On the alert: it turns to the noise and listens, then goes and looks.
    if (std::exchange(h.startled, false)) {
        const int dir = direction_8(here.x, here.y, h.known.x, h.known.y);
        const Pid turned = turn_to(k, world_, anims_, id, dir, true, !weapon_drawn(world_, id));
        if (turned != 0) wait_for(turned);
        sleep(Hunt::kListenTicks + rnd(world_, Hunt::kListenMore));
        return true;
    }
    // Just lost: the original's round (it may go on firing for a while).
    if (h.stage == Hunt::Stage::Chase && h.seen_at != 0 && now < h.seen_at + Hunt::kReactionTicks) return false;

    if (h.stage == Hunt::Stage::Chase) {
        const bool there = chebyshev(here, h.known) <= 0x50 || (h.went && chebyshev(h.goal, h.known) <= 0x40);
        if (!there && h.blocked < 3) {
            if (h.blocked != 0 && !woke) h.blocked = 0;
            if (h.blocked != 0) sleep(15);
            h.went = false;
            h.goal = h.known;
            walk_hunting({HuntWalk::Aim::Reach, h.known, Hunt::kChaseSteps, {}, 0, 0});
            return true;
        }
        enter(Hunt::Stage::Search);
        h.searched.assign(1, h.known);
        h.searched.push_back(here);
    } else if (h.stage == Hunt::Stage::Search && woke) {
        // It looks around where it came.
        h.searched.push_back(here);
        const Pid turned = turn_to(k, world_, anims_, id, rnd(world_, 8) * 2, true, !weapon_drawn(world_, id));
        if (turned != 0) wait_for(turned);
        sleep(30);
        return true;
    }
    if (h.stage == Hunt::Stage::Search) {
        if (h.searched.size() < 2 + Hunt::kSearchPoints && h.blocked < 2) {
            // The others' places too, when they search around the same one.
            std::vector<World::Point> searched = h.searched;
            for (const AttackProcess* other : hunters_around(k, world_, id)) {
                const Hunt& o = other->hunting();
                if ((o.stage != Hunt::Stage::Search && o.stage != Hunt::Stage::Return) || chebyshev(o.known, h.known) > 0x200) continue;
                searched.insert(searched.end(), o.searched.begin(), o.searched.end());
                if (o.stage == Hunt::Stage::Search && o.walking && !o.way.empty()) searched.push_back(o.way.back());
            }
            walk_hunting({HuntWalk::Aim::Explore, h.known, 0, std::move(searched), h.heading_x, h.heading_y});
            return true;
        }
        enter(Hunt::Stage::Return);
    }
    if (h.stage == Hunt::Stage::Return) {
        const bool back = chebyshev(here, h.home) <= 0x50 || (woke && result == HuntWalk::kArrived);
        if (!back && h.blocked < 3) {
            walk_hunting({HuntWalk::Aim::Reach, h.home, 0, {}, 0, 0});
            return true;
        }
        enter(Hunt::Stage::Watch);
    }
    if (rnd(world_, 15) == 0)
        turn_to(k, world_, anims_, id, rnd(world_, 8) * 2, true, !weapon_drawn(world_, id));
    sleep(10);
    return true;
}

// @orig ?: ATTACK.C helper (segment 1110), not split yet
int AttackProcess::target_direction(ObjId target, int dirs) const {
    const Item* self = world_.get(owner());
    const Item* t = world_.get(target);
    if (!self || !t) return 0;
    const int d = closest_direction_in_range(self->x, self->y, t->x, t->y, dirs, 0, dirs - 1);
    return dirs == 8 ? d * 2 : d;
}

// @orig ?: ATTACK.C barks (segment 1110), not split yet
bool AttackProcess::bark(std::uint16_t shape) {
    // Sound tables DS:1FFD..2031.
    static constexpr std::uint16_t kGuard[] = {0x15, 0x78, 0x80, 0x83, 0xDC, 0xDD};    // shapes 0x2FD, 0x319
    static constexpr std::uint16_t kShape384[] = {0xF7, 0xF8, 0xF9, 0xFA, 0xFB, 0xE7};
    static constexpr std::uint16_t kShape371[] = {0xFC, 0xFD, 0xFE, 0xC8};
    static constexpr std::uint16_t kShape4D1[] = {0xCC, 0xCD, 0xCE, 0xCF};  // and 0x528
    static constexpr std::uint16_t kShape1B4[] = {0xC7, 0xCA, 0xC9};
    std::int16_t sound = -1;
    switch (shape) {
    case 0x2FD: case 0x319: sound = static_cast<std::int16_t>(kGuard[crt_rnd(world_, 6)]); break;
    case 0x384: sound = static_cast<std::int16_t>(kShape384[crt_rnd(world_, 6)]); break;
    case 0x371: sound = static_cast<std::int16_t>(kShape371[crt_rnd(world_, 4)]); break;
    case 0x4D1: case 0x528: sound = static_cast<std::int16_t>(kShape4D1[crt_rnd(world_, 4)]); break;
    case 0x1B4: sound = static_cast<std::int16_t>(kShape1B4[crt_rnd(world_, 3)]); break;
    default: break;
    }
    if (sound == -1) return false;
    play_bark(sound);
    return true;
}

void AttackProcess::play_bark(std::int16_t sfx) {
    sound_ = sfx;
    if (Audio* audio = world_.audio()) audio->sources.play(world_, sfx, owner());
}

// @orig ?: ATTACK.C barks (segment 1110), not split yet
bool AttackProcess::bark_playing() {
    if (sound_ == -1) return false;
    if (Audio* audio = world_.audio(); audio && audio->sources.is_playing(sound_, owner())) return true;
    sound_ = -1;
    return false;
}

// @orig ?: ATTACK.C shot (segment 1110), not split yet
void AttackProcess::fire(std::uint32_t now, ObjId weapon_id) {
    const ObjId id = owner();
    auto r = world_.npc_record(id);
    int burst = 1;
    if (const Item* weapon = world_.get(weapon_id)) {
        burst = dtable::weapon(weapon->shape).burst();
        if (burst >= 3 && ((double_time_ && rnd(world_, 2) == 0) || rnd(world_, 5) == 0)) {
            r[npc::kLongBurst] = 1;
            burst *= 4;
        }
    }
    const Pid pid = do_anim(kernel(), world_, anims_, id, 8, kDirCurrent, 0, false);
    last_shot_ = now;
    if (started_ == 0) started_ = now;
    burst_left_ = burst;
    if (pid == 0) return;
    wait_for(pid);
    if (--burst_left_ != 0) listening_ = pid;
}

// @orig 1110:22CA
void AttackProcess::next_burst_shot() {
    // Message handler 1110:22CA, on the end of the animation listened to.
    const ObjId id = owner();
    const auto r = world_.npc_record(id);
    const ObjId target = r.empty() ? 0 : word_at(r, npc::kTarget);
    // The burst ends with the target's death, or when the shot animation
    // listened to failed (its flag 0x20).
    if (world_.is_dead(target) || wake_failed()) {
        burst_left_ = 0;
        return;
    }
    // The direction is not doubled for 8-direction actions, as in the original.
    const Item* self = world_.get(id);
    const Item* t = world_.get(target);
    const int dirs = action_directions(world_, anims_, id, 8);
    const int dir = self && t ? closest_direction_in_range(self->x, self->y, t->x, t->y, dirs, 0, dirs - 1) : 0;
    const Pid pid = do_anim(kernel(), world_, anims_, id, 8, dir, 1, false);
    last_shot_ = kernel().ticks();
    if (pid == 0) return;
    wait_for(pid);
    if (--burst_left_ != 0) {
        listening_ = pid;
        return;
    }
    world_.npc_record(id)[npc::kLongBurst] = 0;
    if (self && self->shape != 0x338 && self->shape != 0x4E6 && !controlled_npc_still(world_, kernel().ticks()) &&
        rnd(world_, 2) == 0) {
        sleep(60);
    }
}

// @orig 1110:06B9 1110:14F6
void AttackProcess::run() {
    if (listening_ != 0) {
        listening_ = 0;
        next_burst_shot();
        return;
    }
    Kernel& k = kernel();
    const ObjId id = owner();
    Item* self = world_.get(id);
    auto r = world_.npc_record(id);
    if (!self || r.empty()) return;
    const int dir = world_.npc_direction(id) & 0xF;
    const std::uint32_t now = k.ticks();
    const std::uint16_t shape = self->shape;
    if (actor_busy(k, id)) return;
    const ObjId weapon = world_.active_weapon(id);

    const ObjId controlled = world_.state.controlled_npc;
    if (word_at(r, npc::kTarget) != controlled) set_target(k, world_, anims_, id, controlled != 0 ? controlled : 1);
    const ObjId target = word_at(r, npc::kTarget);
    const Item* t = world_.get(target);
    if (!t || (t->z & 0xFF) == 0xFE || world_.is_dead(target) || !world_.is_partly_in_combat_zone(*t)) {
        set_target(k, world_, anims_, id, 0);
        if (stationary_) return;
        // Wander to a random point within 0x200 (12 steps at most, stopping
        // within 0x40, turning to the point at the end).
        World::Point goal = world_.location(*self);
        goal.x += rnd(world_, 0x401) - 0x200;
        goal.y += rnd(world_, 0x401) - 0x200;
        moved_ = true;
        const Pid pid = walk_to(k, world_, anims_, id, 0, goal, 0xC, 0x40, true);
        if (pid != 0) wait_for(pid);
        return;
    }

    const std::uint16_t stance_action = in_combat(world_, id) ? 4 : 0;
    int dirs = action_directions(world_, anims_, id, stance_action);
    int target_dir = -1;

    if (timed_) {
        if (timeout_ < now) {
            timed_ = false;
            // NPC_10f0_2cc6: activity 5 without the activity change.
            set_word(r, npc::kPreviousActivity, word_at(r, npc::kActivity));
            set_word(r, npc::kActivity, 5);
        } else if (stance_action == 4) {
            if (rnd(world_, 3) == 0) {
                if (rnd(world_, 3) == 0) {
                    turn_to(k, world_, anims_, id, crt_rnd(world_, 16), true, !weapon_drawn(world_, id));
                    return;
                }
                if (!weapon_drawn(world_, id)) return;
                if (target_direction(target, dirs) != dir) return;
                if (bark_playing()) return;
                int burst = 1;
                if (const Item* w = world_.get(weapon)) {
                    burst = dtable::weapon(w->shape).burst();
                    if (burst < 3) {
                        burst = 1;
                    } else if ((double_time_ && rnd(world_, 2) == 0) || rnd(world_, 5) == 0) {
                        r[npc::kLongBurst] = 1;
                        burst *= 4;
                    }
                }
                const Pid pid = do_anim(k, world_, anims_, id, 8, kDirCurrent, 0, false);
                last_shot_ = now;
                if (started_ == 0) started_ = now;
                burst_left_ = burst;
                if (pid == 0) return;
                wait_for(pid);
                if (--burst_left_ != 0) listening_ = pid;
                return;
            }
            const std::uint16_t last = word_at(r, npc::kLastAnim);
            do_anim(k, world_, anims_, id, last == 0xB || last == 0x10 ? 7 : 0xB, kDirCurrent, 0, false);
            return;
        }
    }

    // Port addition (advanced AI): out of its sight, the target is hunted.
    if (hunts() && hunt(now, *self, *t)) return;

    if (target_dir == -1) target_dir = target_direction(target, dirs);
    const int distance = chebyshev3(*self, *t);
    const bool steep = std::abs((self->z & 0xFF) - (t->z & 0xFF)) * 2 >= distance;
    const bool visible = world_.is_mostly_in_combat_zone(*self);
    if ((!stationary_ && !visible) || steep) {
        approach();
        return;
    }

    if (target_dir == dir) {
        const int roll = crt_rnd(world_, 10);
        if (!visible) {
            sleep(20);
            return;
        }
        const bool go = moved_ || recently_started(now) || controlled_npc_still(world_, now) || roll < 3 ||
                        (cautious_ && roll < 4);
        if (!go) {
            sleep(20);
            return;
        }
        moved_ = false;
        const bool hit_possible = recently_hit(world_, id, now) || can_hit(target_dir, now);
        if (sighted_ && (rnd(world_, 5) == 0 || sighting_old(now))) sighted_ = false;
        if (!hit_possible) {
            if (!stationary_) {
                approach();
                return;
            }
            sleep(15);
            return;
        }
        if (!barked_) {
            barked_ = true;
            if (rnd(world_, 3) == 0 && bark(shape)) return;
        } else if (bark_timer(now) && (shape == 0x2DF || shape == 0x383)) {
            static constexpr std::uint16_t kShape2DF[] = {0x82, 0x84, 0x85};
            static constexpr std::uint16_t kShape383[] = {0x9B, 0x9C, 0x9D, 0x9E, 0x9F};
            play_bark(static_cast<std::int16_t>(shape == 0x2DF ? kShape2DF[crt_rnd(world_, 3)] : kShape383[crt_rnd(world_, 5)]));
            return;
        }
        if (!weapon_drawn(world_, id)) {
            started_ = now;
            do_anim(k, world_, anims_, id, 7, kDirCurrent, 10000, true);
            return;
        }
        if (bark_playing()) return;
        const std::uint32_t since_start = now - reference_;
        if (since_start <= first_delay_) {
            if (since_start != 0) sleep(first_delay_ - since_start);
            return;
        }
        const std::uint32_t since_shot = now - last_shot_;
        if (since_shot <= shot_delay_) {
            sleep(shot_delay_ - since_shot);
            return;
        }
        fire(now, weapon);
        return;
    }

    bool hit_possible = false;
    if (recently_started(now) || forced_sight_) {
        note_sighting(now);
        forced_sight_ = false;
        hit_possible = true;
    } else {
        if (dirs != 16) {
            dirs = 16;
            target_dir = target_direction(target, 16);
        }
        hit_possible = fire_distance(world_, anims_, id, target, target_dir) != 0;
        if (hit_possible) note_sighting(now);
    }
    const bool drawn = weapon_drawn(world_, id);
    if (!drawn && hit_possible) {
        started_ = now;
        do_anim(k, world_, anims_, id, 7, kDirCurrent, 10000, true);
        return;
    }
    if (hit_possible || stationary_) {
        turn_to(k, world_, anims_, id, target_dir, true, !drawn);
        return;
    }
    approach();
}

}  // namespace crusader
