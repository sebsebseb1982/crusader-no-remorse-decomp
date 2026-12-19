#pragma once
// The port's own guns as small 3D models (port addition: the minigun,
// minigun.hpp, and the rail gun, railgun.hpp): boxes, cylinders and extruded
// outlines, lit from the top left, outlined and put in the game's palette.

#include "core/palette.hpp"

#include <utility>
#include <vector>

namespace crusader::gun_model {

constexpr double kPi = 3.14159265358979323846;

struct V3 {
    double x = 0, y = 0, z = 0;
};
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator*(V3 a, double k) { return {a.x * k, a.y * k, a.z * k}; }
inline double dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 unit(V3 a);

struct Colour {
    double r = 0, g = 0, b = 0;
};

struct Material {
    Colour colour;
    double shine = 0.3;  // strength of the highlight
    double heats = 0;    // how much it glows with the gun's glow (0..1)
};

// The model, in its own axes: a along the barrels (towards the muzzle), u up,
// s to its right.
struct Prim {
    enum Kind { kCylinder, kBox, kPrism } kind = kBox;
    // Cylinder: from `from`, `length` along `dir` (a unit vector), radius r;
    // its two ends drawn with `cap`.
    V3 from, dir;
    double length = 0, radius = 0;
    Material cap;
    // Box: from lo to hi.
    V3 lo, hi;
    // Prism: an outline (a, u), hollow or not, from s = lo.z to s = hi.z;
    // its faces catch the light along their edges, `bevel` wide.
    std::vector<std::pair<double, double>> outline;
    double bevel = 0;
    Material material;
};

Prim cylinder_a(double a0, double a1, double u, double s, double radius, Material m, Material cap);
Prim cylinder(V3 from, V3 dir, double length, double radius, Material m, Material cap);
Prim box(V3 lo, V3 hi, Material m);
Prim prism(std::vector<std::pair<double, double>> outline, double s0, double s1, Material m, double bevel = 0);

// Where the model goes: its axes (a, u, s) in the world's, and the scale.
struct Placement {
    V3 a, u, s;
    double scale = 1;
};

// A view: screen x and y along two axes, the viewer along a third, the light.
struct View {
    V3 sx, sy, toward_viewer, light;
};

// The isometric view of the world (2:1): x and y go down to the right and to
// the left, z up; the light comes from the top left.
inline const View kIsometric{{0.7071, -0.7071, 0}, {0.3536, 0.3536, -0.8660}, {0.6124, 0.6124, 0.5},
                             {-0.22, 0.65, 0.72}};
// The carry's view: the world's own projection (render.cpp's
// project_x = (x - y) >> 2, project_y = ((x + y) >> 3) - z) in true
// proportions -- a footpad unit is 32 world units across and 8 high
// (render.hpp), so a z unit is as long as 4 across: screen right along
// (1, -1, 0), screen down along (1, 1, -2) / 2, both 1 / sqrt 8 of a pixel a
// unit. Its ground directions show as the world's (the floor's 2:1), unlike
// a view that would flatten the floor; the viewer is along (1, 1, 1), which
// that projection sends to a point.
inline const View kCarryView{{0.7071, -0.7071, 0}, {0.3536, 0.3536, -0.7071}, {0.5774, 0.5774, 0.5774},
                             {-0.22, 0.65, 0.72}};
// The icons: the right side of the weapon, its muzzle to the right.
inline const View kSide{{1, 0, 0}, {0, 0, -1}, {0, 1, 0}, {-0.45, 0.55, 0.7}};

// What makes the materials that heat (Material::heats) shine by themselves, at
// `level` (0..1): hot barrels, from a dull red to a bright orange, more from
// a = `rear` to a = `front`; or `charge`, the rail gun's blue.
struct Glow {
    double level = 0;
    double rear = 0, front = 1;
    bool charge = false;
};

struct Image {
    int width = 0, height = 0, xoff = 0, yoff = 0;
    std::vector<int> pixels;  // palette indices, -1 transparent
};

// Renders `model`; world items have their anchor at the corner of their box
// nearest to the viewer at the bottom, icons in their middle, and with `pin`
// (a point of the model) the anchor is there.
Image render(const std::vector<Prim>& model, const Placement& at, const View& view, bool item, const Palette& palette,
             const V3* pin = nullptr, const Glow& glow = {});

}  // namespace crusader::gun_model
