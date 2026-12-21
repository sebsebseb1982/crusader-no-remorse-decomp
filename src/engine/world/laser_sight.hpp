#pragma once
// Laser sight (port addition; Enhancements screen, GameConfig::laser_sight).
//
// In the aiming mode, a beam leaves the muzzle of the controlled NPC and
// shows where its next shot goes:
//  - on the target the shot would take (find_target in the NPC's direction,
//    as Item::I_fireWeapon does: with precise aim, only one it can reach),
//    at the point aimed at on it (aim_point). Turning sweeps the beam from
//    target to target: it locks on each with a quick swing and a flash
//    along the beam, its dot on the target;
//  - without a target, towards the crosshair at the muzzle's height, as the
//    shot flies, up to the first thing in the way (a sweep with the shot's
//    shape), where a dot shows; nothing in the way within 0x400: the
//    beam fades out.
// It follows the gun as it is drawn: it leaves the tip of its barrel
// (leave_from), and while the aim is elsewhere than where the gun points (the
// stick turned at once, the NPC only at the end of his step; a smooth turn
// still under way) it goes straight on from the gun, not out of his back.
// As a real one, the beam shows by what it lights in the air: in clear air
// only a faint line of its colour, as through a little haze; where it crosses
// the volumetric smoke (3D lighting) it shines in it, as bright as the smoke is
// thick there, its glow spread by the smoke. Its dot shows on what it meets.
// It is drawn over the lit or unlit picture in true colour
// (LaserSight::draw), under the status bar, the windows and the cursor. With
// the 3D lighting its dot lights what is around it. Red (the default), green or
// blue (GameConfig::laser_colour, LaserSight::set_colour).
// Nothing changes in the game: the shots go where they went.

#include "core/anim_dat.hpp"
#include "engine/world/world.hpp"

#include <cstdint>
#include <functional>
#include <optional>

namespace crusader {

// A colour, 0..255 per channel.
struct RGB {
    double r, g, b;
};

// The laser sight's colour (GameConfig::laser_colour): the beam and its dot.
enum class LaserColour { kRed = 0, kGreen = 1, kBlue = 2 };

struct LaserAim {
    World::Point from{};   // the muzzle (usecode units)
    World::Point to{};     // where the beam ends
    ObjId target = 0;      // the target the shot would take, 0 for none
    bool stopped = false;  // without a target: something in the way at `to`
};

// What the beam of the controlled NPC shows now; none out of the aiming
// mode (unless the stick keeps the crosshair shown there, in a side step),
// for a dead NPC, or one without a firing frame. `heading` (0..16): where
// the gun points as drawn, the NPC's direction without it; an aim more than
// kOffGun directions away from it is not shown, the beam goes straight on.
constexpr double kOffGun = 2;
std::optional<LaserAim> laser_aim(const World& world, const AnimDat& anims, std::optional<float> heading = {});

class LaserSight {
public:
    struct V3 {
        double x = 0, y = 0, z = 0;
    };
    // The smoke's extinction (per lighting-space unit) at a point in usecode
    // units; empty: no smoke.
    using SmokeAt = std::function<double(double x, double y, double z)>;

    // `dt` in seconds. Without `aim` the beam fades out.
    void update(const std::optional<LaserAim>& aim, double dt);
    // The beam leaves this point (the tip of the gun as just drawn), until the
    // next update. Not when what it lights is nearer than that.
    void leave_from(const World::Point& tip);
    bool visible() const { return alpha_ > 0.0; }
    void set_colour(LaserColour colour) { colour_ = colour; }
    LaserColour colour() const { return colour_; }

    // Adds the beam to `argb` (width x height, 0x00RRGGBB), the view's top
    // left at (view_left, view_top) in screen units. Where `final_layer`
    // differs from `world_layer` (the 8-bit picture before the status bar,
    // windows and cursor were drawn over it) nothing is drawn. `smoke` says
    // where the beam crosses smoke.
    void draw(std::uint32_t* argb, int width, int height, int view_left, int view_top,
              const std::uint8_t* world_layer, const std::uint8_t* final_layer, const SmokeAt& smoke = {}) const;

    // The beam's ends now (usecode units).
    const V3& from() const { return from_; }
    const V3& to() const { return to_; }

    // The dot's light: its place (usecode units, a little off what it lies
    // on), its strength (0..1) and what it lies on (0: a wall or nothing).
    struct Dot {
        double x, y, z;
        double strength;
        ObjId on;
    };
    std::optional<Dot> dot() const;

private:
    V3 from_, to_, to_vel_;
    double alpha_ = 0;      // fades in and out
    double time_ = 0;       // seconds, for the pulses
    double lock_time_ = 0;  // seconds since the current target was locked on
    ObjId target_ = 0;
    bool stopped_ = false;
    bool started_ = false;
    LaserColour colour_ = LaserColour::kRed;
};

}  // namespace crusader
