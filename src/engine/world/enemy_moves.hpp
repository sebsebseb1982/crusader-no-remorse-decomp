#pragma once
// New moves of the human enemies (port addition, the ADVANCED AI option): the
// side step, weapon aimed, and kneeling. The game's data gives them neither,
// so they are made when the game starts, from the pictures of the player's own
// data; nothing is shipped.
// - The side step: the bust of the combat stance (action 4, 16 directions) on
//   the legs of the combat walk (0x24) facing a quarter turn away. The hands
//   that swing below the belt are taken off. Half a stride per action, along
//   the walk's own steps.
// - Kneeling: the level designers had two enemies that only kneel, shapes
//   0x319 and 0x528: the guard 0x2FD and the soldier 0x4D1, whose pictures
//   they are. Shapes 0x371 and 0x3AC kneel in their deaths. The three others
//   get their own bust on the knees of 0x528, in the colours of their own legs.
// The actions take numbers that no shape of ANIM.DAT uses, so that nothing of
// the original ever plays them; the pictures made are added after the last
// frame of each shape. A kneeling enemy is as low as the kneeling Silencer
// (World::footpad_z): a crate hides it.

#include "core/anim_dat.hpp"
#include "core/palette.hpp"
#include "engine/world/render.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

namespace crusader {

class EnemyMoves {
public:
    // Half a stride to the right, the other half, and the same to the left.
    static constexpr std::uint16_t kStepRight = 0xE0, kStepRightOn = 0xE1;
    static constexpr std::uint16_t kStepLeft = 0xE2, kStepLeftOn = 0xE3;
    static constexpr std::uint16_t kKneelDown = 0xE4;
    static constexpr std::uint16_t kKneel = 0xE5;  // the stance, also to turn
    static constexpr std::uint16_t kRise = 0xE6;

    // Makes the moves of every shape that `shapes` and `anims` have, before
    // any of their frames is drawn. Returns how many shapes got them.
    int install(ShapeCache& shapes, AnimDat& anims, const Palette& palette);
    std::size_t added_frames() const { return added_frames_; }

private:
    std::deque<std::vector<std::uint8_t>> pixels_;  // the RLE data of the frames made
    std::size_t added_frames_ = 0;
};

// Whether the shape has the moves.
bool can_side_step(const AnimDat& anims, std::uint16_t shape);
bool can_kneel(const AnimDat& anims, std::uint16_t shape);
// True for the actions above.
constexpr bool is_enemy_move(std::uint16_t action) {
    return action >= EnemyMoves::kStepRight && action <= EnemyMoves::kRise;
}

}  // namespace crusader
