#include "engine/world/moving_fire.hpp"

#include "engine/world/actor_anim.hpp"
#include "engine/world/aim_mode.hpp"
#include "engine/world/no_regret_moves.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace crusader {

// @orig none: port addition (fire on the move)
bool armed_advance(std::uint16_t action) { return action == 0x24 || action == 0x2C; }

// @orig none: port addition (fire on the move)
std::uint16_t armed_move(std::uint16_t action) {
    return action == 1 ? 0x24 : 0;
}

// @orig none: port addition (fire on the move)
bool moving_fire_action(const World& world, ObjId actor, std::uint16_t action) {
    if (!world.fire_on_move() || actor != 1 || world.state.controlled_npc != 1) return false;
    switch (action) {
    case 2: case 0x2D:              // retreat
    case 0x24: case 0x2C:           // advance
    case 0x1C: case 0x1D:           // side steps
        return true;
    default:
        return action != NoRegretMoves::kFrontRoll && is_no_regret_move(world, actor, action);
    }
}

// @orig none: port addition (fire on the move)
bool steers(const World& world, std::uint16_t action) {
    return forward_locomotion(action) || (world.fire_on_move() && armed_advance(action));
}

// @orig none: port addition (fire on the move)
bool fires_moving(const Kernel& kernel, const World& world, bool keeps_moving) {
    const ObjId npc = world.state.controlled_npc;
    if (!world.fire_on_move() || npc != 1) return false;
    if (const ActorAnimProcess* anim = current_anim(kernel, npc)) return moving_fire_action(world, npc, anim->action());
    return keeps_moving && moving_fire_action(world, npc, world.npc_word(npc, npc::kLastAnim));
}

// @orig none: port addition (fire on the move)
bool running_armed(const World& world) {
    if (!world.fire_on_move() || world.state.controlled_npc != 1) return false;
    const std::uint16_t last = world.npc_word(1, npc::kLastAnim);
    return last != 1 && forward_locomotion(last);
}

// @orig none: port addition (fire on the move)
bool fires_without_aiming(const World& world, ObjId shooter) {
    if (shooter != 1) return false;
    const std::uint16_t last = world.npc_word(shooter, npc::kLastAnim);
    return moving_fire_action(world, shooter, last) && !aim_action(last);
}

// @orig none: port addition (fire on the move)
std::optional<World::Point> moving_aim(const World& world, const World::Point& from, int dir) {
    constexpr double kDistance = 200;  // the crosshair's
    const GameState::Aim& aim = world.state.aim;
    if (aim.crosshair == -1 || aim.angle < 0 || aim.angle > 360) return std::nullopt;
    const double heading = (aim.angle + 90) / 22.5;  // 0 is -y, clockwise, 16 a turn
    if (std::abs(std::remainder(heading - dir, 16.0)) > 2) return std::nullopt;
    const double radians = heading * std::numbers::pi / 8;
    return World::Point{from.x + static_cast<std::int32_t>(std::lround(std::sin(radians) * kDistance)),
                        from.y - static_cast<std::int32_t>(std::lround(std::cos(radians) * kDistance)), from.z};
}

// @orig none: port addition (fire on the move)
void arm_walk(const Kernel& kernel, World& world) {
    if (!world.fire_on_move() || world.state.controlled_npc != 1 || world.state.avatar_in_stasis) return;
    if (!world.get(world.active_weapon(1))) return;
    world.state.armed_walk_until = kernel.ticks() + kArmedWalkTicks;
}

// @orig none: port addition (fire on the move)
bool walks_armed(const Kernel& kernel, const World& world) {
    return world.fire_on_move() && world.state.controlled_npc == 1 &&
           kernel.ticks() < world.state.armed_walk_until && world.get(world.active_weapon(1));
}

// @orig none: port addition (fire on the move)
std::uint32_t action_ticks(const World& world, const AnimDat& anims, ObjId actor, std::uint16_t action) {
    const Item* item = world.get(actor);
    const AnimAction* a = item ? anims.action(item->shape, remap_action(world, actor, action)) : nullptr;
    if (!a) return 0;
    return static_cast<std::uint32_t>(a->frame_count()) * std::max<std::uint32_t>(a->ticks_per_frame(), 1);
}

// @orig none: port addition (fire on the move)
bool shot_gone(const Kernel& kernel, const World& world, const AnimDat& anims) {
    const ObjId npc = world.state.controlled_npc;
    const Item* item = world.get(npc);
    const ActorAnimProcess* anim = current_anim(kernel, npc);
    if (!item || !anim) return false;
    const std::uint16_t action = anim->action();
    if (action != 8 && action != 0xD && action != 0x36 && action != 0x2A && action != 0x2B && action != 0x32)
        return false;
    if (world.npc_word(npc, npc::kLastAnim) != action) return false;  // not started yet
    const AnimAction* a = anims.action(item->shape, action);
    const std::size_t shown = world.npc_record(npc)[npc::kAnimFrame];
    for (std::size_t i = 0; a && i <= shown && i < a->frame_count(); ++i) {
        const AnimFrame* f = a->frame(world.npc_direction(npc), i);
        if (f && f->fires_weapon()) return true;
    }
    return false;
}

}  // namespace crusader
