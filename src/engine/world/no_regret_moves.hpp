#pragma once
// The moves of Crusader: No Regret on the Silencer (port addition, GitHub
// issue #25; options "roulade" and "pas accroupis" of the enhancements
// window's "No Regret" page). No Regret's shape 1 (the Silencer) has the
// same 3960 frames as No Remorse's, but 543 of them were redrawn: the frames
// its new actions show are, at their numbers, other pictures in No Remorse.
// Those of the moves that differ are added after No Remorse's last frame
// (about 230), and No Regret's actions are copied into ANIM.DAT with their
// frame numbers moved there, with their weapon overlays (WPNOVLAY.DAT; the
// overlay shapes are the same in both games). The actions keep No Regret's
// numbers:
// - 5: the front roll (dive), Ctrl + Up (No Regret's key; the jump stays
//   on keypad /). It ends kneeling. Running, it replaces the run at once.
// - 0x34, 0x33, 0x35, 0x1B: the crouched steps forward, back, left and
//   right, kneeling, with Alt + Up / Down / Left / Right (and the gray Home,
//   End, Del, PgDn; keypad 7 and 9 with Num Lock on).
// No Remorse's shape 1 has no actions 5, 0x1B and 0x35; it has 0x33 and
// 0x34 (idle actions nothing plays, activity.cpp), which come back when the
// crouched steps are off. The moves count as the controlled NPC's rolls,
// turns and kneeling actions as in No Regret (actor_anim.cpp, aim_mode.cpp,
// avatar_mover.cpp; is_no_regret_move).
// No Regret's frames carry no sound and no frame event; its overlay draws no
// weapon of classes 0 and 1 (the pistols) during the moves.

#include "core/anim_dat.hpp"
#include "core/no_regret.hpp"
#include "core/shape.hpp"
#include "core/weapon_overlay.hpp"
#include "engine/world/render.hpp"
#include "engine/world/world.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace crusader {

class NoRegretMoves {
public:
    static constexpr std::uint16_t kSilencerShape = 1;
    static constexpr std::uint16_t kFrontRoll = 5;
    static constexpr std::uint16_t kStepForward = 0x34;
    static constexpr std::uint16_t kStepBack = 0x33;
    static constexpr std::uint16_t kStepLeft = 0x35;
    static constexpr std::uint16_t kStepRight = 0x1B;

    // Takes No Regret's actions and frames from `files` and adds the frames to
    // shape 1 of `shapes` (before any is drawn). False, with nothing changed,
    // when `files` lacks one of the actions or a frame.
    bool install(NoRegretFiles files, ShapeCache& shapes, const AnimDat& anims, const WeaponOverlay& overlay);
    bool installed() const { return installed_; }
    // The frames added to shape 1.
    std::size_t added_frames() const { return added_frames_; }

    // Puts No Regret's actions (and overlays) of the moves that are on into
    // `anims` and `overlay`, No Remorse's back for those that are off.
    void apply(AnimDat& anims, WeaponOverlay& overlay, bool front_roll, bool crouched_steps);

private:
    struct Move {
        std::uint16_t action = 0;
        bool roll = false;  // the front roll, else a crouched step
        AnimAction regret;
        std::optional<AnimAction> remorse;
        std::vector<std::uint8_t> regret_overlay, remorse_overlay;
    };
    std::vector<std::uint8_t> silencer_;  // No Regret's shape 1: the RLE data of the frames added
    std::vector<Move> moves_;
    bool installed_ = false;
    std::size_t added_frames_ = 0;
    std::optional<bool> roll_on_, steps_on_;  // as last applied
};

// True when `action` is one of the No Regret moves now on (World::front_roll,
// World::crouched_steps) and `actor` is the Silencer's shape: the actions of
// No Regret's tables (rolls, turns, kneeling) for it.
bool is_no_regret_move(const World& world, ObjId actor, std::uint16_t action);

}  // namespace crusader
