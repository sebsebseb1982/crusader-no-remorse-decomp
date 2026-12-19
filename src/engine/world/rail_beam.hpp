#pragma once
// What a shot of the rail gun looks like (port addition, railgun.hpp), in true
// colour over the world's picture, as the laser sight (laser_sight.hpp):
//  - the beam: a white-hot core in a blue glow, gone in a third of a second;
//  - round it, two strands of energy wound in a helix, in the world's own
//    proportions (those behind the beam dimmer). They unwind from the muzzle
//    outwards, turn, widen and come apart into sparks within kHelixLife;
//  - a flash at the muzzle, where the shot went through something and where a
//    wall stopped it;
//  - before the shot, the charge (set_charge): a blue glow growing at the
//    muzzle, sparks drawn to it.
// The picture itself bends round them: a shock wave leaves the beam, the air
// shimmers along it (kDistortionLife), the charge draws what is round the
// muzzle in.
// With the 3D lighting, the beam and the charge light what is round them.

#include "engine/world/lighting.hpp"
#include "engine/world/world.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace crusader {

class RailBeams {
public:
    static constexpr double kHelixLife = 1.35;  // seconds
    static constexpr double kDistortionLife = 1.0;
    static constexpr double kDistortionReach = 80;  // pixels from the beam

    struct V3 {
        double x = 0, y = 0, z = 0;  // usecode units
    };
    struct Beam {
        V3 from, to;
        std::vector<V3> flashes;  // what it went through, the wall
        double age = 0;           // seconds
        std::uint32_t seed = 0;
    };
    struct Charge {
        V3 at;             // the muzzle
        double level = 0;  // 0..1
    };

    // A shot from `from` to `to`, through `flashes`.
    void add(const World::Point& from, const World::Point& to, const std::vector<World::Point>& flashes);
    // The charge shown at the muzzle; none.
    void set_charge(const std::optional<Charge>& charge) { charge_ = charge; }
    // `dt` seconds of game time.
    void advance(double dt);
    void clear();
    bool active() const { return !beams_.empty() || charge_; }
    const std::vector<Beam>& beams() const { return beams_; }

    // Adds them to `argb` (width x height, 0x00RRGGBB), the view's top left
    // at (view_left, view_top) in screen units. Where `final_layer` differs
    // from `world_layer` (the status bar, windows, cursor) nothing is drawn.
    void draw(std::uint32_t* argb, int width, int height, int view_left, int view_top,
              const std::uint8_t* world_layer, const std::uint8_t* final_layer) const;

    // Their light for the 3D lighting (`shooter` casts no shadow in it).
    std::vector<PointLight> lights(ObjId shooter) const;

private:
    std::vector<Beam> beams_;
    std::optional<Charge> charge_;
    double time_ = 0;
    std::uint32_t next_seed_ = 1;
};

}  // namespace crusader
