#pragma once
// What the port's flying debris share (port addition): the glass of the
// glass walls (glass_debris.hpp) and the pieces of the scenery that breaks
// (scenery_debris.hpp). A piece is a little sprite of its own that flies
// under gravity, bounces off the floor and what is solid, slides to a stop
// and falls off the edge of a floor onto the one below; blasts throw it
// again. None of it changes the world or uses the game's random generators.

#include "core/shape.hpp"
#include "engine/world/world.hpp"

#include <cstdint>
#include <deque>
#include <functional>
#include <vector>

namespace crusader::debris {

// splitmix32, as the marks': never the game's generators.
std::uint32_t mix(std::uint32_t v);

struct Footprint {
    int w = 0, d = 0, h = 0;  // usecode units
};
// The item's box, mirroring included.
Footprint footprint(const World& world, const Item& item);

// The floor under (x, y): the highest scenery whose box holds the point and
// whose top lies between z - `below` and z + 4; its top in `top`.
const Item* floor_under(const World& world, double x, double y, double z, int below, std::int32_t& top);

// How a piece flies, bounces and slides.
struct Material {
    double gravity = 0.34;     // units a tick, a tick
    double drag = 0.992;       // of the speed kept each tick in the air
    double bounce = 0.32;      // of the speed down kept up
    double slide_brake = 0.16; // units a tick taken off a sliding piece each tick
    double slide_drag = 0.88;  // of the speed kept each tick on the floor
    double flutter = 0;        // sideways drift in the air, units a tick (paper, leaves)
    double lightness = 1;      // how far blasts throw it
};

inline constexpr double kMaxSpeed = 9.0;  // units a tick along the floor
inline constexpr int kMaxFlight = 600;    // a piece still moving after that is laid down

// A flying piece.
struct Body {
    double x = 0, y = 0, z = 0;     // usecode units
    double vx = 0, vy = 0, vz = 0;  // units a tick
    bool resting = false;
    bool mirrored = false;
    int spin = 0;  // ticks between turns over in flight
    int age = 0;   // ticks since it was last thrown
    // The floor under it, found at (gx, gy).
    double gx = 0, gy = 0;
    std::int32_t ground = 0;
    bool ground_known = false;
    // The box it was thrown out of (usecode units, x0 < x <= x1...): nothing
    // inside it stops the piece, which leaves it. Empty when x1 <= x0.
    std::int32_t from_x0 = 0, from_y0 = 0, from_z0 = 0, from_x1 = 0, from_y1 = 0, from_z1 = 0;
};

// Sets the piece flying at (vx, vy, vz), along the floor at kMaxSpeed at most.
void launch(Body& b, double vx, double vy, double vz);

// One tick of a piece that moves; `unit` gives its numbers, 0..1.
void step(const World& world, Body& b, const Material& m, const std::function<double()>& unit);

// A piece of art: a small sprite of its own.
struct Art {
    std::uint16_t shape = 0, source_frame = 0;  // what it was cut from (or made for)
    std::vector<std::uint8_t> data;             // the frame's runs
    ShapeFrame frame;                           // drawn with its anchor at the piece's place
    int dx = 0, dy = 0;                         // its anchor from the source frame's anchor (pixels)
    double ox = 0, oy = 0;                      // the same on the floor plane (usecode units)
    int pixels = 0;
};

// Fills `art` with a frame of w x h colour indices (-1 transparent), its
// anchor at (ax, ay). `art` must already be where it stays (its frame points
// into its data).
void make_frame(Art& art, int w, int h, const std::vector<int>& grid, int ax, int ay);

// Cuts `frame` into irregular pieces of about cw x ch pixels (its opaque
// pixels go to the nearest of seeds strewn one to a cell), appended to `out`.
// Returns how many.
std::size_t cut_frame(const ShapeFrame& frame, std::uint16_t shape, std::uint16_t frame_no, std::uint32_t seed,
                      int cw, int ch, std::deque<Art>& out);

}  // namespace crusader::debris
