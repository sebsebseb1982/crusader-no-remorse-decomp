#pragma once
// How the Silencer holds the port's own guns (port addition: the minigun,
// minigun.hpp, and the rail gun, railgun.hpp): one steady carry, the same for
// every action and frame, its barrel along the world's direction he faces.
// The hand's place, per direction, is that of the big guns' overlay frames
// (kBigGunOverlay, WPNOVLAY.DAT class 3) in the combat stance: a little ahead
// of the big gun's rear end (which is all those frames show of it on his far
// side, at his hip); kneeling, of the kneeling stance.

#include "core/anim_dat.hpp"
#include "core/palette.hpp"
#include "core/weapon_overlay.hpp"
#include "engine/world/gun_model.hpp"
#include "engine/world/render.hpp"

#include <array>
#include <vector>

namespace crusader {

class HeldGun {
public:
    static constexpr std::uint16_t kBigGunOverlay = 0x36E;  // overlay class 3's shape
    static constexpr std::uint16_t kBigGun = 0x38B;         // AC-88, one of the big guns
    // The yaws a carry is drawn at: a full turn in steps of 2.5 degrees.
    static constexpr int kYawSteps = 144;

    // Studies the big guns' overlay frames (with those added by No Regret's
    // moves: after them) to find where the Silencer's hand holds the gun in
    // each of the eight directions (`overlay`, `anims`). False without that
    // shape.
    bool install(ShapeCache& shapes, const WeaponOverlay& overlay, const AnimDat& anims, const Palette& palette);
    bool ready() const { return !carry_.empty(); }
    // The big gun's length on the screen, at its longest (pixels).
    double big_gun_length() const { return longest_; }

    // The carry for a facing (0..16, the Silencer's heading, as the rendering
    // uses it), standing or `kneeling`: the yaw to draw at (steps of 2.5
    // degrees), the grip's place from the actor's anchor, and whether his
    // body hides the gun (he faces away from the viewer).
    struct Carry {
        int yaw = 0;
        int x = 0, y = 0;
        bool behind = false;
        double ax = 1, ay = 0;  // the barrels' direction on the screen (unit)
    };
    Carry carry_at(float facing, bool kneeling = false) const;

    // The axes of a gun carried at that yaw (gun_model::kCarryView).
    static gun_model::Placement placement(int yaw_steps, double scale);

private:
    // The hand's place per direction (0..15), from the actor's anchor.
    struct CarryDir {
        double x = 0, y = 0;
        int votes = 0;
    };
    std::vector<CarryDir> carry_;
    std::vector<CarryDir> kneel_;  // kneeling
    double longest_ = 30;
};

}  // namespace crusader
