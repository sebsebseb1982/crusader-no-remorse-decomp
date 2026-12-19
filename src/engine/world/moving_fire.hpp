#pragma once
// Port addition, the FIRE ON THE MOVE option (GameConfig::fire_on_move,
// World::fire_on_move): the Silencer fires while he walks.
//
// In the original a shot is an action of its own (8, kneeling 0x2A), which he
// only starts when no other plays: moving, the fire key does nothing. With the
// option, CombatControl::fire sends the shot during the moves made at a walk
// that show his gun (moving_fire_action: advance, retreat, side steps, No
// Regret's crouched steps), from the muzzle of the shot action's firing frame in his
// direction, as the AutoFirer does, without playing that action: the stride
// goes on. Nothing else changes: the rounds, the bursts and the rate of fire
// are those he has standing (the shot action's length between two shots; the
// shotgun's pump and the reloads take their action's time, unseen).
// - Walking with the gun put away, the fire key takes it out at once: the walk
//   becomes the armed advance (0x24). He walks so until a second after the key
//   was last down (GameState::armed_walk_until), then puts it away as he walks.
// - Standing and firing, a move breaks the shot action off once its shot has
//   gone (AvatarMover), instead of waiting for its end.
// - Stepping aside, the aiming mode stays off, as ever: the shots go to the
//   target in his direction, else where the right stick aims, or straight on.
// Running, as rolling, jumping and falling, he still does not fire, the
// minigun and the rail gun neither (running_armed). The player only.

#include "core/anim_dat.hpp"
#include "engine/kernel.hpp"
#include "engine/world/world.hpp"

#include <cstdint>
#include <optional>

namespace crusader {

// How long after the fire key he still walks with his gun out (ticks).
constexpr std::uint32_t kArmedWalkTicks = 60;

// The moves the player fires during, with the option on.
bool moving_fire_action(const World& world, ObjId actor, std::uint16_t action);
// 0x24, or 0x2C with a big gun: the armed advance.
bool armed_advance(std::uint16_t action);
// `action`, the walk with the gun put away, with the gun out; 0 for any other
// action.
std::uint16_t armed_move(std::uint16_t action);
// The analogue movement steers this action: a walk or a run
// (forward_locomotion), the armed advance too with the option on.
bool steers(const World& world, std::uint16_t action);

// He is in the middle of such a move: the animation under way, or else the
// last one when the next stride is about to start (`keeps_moving`).
bool fires_moving(const Kernel& kernel, const World& world, bool keeps_moving = false);
// With the option on, he runs: what fires by itself (the minigun, the rail gun)
// waits.
bool running_armed(const World& world);
// His last move keeps the aiming mode off (a step aside): its shots do not
// enter it.
bool fires_without_aiming(const World& world, ObjId shooter);
// Where such a shot goes without a target: to the crosshair the right stick
// keeps there, when that is within two directions of `dir`, his; else none,
// straight on.
std::optional<World::Point> moving_aim(const World& world, const World::Point& from, int dir);

// The fire key is down: he walks with his gun out for a while.
void arm_walk(const Kernel& kernel, World& world);
bool walks_armed(const Kernel& kernel, const World& world);

// How long `action` plays (ticks), remapped for his weapon.
std::uint32_t action_ticks(const World& world, const AnimDat& anims, ObjId actor, std::uint16_t action);
// The shot action under way has fired: a move may break it off.
bool shot_gone(const Kernel& kernel, const World& world, const AnimDat& anims);

}  // namespace crusader
