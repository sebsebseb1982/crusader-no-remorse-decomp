#include "engine/world/lighting.hpp"

#include "engine/world/christmas_rockets.hpp"
#include "engine/world/projectile.hpp"
#include "engine/world/sprite_process.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <functional>
#include <map>
#include <mutex>
#include <span>
#include <thread>

namespace crusader {

namespace {

Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 operator*(Vec3 a, float k) { return {a.x * k, a.y * k, a.z * k}; }
Vec3 mul(Vec3 a, Vec3 b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 normalize(Vec3 a) {
    const float l = std::sqrt(dot(a, a));
    return l > 1e-6f ? a * (1.0f / l) : Vec3{0, 0, 1};
}
float smoothstep(float a, float b, float x) {
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

// Camera basis of the isometric view, in lighting space.
const Vec3 kToViewer{0.6124f, 0.6124f, 0.5f};
const Vec3 kScreenRight{0.7071f, -0.7071f, 0.0f};
const Vec3 kScreenUp{-0.3536f, -0.3536f, 0.8660f};
// Screen pixels per lighting-space unit across the view: (x - y) / 4 = k (x - y) cos 45.
constexpr float kPixelScale = 0.35355f;
// Along a pixel's view ray, lighting-space point = A + B s, with s = x + y:
// A = (2 sx, -2 sx, -sy kLightZScale), B = (1/2, 1/2, kLightZScale / 8).
const Vec3 kRayStep{0.5f, 0.5f, kLightZScale / 8};
const float kRayStepLength = std::sqrt(dot(kRayStep, kRayStep));

constexpr int kTile = 16;  // shade_cpu's (the GPU's: LitFrame::kTile)
constexpr std::size_t kMaxPuffs = 160;
// A lamp's halo (halo_over): its light times this at its centre, and how far
// behind a surface the light may be and still glow over it (a lamp's wall).
constexpr float kHaloGain = 0.1f;
constexpr float kHaloDepth = 16;

// Colour-cycled palette entries (palette_cycle.hpp): blinking lamps,
// screens, force fields, lasers.
bool glowing(int c) { return c >= 1 && c <= 14; }

// Characters, drawn as billboards: the NPC table (ids 1..255, the Silencer
// included, whose shape has no NPC typeflag) and NPC shapes created later.
bool is_actor(const Item& item, const ShapeInfo* info) {
    return is_npc_id(item.id) || (info && info->is(ShapeInfo::kNpc));
}

// Things lying on the floor whose sprite spreads past their box: a flat box
// (one z unit of footpad or none), a frame lower than wide, as a patch of
// floor is (2:1), and wider than the box shows: bodies lying on the floor
// (0x4B9 frame 1: 94 x 25 pixels over a 4 x 4 x 1 box, 64 wide), floor
// grates (0x3AE), No Regret's debris of a body the BK-16 killed. Off the box,
// such a pixel was a billboard through its middle, upright, facing the
// viewer: dark against the Silencer's lamp, round a bright lozenge, the top
// of the box. All of it lies on the box's top. Not
// the flat things that fit their box (floor pads, roof tiles: their front
// edge stays a side), nor the small upright props on a flat box (bottles
// 0x21F, 19 x 30 pixels): taller than wide.
// @orig none: port lighting
bool lies_flat(const ShapeInfo* info, const DrawItem& d) {
    const int box_width = (d.x - d.x_left + d.y - d.y_far) / 4;
    return info && info->footpad_z <= 1 && d.frame->height * 4 <= d.frame->width * 3 &&
           d.frame->width > box_width + 8;
}

// How thick a body lying on the floor is, in z units (the Silencer: 80).
constexpr int kLyingThickness = 12;

// Bodies lying on the floor, for the shadows (issue #49): a dead NPC once
// its frame lies (lower than wide, as a patch of floor; not the frames of
// his fall), and the bodies left in the maps, containers (family 6, they
// are searched) on a flat box their sprite spreads past (0x4E1). As
// characters, turned round their box's axis, the dead were a low disc, and
// the flat bodies, as flat items, cast none: a man who fell lost his
// shadow. Their sprite laid on the floor, as thick as a body, casts one.
// Not grates, mats and pads: no container.
// @orig none: port lighting
bool lies_down(const World& world, const Item& item, const ShapeInfo* info, const ShapeFrame& frame) {
    if (frame.height * 4 > frame.width * 3) return false;
    if (is_npc_id(item.id)) return world.is_dead(item.id);
    const int box_width = (info->footpad_x + info->footpad_y) * kFootpadXY / 4;
    return info->footpad_z <= 1 && world.family_of(item.shape) == kFamilyContainer && frame.width > box_width + 8;
}

// A rocket in flight: the projectile's frames 0x11..0x20, by direction, for
// fire types 3, 9 (guided) and 10 (projectile.cpp, projectile_frame).
// @orig none: port lighting
bool is_rocket(const Item& item) {
    return item.shape == kProjectileShape && item.frame >= 0x11 && item.frame <= 0x20;
}

}  // namespace

// Liquid surfaces (SHAPES.FLX; no TYPEFLAG bit marks them): the pools 0x150
// and 0x59E (16 x 16), their strips 0x227, 0x228, 0x5A2, thin edges 0x55A,
// 0x56D, 0x56E, ripples and bubbles 0x1D6, 0x539, 0x54C, 0x580, and the
// bubbling green puddle G_POOL 0x15D (12 x 9, frames 0..3 animated).
// @orig none: port lighting (liquids)
bool is_liquid(std::uint16_t shape) {
    switch (shape) {
    case 0x150: case 0x59E: case 0x227: case 0x228: case 0x5A2: case 0x55A: case 0x56D: case 0x56E:
    case 0x1D6: case 0x539: case 0x54C: case 0x580: case 0x15D:
        return true;
    default:
        return false;
    }
}

namespace {
// The pools and their strips give off steam.
bool steams(std::uint16_t shape) {
    return shape == 0x150 || shape == 0x59E || shape == 0x227 || shape == 0x228 || shape == 0x5A2 || shape == 0x15D;
}

// The liquids' radioactive green, and how much of their own colour they glow
// with (times liquid_glow), so that they show but stay a background.
const Vec3 kLiquidTint{0.35f, 1.0f, 0.15f};
constexpr float kLiquidGlow = 2.0f;
// Their light on what is around them: one by 1024 x 1024 cell of liquid.
constexpr float kLiquidCell = 1024;
constexpr float kLiquidLight = 3.0f;
// The ambient light near them, at most this much lower (liquid_dim).
constexpr float kLiquidDim = 0.9f;
constexpr std::size_t kMaxSteam = 128;

// Light fixtures (SHAPES.FLX; no TYPEFLAG bit marks them): the frames where
// they are whole give light, their broken frames none, so that a lamp shot
// goes out; a shape may have one entry per light colour. `bulb`: the light
// is at the sprite's brightest pixels (the bulb), else in the middle of the
// box (screens, whose frame is bright too). `pulse`: the alarm lights, whose
// lit frames are those of an alert (set_alert, world_intrinsics.hpp) and
// whose red is colour-cycled (entries 8 and 10, two ramps half a cycle apart:
// palette_cycle.hpp): the light stays at the middle of those pixels and is as
// bright as they are now, so that it pulses with the sprite. `halo`: the glow round the bulb
// (PointLight::halo), lamps only: a screen's light comes from its whole face.
// `face`: a machine lit from inside behind its glass (vending machines, a
// drinks fridge), its glass on the box's +x (1) or +y (2) face: the light
// sits just in front of the glass and shines out of it, a spot, so the wall
// behind the machine stays dark. `levels`: the light's strength by lit
// frame (from frame 0), for a light that flickers with the sprite's
// animation (TYPEFLAG, item_anim.cpp), a vending machine's neon; null: whole.
// `flicker`: a flame's light wavers (kFlame), an electric arc's jumps from
// one strength to another a few times a second (kSpark); each item its own.
// `glows`: the sprite itself is a light (an arc): drawn as it is, not
// shaded, as a flash.
struct Fixture {
    enum Flicker : std::uint8_t { kSteady, kFlame, kSpark };
    std::uint16_t shape;
    std::uint32_t lit_frames;  // bit n: frame n gives light
    Vec3 colour;
    float strength, radius;
    bool bulb;
    bool pulse = false;
    float halo = 0;
    float halo_gain = 1;
    std::uint8_t face = 0;
    const float* levels = nullptr;
    Flicker flicker = kSteady;
    bool glows = false;
};
Fixture flickering(Fixture f, Fixture::Flicker how) {
    f.flicker = how;
    return f;
}
const Vec3 kWarmLight{1.0f, 0.86f, 0.66f};
const Vec3 kTubeLight{0.85f, 0.95f, 1.0f};
const Vec3 kScreenLight{0.55f, 0.75f, 1.0f};
const Vec3 kRedLight{1.0f, 0.38f, 0.25f};
const Vec3 kAlarmLight{1.0f, 0.15f, 0.08f};
const Vec3 kVendingLight{0.75f, 0.88f, 1.0f};
const Vec3 kTerminalOrange{1.0f, 0.6f, 0.25f};
const Vec3 kTeleportLight{0.45f, 0.65f, 1.0f};
const Vec3 kArcLight{0.45f, 0.7f, 1.0f};
const Vec3 kFieldLight{0.6f, 0.55f, 1.0f};
const Vec3 kFireLight{1.0f, 0.55f, 0.2f};
// The flame traps' jets (is_flame_jet): a long roaring flame lights the room
// round it in orange, more than a small fire does (save MS: at 1.4 and 560,
// it hardly showed). Its light is in the middle of the jet, at the top of
// its box: low and flat, its brightest pixels taken at the box's middle
// depth put the light against the pipe, whose glow (halo) showed there as a
// pale haze. It has no halo, and its sprite is drawn as it is (`glows`):
// shaded, lit by its own orange light, the flames turned dull.
constexpr float kJetFire = 3.6f, kJetFireReach = 900;
// @orig none: port lighting (light fixtures)
Fixture jet_flame(std::uint16_t shape, std::uint32_t lit_frames) {
    Fixture f{shape, lit_frames, kFireLight, kJetFire, kJetFireReach, false};
    f.flicker = Fixture::kFlame;
    f.glows = true;
    return f;
}
// Bodies in flames, drawn so by the game: the burning man (0x576), who runs,
// falls and burns out. His flames are the palette's fire ramp, 98 (yellow) to
// 110 (dark red), which the charred body does not use: his light follows the
// flames of the frame shown and dies with them.
bool is_burning_body(std::uint16_t shape) { return shape == 0x576; }
bool is_flame(int c) { return c >= 98 && c <= 110; }
// Redder than a fixture's fire, or a grey floor lit at 85 % of ambient light
// hardly turned orange; stronger the brighter the ambient (fixture_boost).
const Vec3 kBodyFireLight{1.0f, 0.42f, 0.1f};
constexpr float kBodyFire = 2.5f, kBodyFireReach = 850;
// Flames (pixels, each by its brightness) that give kBodyFire: those of the
// running man; the strength goes as their square root, up to kBodyFireMost.
constexpr float kBodyFlames = 1500, kBodyFireMost = 1.25f;
// The last dark embers on a burnt body (under this much flame) give none.
constexpr float kBodyEmbers = 12;
// Least height of the light over the body's floor (z units): lying, at the
// flames' own place, it lit little more than the floor under it.
constexpr float kBodyFireHeight = 20;

constexpr float kArcHalo = 96;
constexpr float kArcHaloGain = 2.5f;
// How far in front of its glass a lit machine's light is, how high up its
// box (0 floor, 1 top), and its cone round the face's normal.
constexpr float kFaceOut = 20;
constexpr float kFaceHeight = 0.55f;
constexpr float kFaceCosInner = 0.35f, kFaceCosOuter = -0.15f;
// A vending machine's neon (frames 0..2): bright, dimmer, off.
const float kVendingLevels[] = {1.0f, 0.65f, 0.2f};
const Fixture kFixtures[] = {
    {0x2A0, 0x0F, kWarmLight, 1.3f, 620, true, false, 44},  // wall lamp, a dome (4..7 broken)
    {0x269, 0x01, kWarmLight, 1.3f, 650, true, false, 48},  // ceiling lamp
    {0x4EB, 0x03, kTubeLight, 1.2f, 620, true, false, 44},  // strip lights (2, 3 broken)
    {0x519, 0x03, kTubeLight, 1.2f, 620, true, false, 44},
    {0x3B7, 0x0F, kWarmLight, 0.9f, 380, true, false, 30},  // desk lamps (frames 0..3)
    {0x435, 0x30, kWarmLight, 1.1f, 520, true, false, 40},  // a globe on a stand (frames 4, 5)
    {0x102, 0x01, kScreenLight, 0.45f, 300, false},  // monitors (1: back, 2, 3 broken)
    {0x165, 0x01, kScreenLight, 0.45f, 300, false},
    {0x130, 0x01, Vec3{1.0f, 0.75f, 0.35f}, 0.6f, 420, false},  // wall screens with the E (1 broken)
    {0x1A3, 0x01, Vec3{1.0f, 0.75f, 0.35f}, 0.6f, 420, false},
    {0x0BC, 0x09, kTubeLight, 2.6f, 800, true, false, 30, 0.6f},  // wall lamps: a floodlight (frames 0, 3),
    {0x0BC, 0x36, kRedLight, 1.4f, 520, true, false, 40},   // red caged lamps (1, 4) and lanterns (2, 5); 6..11 broken
    {0x021, 0x02, kAlarmLight, 1.2f, 460, true, true, 40},  // ALERT signs (0 off, 1 on, 2 broken)
    {0x049, 0x02, kAlarmLight, 1.2f, 460, true, true, 40},
    {0x174, 0x02, kAlarmLight, 1.4f, 520, true, true, 44},  // alarm lights (0 off, 1 on, 2 broken)
    {0x271, 0x02, kAlarmLight, 1.4f, 520, true, true, 44},
    {0x477, 0x0C, kAlarmLight, 0.8f, 320, true, true, 30},  // alarm box: 2, 3 its frames 0, 1 on
    // Vending machines (PEPSIEW +x, PEPSINS +y; frames 0..2, their neon
    // flickering; shot: replaced by 0x39F, 0x3A0) and a drinks fridge (+x;
    // 1 broken, DAMAGE.FLX).
    {0x094, 0x07, kVendingLight, 0.9f, 400, false, false, 60, 0.3f, 1, kVendingLevels},
    {0x09A, 0x07, kVendingLight, 0.9f, 400, false, false, 60, 0.3f, 2, kVendingLevels},
    {0x40B, 0x01, kTubeLight, 0.8f, 360, false, false, 56, 0.3f, 1},
    // Lamps on desks (swan necks 0x405, 0x406: 4..7 broken; the mushroom
    // 0x414: 3..5 broken), standing lamps 0x407 (3..5 broken), globes on a
    // wall bracket 0x3D8 (4..11 broken).
    {0x405, 0x0F, kWarmLight, 0.9f, 380, true, false, 28},
    {0x406, 0x0F, kWarmLight, 0.9f, 380, true, false, 28},
    {0x414, 0x07, kWarmLight, 0.9f, 380, true, false, 30},
    {0x407, 0x07, kWarmLight, 1.1f, 520, true, false, 40},
    {0x3D8, 0x0F, kWarmLight, 1.0f, 460, true, false, 36},
    // Wall terminals: an orange screen (frame 0) or a blue one (1); 2, 3
    // off, 4, 5 broken.
    {0x3AB, 0x01, kTerminalOrange, 0.45f, 300, false},
    {0x3AB, 0x02, kScreenLight, 0.45f, 300, false},
    {0x474, 0x01, kTerminalOrange, 0.45f, 300, false},
    {0x474, 0x02, kScreenLight, 0.45f, 300, false},
    // The blue teleporter pad (RTELEPAD), a faint glow from its pool.
    {0x188, 0x03, kTeleportLight, 0.5f, 340, false},
    // Force fields (EWALLEW, EWALLNS: translucent, no colour-cycled pixels).
    {0x329, 0x7F, kFieldLight, 0.5f, 360, false},
    {0x32A, 0x7F, kFieldLight, 0.5f, 360, false},
    // Electric arcs between two transformers (SHOCKEW, SHOCKNS: 0..5, 6
    // none; TRANSFOR's usecode destroys them when it breaks), and the arcs
    // that the shockers on the walls throw at whoever touches them (WSHOCKNS
    // 0x44D and WSHOCKEW 0x44E create SHOCKNS1 0x459 and SHOCKEW1 0x45A, the
    // same frames). Drawn as lights, with a wide halo.
    {0x1C2, 0x3F, kArcLight, 2.8f, 700, false, false, kArcHalo, kArcHaloGain, 0, nullptr, Fixture::kSpark, true},
    {0x1C9, 0x3F, kArcLight, 2.8f, 700, false, false, kArcHalo, kArcHaloGain, 0, nullptr, Fixture::kSpark, true},
    {0x459, 0x3F, kArcLight, 2.8f, 700, false, false, kArcHalo, kArcHaloGain, 0, nullptr, Fixture::kSpark, true},
    {0x45A, 0x3F, kArcLight, 2.8f, 700, false, false, kArcHalo, kArcHaloGain, 0, nullptr, Fixture::kSpark, true},
    // Fires (items, not sprites): what burns (class ITEM, Item::I_create:
    // 0x085, 0x44A, 0x456, 0x591..0x593), the jets of the flame traps
    // (FLAMEBOX: 0x43A..0x43C, 0x50A, 0x4CB, 0x518) and the columns of
    // NOSTRIL (0x515, 0x516). Every frame burns.
    flickering({0x085, 0x1F, kFireLight, 1.3f, 520, true, false, 30}, Fixture::kFlame),
    flickering({0x44A, 0x1F, kFireLight, 1.3f, 520, true, false, 30}, Fixture::kFlame),
    flickering({0x456, 0x1F, kFireLight, 1.3f, 520, true, false, 30}, Fixture::kFlame),
    flickering({0x591, 0x3FF, kFireLight, 1.3f, 560, true, false, 30}, Fixture::kFlame),
    flickering({0x592, 0x3FF, kFireLight, 1.1f, 460, true, false, 26}, Fixture::kFlame),
    flickering({0x593, 0x3FF, kFireLight, 1.3f, 560, true, false, 30}, Fixture::kFlame),
    jet_flame(0x43A, 0x3F), jet_flame(0x43B, 0x0FFFFFFF), jet_flame(0x43C, 0x1F),
    jet_flame(0x50A, 0x0FFFFFFF), jet_flame(0x4CB, 0x1F), jet_flame(0x518, 0x3F),
    flickering({0x515, 0x3FFFFF, kFireLight, 1.4f, 560, true, false, 30}, Fixture::kFlame),
    flickering({0x516, 0xFFFFF, kFireLight, 1.4f, 560, true, false, 30}, Fixture::kFlame),
};

// The fixtures' light against the ambient light (LightingOptions::ambient):
// tuned dark, they would hardly show in the game's bright default (85 %).
float fixture_boost(float ambient) { return 1 + 1.2f * std::clamp(ambient, 0.0f, 1.0f); }

// Broken machines (SHAPES.FLX, their frames once shot, as the usecode or
// DAMAGE.FLX leave them): they smoulder, a thin wisp rising from them for
// good. Electronics only: a lamp has none, nor a desk.
// Not only broken things: a fire gives off its smoke (as long as it burns:
// the fixtures that burn, kFixtures), a glowing core its heat, a pierced pipe
// or a blown tank its steam.
enum class Plume : std::uint8_t {
    kWisp,   // a thin wisp from the top
    kMotor,  // a fan: a thicker smoke from its hub, in the middle of its face
    kFire,   // a fire: thick dark smoke rising fast
    kHeat,   // a glowing core: a wide, faint haze over its surface
    kSteam,  // a leak: small white puffs, quickly gone
};
// `mended`: a leak whose frame less this is the same thing whole (a pierced
// pipe): the plume comes out of the hole, the pixels that differ.
struct Smoulder {
    std::uint16_t shape;
    std::uint32_t frames;  // bit n: frame n gives off smoke
    Plume plume = Plume::kWisp;
    std::uint8_t mended = 0;
};
const Smoulder kSmoulders[] = {
    // Screens and computers.
    {0x102, 0x0C}, {0x165, 0x0C},  // monitors
    {0x130, 0x02}, {0x1A3, 0x02},  // wall screens with the E
    {0x370, 0x02},                 // a small screen
    {0x3DE, 0xF0}, {0x3DF, 0xF0}, {0x3E0, 0xF0},  // small monitors and sets
    {0x131, 0x0C}, {0x13A, 0x0C}, {0x182, 0x0C},  // computers
    {0x0E8, 0x0C}, {0x185, 0x0C}, {0x3D9, 0x38}, {0x446, 0x38},  // electronic boxes
    {0x257, 0x08}, {0x258, 0x08},  // BIGCOMNS, BIGCOMEW
    {0x1B0, 0x08}, {0x1B1, 0x08}, {0x1B2, 0x02}, {0x1B3, 0x02},  // consoles
    {0x1EF, 0x30}, {0x1F8, 0x30},  // control desks
    {0x25B, 0x60}, {0x25C, 0x60}, {0x25D, 0x02}, {0x25E, 0x02},
    {0x26A, 0x02}, {0x26B, 0x02},  // racks
    {0x3BF, 0xF0}, {0x3C0, 0xF0},  // cabinets
    // Not 0x431: lockers, nothing electric in them (broken: 8..23).
    {0x409, 0xF0},                 // arcade cabinets
    {0x2ED, 0x02}, {0x2EE, 0x02},  // computer cabinets
    {0x37B, 0x02}, {0x37C, 0x02}, {0x380, 0x02}, {0x381, 0x02},  // consoles
    {0x3AB, 0x30}, {0x474, 0x30},  // wall terminals
    {0x3D4, 0x0A},                 // black cabinets (1, 3)
    {0x3E1, 0xF0},                 // beige consoles
    {0x3E4, 0x2A}, {0x3E5, 0x2A},  // computers (1, 3, 5)
    {0x433, 0x0C}, {0x434, 0x0C},  // copiers (COPY_EW, COPY_NS)
    {0x39F, 0x01}, {0x3A0, 0x01},  // vending machines, broken (PEPSIEW, PEPSINS replaced)
    {0x40B, 0x02},                 // drinks fridge
    // Fans: shot, they are replaced by these shapes, frame 0.
    {0x3CE, 0x01, Plume::kMotor}, {0x3D3, 0x01, Plume::kMotor},  // RFANBADE, RFANBADN (RFANEW, RFANNS)
    {0x32C, 0x03, Plume::kMotor}, {0x32D, 0x03, Plume::kMotor},  // MFAN_EW, MFAN_NS broken
    {0x3E7, 0x0C}, {0x3E8, 0x0C},  // wall vents (WVENTNS, WVENTEW)
    // Power: chargers, generators, transformers.
    {0x136, 0x30}, {0x158, 0x30},  // chargers (RECHAGNS, RECHAGEW: both parts)
    {0x3C1, 0x3C},                 // GENERATR
    {0x3C2, 0x0C}, {0x3C3, 0x0C},  // generator cabinets
    {0x1BF, 0x02},                 // TRANSFOR
    {0x073, 0x02}, {0x0C8, 0x02}, {0x0FF, 0x02}, {0x21C, 0x02}, {0x2A5, 0x02},  // power units
    {0x4F6, 0x0C}, {0x55C, 0x0C},
    {0x176, 0xF0},                 // power cubes
    {0x454, 0xF0}, {0x455, 0xF0},  // heaters
    {0x1F1, 0x38}, {0x1FA, 0x38}, {0x1F0, 0x02}, {0x1F9, 0x02},  // heating conduits
    {0x1B6, 0x20}, {0x1B8, 0x200}, {0x1D7, 0x200},  // cameras (CAMERACO, CAMERANS, CAMERAEW)
    // Fires: what burns, NOSTRIL's columns. Not the flame traps' jets
    // (is_flame_jet): low and flat, out of a pipe, their smoke rose from the
    // top of their box, over the pipe, apart from the flames (save MS).
    {0x085, 0x1F, Plume::kFire}, {0x44A, 0x1F, Plume::kFire}, {0x456, 0x1F, Plume::kFire},
    {0x591, 0x3FF, Plume::kFire}, {0x592, 0x3FF, Plume::kFire}, {0x593, 0x3FF, Plume::kFire},
    {0x515, 0x3FFFFF, Plume::kFire}, {0x516, 0xFFFFF, Plume::kFire},
    // Gas tanks (0x520, 0x521: 2, 3 blown open) leak.
    {0x520, 0x0C, Plume::kSteam}, {0x521, 0x0C, Plume::kSteam},
    // Pierced pipes leak steam, some from the start (placed so on the maps),
    // others once shot: straight pipes (1 pierced) and joints (4..7).
    {0x02E, 0x02, Plume::kSteam, 1}, {0x02F, 0x02, Plume::kSteam, 1}, {0x03D, 0x02, Plume::kSteam, 1},
    {0x03E, 0x02, Plume::kSteam, 1}, {0x03F, 0x02, Plume::kSteam, 1}, {0x04C, 0x02, Plume::kSteam, 1},
    {0x04E, 0x02, Plume::kSteam, 1}, {0x050, 0x02, Plume::kSteam, 1}, {0x051, 0x02, Plume::kSteam, 1},
    {0x052, 0x02, Plume::kSteam, 1}, {0x053, 0x02, Plume::kSteam, 1}, {0x054, 0x02, Plume::kSteam, 1},
    {0x03C, 0xF0, Plume::kSteam, 4}, {0x041, 0xF0, Plume::kSteam, 4}, {0x056, 0xF0, Plume::kSteam, 4},
    {0x057, 0xF0, Plume::kSteam, 4},
};
constexpr std::size_t kMaxSmoulder = 96;

// The game's own jets of steam (STEAMBOX 0x500, both games): STEAM1 0x4FA
// and STEAM2 0x511, opening (0x4F9, 0x4FD) and shutting (0x4FB, 0x512), and
// the marker 0x3A9 of a shut one, which a valve opens again. Each stands in
// front of the hole of a pierced pipe, its box 64 to 100 units off the pipe:
// that pipe's steam is the jet's sprite, shut with its valve, not a leak.
// @orig none: port lighting (smoke)
bool is_steam_jet(std::uint16_t shape) {
    return shape == 0x3A9 || shape == 0x4F9 || shape == 0x4FA || shape == 0x4FB || shape == 0x4FD || shape == 0x511 ||
           shape == 0x512;
}
// The flame traps' jets (FLAMEBOX 0x403's flames, as kFixtures: 0x43A..0x43C,
// 0x50A, 0x4CB, 0x518): a jet's box starts at the hole of the pierced pipe
// it comes out of (save MS, map 7: FLAMEBOX 3496, its jet 0x43C out of the
// pipe 3495). While it burns, that pipe's hole throws flames, not steam; shut
// with its valve, the jet is gone and the pipe leaks again.
// @orig none: port lighting (smoke)
bool is_flame_jet(std::uint16_t shape) {
    return shape == 0x43A || shape == 0x43B || shape == 0x43C || shape == 0x50A || shape == 0x4CB || shape == 0x518;
}
// From the jet's box to the hole, x and y: the hole is found 129 units off
// the box of the jet 6531 of map 1 (its pipe 6532, SAVEGAME VAPEUR), whose
// leak doubled the jet (issue #37).
constexpr float kJetReach = 192;
// The cells, in pixels, a jet's sprite is cut in for its volumetric steam.
constexpr int kJetCell = 6;

// @orig none: port lighting (smoke)
const Smoulder* smoulders(std::uint16_t shape, std::uint32_t frame) {
    for (const Smoulder& s : kSmoulders)
        if (s.shape == shape && frame < 32 && (s.frames >> frame & 1)) return &s;
    return nullptr;
}

// @orig none: port lighting (light fixtures)
const Fixture* fixture(std::uint16_t shape, std::uint32_t frame) {
    for (const Fixture& f : kFixtures) {
        if (f.shape == shape && frame < 32 && (f.lit_frames >> frame & 1)) return &f;
    }
    return nullptr;
}

// Explosion and flash shapes (sprite_process.hpp, list DS:29C2).
bool is_blast_shape(std::uint16_t shape) { return shape == 0x31C || (shape >= 0x31F && shape <= 0x327); }

// The impact of a bullet (impact_sprite: fire types 1, 2, 0xB, 0xD): a
// spark, so a small light, smaller than the flash at the muzzle.
constexpr std::uint16_t kBulletImpactShape = 0x1D8;

// Muzzle flash by fire type (dtable.cpp: the weapons' fire types): bullets
// 1 (RP-22, RP-32), 0xB (BA-40, BA-41), several pellets 2 (SG-A1) and 0xD
// (AC-88), grenades 3 (GL-303). Energy weapons and rockets have none: their
// shot is a bright sprite that lights from the muzzle on.
struct FlashKind {
    Vec3 colour;
    float strength;
    float radius;
    std::uint32_t life;  // ticks (60 a second)
};

// The fire types of the firearms, whose barrel heats up and smokes after a
// burst (DTABLE weapons): BA-40 and BA-41 (0xB), SG-A1 (2), RP-22 and RP-32
// (1), AR-7 (0xA), AC-88 (0xD). Not the grenade launcher (3, one shot at a
// time) nor the energy weapons.
// @orig none: port lighting (smoke)
bool is_firearm(int fire_type) {
    switch (fire_type) {
    case 1: case 2: case 0xA: case 0xB: case 0xD: return true;
    default: return false;
    }
}

// A barrel's heat: a shot adds one (a shotgun's 1.5), it cools by
// kBarrelCooling a second, up to kBarrelMaxHeat. Hot from
// WorldLighting::kBarrelSmokeFrom (some 11 shots of a machine gun's burst
// or of the shotgun, one a second with its pump, 14 of a pistol), it smokes
// once the shooter has stopped firing (kBarrelIdleTicks, then fading in),
// fully from kBarrelSmokeFull, on some 7 seconds as it cools.
constexpr float kBarrelCooling = 0.6f;
constexpr float kBarrelSmokeFull = 13;
constexpr float kBarrelMaxHeat = 15;
constexpr std::uint32_t kBarrelIdleTicks = 75;
constexpr std::uint32_t kBarrelFadeInTicks = 45;

// A puff of the thread every so many game ticks.
constexpr std::uint32_t kBarrelPuffTicks = 5;

// @orig none: port lighting (smoke)
float barrel_heating(int fire_type) { return fire_type == 2 ? 1.5f : 1.0f; }

// @orig none: port lighting (smoke)
float cooled(float heat, std::uint32_t from, std::uint32_t to) {
    const float seconds = to >= from ? float(to - from) / 60.0f : 0.0f;
    return std::max(0.0f, heat - seconds * kBarrelCooling);
}

// @orig none: port lighting (muzzle flash)
std::optional<FlashKind> muzzle_flash(int fire_type, bool minigun = false) {
    const Vec3 gunfire{1.0f, 0.72f, 0.38f};
    // The minigun (port addition, minigun.hpp): its twenty bullets a second
    // light a bigger, longer flash than the rifles' one shot.
    if (minigun) return FlashKind{gunfire, 3.6f, 1000, 6};
    switch (fire_type) {
    case 1: case 0xB: return FlashKind{gunfire, 2.4f, 650, 4};
    case 2: case 0xD: return FlashKind{gunfire, 2.8f, 750, 5};
    case 3: return FlashKind{Vec3{1.0f, 0.6f, 0.3f}, 2.0f, 600, 5};
    default: return std::nullopt;
    }
}

float srgb_to_linear(std::uint8_t c) { return std::pow(c / 255.0f, 2.2f); }

float fract(float v) { return v - std::floor(v); }

// 1 / each coordinate of a segment's direction, kept finite (box slabs).
Vec3 inverse_dir(const Vec3& d) {
    return {1 / (std::abs(d.x) > 1e-6f ? d.x : 1e-6f), 1 / (std::abs(d.y) > 1e-6f ? d.y : 1e-6f),
            1 / (std::abs(d.z) > 1e-6f ? d.z : 1e-6f)};
}

// Interleaved gradient noise (Jimenez 2014) at a pixel of the world picture,
// anchored to the world (view offset added) so that it scrolls with it: how
// a soft shadow's samples are turned there. The same on the GPU
// (gl_lighting.cpp jitterAt).
// @orig none: port lighting (soft shadows)
float pixel_jitter(int x, int y) { return fract(52.9829189f * fract(0.06711056f * float(x) + 0.00583715f * float(y))); }

// How much of a spot's light goes to a point `to` away from the light (to =
// light - point) at distance `dist`: 1 for a light all round.
// @orig none: port lighting (the Silencer's lamp)
float spot(const PointLight& L, const Vec3& to, float dist) {
    if (L.dir.x == 0 && L.dir.y == 0 && L.dir.z == 0) return 1;
    return smoothstep(L.cos_outer, L.cos_inner, -dot(to, L.dir) / std::max(dist, 1e-3f));
}

// Integer hash (also in the shaders).
// @orig none: port lighting
std::uint32_t hash32(std::uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

// A flickering fixture's strength now (Fixture::flicker), times its own.
// @orig none: port lighting (light fixtures)
float flicker_at(const Fixture& fx, ObjId id, std::uint32_t ticks) {
    if (fx.flicker == Fixture::kFlame) {
        const float t = float(ticks);
        return 0.8f + 0.12f * std::sin(t * 0.9f + id * 0.7f) + 0.08f * std::sin(t * 2.3f + id * 1.3f);
    }
    // An arc: a new strength every 3 ticks, now and then almost out.
    const std::uint32_t step = ticks / 3;
    const float r = float(hash32((step + id * 7919u) * 2654435761u) & 0xFF) / 255.0f;
    return r < 0.15f ? 0.25f : 0.6f + 0.5f * r;
}

float lattice(std::int32_t x, std::int32_t y, std::int32_t z) {
    const std::uint32_t h = hash32(static_cast<std::uint32_t>(x) * 73856093u ^ static_cast<std::uint32_t>(y) * 19349663u ^
                                   static_cast<std::uint32_t>(z) * 83492791u);
    return static_cast<float>(h & 0xFFFFFFu) / 16777215.0f;
}

// @orig none: port lighting
float value_noise(float x, float y, float z) {
    const float fx = std::floor(x), fy = std::floor(y), fz = std::floor(z);
    const std::int32_t ix = static_cast<std::int32_t>(fx), iy = static_cast<std::int32_t>(fy),
                       iz = static_cast<std::int32_t>(fz);
    float tx = x - fx, ty = y - fy, tz = z - fz;
    tx = tx * tx * (3 - 2 * tx);
    ty = ty * ty * (3 - 2 * ty);
    tz = tz * tz * (3 - 2 * tz);
    auto lerp = [](float a, float b, float t) { return a + (b - a) * t; };
    const float x00 = lerp(lattice(ix, iy, iz), lattice(ix + 1, iy, iz), tx);
    const float x10 = lerp(lattice(ix, iy + 1, iz), lattice(ix + 1, iy + 1, iz), tx);
    const float x01 = lerp(lattice(ix, iy, iz + 1), lattice(ix + 1, iy, iz + 1), tx);
    const float x11 = lerp(lattice(ix, iy + 1, iz + 1), lattice(ix + 1, iy + 1, iz + 1), tx);
    return lerp(lerp(x00, x10, ty), lerp(x01, x11, ty), tz);
}

// A random number 0..1 for puff `serial`, draw `k` (smoke only: never the game's generators).
float puff_random(std::uint32_t serial, std::uint32_t k) {
    return static_cast<float>(hash32(serial * 2654435761u + k * 40503u) & 0xFFFFu) / 65535.0f;
}

using Clock = std::chrono::steady_clock;

// Milliseconds since `t0` (LightingTimes).
double ms_since(Clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

}  // namespace

// Low: a quarter of the shadows' work (found at half resolution), as few
// points as soft shadows need, thinner smoke sampling. High: twice the points
// (smoother penumbrae, no grain), soft shadows for the lamps too, smoke and
// steam sampled finer with a fourth octave of detail.
// @orig none: port lighting (quality, issue #35)
LightingQualityParams lighting_quality_params(LightingQuality quality) {
    LightingQualityParams q;
    switch (quality) {
    case LightingQuality::kLow:
        q.area_samples = 4;
        q.area_first = 4;
        q.smoke_steps = 4;
        q.smoke_octaves = 2;
        q.half_res_shadows = true;
        q.simple_liquid_glow = true;
        break;
    case LightingQuality::kMedium: break;
    case LightingQuality::kHigh:
        q.area_samples = 24;
        q.area_first = 6;
        q.smoke_steps = 16;
        q.smoke_octaves = 4;
        q.steam_lit_per_step = true;
        q.lamp_size = 12;
        break;
    }
    return q;
}

// @orig none: port lighting (smoke)
float smoke_noise(const Vec3& p, float seed, float t, float feature, int octaves) {
    const float k = 1.0f / feature;
    const float x = p.x * k + seed * 17.3f, y = p.y * k + seed * 9.1f, z = p.z * k + seed * 5.7f - t * 0.35f;
    // Two octaves: the third at its mean.
    const float third = octaves >= 3 ? value_noise(x * 4.01f, y * 4.01f, z * 4.01f) : 0.5f;
    float n = 0.5f * value_noise(x, y, z) + 0.3f * value_noise(x * 2.03f, y * 2.03f, z * 2.03f) + 0.2f * third;
    // Four: the fourth in place of half the third, finer detail, the same mean.
    if (octaves >= 4) n += 0.1f * (value_noise(x * 8.07f, y * 8.07f, z * 8.07f) - third);
    return n;
}

// @orig none: port lighting (liquids)
float liquid_glow(const Vec3& p, float t, bool simple) {
    float n;
    if (simple) {
        n = 0.5f + 0.25f * std::sin(p.x * 0.035f + t * 0.9f) * std::cos(p.y * 0.035f - t * 0.7f) +
            0.25f * std::sin((p.x + p.y) * 0.025f + t * 1.3f);
    } else {
        const float x = p.x / 170.0f + t * 0.06f, y = p.y / 170.0f - t * 0.04f, z = t * 0.12f;
        n = 0.65f * value_noise(x, y, z) + 0.35f * value_noise(x * 2.1f + 5.2f, y * 2.1f + 1.3f, z * 1.7f);
    }
    return (0.35f + 0.9f * smoothstep(0.3f, 0.75f, n)) * (0.85f + 0.15f * std::sin(t * 1.1f));
}

// The ambient light round a liquid is lower, so that the place is lit by its
// green glow: down to 1 - kLiquidDim over most of the light's reach, back to
// whole at its edge. The strongest liquid near counts, not their sum.
// @orig none: port lighting (liquids)
float liquid_dim(const std::vector<PointLight>& lights, const std::vector<std::uint32_t>* ids, const Vec3& p) {
    float most = 0;
    const std::size_t count = ids ? ids->size() : lights.size();
    for (std::size_t k = 0; k < count; ++k) {
        const PointLight& L = lights[ids ? (*ids)[k] : k];
        if (L.dim <= 0) continue;
        const Vec3 to = L.pos - p;
        const float f = 1 - dot(to, to) / (L.radius * L.radius);
        if (f > 0) most = std::max(most, L.dim * smoothstep(0.0f, 0.5f, f));
    }
    return 1 - kLiquidDim * most;
}

// A frame decoded once: colours (-1 transparent), a normal rounded from the
// silhouette (screen x / y, -127..127), and how many pixels of each colour.
struct WorldLighting::Decoded {
    int w = 0, h = 0;
    std::vector<std::int16_t> color;
    std::vector<std::int8_t> nx, ny;
    std::vector<std::pair<std::uint8_t, std::uint16_t>> histogram;
    int glow_pixels = 0;
    bool live = false;
    std::uint64_t live_revision = 0;
};

// An occluder: the item's box, cut by its sprite. Seen from the camera the
// item covers only the sprite's opaque pixels, so a point of the box whose
// projection falls on a transparent pixel is empty (railings, grids and
// bodies cast their own outline, not a block).
struct WorldLighting::Box {
    Vec3 lo, hi;
    ObjId owner;
    const Decoded* sprite = nullptr;
    int left = 0, top = 0;  // frame rectangle, absolute screen coordinates
    bool mirrored = false;
    // A character: its sprite turned round the box's vertical axis (box_hides),
    // not pushed through the whole box.
    bool actor = false;
    // A body lying on the floor (lies_down): its sprite laid on the plane at
    // this z (z units), the box a slab as thick as a body under it.
    int plane = -1;
};

// Worker threads kept for the whole run: run(n, f) calls f(0..n-1) spread
// over them and the caller, and returns when all are done.
class WorldLighting::Pool {
public:
    Pool() {
        const unsigned n = std::max(1u, std::thread::hardware_concurrency()) - 1;
        for (unsigned i = 0; i < n; ++i) threads_.emplace_back([this] { work(); });
    }
    // @orig none: port lighting
    ~Pool() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stop_ = true;
        }
        wake_.notify_all();
        for (auto& t : threads_) t.join();
    }
    std::size_t size() const { return threads_.size() + 1; }

    // @orig none: port lighting
    void run(std::size_t n, const std::function<void(std::size_t)>& f) {
        if (n == 0) return;
        const auto job = std::make_shared<Job>();
        job->task = &f;
        job->count = n;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            job_ = job;
            ++generation_;
        }
        wake_.notify_all();
        drain(*job);
        std::unique_lock<std::mutex> lock(mutex_);
        finished_.wait(lock, [&] { return job->done == job->count; });
        job_.reset();
    }

private:
    // One run's work, with its own counters: a worker still on the last one
    // when the next starts finds it all taken. (With counters shared by the
    // runs and reset by each, such a worker could take an item of the next
    // run and count it twice: run() then waited for ever.)
    struct Job {
        const std::function<void(std::size_t)>* task = nullptr;
        std::size_t count = 0;
        std::atomic<std::size_t> next{0}, done{0};
    };

    // @orig none: port lighting
    void drain(Job& job) {
        for (std::size_t i; (i = job.next++) < job.count;) {
            (*job.task)(i);
            if (++job.done == job.count) {
                std::lock_guard<std::mutex> lock(mutex_);
                finished_.notify_all();
            }
        }
    }
    // @orig none: port lighting
    void work() {
        std::uint64_t seen = 0;
        while (true) {
            std::shared_ptr<Job> job;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                wake_.wait(lock, [&] { return stop_ || generation_ != seen; });
                if (stop_) return;
                seen = generation_;
                job = job_;
            }
            if (job) drain(*job);
        }
    }

    std::vector<std::thread> threads_;
    std::mutex mutex_;
    std::condition_variable wake_, finished_;
    std::shared_ptr<Job> job_;
    std::uint64_t generation_ = 0;
    bool stop_ = false;
};

WorldLighting::WorldLighting(ShapeCache& shapes, const XformTable& xform, const AnimDat* anims)
    : shapes_(shapes), xform_(xform), anims_(anims), pool_(std::make_unique<Pool>()) {
    for (int i = 0; i < 4096; ++i)
        out_lut_[i] = static_cast<std::uint8_t>(std::lround(255.0 * std::pow(i / 4095.0, 1 / 2.2)));
}

WorldLighting::~WorldLighting() = default;

// @orig none: port lighting
const WorldLighting::Decoded& WorldLighting::decode(const ShapeFrame& f) {
    auto [it, fresh] = decoded_.try_emplace(&f);
    const bool live = !f.live_pixels.empty();
    if (!fresh && live == it->second->live &&
        (!live || (f.live_revision != 0 && f.live_revision == it->second->live_revision)))
        return *it->second;
    if (fresh) it->second = std::make_unique<Decoded>();
    auto* d = it->second.get();
    d->live = live;
    d->live_revision = f.live_revision;
    d->w = f.width;
    d->h = f.height;
    const std::size_t n = static_cast<std::size_t>(d->w) * d->h;
    d->color.resize(n);
    d->nx.assign(n, 0);
    d->ny.assign(n, 0);
    d->histogram.clear();
    d->glow_pixels = 0;
    std::array<std::uint16_t, 256> counts{};
    for (int y = 0; y < d->h; ++y)
        for (int x = 0; x < d->w; ++x) {
            const int c = f.pixel(x, y);
            d->color[y * d->w + x] = static_cast<std::int16_t>(c);
            if (c >= 0 && counts[c] < 0xFFFF) ++counts[c];
        }
    for (int c = 0; c < 256; ++c) {
        if (!counts[c]) continue;
        d->histogram.emplace_back(static_cast<std::uint8_t>(c), counts[c]);
        if (glowing(c)) d->glow_pixels += counts[c];
    }
    // Rows: the place between the first and last opaque pixels gives nx;
    // columns the same for ny, weaker (bodies are rounder across than along).
    for (int y = 0; y < d->h; ++y) {
        int a = d->w, b = -1;
        for (int x = 0; x < d->w; ++x)
            if (d->color[y * d->w + x] >= 0) a = std::min(a, x), b = std::max(b, x);
        for (int x = a; x <= b; ++x) {
            const float t = b > a ? (x - a + 0.5f) / (b - a + 1.0f) : 0.5f;
            d->nx[y * d->w + x] = static_cast<std::int8_t>((2 * t - 1) * 120);
        }
    }
    for (int x = 0; x < d->w; ++x) {
        int a = d->h, b = -1;
        for (int y = 0; y < d->h; ++y)
            if (d->color[y * d->w + x] >= 0) a = std::min(a, y), b = std::max(b, y);
        for (int y = a; y <= b; ++y) {
            const float t = b > a ? (y - a + 0.5f) / (b - a + 1.0f) : 0.5f;
            d->ny[y * d->w + x] = static_cast<std::int8_t>((1 - 2 * t) * 50);
        }
    }
    return *d;
}

namespace {

// Where the view ray of absolute screen position (sx, sy) meets an item's
// surface: its s (x + y of the point), and the `face` it meets, 0 top, 1 +x,
// 2 +y, 3 a billboard through the box centre (a character, or a pixel off
// the box). An item that lies flat (lies_flat) is its top's plane, past its
// box too. A box with no height (the floor tiles, z_top == z) has no sides:
// the row of its sprite drawn just past its front edge (a tile drawn after
// the one in front of it) met a side below the floor, lit as a wall facing
// +x or +y, a black line across the floor (SAVEGAME MS); it is the top's
// plane too.
// @orig none: port lighting
float surface_s(const DrawItem& d, bool actor, bool flat, float sx, float sy, int& face) {
    const float xl = float(d.x_left), xh = float(d.x), yl = float(d.y_far), yh = float(d.y);
    const float zl = float(d.z), zh = float(d.z_top);
    // Points of the view ray: x = (s + 4sx)/2, y = (s - 4sx)/2, z = s/8 - sy.
    const float ux = 2 * xh - 4 * sx, uy = 2 * yh + 4 * sx, uz = 8 * (zh + sy);
    if (flat && !actor) {
        face = 0;
        return uz;
    }
    const float lo = std::max({2 * xl - 4 * sx, 2 * yl + 4 * sx, 8 * (zl + sy)});
    const float hi = std::min({ux, uy, uz});
    if (!actor && hi >= lo - 24) {
        if (zh <= zl) {
            face = 0;
            return uz;
        }
        face = hi == uz ? 0 : hi == ux ? 1 : 2;
        return hi;
    }
    face = 3;
    return (xl + xh + yl + yh) * 0.5f;
}

}  // namespace

// 3D point and normal of the frame pixel (fx, fy) of an item drawn at
// absolute screen position (sx, sy). `face`: 0 top, 1 +x, 2 +y, 3 billboard.
// @orig none: port lighting
void WorldLighting::surface(const DrawItem& d, bool actor, bool flat, float sx, float sy, int fx, int fy, bool bump,
                            Vec3& p, Vec3& n, int* face) const {
    int side;
    const float s = surface_s(d, actor, flat, sx, sy, side);
    p = {(s + 4 * sx) * 0.5f, (s - 4 * sx) * 0.5f, (s / 8 - sy) * kLightZScale};
    if (face) *face = side;
    const Decoded& f = decoded(d.frame);
    if (side < 3) {
        n = side == 0 ? Vec3{0, 0, 1} : side == 1 ? Vec3{1, 0, 0} : Vec3{0, 1, 0};
    } else {
        // Billboard through the box centre, rounded by the silhouette.
        float nx = f.nx[fy * f.w + fx] / 127.0f, ny = f.ny[fy * f.w + fx] / 127.0f;
        if (d.mirrored) nx = -nx;
        const float nz = std::sqrt(std::max(0.05f, 1 - nx * nx - ny * ny));
        n = normalize(kScreenRight * nx + kScreenUp * ny + kToViewer * nz);
    }
    if (!bump) return;
    // Bumps from the sprite's own shading (brighter = raised), within the frame.
    const int c = f.color[fy * f.w + fx];
    auto l = [&](int x, int y) {
        if (x < 0 || y < 0 || x >= f.w || y >= f.h) return lum_[c];
        const int v = f.color[y * f.w + x];
        return v < 0 ? lum_[c] : lum_[v];
    };
    float gx = (l(fx + 1, fy) - l(fx - 1, fy)) * 0.5f;
    const float gy = (l(fx, fy + 1) - l(fx, fy - 1)) * 0.5f;
    if (d.mirrored) gx = -gx;
    const Vec3 tr = normalize(kScreenRight - n * dot(kScreenRight, n));
    const Vec3 tu = normalize(kScreenUp - n * dot(kScreenUp, n));
    constexpr float k = 2.5f;
    n = normalize(n - tr * (k * gx) + tu * (k * gy));
}

// The point and normal of an owned pixel.
// @orig none: port lighting
void WorldLighting::point_at(int x, int y, Vec3& p, Vec3& n) const {
    const std::int32_t o = owner_[static_cast<std::size_t>(y) * width_ + x];
    const DrawItem& d = list_[o];
    const int fx = d.mirrored ? d.right - 1 - x : x - d.left;
    surface(d, actor_[o], lying_[o], view_left_ + x + 0.5f, view_top_ + y + 0.5f, fx, y - d.top, true, p, n);
}

// @orig none: port lighting
void WorldLighting::capture(const World& world, const std::vector<DrawItem>& list, const Surface8& screen,
                            int view_left, int view_top, const Palette& palette, const LightingOptions& opt,
                            std::uint32_t ticks) {
    const Clock::time_point t0 = Clock::now();
    list_ = list;
    view_left_ = view_left;
    view_top_ = view_top;
    width_ = screen.width;
    height_ = screen.height;
    ticks_ = ticks;
    christmas_rockets_ = opt.christmas_rockets;
    std::erase_if(flashes_, [&](const MuzzleFlash& f) { return ticks - f.born >= f.life; });
    const std::size_t n = static_cast<std::size_t>(width_) * height_;
    world_ = screen.pixels;
    owner_.assign(n, -1);
    emissive_.assign(n, 0);
    set_palette(palette);
    actor_.resize(list_.size());
    lying_.resize(list_.size());
    liquid_.resize(list_.size());
    glows_.resize(list_.size());
    flames_.resize(list_.size());
    for (std::size_t i = 0; i < list_.size(); ++i) {
        decode(*list_[i].frame);
        const Item& item = *list_[i].item;
        // The glass and scenery debris (no item: id 0) keep the shape they
        // come from: neither a lamp's glow nor an actor's light.
        const bool debris = item.id == 0;
        const Fixture* fx = opt.fixture_lights && !item.sprite_only && !debris ? fixture(item.shape, item.frame) : nullptr;
        glows_[i] = fx && fx->glows;
        flames_[i] = opt.fixture_lights && !item.sprite_only && !debris && is_burning_body(item.shape);
        const ShapeInfo* info = world.shape_info(item.shape);
        actor_[i] = !debris && is_actor(item, info);
        lying_[i] = !actor_[i] && lies_flat(info, list_[i]);
        liquid_[i] = opt.liquids && !actor_[i] && !list_[i].item->sprite_only && is_liquid(list_[i].item->shape);
    }
    // The items just off screen: their lights reach into the view before
    // they show (issue #32). A light of radius r reaches half r pixels from
    // its own (the screen culling of shade), 450 for the largest (900).
    constexpr int kLightMargin = 480;
    around_ = items_around_view(world, shapes_, View{view_left, view_top}, width_, height_, kLightMargin);
    std::erase_if(around_, [&](const DrawItem& d) {
        return d.right > 0 && d.bottom > 0 && d.left < width_ && d.top < height_;  // in list_
    });
    for (const DrawItem& d : around_) decode(*d.frame);
    if (opt.liquids) gather_liquids(world);
    else liquids_.clear();
    if (opt.smoke) gather_jets(world, opt);
    else {
        jets_.clear();
        flame_jets_.clear();
        hidden_jets_.clear();
    }
    // Which item shows at each pixel, in the order they were drawn, by bands
    // of rows. Translucent items leave it to what is below; flashes and
    // explosions (drawn as sprites) only glow, and so do the fixtures that
    // are lights themselves (arcs), above the items behind them.
    const std::size_t bands = std::min<std::size_t>(pool_->size() * 2, static_cast<std::size_t>(height_));
    pool_->run(bands, [&](std::size_t band) {
        const int y0 = static_cast<int>(band * height_ / bands), y1 = static_cast<int>((band + 1) * height_ / bands);
        for (std::size_t i = 0; i < list_.size(); ++i) {
            const DrawItem& d = list_[i];
            if (d.bottom <= y0 || d.top >= y1) continue;
            // Issue #37: a jet's sprite is replaced by volumetric steam: its
            // pixels are left out, so its box faces are never shaded.
            if (std::binary_search(hidden_jets_.begin(), hidden_jets_.end(), d.item->id)) continue;
            const Decoded& f = decoded(d.frame);
            const bool translucent = d.shape_flags & ShapeInfo::kTranslucent;
            for (int y = std::max(d.top, y0); y < std::min(d.bottom, y1); ++y) {
                const int fy = y - d.top;
                for (int fx = 0; fx < f.w; ++fx) {
                    const int c = f.color[fy * f.w + fx];
                    if (c < 0) continue;
                    const int x = d.mirrored ? d.left + (f.w - 1 - fx) : d.left + fx;
                    if (x < 0 || x >= width_) continue;
                    const std::size_t j = static_cast<std::size_t>(y) * width_ + x;
                    if (d.item->sprite_only) {
                        emissive_[j] = 1;
                    } else if (!translucent) {
                        owner_[j] = static_cast<std::int32_t>(i);
                        emissive_[j] = (glows_[i] && lum_[c] >= 0.62f) || (flames_[i] && is_flame(c));
                    }
                }
            }
        }
    });
    if (opt.smoke) spawn_smoke(world);
    else puffs_.clear();
    times_.capture = ms_since(t0);
}

// Position and normal of every owned pixel (processor shading).
// @orig none: port lighting
void WorldLighting::geometry(const LightingOptions& opt) {
    const std::size_t n = static_cast<std::size_t>(width_) * height_;
    pos_.resize(n);
    nrm_.resize(n);
    pool_->run(static_cast<std::size_t>(height_), [&](std::size_t row) {
        const int py = static_cast<int>(row);
        for (int px = 0; px < width_; ++px) {
            const std::size_t j = static_cast<std::size_t>(py) * width_ + px;
            const int o = owner_[j];
            if (o < 0) continue;
            const DrawItem& d = list_[o];
            const int fx = d.mirrored ? d.right - 1 - px : px - d.left;
            surface(d, actor_[o], lying_[o], view_left_ + px + 0.5f, view_top_ + py + 0.5f, fx, py - d.top, opt.bump,
                    pos_[j], nrm_[j]);
        }
    });
}

// New flashes, explosions and shots (sprites) leave smoke.
// @orig none: port lighting (smoke)
void WorldLighting::spawn_smoke(const World& world) {
    std::unordered_map<ObjId, std::uint16_t> seen;
    for (const DrawItem& d : list_) {
        if (!d.item->sprite_only) continue;
        const ObjId id = d.item->id;
        const std::uint16_t shape = d.item->shape;
        seen[id] = shape;
        const auto before = sprites_seen_.find(id);
        const bool fresh = before == sprites_seen_.end() || before->second != shape;
        // Shots and impacts are points: the item's location.
        const Vec3 centre{float(d.x), float(d.y), d.z * kLightZScale};
        if (shape == kProjectileShape) {
            // A trail behind rockets (not the Christmas baubles), and behind
            // other bright shots.
            if (is_rocket(*d.item)) {
                if (ticks_ % 3 == 0 && !christmas_rockets_) add_puff(centre, SmokePuff::kTrail);
                continue;
            }
            if (christmas_rockets_ && is_energy_shot_sprite(*d.item)) continue;  // a candy cane
            if (ticks_ % 4 != 0) continue;
            const Decoded& f = decoded(d.frame);
            int bright = 0;
            for (const auto& [c, k] : f.histogram)
                if (lum_[c] > 0.62f) bright += k;
            if (bright >= 20) add_puff(centre, SmokePuff::kTrail);
            continue;
        }
        if (!is_blast_shape(shape)) {
            // An impact (these sprites keep their place): dust, only where the
            // shot met something; a shot that ran out of range in the air
            // leaves none.
            if (fresh && on_surface(centre)) add_puff(centre, SmokePuff::kImpact);
            continue;
        }
        {
            if (!fresh) continue;
            // Over the surface drawn where the sprite was created: these
            // sprites are raised to z 240 at the same screen place, then moved
            // by their shape's offset (sprite_process.hpp), which takes their
            // anchor tens of pixels lower on the screen. Without the offset
            // the point projects where it was created: a camera on its wall,
            // the floor under a grenade.
            int ox = 0, oy = 0;
            overlay_offset(shape, ox, oy);
            const float x0 = float(world_from_usecode(d.item->x - ox)), y0 = float(world_from_usecode(d.item->y - oy));
            const int px = static_cast<int>(std::floor((x0 - y0) * 0.25f)) - view_left_;
            const int py = static_cast<int>(std::floor((x0 + y0) * 0.125f - float(d.item->z))) - view_top_;
            std::optional<Vec3> at;
            for (int dy = 0; dy < 24 && !at; dy += 4) at = surface_at(px, py - dy);
            if (!at) at = Vec3{(d.x + d.x_left) * 0.5f, (d.y + d.y_far) * 0.5f, float(d.z) * kLightZScale};
            // Big shapes are explosions, small ones flashes and impacts.
            int area = 0;
            if (const Shape* s = shapes_.get(shape))
                for (const ShapeFrame& f : s->frames()) area = std::max(area, f.width * f.height);
            const bool blast = area > 3000;
            const Vec3 base = *at + Vec3{0, 0, (blast ? 16.0f : 10.0f) * kLightZScale};
            add_puff(base, blast ? SmokePuff::kExplosion : SmokePuff::kImpact,
                     blast ? std::clamp(std::sqrt(float(area)) / 70.0f, 0.8f, 2.0f) : 1.5f);
        }
    }
    sprites_seen_ = std::move(seen);
    // The hot barrels, once the shooter has stopped firing: a thread as thin
    // as a cigarette's rising from the muzzle, where it is drawn now.
    for (auto it = barrels_.begin(); it != barrels_.end();) {
        HotBarrel& b = it->second;
        const ObjId shooter = it->first;
        const float heat = cooled(b.heat, b.at, ticks_);
        const Item* item = world.get(shooter);
        if (heat <= 0 || !item || world.is_dead(shooter)) {
            it = barrels_.erase(it);
            continue;
        }
        ++it;
        const float idle = float(ticks_ - b.at);
        const float strength = smoothstep(kBarrelSmokeFrom, kBarrelSmokeFull, heat) *
                               smoothstep(float(kBarrelIdleTicks), float(kBarrelIdleTicks + kBarrelFadeInTicks), idle);
        if (strength <= 0 || ticks_ - b.puffed < kBarrelPuffTicks) continue;
        const auto drawn = std::find_if(gun_tips_.begin(), gun_tips_.end(),
                                        [&](const auto& t) { return t.first == shooter; });
        if (drawn == gun_tips_.end()) continue;
        b.puffed = ticks_;
        const World::Point& tip = drawn->second;
        add_puff(Vec3{float(world_from_usecode(tip.x)), float(world_from_usecode(tip.y)), tip.z * kLightZScale},
                 SmokePuff::kBarrel, strength);
    }
    // Gone when their life is over.
    std::erase_if(puffs_, [&](const SmokePuff& p) { return (ticks_ - p.born) / 60.0f >= p.life; });
}

// Whether a point is on (or just in front of) the surface drawn where it
// projects: an impact on a wall, a floor, an item, not in the air.
// @orig none: port lighting (smoke)
bool WorldLighting::on_surface(const Vec3& p) const {
    const float x = p.x, y = p.y, z = p.z / kLightZScale;
    const int px = static_cast<int>(std::floor((x - y) * 0.25f)) - view_left_;
    const int py = static_cast<int>(std::floor((x + y) * 0.125f - z)) - view_top_;
    for (int dy = -2; dy <= 2; dy += 2)
        for (int dx = -2; dx <= 2; dx += 2)
            if (const auto s = surface_at(px + dx, py + dy); s && dot(*s - p, *s - p) < 64.0f * 64.0f) return true;
    return false;
}

// @orig none: port lighting (smoke)
void WorldLighting::add_puff(const Vec3& at, SmokePuff::Kind kind, float scale) {
    const std::uint32_t serial = ++puff_serial_;
    auto rnd = [&](std::uint32_t k) { return puff_random(serial, k); };
    const int count = kind == SmokePuff::kExplosion ? 6 : 1;
    for (int i = 0; i < count; ++i) {
        SmokePuff p;
        p.kind = kind;
        p.born = ticks_;
        p.seed = rnd(10 + i) * 100.0f;
        const float jx = rnd(20 + i) * 2 - 1, jy = rnd(30 + i) * 2 - 1, jz = rnd(40 + i);
        switch (kind) {
        case SmokePuff::kExplosion:
            p.pos = at + Vec3{jx * 60, jy * 60, jz * 40} * scale;
            p.drift = {jx * 12, jy * 12, 0};
            p.rise = 45 + rnd(50 + i) * 30;
            p.radius0 = (45 + rnd(60 + i) * 30) * scale;
            p.radius1 = (140 + rnd(70 + i) * 80) * scale;
            // Thinner the bigger, so that a big blast is no thicker to see
            // through than a small one: what happens in it stays visible.
            p.density = 0.010f / scale;
            p.life = 4.5f + rnd(80 + i) * 2;
            p.feature = 45;
            break;
        case SmokePuff::kBarrel: {
            // A cigarette's: thin, faint and pale, rising slowly and swaying
            // (each puff carried a little aside, the side turning with
            // time), widening a little; `scale` is how hot the barrel is
            // (0..1).
            const float t = float(ticks_) / 60.0f;
            p.pos = at + Vec3{jx * 0.5f, jy * 0.5f, 0};
            p.drift = {std::sin(t * 1.9f) * 5 + jx, std::cos(t * 1.3f) * 5 + jy, 0};
            p.rise = 26;
            p.radius0 = 2;
            p.radius1 = 9;
            p.density = 0.035f * scale;
            p.life = 2.8f;
            p.feature = 4;
            break;
        }
        case SmokePuff::kImpact:
            p.pos = at;
            p.drift = Vec3{jx * 20, jy * 20, 0} * scale;
            p.drag = 3;
            p.rise = 12;
            p.radius0 = 8 * scale;
            p.radius1 = 30 * scale;
            p.density = 0.035f;
            p.life = 1.1f * scale;
            p.feature = 14;
            break;
        case SmokePuff::kTrail:
            p.pos = at;
            p.drift = {jx * 4, jy * 4, 0};
            p.rise = 14;
            p.radius0 = 10;
            p.radius1 = 34;
            p.density = 0.015f;
            p.life = 1.0f;
            p.feature = 16;
            break;
        case SmokePuff::kFire:
            // Rising fast off the flames, widening, dark.
            p.pos = at + Vec3{jx * 6, jy * 6, 0} * scale;
            p.drift = {jx * 8, jy * 8, 0};
            p.rise = 70 + rnd(50) * 30;
            p.radius0 = 14 * scale;
            p.radius1 = (60 + rnd(60) * 30) * scale;
            p.density = 0.022f;
            p.life = 2.4f + rnd(80) * 1.2f;
            p.feature = 22;
            break;
        case SmokePuff::kSmoulder:
            // A thin grey wisp off a burnt piece, rising slowly, swaying.
            p.pos = at + Vec3{jx * 4, jy * 4, 0};
            p.drift = {jx * 8, jy * 8, 0};
            p.rise = 36 + rnd(50) * 14;
            p.radius0 = 8 * scale;
            p.radius1 = (44 + rnd(60) * 24) * scale;
            p.density = 0.03f;
            p.life = 3.0f + rnd(80) * 1.2f;
            p.feature = 12;
            break;
        }
        if (puffs_.size() >= kMaxPuffs) puffs_.erase(puffs_.begin());
        puffs_.push_back(p);
    }
}

// @orig none: port lighting (barrel leaks)
void WorldLighting::glow(const std::vector<std::pair<std::uint32_t, std::uint8_t>>& pixels) {
    for (const auto& [j, colour] : pixels)
        if (j < emissive_.size() && j < world_.size() && world_[j] == colour) emissive_[j] = 1;
}

// The liquids around the view (steam and light from just off screen too).
// @orig none: port lighting (liquids)
void WorldLighting::gather_liquids(const World& world) {
    liquids_.clear();
    // The view in x - y and x + y (z from 0 up to 256), with a margin.
    constexpr float kMargin = 900;
    const float dlo = 4.0f * view_left_ - kMargin, dhi = 4.0f * (view_left_ + width_) + kMargin;
    const float slo = 8.0f * view_top_ - kMargin, shi = 8.0f * (view_top_ + height_ + 256) + kMargin;
    world.for_each([&](const Item& item) {
        if (!is_liquid(item.shape) || item.off_map || item.parent != 0 || item.sprite_only ||
            (item.flags & (kItemInvisible | kItemContained)))
            return;
        const ShapeInfo* info = world.shape_info(item.shape);
        if (!info || !info->footpad_x || !info->footpad_y) return;
        const bool mirrored = item.flags & kItemFlipped;
        const float x = float(world_from_usecode(item.x)), y = float(world_from_usecode(item.y));
        const float dx = float((mirrored ? info->footpad_y : info->footpad_x) * kFootpadXY);
        const float dy = float((mirrored ? info->footpad_x : info->footpad_y) * kFootpadXY);
        if (x - (y - dy) < dlo || (x - dx) - y > dhi || x + y < slo || (x - dx) + (y - dy) > shi) return;
        const float top = float(item.z + info->footpad_z * kFootpadZ) * kLightZScale;
        liquids_.push_back({{x - dx, y - dy, top}, {x, y, top}, steams(item.shape)});
    });
}

// The game's jets of steam around the view, open or shut (is_steam_jet),
// and the flame traps' that burn (is_flame_jet): the pierced pipes behind
// them do not leak. The ids gathered when opt.jet_steam replaces the
// sprites by volumetric steam are `hidden`.
// @orig none: port lighting (smoke)
void WorldLighting::gather_jets(const World& world, const LightingOptions& opt) {
    jets_.clear();
    flame_jets_.clear();
    hidden_jets_.clear();
    constexpr float kMargin = 900;
    const float dlo = 4.0f * view_left_ - kMargin, dhi = 4.0f * (view_left_ + width_) + kMargin;
    const float slo = 8.0f * view_top_ - kMargin, shi = 8.0f * (view_top_ + height_ + 256) + kMargin;
    world.for_each([&](const Item& item) {
        const bool flame = is_flame_jet(item.shape);
        if ((!flame && !is_steam_jet(item.shape)) || item.off_map || item.parent != 0 ||
            (item.flags & kItemContained))
            return;
        const ShapeInfo* info = world.shape_info(item.shape);
        if (!info) return;
        // The marker 0x3A9 of a shut jet is not drawn (an editor shape): no steam.
        const bool shown = !info->is(ShapeInfo::kEditor) && !(item.flags & (kItemInvisible | kItemEthereal));
        const bool mirrored = item.flags & kItemFlipped;
        const float x = float(world_from_usecode(item.x)), y = float(world_from_usecode(item.y));
        const float dx = float((mirrored ? info->footpad_y : info->footpad_x) * kFootpadXY);
        const float dy = float((mirrored ? info->footpad_x : info->footpad_y) * kFootpadXY);
        if (x - (y - dy) < dlo || (x - dx) - y > dhi || x + y < slo || (x - dx) + (y - dy) > shi) return;
        const float z = float(item.z), top = float(item.z + info->footpad_z * kFootpadZ);
        if (flame) {
            if (shown) flame_jets_.push_back({{x - dx, y - dy, z * kLightZScale}, {x, y, top * kLightZScale}});
            return;
        }
        Jet jet;
        jet.lo = {x - dx, y - dy, z * kLightZScale};
        jet.hi = {x, y, top * kLightZScale};
        jet.id = item.id;
        jet.shown = shown;
        jet.mirrored = mirrored;
        jet.shape = item.shape;
        jet.frame = item.frame;
        jet.x = world_from_usecode(item.x);
        jet.y = world_from_usecode(item.y);
        jet.z = item.z;
        jets_.push_back(jet);
        // Volumetric steam instead of the sprite (issue #37): the item's
        // pixels are not recorded, so the shading never sees the box faces
        // of its sprite.
        if (opt.jet_steam && shown) hidden_jets_.push_back(item.id);
    });
    std::sort(hidden_jets_.begin(), hidden_jets_.end());
}

// @orig none: port lighting (smoke)
void WorldLighting::drop_jet_sprites(std::vector<DrawItem>& list) {
    std::erase_if(list, [](const DrawItem& d) {
        const Item& item = *d.item;
        return is_steam_jet(item.shape) && item.parent == 0 && !(item.flags & kItemContained);
    });
}

// @orig none: port lighting (smoke)
bool WorldLighting::by_jet(const Vec3& p) const {
    const auto near = [&](const Vec3& lo, const Vec3& hi) {
        return p.x >= lo.x - kJetReach && p.x <= hi.x + kJetReach && p.y >= lo.y - kJetReach &&
               p.y <= hi.y + kJetReach && p.z >= lo.z - 32 * kLightZScale && p.z <= hi.z + 32 * kLightZScale;
    };
    return std::any_of(jets_.begin(), jets_.end(), [&](const Jet& j) { return near(j.lo, j.hi); }) ||
           std::any_of(flame_jets_.begin(), flame_jets_.end(), [&](const FlameJet& f) { return near(f.lo, f.hi); });
}

// The liquids' glow on what is around them: a green light high over (so that
// it falls on the floors past the rims) each cell of liquid, breathing with
// the glow. It does not light the liquids themselves (their glow is their
// own).
// @orig none: port lighting (liquids)
void WorldLighting::liquid_lights(std::vector<PointLight>& lights) const {
    struct Cell {
        float area = 0, x = 0, y = 0, z = 0;
        float lox = 1e9f, loy = 1e9f, hix = -1e9f, hiy = -1e9f;  // the liquid's extent
    };
    std::map<std::pair<int, int>, Cell> cells;
    for (const Liquid& l : liquids_) {
        const float area = (l.hi.x - l.lo.x) * (l.hi.y - l.lo.y);
        const float cx = (l.lo.x + l.hi.x) * 0.5f, cy = (l.lo.y + l.hi.y) * 0.5f;
        Cell& c = cells[{static_cast<int>(std::floor(cx / kLiquidCell)), static_cast<int>(std::floor(cy / kLiquidCell))}];
        c.area += area;
        c.x += cx * area;
        c.y += cy * area;
        c.z += l.hi.z * area;
        c.lox = std::min(c.lox, l.lo.x);
        c.loy = std::min(c.loy, l.lo.y);
        c.hix = std::max(c.hix, l.hi.x);
        c.hiy = std::max(c.hiy, l.hi.y);
    }
    const float t = ticks_ / 60.0f;
    const float breathe = 0.85f + 0.15f * std::sin(t * 1.1f);
    for (const auto& [key, c] : cells) {
        const float share = std::min(1.0f, c.area / (kLiquidCell * kLiquidCell * 0.5f));
        if (share < 0.05f) continue;
        const Vec3 at{c.x / c.area, c.y / c.area, c.z / c.area + 160 * kLightZScale};
        PointLight light{at, kLiquidTint * (kLiquidLight * share * breathe), 1600, 0};
        light.liquid = true;
        light.dim = share;
        // The glow comes from the whole surface: a source as wide as the
        // liquid of the cell, whose shadows are soft (issue #29: as a point,
        // the walkways over the acid threw long hard shadows on the floor).
        light.area_x = (c.hix - c.lox) * 0.5f;
        light.area_y = (c.hiy - c.loy) * 0.5f;        lights.push_back(light);
    }
}

// Thin steam over the liquids: puffs that need no memory, each a slot of a
// pool coming back every few seconds at a new place, so it is there as soon
// as the pool is in view and the same whenever it is seen.
// @orig none: port lighting (liquids)
void WorldLighting::steam(std::vector<PuffState>& out) const {
    const float t = ticks_ / 60.0f;
    std::size_t count = 0;
    for (const Liquid& l : liquids_) {
        if (!l.steams) continue;
        const float area = (l.hi.x - l.lo.x) * (l.hi.y - l.lo.y);
        const int slots = std::max(1, static_cast<int>(std::lround(area / (512.0f * 512.0f) * 3)));
        for (int k = 0; k < slots && count < kMaxSteam; ++k) {
            const std::uint32_t serial =
                hash32(static_cast<std::uint32_t>(static_cast<std::int32_t>(l.lo.x)) * 73856093u ^
                       static_cast<std::uint32_t>(static_cast<std::int32_t>(l.lo.y)) * 19349663u ^
                       static_cast<std::uint32_t>(k) * 83492791u);
            const float period = 7.0f + 4.0f * puff_random(serial, 1);
            const float phase = t / period + puff_random(serial, 2);
            const float cycle = std::floor(phase), u = phase - cycle;
            const std::uint32_t round = serial + static_cast<std::uint32_t>(cycle) * 0x9E3779B9u;
            const float age = u * period;
            PuffState s;
            const Vec3 drift{(puff_random(round, 5) * 2 - 1) * 10, (puff_random(round, 6) * 2 - 1) * 10, 5};
            s.centre = Vec3{l.lo.x + (l.hi.x - l.lo.x) * puff_random(round, 3),
                            l.lo.y + (l.hi.y - l.lo.y) * puff_random(round, 4), l.hi.z + 4 * kLightZScale} +
                       drift * age;
            s.radius = 60 + 90 * u + 30 * puff_random(round, 7);
            // Off screen: nothing to draw.
            const float x = s.centre.x, y = s.centre.y, z = s.centre.z / kLightZScale;
            const float sx = (x - y) * 0.25f - view_left_, sy = (x + y) * 0.125f - z - view_top_;
            const float r = s.radius * kPixelScale * 1.5f;
            if (sx < -r || sy < -r || sx > width_ + r || sy > height_ + r) continue;
            s.density = 0.006f * smoothstep(0.0f, 0.25f, u) * (1 - smoothstep(0.55f, 1.0f, u));
            s.heat = 0;
            s.grey = 0.7f;
            s.seed = puff_random(round, 8) * 100.0f;
            s.time = age;
            s.feature = 40;
            s.emit = 0.08f;
            if (s.density <= 1e-5f) continue;
            out.push_back(s);
            ++count;
        }
    }
}

// A jet's sprite frame cut in cells of kJetCell x kJetCell pixels, on a
// grid anchored at the item's anchor: the cells it covers, with their share
// of covered pixels, the middle of those, from the anchor, unmirrored, and
// their brightness (in the palette shown: set_palette forgets the cells).
// @orig none: port lighting (smoke)
const std::vector<WorldLighting::JetCell>& WorldLighting::jet_cells(std::uint16_t shape, std::uint32_t frame) const {
    const std::uint32_t key = std::uint32_t{shape} << 16 | (frame & 0xFFFF);
    if (const auto it = jet_cells_.find(key); it != jet_cells_.end()) return it->second;
    std::vector<JetCell> cells;
    const Shape* sh = shapes_.get(shape);
    if (sh && frame < sh->frames().size()) {
        const ShapeFrame& f = sh->frames()[frame];
        struct Sum {
            float x = 0, y = 0, lum = 0;
            int n = 0;
        };
        std::map<std::pair<int, int>, Sum> sums;
        for (int fy = 0; fy < f.height; ++fy) {
            for (int fx = 0; fx < f.width; ++fx) {
                const int colour = f.pixel(fx, fy);
                if (colour < 0) continue;
                const int ox = fx - f.xoff, oy = fy - f.yoff;
                const auto cell = std::pair{static_cast<int>(std::floor(ox / float(kJetCell))),
                                            static_cast<int>(std::floor(oy / float(kJetCell)))};
                Sum& sum = sums[cell];
                sum.x += ox + 0.5f;
                sum.y += oy + 0.5f;
                sum.lum += lum_[colour & 0xFF];
                ++sum.n;
            }
        }
        for (const auto& [_, sum] : sums) {
            cells.push_back({sum.x / sum.n, sum.y / sum.n, sum.n / float(kJetCell * kJetCell), sum.lum / sum.n});
        }
    }
    return jet_cells_.emplace(key, std::move(cells)).first->second;
}

// The volumetric steam of the game's jets (issue #37), in place of their
// sprites: the frame the item shows, cut in cells (jet_cells), each covered
// cell a puff on the line of sight through its pixels, in the middle of the
// jet's box (the damaging one) and kept inside it. So the steam has the
// sprite's shape, frame by frame (opening, looping, shutting), in the box
// that hurts; the lighting gives it its relief, the same from every side.
// All the puffs of a jet share one noise (seed and time): puffs of their
// own noise, overlapping, left the steam speckled. Its holes are filled
// (PuffState::floor): the sprite gives the shape, the noise only billows.
// @orig none: port lighting (smoke)
void WorldLighting::jet_steam(std::vector<PuffState>& out) const {
    constexpr std::size_t kMaxJetSteam = 640;
    // About 0.3 pixel a lighting unit, in any direction on screen.
    constexpr float kUnitsPerPixel = 1 / 0.3f;
    const float t = ticks_ / 60.0f;
    std::size_t count = 0;
    for (const Jet& jet : jets_) {
        if (!jet.shown) continue;
        const std::vector<JetCell>& cells = jet_cells(jet.shape, jet.frame);
        if (cells.empty()) continue;
        // The sprite's anchor (projected, absolute), the box in world units.
        const float ax = float((jet.x - jet.y) >> 2), ay = float(((jet.x + jet.y) >> 3) - jet.z);
        const float lox = jet.lo.x, hix = jet.hi.x, loy = jet.lo.y, hiy = jet.hi.y;
        const float loz = jet.lo.z / kLightZScale, hiz = jet.hi.z / kLightZScale;
        const std::uint32_t own = hash32(jet.id * 2654435761u);
        // Off screen: nothing to draw.
        const float margin = 160;
        if (ax + margin < float(view_left_) || ax - margin > float(view_left_ + width_) ||
            ay + margin < float(view_top_) || ay - 2 * margin > float(view_top_ + height_))
            continue;
        for (const JetCell& c : cells) {
            if (count >= kMaxJetSteam) return;
            // The cell's pixels on screen (projected): mirrored, the sprite
            // is flipped round its anchor.
            const float u = ax + (jet.mirrored ? -c.x : c.x), v = ay + c.y;
            // Its line of sight: x - y = 4u, (x + y) / 8 - z = v, along
            // s = x + y; the stretch of it within the box, by each axis.
            const float s0 = std::max({2 * lox - 4 * u, 2 * loy + 4 * u, 8 * (loz + v)});
            const float s1 = std::min({2 * hix - 4 * u, 2 * hiy + 4 * u, 8 * (hiz + v)});
            const float sm = (s0 + s1) * 0.5f;
            PuffState p;
            p.radius = kJetCell * (0.6f + 0.3f * c.cover) * kUnitsPerPixel;
            // In the middle of that stretch; a cell whose line misses the box
            // (the sprite overflowing it) at the nearest place inside it. Kept
            // off the box's sides by part of the puff.
            const float inset = p.radius * 0.35f;
            auto keep = [&](float w, float lo, float hi) {
                return lo + inset < hi - inset ? std::clamp(w, lo + inset, hi - inset) : (lo + hi) * 0.5f;
            };
            const float wx = keep((sm + 4 * u) * 0.5f, lox, hix), wy = keep((sm - 4 * u) * 0.5f, loy, hiy);
            const float wz = keep(sm * 0.125f - v, loz, hiz);
            p.centre = {wx, wy, wz * kLightZScale};
            // As thick as the cell is covered; as light as its pixels (the
            // sprite's billows, darker in their folds).
            p.density = 0.03f * std::min(1.0f, c.cover * 1.4f);
            p.heat = 0;
            p.grey = std::clamp(c.lum * 0.95f, 0.2f, 0.85f);
            p.seed = puff_random(own, 8) * 100.0f;
            p.time = t + puff_random(own, 9) * 10.0f;
            p.feature = 20;
            p.floor = 0.2f;
            p.emit = 0;
            if (p.density <= 1e-5f) continue;
            out.push_back(p);
            ++count;
        }
    }
}

// Smoke rising from the things in view that give some off (kSmoulders):
// the broken electric things, fires, glowing cores, leaks. As the steam,
// puffs that need no memory, each slot of an item coming back every few
// seconds, so that it smokes as soon as it is seen.
// Where a leak's hole is in `frame` of `shape` (frame coordinates): the
// middle of its opaque pixels that differ from `whole`, the same thing whole.
// @orig none: port lighting (smoke)
std::optional<std::pair<float, float>> WorldLighting::hole(std::uint16_t shape, std::uint32_t frame,
                                                           std::uint32_t whole) const {
    const std::uint32_t key = std::uint32_t{shape} << 16 | frame << 8 | whole;
    if (const auto it = holes_.find(key); it != holes_.end()) return it->second;
    std::optional<std::pair<float, float>> found;
    const Shape* s = shapes_.get(shape);
    if (s && frame < s->frames().size() && whole < s->frames().size()) {
        const ShapeFrame& a = s->frames()[frame];
        const ShapeFrame& b = s->frames()[whole];
        float sx = 0, sy = 0;
        int n = 0;
        for (int y = 0; y < a.height; ++y) {
            for (int x = 0; x < a.width; ++x) {
                const int c = a.pixel(x, y);
                if (c < 0) continue;
                const int bx = x - a.xoff + b.xoff, by = y - a.yoff + b.yoff;
                const bool inside = bx >= 0 && by >= 0 && bx < b.width && by < b.height;
                if (inside && b.pixel(bx, by) == c) continue;
                sx += float(x);
                sy += float(y);
                ++n;
            }
        }
        if (n > 0) found = std::pair{sx / n, sy / n};
    }
    holes_.emplace(key, found);
    return found;
}

// @orig none: port lighting (smoke)
void WorldLighting::smoulder(std::vector<PuffState>& out) const {
    const float t = ticks_ / 60.0f;
    std::size_t count = 0;
    for (const DrawItem& d : list_) {
        if (count >= kMaxSmoulder) break;
        const Item& item = *d.item;
        // Nor do the debris smoulder (no item: id 0).
        const Smoulder* kind = item.sprite_only || item.id == 0 ? nullptr : smoulders(item.shape, item.frame);
        if (!kind) continue;
        const Plume plume = kind->plume;
        // From the top of the thing, in the middle of its box. A fan's motor:
        // the middle of its face (the box's middle, on its near side along
        // its thin axis), a little out of it.
        Vec3 top{(d.x + d.x_left) * 0.5f, (d.y + d.y_far) * 0.5f, float(d.z_top) * kLightZScale};
        if (plume == Plume::kMotor) {
            top.z = (d.z + d.z_top) * 0.5f * kLightZScale;
            if (d.x - d.x_left < d.y - d.y_far) top.x = float(d.x) + 10;
            else top.y = float(d.y) + 10;
        }
        // A leak: out of the hole, at the box's middle depth (as a lamp's
        // bulb), just in front of the pipe, blown out towards the viewer.
        Vec3 blow{};
        if (kind->mended && item.frame >= kind->mended) {
            if (const auto at = hole(item.shape, item.frame, item.frame - kind->mended)) {
                const float u = float(d.mirrored ? d.left + (d.frame->width - 1) - at->first : d.left + at->first) -
                                float(d.sx);
                const float v = float(d.top) + at->second - float(d.sy);
                const float depth = (d.x_left - d.x + d.y_far - d.y) * 0.5f;
                top = Vec3{d.x + 2 * u + depth * 0.5f, d.y - 2 * u + depth * 0.5f, (d.z - v + depth / 8) * kLightZScale};
                // The game blows its own steam out of this hole, or will, or a
                // flame trap its flames.
                if (by_jet(top)) continue;
                top = top + kToViewer * 8.0f;
                blow = Vec3{kToViewer.x, kToViewer.y, 0} * 30.0f;
            }
        }
        // Its slots share a period, evenly spaced: a steady thread.
        int slots = 6;
        float period = 2.6f;
        switch (plume) {
        case Plume::kWisp: break;
        case Plume::kMotor: slots = 8, period = 3.4f; break;
        case Plume::kFire: slots = 8, period = 2.2f; break;
        case Plume::kHeat: slots = 5, period = 6.0f; break;
        case Plume::kSteam: slots = 6, period = 1.4f; break;
        }
        const std::uint32_t own = hash32(item.id * 2654435761u);
        period += 0.8f * puff_random(own, 1);
        for (int k = 0; k < slots && count < kMaxSmoulder; ++k) {
            const std::uint32_t serial = hash32(own ^ static_cast<std::uint32_t>(k) * 83492791u);
            const float phase = t / period + puff_random(own, 2) + (k + 0.4f * puff_random(serial, 2)) / slots;
            const float cycle = std::floor(phase), u = phase - cycle;
            const std::uint32_t round = serial + static_cast<std::uint32_t>(cycle) * 0x9E3779B9u;
            const float age = u * period;
            PuffState s;
            const Vec3 drift{(puff_random(round, 5) * 2 - 1) * 6, (puff_random(round, 6) * 2 - 1) * 6, 0};
            s.feature = 9;
            s.heat = 0;
            switch (plume) {
            case Plume::kWisp:
                s.centre = top + drift * age + Vec3{0, 0, 4 + 30 * age};
                s.radius = 5 + 20 * u;
                s.density = 0.02f * smoothstep(0.0f, 0.15f, u) * (1 - smoothstep(0.4f, 1.0f, u));
                s.grey = 0.5f;
                break;
            case Plume::kMotor:
                // Thick and dark, pushed out of the face, then rising.
                s.centre = top + drift * age + Vec3{0, 0, 2 + 48 * age};
                s.radius = 12 + 48 * u;
                s.density = 0.04f * smoothstep(0.0f, 0.1f, u) * (1 - smoothstep(0.4f, 1.0f, u));
                s.grey = 0.2f;
                break;
            case Plume::kFire:
                // Out of the flames' top, thick and dark, rising fast and
                // spreading; hot at first.
                s.centre = top + drift * (age * 1.5f) + Vec3{0, 0, 70 * age};
                s.radius = 14 + 56 * u;
                s.density = 0.035f * smoothstep(0.0f, 0.1f, u) * (1 - smoothstep(0.35f, 1.0f, u));
                s.grey = 0.15f;
                s.heat = 0.35f * (1 - smoothstep(0.0f, 0.25f, u));
                s.feature = 14;
                break;
            case Plume::kHeat: {
                // Anywhere over the surface, wide, faint and slow.
                const Vec3 at{d.x_left + (d.x - d.x_left) * puff_random(round, 3),
                              d.y_far + (d.y - d.y_far) * puff_random(round, 4), top.z};
                s.centre = at + drift * age + Vec3{0, 0, 4 + 22 * age};
                s.radius = 30 + 80 * u;
                s.density = 0.007f * smoothstep(0.0f, 0.25f, u) * (1 - smoothstep(0.5f, 1.0f, u));
                s.grey = 0.6f;
                s.feature = 30;
                break;
            }
            case Plume::kSteam:
                // White, blown out and quickly gone.
                s.centre = top + (drift * 2.0f + blow) * age + Vec3{0, 0, 2 + 40 * age};
                s.radius = 6 + 36 * u;
                s.density = 0.06f * smoothstep(0.0f, 0.08f, u) * (1 - smoothstep(0.3f, 1.0f, u));
                s.grey = 0.85f;
                s.feature = 7;
                break;
            }
            if (s.density <= 1e-5f) continue;
            s.seed = puff_random(round, 8) * 100.0f;
            s.time = age;
            out.push_back(s);
            ++count;
        }
    }
}

// The puffs now, far to near.
// @orig none: port lighting (smoke)
void WorldLighting::puff_states(std::vector<PuffState>& out) const {
    out.clear();
    steam(out);
    jet_steam(out);
    smoulder(out);
    for (const SmokePuff& p : puffs_) {
        const float age = (ticks_ - p.born) / 60.0f;
        const float u = std::clamp(age / p.life, 0.0f, 1.0f);
        PuffState s;
        // The drift slows down (drag), the rise keeps up.
        const float travelled = p.drag > 0 ? (1 - std::exp(-p.drag * age)) / p.drag : age;
        s.centre = p.pos + p.drift * travelled + Vec3{0, 0, p.rise * age};
        s.radius = p.radius0 + (p.radius1 - p.radius0) * (1 - (1 - u) * (1 - u));
        // Fades in, thins out to nothing.
        s.density = p.density * std::min(1.0f, age / 0.1f) * std::pow(1 - u, 1.5f);
        s.heat = p.kind == SmokePuff::kExplosion ? std::max(0.0f, 1 - age / 0.9f)
                 : p.kind == SmokePuff::kFire    ? std::max(0.0f, 0.7f - age / 0.4f)
                                                 : 0.0f;
        s.grey = p.kind == SmokePuff::kExplosion || p.kind == SmokePuff::kFire ? 0.3f
                 : p.kind == SmokePuff::kImpact  ? 0.55f
                 : p.kind == SmokePuff::kBarrel  ? 0.85f
                 : p.kind == SmokePuff::kSmoulder ? 0.42f
                                                 : 0.75f;
        s.seed = p.seed;
        s.time = age;
        s.feature = p.feature;
        if (s.density > 1e-5f) out.push_back(s);
    }
    std::sort(out.begin(), out.end(),
              [](const PuffState& a, const PuffState& b) { return dot(a.centre, kToViewer) < dot(b.centre, kToViewer); });
}

// Whether a box (lo, hi) can hide part of a level rectangle source (centre
// c, half sizes ax, ay) from o: the segments from o to it cross the box's z
// slab between t0 and t1 (of their length), and over those the x and y spans
// they sweep meet the box's. Conservative, a few operations: it leaves out
// the boxes beside the beam before testing each segment.
// @orig none: port lighting (soft shadows)
bool beam_meets(const Vec3& lo, const Vec3& hi, const Vec3& o, const Vec3& c, float ax, float ay) {
    float t0 = 1e-3f, t1 = 0.98f;
    const float dz = c.z - o.z;
    if (std::abs(dz) > 1e-3f) {
        float ta = (lo.z - o.z) / dz, tb = (hi.z - o.z) / dz;
        if (ta > tb) std::swap(ta, tb);
        t0 = std::max(t0, ta);
        t1 = std::min(t1, tb);
        if (t0 > t1) return false;
    } else if (o.z < lo.z || o.z > hi.z) {
        return false;
    }
    const float os[2] = {o.x, o.y}, cs[2] = {c.x, c.y}, as[2] = {ax, ay}, los[2] = {lo.x, lo.y}, his[2] = {hi.x, hi.y};
    for (int a = 0; a < 2; ++a) {
        const float near = cs[a] - as[a] - os[a], far = cs[a] + as[a] - os[a];
        const float from = os[a] + std::min(t0 * near, t1 * near), to = os[a] + std::max(t0 * far, t1 * far);
        if (to < los[a] || from > his[a]) return false;
    }
    return true;
}

// @orig none: port lighting (muzzle flash)
Vec3 out_of_box(const World& world, ObjId item, Vec3 pos, const Vec3& ahead) {
    constexpr float kClear = 4;
    const Item* it = world.get(item);
    const ShapeInfo* info = it ? world.shape_info(it->shape) : nullptr;
    if (!info) return pos;
    const bool mirrored = it->flags & kItemFlipped;
    const float x = float(world_from_usecode(it->x)), y = float(world_from_usecode(it->y));
    const float dx = float((mirrored ? info->footpad_y : info->footpad_x) * kFootpadXY);
    const float dy = float((mirrored ? info->footpad_x : info->footpad_y) * kFootpadXY);
    const float z0 = it->z * kLightZScale, z1 = (it->z + info->footpad_z * kFootpadZ) * kLightZScale;
    const float lo[2] = {x - dx - kClear, y - dy - kClear}, hi[2] = {x + kClear, y + kClear};
    const float p[2] = {pos.x, pos.y}, d[2] = {ahead.x, ahead.y};
    if (p[0] <= lo[0] || p[0] >= hi[0] || p[1] <= lo[1] || p[1] >= hi[1] || pos.z < z0 || pos.z > z1) return pos;
    float t = 1e9f;
    for (int a = 0; a < 2; ++a)
        if (std::abs(d[a]) > 1e-4f) t = std::min(t, ((d[a] > 0 ? hi[a] : lo[a]) - p[a]) / d[a]);
    return t < 1e9f ? pos + ahead * t : pos;
}

// @orig none: port lighting
void WorldLighting::shot_fired(ObjId shooter, std::int32_t x, std::int32_t y, std::int32_t z, int dir, int fire_type,
                               std::uint32_t ticks, bool minigun) {
    if (is_firearm(fire_type)) {
        HotBarrel& b = barrels_[shooter];
        b.heat = std::min(kBarrelMaxHeat, cooled(b.heat, b.at, ticks) + barrel_heating(fire_type));
        b.at = ticks;
    }
    const auto kind = muzzle_flash(fire_type, minigun);
    if (!kind) return;
    // A little ahead of the muzzle (direction 0 towards -y, 4 towards +x),
    // so that the wall the shooter faces catches it as much as the shooter.
    const float a = static_cast<float>(dir & 15) * 0.39269908f;
    const Vec3 ahead{std::sin(a), -std::cos(a), 0};
    const Vec3 at = Vec3{float(world_from_usecode(x)), float(world_from_usecode(y)), float(z) * kLightZScale} +
                    ahead * 10.0f;
    // Each flash a little brighter or dimmer than the last.
    const float flicker = 0.85f + 0.3f * float(hash32(ticks * 2654435761u + shooter) & 0xFF) / 255.0f;
    flashes_.push_back({at, ahead, kind->colour * (kind->strength * flicker), kind->radius, ticks, kind->life, shooter});
}

// @orig none: port lighting (smoke)
float WorldLighting::barrel_heat(ObjId shooter, std::uint32_t ticks) const {
    const auto it = barrels_.find(shooter);
    return it == barrels_.end() ? 0.0f : cooled(it->second.heat, it->second.at, ticks);
}

// @orig none: port lighting
void WorldLighting::gather_lights(const World& world, const LightingOptions& opt, std::vector<PointLight>& lights) {
    // The items drawn, and those just off screen.
    std::vector<const DrawItem*> items;
    items.reserve(list_.size() + around_.size());
    for (const DrawItem& d : list_) items.push_back(&d);
    for (const DrawItem& d : around_) items.push_back(&d);
    for (const DrawItem* item : items) {
        const DrawItem& d = *item;
        // The glass and scenery debris (DisplayExtras, no item: id 0) give no
        // light, though they keep the shape they come from: a lamp's pieces
        // on the floor were as many lamps.
        if (d.item->id == 0) continue;
        const Decoded& f = decoded(d.frame);
        if (d.item->sprite_only) {
            if (!opt.flash_lights) continue;
            if (is_rocket(*d.item)) {
                if (opt.christmas_rockets) continue;  // a Christmas bauble: no exhaust
                // A rocket's exhaust: an orange light that flickers, where it is.
                const float flicker = 0.8f + 0.2f * std::sin(ticks_ * 1.9f + d.item->id * 0.7f) *
                                                 std::sin(ticks_ * 0.83f + d.item->id);
                lights.push_back({{float(d.x), float(d.y), d.z * kLightZScale},
                                  Vec3{1.0f, 0.55f, 0.2f} * (1.6f * flicker), 520, d.item->id});
                continue;
            }
            if (opt.christmas_rockets && is_energy_shot_sprite(*d.item)) continue;  // a candy cane: no glow
            // Flashes, explosions, shots: their bright pixels.
            int count = 0;
            Vec3 sum;
            for (const auto& [c, k] : f.histogram) {
                if (lum_[c] < 0.62f) continue;
                count += k;
                sum = sum + lin_[c] * float(k);
            }
            if (count < 4) continue;
            Vec3 col = sum * (1.0f / count);
            col = col * (1.0f / std::max({col.x, col.y, col.z, 0.05f}));
            // Shots and impacts keep their place: the light is where they
            // are. Explosions and flashes are moved up over the scene
            // (sprite_process.hpp): their light goes over the surface drawn
            // under their anchor.
            Vec3 at{float(d.x), float(d.y), d.z * kLightZScale};
            if (is_blast_shape(d.item->shape)) {
                std::optional<Vec3> under;
                for (int dy = 0; dy < 24 && !under; dy += 4) under = surface_at(d.sx, d.sy - dy);
                at = under ? *under + Vec3{0, 0, 24 * kLightZScale}
                           : Vec3{(d.x + d.x_left) * 0.5f, (d.y + d.y_far) * 0.5f, float(d.z + 24) * kLightZScale};
            }
            float strength = std::min(2.2f, 0.7f + count / 120.0f);
            float radius = std::min(900.0f, 300.0f + count * 1.5f);
            if (d.item->shape == kBulletImpactShape) {
                strength *= 0.4f;
                radius *= 0.6f;
            }
            lights.push_back({at, col * strength, radius, d.item->id});
            continue;
        }
        if (opt.fixture_lights) {
            if (const Fixture* fx = fixture(d.item->shape, d.item->frame)) {
                // Screen offset (u, v) from the item's anchor, at the depth of
                // the box's middle: x - y = 4 sx, x + y the depth, z = depth / 8 - sy.
                float u = 0, v = 0;
                int bright = 0;
                if (fx->bulb) {
                    float su = 0, sv = 0;
                    for (int y = 0; y < f.h; ++y) {
                        for (int x = 0; x < f.w; ++x) {
                            const int c = f.color[y * f.w + x];
                            if (c < 0 || (fx->pulse ? !glowing(c) : lum_[c] < 0.85f)) continue;
                            su += float(d.mirrored ? f.w - 1 - x : x);
                            sv += float(y);
                            ++bright;
                        }
                    }
                    if (bright > 0) {
                        u = float(d.left) + su / bright - float(d.sx);
                        v = float(d.top) + sv / bright - float(d.sy);
                    }
                }
                Vec3 at, dir;
                if (fx->face) {
                    // Mirrored, the glass shows on the other face.
                    const bool on_x = (fx->face == 1) != d.mirrored;
                    const float z = (d.z + (d.z_top - d.z) * kFaceHeight) * kLightZScale;
                    at = on_x ? Vec3{d.x + kFaceOut, (d.y + d.y_far) * 0.5f, z}
                              : Vec3{(d.x + d.x_left) * 0.5f, d.y + kFaceOut, z};
                    dir = on_x ? Vec3{1, 0, 0} : Vec3{0, 1, 0};
                } else if (bright > 0) {
                    const float depth = (d.x_left - d.x + d.y_far - d.y) * 0.5f;
                    at = Vec3{d.x + 2 * u + depth * 0.5f, d.y - 2 * u + depth * 0.5f,
                              (d.z - v + depth / 8) * kLightZScale} +
                         kToViewer * 12.0f;
                } else {
                    at = {(d.x + d.x_left) * 0.5f, (d.y + d.y_far) * 0.5f, (d.z + d.z_top) * 0.5f * kLightZScale};
                    at = at + kToViewer * 12.0f;
                }
                // A flame trap's jet: in its middle, at the top of its box (kJetFire).
                if (is_flame_jet(d.item->shape))
                    at = {(d.x + d.x_left) * 0.5f, (d.y + d.y_far) * 0.5f, float(d.z_top) * kLightZScale};
                float strength = fx->strength * fixture_boost(opt.ambient);
                if (fx->levels) strength *= fx->levels[d.item->frame];  // lit frames only: 0..2
                if (fx->flicker != Fixture::kSteady) strength *= flicker_at(*fx, d.item->id, ticks_);
                if (fx->pulse) {
                    float lit = 0;
                    for (const auto& [c, k] : f.histogram)
                        if (glowing(c)) lit += std::max({lin_[c].x, lin_[c].y, lin_[c].z}) * float(k);
                    strength *= f.glow_pixels > 0 ? lit / float(f.glow_pixels) : 1.0f;
                }
                PointLight light{at, fx->colour * strength, fx->radius, d.item->id};
                light.halo = fx->halo;
                light.halo_gain = fx->halo_gain;
                if (fx->face) {
                    light.dir = dir;
                    light.cos_inner = kFaceCosInner;
                    light.cos_outer = kFaceCosOuter;
                }
                lights.push_back(light);
                continue;  // in place of the light of its colour-cycled pixels (the alarms')
            }
        }
        if (opt.fixture_lights && is_burning_body(d.item->shape)) {
            // In the middle of the flames, at the depth of the body's box, as
            // a fixture's bulb above.
            float su = 0, sv = 0, fire = 0;
            for (int y = 0; y < f.h; ++y) {
                for (int x = 0; x < f.w; ++x) {
                    const int c = f.color[y * f.w + x];
                    if (!is_flame(c)) continue;
                    const float k = lin_[c].x;
                    su += k * float(d.mirrored ? f.w - 1 - x : x);
                    sv += k * float(y);
                    fire += k;
                }
            }
            if (fire <= kBodyEmbers) continue;  // burnt out
            const float u = float(d.left) + su / fire - float(d.sx), v = float(d.top) + sv / fire - float(d.sy);
            const float depth = (d.x_left - d.x + d.y_far - d.y) * 0.5f;
            const float z = std::max(d.z - v + depth / 8, d.z + kBodyFireHeight);
            const float t = float(ticks_);
            const float flicker = 0.88f + 0.08f * std::sin(t * 0.9f + d.item->id) +
                                  0.04f * std::sin(t * 2.3f + d.item->id * 1.3f);
            const float strength = kBodyFire * fixture_boost(opt.ambient) *
                                   std::min(std::sqrt((fire - kBodyEmbers) / kBodyFlames), kBodyFireMost) * flicker;
            lights.push_back({Vec3{d.x + 2 * u + depth * 0.5f, d.y - 2 * u + depth * 0.5f, z * kLightZScale},
                              kBodyFireLight * strength, kBodyFireReach, d.item->id});
            continue;
        }
        if (!opt.glow_lights || f.glow_pixels < 6) continue;
        Vec3 sum;
        for (const auto& [c, k] : f.histogram)
            if (glowing(c)) sum = sum + lin_[c] * float(k);
        Vec3 col = sum * (1.0f / f.glow_pixels);
        col = col * (1.0f / std::max({col.x, col.y, col.z, 0.05f}));
        const float strength = std::min(1.2f, 0.35f + f.glow_pixels / 80.0f);
        const Vec3 centre{(d.x + d.x_left) * 0.5f, (d.y + d.y_far) * 0.5f, (d.z_top + 4.0f) * kLightZScale};
        lights.push_back({centre, col * strength, 260.0f + std::min(f.glow_pixels, 200) * 2.0f, d.item->id});
    }
    if (opt.flash_lights) {
        // Muzzle flashes: full on the tick of the shot, then fading out. Owned
        // by no item: the shooter casts its shadow, behind it on the floor and
        // the walls (issue #29), from just out of its box.
        for (const MuzzleFlash& f : flashes_) {
            const float age = float(ticks_ - f.born) / float(f.life);
            if (age >= 1) continue;
            const float k = (1 - age) * (1 - age);
            lights.push_back({out_of_box(world, f.owner, f.pos, f.ahead), f.colour * k,
                              f.radius * (0.6f + 0.4f * k), 0});
        }
    }
    if (opt.player_lamp) {
        // The Silencer's lamp: a beam from his chest the way he faces
        // (direction 0..15, 0 towards -y, 4 towards +x), tipped down so that
        // it lights the floor ahead and what stands there.
        const Item* p = world.get(1);
        if (p && !p->off_map && !p->parent) {
            const ShapeInfo* info = world.shape_info(p->shape);
            const float x = float(world_from_usecode(p->x)), y = float(world_from_usecode(p->y));
            const float half = info ? info->footpad_x * kFootpadXY * 0.5f : 32.0f;
            const float height = float(info ? info->footpad_z * kFootpadZ : 40);
            const float heading = opt.player_lamp_heading.value_or(float(world.npc_direction(1) & 15));
            const float a = heading * 0.39269908f;
            const Vec3 ahead{std::sin(a), -std::cos(a), 0};
            const Vec3 at = Vec3{x - half, y - half, (p->z + height * 0.9f) * kLightZScale} + ahead * (half + 8);
            PointLight lamp{at, Vec3{1.0f, 0.95f, 0.85f} * 4.5f, 1600, p->id};
            lamp.dir = normalize(ahead + Vec3{0, 0, -0.55f});
            lamp.cos_inner = 0.92f;   // 23 degrees
            lamp.cos_outer = 0.77f;   // 40 degrees
            lights.push_back(lamp);
        }
    }
    if (opt.liquids) liquid_lights(lights);
}

// Boxes that can shadow the lit area.
// @orig none: port lighting
void WorldLighting::gather_occluders(const World& world) {
    boxes_.clear();
    per_light_.assign(lights_.size(), {});
    if (lights_.empty()) return;
    float lox = 1e9f, loy = 1e9f, hix = -1e9f, hiy = -1e9f;
    for (const PointLight& l : lights_) {
        lox = std::min(lox, l.pos.x - l.radius - l.area_x);
        loy = std::min(loy, l.pos.y - l.radius - l.area_y);
        hix = std::max(hix, l.pos.x + l.radius + l.area_x);
        hiy = std::max(hiy, l.pos.y + l.radius + l.area_y);
    }
    world.for_each([&](const Item& item) {
        if (item.off_map || item.parent != 0 || item.sprite_only ||
            (item.flags & (kItemInvisible | kItemContained | kItemEthereal)))
            return;
        const ShapeInfo* info = world.shape_info(item.shape);
        if (!info || info->is(ShapeInfo::kEditor) || info->is(ShapeInfo::kTranslucent)) return;
        // Lasers, electrified floors: light, not matter.
        if (info->is(ShapeInfo::kDamaging)) return;
        const Shape* shape = shapes_.get(item.shape);
        const ShapeFrame* frame = shape && item.frame < shape->frames().size() ? &shape->frames()[item.frame] : nullptr;
        const bool lying = frame && lies_down(world, item, info, *frame);
        // Flat items (floors, grates, mats: one z unit of footpad) cast none:
        // a low light would see the floor tiles shade one another.
        if (!lying && (!info->footpad_x || !info->footpad_y || info->footpad_z <= 1)) return;
        const bool mirrored = item.flags & kItemFlipped;
        const std::int32_t wx = world_from_usecode(item.x), wy = world_from_usecode(item.y);
        const float x = float(wx), y = float(wy);
        const float dx = float((mirrored ? info->footpad_y : info->footpad_x) * kFootpadXY);
        const float dy = float((mirrored ? info->footpad_x : info->footpad_y) * kFootpadXY);
        Box b{{x - dx, y - dy, item.z * kLightZScale},
              {x, y, (item.z + info->footpad_z * kFootpadZ) * kLightZScale},
              item.id};
        if (frame) {
            const int sx = (wx - wy) >> 2, sy = ((wx + wy) >> 3) - item.z;
            b.sprite = &decode(*frame);
            b.mirrored = mirrored;
            b.actor = !lying && is_actor(item, info);
            b.left = mirrored ? sx + frame->xoff - (frame->width - 1) : sx - frame->xoff;
            b.top = sy - frame->yoff;
        }
        if (lying) {
            // The sprite laid on the plane the lit pixels of a lying thing
            // take (surface_s: its box's top; the dead, the floor), over the
            // ground the frame covers there: x + y = 8 (row + plane),
            // x - y = 4 column.
            b.plane = item.z + (is_npc_id(item.id) ? 0 : info->footpad_z * kFootpadZ);
            const float s0 = 8.0f * float(b.top + b.plane), s1 = 8.0f * float(b.top + frame->height + b.plane);
            const float d0 = 4.0f * float(b.left), d1 = 4.0f * float(b.left + frame->width);
            b.lo = {(s0 + d0) * 0.5f, (s0 - d1) * 0.5f, item.z * kLightZScale};
            b.hi = {(s1 + d1) * 0.5f, (s1 - d0) * 0.5f, (item.z + kLyingThickness) * kLightZScale};
        }
        if (b.hi.x < lox || b.lo.x > hix || b.hi.y < loy || b.lo.y > hiy) return;
        boxes_.push_back(b);
    });
    for (std::size_t l = 0; l < lights_.size(); ++l) {
        const PointLight& L = lights_[l];
        // Between a lit point (within the radius) and the source (within its
        // spread).
        const float rx = L.radius + L.area_x, ry = L.radius + L.area_y;
        for (std::uint32_t i = 0; i < boxes_.size(); ++i) {
            const Box& b = boxes_[i];
            if (b.hi.x < L.pos.x - rx || b.lo.x > L.pos.x + rx || b.hi.y < L.pos.y - ry || b.lo.y > L.pos.y + ry ||
                b.hi.z < L.pos.z - L.radius || b.lo.z > L.pos.z + L.radius)
                continue;
            per_light_[l].push_back(i);
        }
    }
}

// Whether a box hides light `l` from point p: the segment from just off the
// surface to the light (to `at`, a point of a spread one, when given)
// crosses an opaque part of it.
// @orig none: port lighting
bool WorldLighting::occluded(const Vec3& p, const Vec3& n, ObjId self, std::size_t light, bool sprite_cut,
                             std::span<const std::uint32_t> boxes, const Vec3* at) const {
    const PointLight& L = lights_[light];
    const Vec3 o = p + n * 3.0f;
    const Vec3 dir = (at ? *at : L.pos) - o;
    const Vec3 inv = inverse_dir(dir);
    for (std::uint32_t bi : boxes) {
        const Box& b = boxes_[bi];
        if (b.owner == self || b.owner == L.owner) continue;
        if (box_hides(b, o, dir, inv, sprite_cut)) return true;
    }
    return false;
}

// Whether box `b` hides the segment from o to o + dir (`inv` its
// inverse_dir): crosses it (ends
// excluded: a light or a surface touching a box is not hidden by it), cut by
// its sprite when `sprite_cut`.
//
// A thing fills its box: a point of it is solid where its sprite is, the
// sprite pushed along the view through the box. Not a character: pushed
// through his box he is a slab as deep as it, his head's pixels higher at its
// front than his head (a lamp over him threw a blob in front of him, not a
// disc round his feet; a lamp beside him, a shadow as wide as the box is
// deep). A character is his sprite turned round the box's vertical axis: a point of
// the box is solid when the sprite, at the axis and the point's height, is at
// the point's distance from the axis (on the side the point is, across the
// view): his shadow is as high as he is, from wherever the light comes.
// @orig none: port lighting
bool WorldLighting::box_hides(const Box& b, const Vec3& o, const Vec3& dir, const Vec3& inv, bool sprite_cut) {
    const float os[3] = {o.x, o.y, o.z};
    const float is[3] = {inv.x, inv.y, inv.z};
    float t0 = 1e-3f, t1 = 0.98f;
    const float lo[3] = {b.lo.x, b.lo.y, b.lo.z}, hi[3] = {b.hi.x, b.hi.y, b.hi.z};
    for (int a = 0; a < 3; ++a) {
        float ta = (lo[a] - os[a]) * is[a], tb = (hi[a] - os[a]) * is[a];
        if (ta > tb) std::swap(ta, tb);
        t0 = std::max(t0, ta);
        t1 = std::min(t1, tb);
        if (t0 > t1) return false;
    }
    if (!sprite_cut || !b.sprite) return true;
    const Decoded& f = *b.sprite;
    // More along a character's segment: he is thinner than his box.
    const int samples = b.actor ? 8 : 5;
    const float cx = (b.lo.x + b.hi.x) * 0.5f, cy = (b.lo.y + b.hi.y) * 0.5f;
    for (int k = 0; k < samples; ++k) {
        const float t = t0 + (t1 - t0) * (k + 0.5f) / samples;
        const Vec3 q = o + dir * t;
        float qx = q.x, qy = q.y;
        if (b.actor) {
            // Across the view by the point's distance from the axis
            // (lighting space, one screen pixel across is 2 sqrt(2) units).
            const float across = q.x - cx - (q.y - cy), along = q.x - cx + (q.y - cy);
            const float r = std::sqrt(across * across + along * along) * 0.5f;
            qx = cx + (across < 0 ? -r : r);
            qy = cy - (across < 0 ? -r : r);
        }
        // A body: where the point is over it, on the plane its sprite lies on.
        const float qz = b.plane >= 0 ? float(b.plane) : q.z / kLightZScale;
        const int sx = static_cast<int>(std::floor((qx - qy) * 0.25f));
        const int sy = static_cast<int>(std::floor((qx + qy) * 0.125f - qz));
        const int fx = b.mirrored ? b.left + f.w - 1 - sx : sx - b.left;
        const int fy = sy - b.top;
        if (fx < 0 || fy < 0 || fx >= f.w || fy >= f.h) continue;
        if (f.color[fy * f.w + fx] >= 0) return true;
    }
    return false;
}

// The share (0..1) of light `l` that point p sees past the boxes: all or
// nothing for a point light; for a spread one, of the quality's area_samples
// points of it (an R2 sequence over its rectangle, turned by the pixel's
// `jitter`), so that its shadows are soft. Box by box, only those in the
// bounds of p and the source, against the points not hidden yet. The same on
// the GPU (gl_lighting.cpp seenShare).
// @orig none: port lighting (soft shadows)
float WorldLighting::seen_share(const Vec3& p, const Vec3& n, ObjId self, std::size_t light, bool sprite_cut,
                                std::span<const std::uint32_t> boxes, float jitter) const {
    const PointLight& L = lights_[light];
    if (L.area_x <= 0 && L.area_y <= 0) return occluded(p, n, self, light, sprite_cut, boxes) ? 0.0f : 1.0f;
    if (boxes.empty()) return 1;
    const int samples = quality_.area_samples, first_samples = quality_.area_first;
    const Vec3 o = p + n * 3.0f;
    std::array<Vec3, kMaxAreaSamples> dirs, invs;
    for (int k = 0; k < samples; ++k) {
        const float u = fract(jitter + float(k) * 0.7548776662f);
        const float v = fract(jitter * 0.618034f + float(k) * 0.5698402910f);
        dirs[k] = L.pos + Vec3{(2 * u - 1) * L.area_x, (2 * v - 1) * L.area_y, 0} - o;
        invs[k] = inverse_dir(dirs[k]);
    }
    // The boxes in the beam from o to the source (kept for both passes while
    // they fit, else found again).
    const auto in_beam = [&](std::uint32_t bi) {
        const Box& b = boxes_[bi];
        return b.owner != self && b.owner != L.owner && beam_meets(b.lo, b.hi, o, L.pos, L.area_x, L.area_y);
    };
    std::array<std::uint32_t, 128> beam;
    std::size_t beam_size = 0;
    bool overflow = false;
    for (std::uint32_t bi : boxes) {
        if (!in_beam(bi)) continue;
        if (beam_size == beam.size()) {
            overflow = true;
            break;
        }
        beam[beam_size++] = bi;
    }
    if (beam_size == 0) return 1;
    const std::size_t tested = overflow ? boxes.size() : beam_size;
    // How many of points k0..k1 - 1 are hidden.
    const auto hidden = [&](int k0, int k1) {
        std::uint32_t mask = 0;
        int count = 0;
        for (std::size_t j = 0; j < tested; ++j) {
            if (overflow && !in_beam(boxes[j])) continue;
            const Box& b = boxes_[overflow ? boxes[j] : beam[j]];
            for (int k = k0; k < k1; ++k) {
                if (mask & (1u << k) || !box_hides(b, o, dirs[k], invs[k], sprite_cut)) continue;
                mask |= 1u << k;
                ++count;
            }
            if (count == k1 - k0) break;
        }
        return count;
    };
    // The first points, spread over the source, first: when they all agree
    // (all seen, all hidden), so does the rest, but in a thin penumbra.
    const int first = hidden(0, first_samples);
    if (first == 0) return 1;
    if (first == first_samples) return 0;
    return 1 - float(first + hidden(first_samples, samples)) / float(samples);
}

// Linear colour of palette entry c at a point lit by the lights `ids`, with
// `boxes` (when given) the occluders of each, in the same order; `jitter`
// the pixel's (pixel_jitter), for soft shadows.
// @orig none: port lighting
Vec3 WorldLighting::shade_point(int c, const Vec3& p, const Vec3& n, ObjId self, const LightingOptions& opt,
                                const std::vector<std::uint32_t>& ids, const TileLights* tile, bool liquid,
                                float jitter) const {
    // The liquid itself is the light: its ambient stays.
    const float a = opt.ambient * (liquid ? 1.0f : liquid_dim(lights_, &ids, p));
    Vec3 light{a, a * 1.02f, a * 1.12f};
    for (std::size_t k = 0; k < ids.size(); ++k) {
        const PointLight& L = lights_[ids[k]];
        if (liquid && L.liquid) continue;
        const Vec3 to = L.pos - p;
        const float d2 = dot(to, to);
        if (d2 >= L.radius * L.radius) continue;
        const float dist = std::max(std::sqrt(d2), 1e-3f);
        const float ndl = dot(n, to) / dist;
        if (ndl <= 0) continue;
        const float cone = spot(L, to, dist);
        if (cone <= 0) continue;
        const float f = 1 - d2 / (L.radius * L.radius);
        float w = ndl * f * f * cone;
        if (opt.shadows) {
            w *= seen_share(p, n, self, ids[k], opt.sprite_shadows,
                            tile ? tile->occluders(k) : std::span<const std::uint32_t>(per_light_[ids[k]]), jitter);
            if (w <= 0) continue;
        }
        light = light + L.color * w;
    }
    Vec3 col = mul(lin_[c], light);
    if (glowing(c)) col = col + lin_[c];
    if (liquid)
        col = col + mul(lin_[c], kLiquidTint) * (kLiquidGlow * liquid_glow(p, ticks_ / 60.0f, quality_.simple_liquid_glow));
    return col;
}

// The glow of the lamps `ids` (PointLight::halo) over a pixel of linear
// colour `colour`: a soft disc round the light where the pixel's view ray
// passes by it. With `clip`, only when the light is in front of the pixel's
// surface (s = x + y of its point) or the pixel is the lamp's own (`self`).
// A character's surface is a flat billboard through the middle of its box,
// where the ray passes closest to the light shifts with the pixel's row, and
// a halo cut there would cross the character in a straight line: over a
// `billboard`, the glow behind fades with how far behind it is, in halo radii.
// @orig none: port lighting (halo)
Vec3 WorldLighting::halo_over(Vec3 colour, int px, int py, bool clip, float surface_s, ObjId self, bool billboard,
                              const std::vector<std::uint32_t>& ids) const {
    const float sx = view_left_ + px + 0.5f, sy = view_top_ + py + 0.5f;
    const Vec3 a{2 * sx, -2 * sx, -sy * kLightZScale};
    const float bb = dot(kRayStep, kRayStep);
    for (std::uint32_t id : ids) {
        const PointLight& L = lights_[id];
        const Vec3 d = a - L.pos;
        const float mid = -dot(kRayStep, d) / bb;  // where the ray passes closest to the light
        float behind = 1;
        if (clip && L.owner != self && mid < surface_s - kHaloDepth) {
            if (!billboard) continue;
            const float t = (surface_s - kHaloDepth - mid) * kRayStepLength / L.halo;
            behind = std::exp(-t * t);
        }
        const Vec3 e = d + kRayStep * mid;
        const float k = dot(e, e) / (L.halo * L.halo);
        if (k >= 9) continue;
        const float edge = 1 - k / 9;  // down to nothing at 3 radii, without a ring on black
        colour = colour + L.color * (kHaloGain * L.halo_gain * std::exp(-k) * edge * edge * behind);
    }
    return colour;
}

// The puffs `ids` (far to near) over a pixel of linear colour `colour`;
// with `clip`, only in front of its surface (s = x + y of its point).
// @orig none: port lighting (smoke)
Vec3 WorldLighting::smoke_over(Vec3 colour, int px, int py, bool clip, float surface_s, const LightingOptions& opt,
                               const std::vector<std::uint32_t>& ids) const {
    const float sx = view_left_ + px + 0.5f, sy = view_top_ + py + 0.5f;
    const Vec3 a{2 * sx, -2 * sx, -sy * kLightZScale};
    const float bb = dot(kRayStep, kRayStep);
    for (std::uint32_t id : ids) {
        const PuffState& puff = puff_now_[id];
        // The ray's closest point to the centre, then the half chord (no
        // b^2 - 4ac: these numbers are far too big for floats).
        const Vec3 d = a - puff.centre;
        const float mid = -dot(kRayStep, d) / bb;
        const Vec3 e = d + kRayStep * mid;
        const float perp2 = dot(e, e), r2 = puff.radius * puff.radius;
        if (perp2 >= r2) continue;
        const float half = std::sqrt((r2 - perp2) / bb);
        float s0 = mid - half;
        const float s1 = mid + half;
        if (clip) s0 = std::max(s0, surface_s);
        if (s1 <= s0) continue;
        // Only the lights that reach the puff can light a point of it.
        const std::vector<std::uint32_t>& near = puff_lights_[id];
        auto light_at = [&](const Vec3& p) {
            const float a = opt.ambient * liquid_dim(lights_, &near, p);
            Vec3 light{a, a * 1.02f, a * 1.12f};
            for (std::uint32_t l : near) {
                const PointLight& L = lights_[l];
                const Vec3 to = L.pos - p;
                const float d2 = dot(to, to);
                if (d2 >= L.radius * L.radius) continue;
                const float f = 1 - d2 / (L.radius * L.radius);
                light = light + L.color * (f * f * 0.8f * spot(L, to, std::sqrt(d2)));
            }
            return light;
        };
        // A liquid's steam is thin and small: lit as at its centre (but in
        // high quality).
        const bool steam = puff.emit > 0;
        const bool centre_lit = steam && !quality_.steam_lit_per_step;
        const Vec3 centre_light = centre_lit ? light_at(puff.centre) : Vec3{};
        const int steps = steam ? quality_.smoke_steps / 2 : quality_.smoke_steps;
        const float ds = (s1 - s0) / steps;
        const float len = ds * kRayStepLength;
        // Far to near.
        for (int i = 0; i < steps; ++i) {
            const Vec3 p = a + kRayStep * (s0 + (i + 0.5f) * ds);
            const float dist = std::sqrt(dot(p - puff.centre, p - puff.centre)) / puff.radius;
            const float shape = 1 - smoothstep(0.35f, 1.0f, dist);
            if (shape <= 0) continue;
            const float noise = std::clamp(
                (smoke_noise(p, puff.seed, puff.time, puff.feature, quality_.smoke_octaves) - 0.3f) * 1.8f, puff.floor, 1.0f);
            const float sigma = puff.density * shape * noise;
            if (sigma <= 0) continue;
            const float keep = std::exp(-sigma * len);
            const Vec3 light = centre_lit ? centre_light : light_at(p);
            const Vec3 glow = Vec3{1.0f, 0.45f, 0.12f} * (puff.heat * puff.heat * 2.5f * shape) +
                              kLiquidTint * (puff.emit * shape);
            const Vec3 radiance = light * puff.grey + glow;
            colour = colour * keep + radiance * (1 - keep);
        }
    }
    return colour;
}

// The palette shown (fades, colour cycling): linear colours and luminance.
// @orig none: port lighting
void WorldLighting::set_palette(const Palette& palette) {
    bool changed = false;
    for (int i = 0; i < 256; ++i) {
        const Rgb& c = palette.colors[i];
        lin_[i] = {srgb_to_linear(c.r), srgb_to_linear(c.g), srgb_to_linear(c.b)};
        lum_[i] = std::sqrt(lin_[i].x * 0.3f + lin_[i].y * 0.59f + lin_[i].z * 0.11f);
        const std::uint32_t flat = 0xFF000000u | std::uint32_t{c.r} << 16 | std::uint32_t{c.g} << 8 | c.b;
        changed = changed || flat != flat_[i];
        flat_[i] = flat;
    }
    // The jets' cells keep their pixels' brightness in this palette.
    if (changed) jet_cells_.clear();
}

std::uint32_t WorldLighting::pack(const Vec3& c) const {
    auto q = [&](float v) { return std::uint32_t{out_lut_[static_cast<int>(std::clamp(v, 0.0f, 1.0f) * 4095)]}; };
    return 0xFF000000u | q(c.x) << 16 | q(c.y) << 8 | q(c.z);
}

// @orig none: port lighting
bool WorldLighting::shade(const World& world, const Surface8& screen, const Palette& palette,
                          const LightingOptions& opt, std::vector<PointLight> extra, std::uint32_t* argb,
                          bool overlap) {
    submitted_ = false;
    if (!captured() || screen.width != width_ || screen.height != height_) return false;
    const Clock::time_point t0 = Clock::now();
    quality_ = lighting_quality_params(opt.quality);
    set_palette(palette);
    lights_ = std::move(extra);
    gather_lights(world, opt, lights_);
    // High quality: the lamps are small round sources, their shadows soft.
    if (quality_.lamp_size > 0) {
        for (PointLight& L : lights_) {
            if (L.area_x > 0 || L.area_y > 0) continue;
            L.area_x = L.area_y = quality_.lamp_size;
        }
    }
    // Lights that reach nothing on the screen (the map's ceiling lights,
    // most of them far away): out. A ball of radius r round a light shows
    // within half r of the light's pixel (the projection stretches no
    // direction by more than kPixelScale * sqrt 2).
    std::erase_if(lights_, [&](const PointLight& L) {
        const float sx = (L.pos.x - L.pos.y) * 0.25f, sy = (L.pos.x + L.pos.y) * 0.125f - L.pos.z / kLightZScale;
        const float r = std::max(L.radius, L.halo * 3) * 0.5f;
        return sx + r < float(view_left_) || sx - r > float(view_left_ + width_) || sy + r < float(view_top_) ||
               sy - r > float(view_top_ + height_);
    });
    gather_occluders(world);
    if (opt.smoke) puff_states(puff_now_);
    else puff_now_.clear();
    times_.gather = ms_since(t0);
    times_.prepare = times_.cpu = 0;
    times_.gpu = {};
    times_.max_tile_lights = 0;
    used_gpu_ = gpu_ && !opt.show_normals && shade_gpu(screen, opt, argb, overlap);
    if (!used_gpu_) {
        times_.gpu = {};
        const Clock::time_point t1 = Clock::now();
        shade_cpu(screen, opt, argb);
        times_.cpu = ms_since(t1);
    }
    times_.used_gpu = used_gpu_;
    times_.lights = lights_.size();
    times_.boxes = boxes_.size();
    times_.puffs = puff_now_.size();
    if (!submitted_) lit_.assign(argb, argb + static_cast<std::size_t>(width_) * height_);
    return true;
}

// The lights reaching the lit points of the screen rectangle x0..x1, y0..y1
// (a tile) and, for each, the occluders that can stand between them (with
// shadows): only those in the box round the points and the source. The
// points are pos_ (`computed`: geometry() ran), else (the GPU's, which its
// shader finds) bounded item by item: a few times cheaper than finding them,
// and a looser box only adds lights and occluders that change nothing.
// @orig none: port lighting
void WorldLighting::tile_lights(int x0, int y0, int x1, int y1, bool computed, const LightingOptions& opt,
                                TileLights& out) const {
    out.ids.clear();
    out.ends.clear();
    out.boxes.clear();
    Vec3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
    const auto add = [&](const Vec3& p) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    };
    if (computed) {
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) {
                const std::size_t j = static_cast<std::size_t>(y) * width_ + x;
                if (owner_[j] >= 0) add(pos_[j]);
            }
    } else {
        // The items showing in the tile, and the rectangle of their pixels.
        struct Shown {
            std::int32_t item;
            int x0, y0, x1, y1;
        };
        std::array<Shown, 32> shown;
        std::size_t count = 0, last = 0;
        bool all = true;
        for (int y = y0; y < y1 && all; ++y)
            for (int x = x0; x < x1; ++x) {
                const std::int32_t o = owner_[static_cast<std::size_t>(y) * width_ + x];
                if (o < 0) continue;
                if (last >= count || shown[last].item != o) {
                    last = 0;
                    while (last < count && shown[last].item != o) ++last;
                    if (last == count) {
                        if (count == shown.size()) {
                            all = false;  // too many: the tile is then lit by all the lights
                            break;
                        }
                        shown[count++] = {o, x, y, x, y};
                    }
                }
                Shown& s = shown[last];
                s.x0 = std::min(s.x0, x), s.x1 = std::max(s.x1, x), s.y1 = y;
            }
        if (!all) {
            lo = {-1e9f, -1e9f, -1e9f};
            hi = {1e9f, 1e9f, 1e9f};
        }
        for (std::size_t k = 0; k < count && all; ++k) {
            const Shown& s = shown[k];
            const DrawItem& d = list_[s.item];
            const float sx0 = view_left_ + s.x0 + 0.5f, sx1 = view_left_ + s.x1 + 0.5f;
            const float sy0 = view_top_ + s.y0 + 0.5f, sy1 = view_top_ + s.y1 + 0.5f;
            // The s of its points (surface_s): that of the billboard through
            // its middle, or on a face of its box, min(ux, uy, uz) and no
            // less than 24 short of max(lx, ly, lz), each the most and least
            // they are over the rectangle.
            const float xl = float(d.x_left), xh = float(d.x), yl = float(d.y_far), yh = float(d.y);
            const float zl = float(d.z), zh = float(d.z_top);
            float s0 = (xl + xh + yl + yh) * 0.5f, s1 = s0;
            if (!actor_[s.item]) {
                s1 = std::max(s1, std::min({2 * xh - 4 * sx0, 2 * yh + 4 * sx1, 8 * (zh + sy1)}));
                s0 = std::min(s0, std::max({2 * xl - 4 * sx1, 2 * yl + 4 * sx0, 8 * (zl + sy0)}) - 24);
            }
            if (lying_[s.item] || (!actor_[s.item] && zh <= zl)) {  // its top's plane: uz
                s0 = std::min(s0, 8 * (zh + sy0));
                s1 = std::max(s1, 8 * (zh + sy1));
            }
            // A point (x, y, z) = ((s + 4sx) / 2, (s - 4sx) / 2, (s / 8 - sy) K).
            add({(s0 + 4 * sx0) * 0.5f, (s0 - 4 * sx1) * 0.5f, (s0 / 8 - sy1) * kLightZScale});
            add({(s1 + 4 * sx1) * 0.5f, (s1 - 4 * sx0) * 0.5f, (s1 / 8 - sy0) * kLightZScale});
        }
    }
    if (lo.x > hi.x) return;
    for (std::uint32_t l = 0; l < lights_.size(); ++l) {
        const PointLight& L = lights_[l];
        const float dx = std::max({lo.x - L.pos.x, 0.0f, L.pos.x - hi.x});
        const float dy = std::max({lo.y - L.pos.y, 0.0f, L.pos.y - hi.y});
        const float dz = std::max({lo.z - L.pos.z, 0.0f, L.pos.z - hi.z});
        if (dx * dx + dy * dy + dz * dz >= L.radius * L.radius) continue;
        out.ids.push_back(l);
        if (!opt.shadows) {
            out.ends.push_back(static_cast<std::uint32_t>(out.boxes.size()));
            continue;
        }
        // The rays leave a point 3 units off its surface: 4 of margin.
        const Vec3 a{std::min(lo.x, L.pos.x - L.area_x) - 4, std::min(lo.y, L.pos.y - L.area_y) - 4,
                     std::min(lo.z, L.pos.z) - 4};
        const Vec3 b{std::max(hi.x, L.pos.x + L.area_x) + 4, std::max(hi.y, L.pos.y + L.area_y) + 4,
                     std::max(hi.z, L.pos.z) + 4};
        // Seen from above, the rays fill the band from the points' box to
        // the source: across it (along nx, ny, square to the line between
        // their middles), a box must meet the band's span. That box round
        // both leaves in all that is beside the band when it runs aslant.
        const float mx = (lo.x + hi.x) * 0.5f, my = (lo.y + hi.y) * 0.5f;
        const float nx = my - L.pos.y, ny = L.pos.x - mx;
        const float anx = std::abs(nx), any = std::abs(ny);
        const float points = (hi.x - lo.x) * 0.5f * anx + (hi.y - lo.y) * 0.5f * any;
        const float source = L.area_x * anx + L.area_y * any;
        const float at_points = mx * nx + my * ny, at_source = L.pos.x * nx + L.pos.y * ny;
        const float margin = 4 * (anx + any);
        const float span0 = std::min(at_points - points, at_source - source) - margin;
        const float span1 = std::max(at_points + points, at_source + source) + margin;
        for (std::uint32_t bi : per_light_[l]) {
            const Box& box = boxes_[bi];
            if (box.hi.x < a.x || box.lo.x > b.x || box.hi.y < a.y || box.lo.y > b.y || box.hi.z < a.z ||
                box.lo.z > b.z)
                continue;
            const float at = (box.lo.x + box.hi.x) * 0.5f * nx + (box.lo.y + box.hi.y) * 0.5f * ny;
            const float half = (box.hi.x - box.lo.x) * 0.5f * anx + (box.hi.y - box.lo.y) * 0.5f * any;
            if (at + half < span0 || at - half > span1) continue;
            out.boxes.push_back(bi);
        }
        out.ends.push_back(static_cast<std::uint32_t>(out.boxes.size()));
    }
}

// The puffs' screen circles and the lights reaching each, the halos' screen
// circles (the view is orthographic: a ball's circle is its radius times
// kPixelScale round its centre's pixel).
// @orig none: port lighting
void WorldLighting::screen_discs() {
    puff_discs_.clear();
    puff_lights_.resize(puff_now_.size());
    for (std::size_t i = 0; i < puff_now_.size(); ++i) {
        const PuffState& p = puff_now_[i];
        const float x = p.centre.x, y = p.centre.y, z = p.centre.z / kLightZScale;
        puff_discs_.push_back({(x - y) * 0.25f, (x + y) * 0.125f - z, p.radius * kPixelScale});
        puff_lights_[i].clear();
        for (std::uint32_t l = 0; l < lights_.size(); ++l) {
            const Vec3 to = lights_[l].pos - p.centre;
            const float reach = lights_[l].radius + p.radius;
            if (dot(to, to) < reach * reach) puff_lights_[i].push_back(l);
        }
    }
    // The lamps' halos, by light (radius 0: none); exp(-9) at 3 halo radii.
    halo_discs_.clear();
    for (const PointLight& L : lights_) {
        const float x = L.pos.x, y = L.pos.y, z = L.pos.z / kLightZScale;
        halo_discs_.push_back({(x - y) * 0.25f, (x + y) * 0.125f - z, L.halo * 3 * kPixelScale});
    }
}

// The halos and the puffs (far to near) over the screen rectangle x0..x1,
// y0..y1 (a tile).
// @orig none: port lighting
void WorldLighting::tile_overlays(int x0, int y0, int x1, int y1, TileLights& out) const {
    out.halos.clear();
    out.puffs.clear();
    const float tx0 = float(view_left_ + x0), ty0 = float(view_top_ + y0);
    const float tx1 = float(view_left_ + x1), ty1 = float(view_top_ + y1);
    const auto meets = [&](const Disc& d) {
        const float cx = std::clamp(d.x, tx0, tx1), cy = std::clamp(d.y, ty0, ty1);
        return (cx - d.x) * (cx - d.x) + (cy - d.y) * (cy - d.y) < d.r * d.r;
    };
    for (std::uint32_t i = 0; i < puff_discs_.size(); ++i)
        if (meets(puff_discs_[i])) out.puffs.push_back(i);
    for (std::uint32_t i = 0; i < halo_discs_.size(); ++i)
        if (halo_discs_[i].r > 0 && meets(halo_discs_[i])) out.halos.push_back(i);
}

// @orig none: port lighting
void WorldLighting::shade_cpu(const Surface8& screen, const LightingOptions& opt, std::uint32_t* argb) {
    geometry(opt);
    screen_discs();
    const int tiles_x = (width_ + kTile - 1) / kTile, tiles_y = (height_ + kTile - 1) / kTile;
    tiles_.resize(static_cast<std::size_t>(tiles_x) * tiles_y);
    pool_->run(static_cast<std::size_t>(tiles_x) * tiles_y, [&](std::size_t t) {
        const int x0 = static_cast<int>(t % tiles_x) * kTile, y0 = static_cast<int>(t / tiles_x) * kTile;
        const int x1 = std::min(x0 + kTile, width_), y1 = std::min(y0 + kTile, height_);
        TileLights& tile = tiles_[t];
        tile_lights(x0, y0, x1, y1, true, opt, tile);
        tile_overlays(x0, y0, x1, y1, tile);
        const std::vector<std::uint32_t>& ids = tile.ids;
        const std::vector<std::uint32_t>& halos = tile.halos;
        const std::vector<std::uint32_t>& puffs = tile.puffs;
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) {
                const std::size_t j = static_cast<std::size_t>(y) * width_ + x;
                const int c = screen.pixels[j];
                if (c != world_[j]) {
                    // Drawn over the world (status bar, cursor, menus): as it is.
                    argb[j] = flat_[c];
                    continue;
                }
                const bool lit = owner_[j] >= 0 && !emissive_[j];
                if (opt.show_normals && lit) {
                    const Vec3& n = nrm_[j];
                    argb[j] = 0xFF000000u | std::uint32_t((n.x * 0.5f + 0.5f) * 255) << 16 |
                              std::uint32_t((n.y * 0.5f + 0.5f) * 255) << 8 | std::uint32_t((n.z * 0.5f + 0.5f) * 255);
                    continue;
                }
                Vec3 col;
                if (emissive_[j]) col = lin_[c];  // a flash: as it is
                else if (!lit) col = lin_[c] * opt.ambient;
                else
                    col = shade_point(c, pos_[j], nrm_[j], list_[owner_[j]].item->id, opt, ids, &tile,
                                      liquid_[owner_[j]] != 0, pixel_jitter(view_left_ + x, view_top_ + y));
                if (!halos.empty())
                    col = halo_over(col, x, y, lit, lit ? pos_[j].x + pos_[j].y : 0.0f,
                                    owner_[j] >= 0 ? list_[owner_[j]].item->id : 0,
                                    owner_[j] >= 0 && actor_[owner_[j]], halos);
                if (!puffs.empty())
                    col = smoke_over(col, x, y, lit, lit ? pos_[j].x + pos_[j].y : 0.0f, opt, puffs);
                argb[j] = pack(col);
            }
    });
}

// Where a decoded frame is in the GPU's atlas, added (to upload) if new.
// @orig none: port lighting (GPU)
void WorldLighting::atlas_place(const Decoded& d, LitFrame& frame) {
    auto at = atlas_.find(&d);
    if (at == atlas_.end()) {
        constexpr int kSize = LitFrame::kAtlasSize;
        if (d.w > kSize || d.h > kSize || d.w <= 0 || d.h <= 0) return;
        if (shelf_x_ + d.w > kSize) {
            shelf_y_ += shelf_h_;
            shelf_x_ = 0;
            shelf_h_ = 0;
        }
        if (shelf_y_ + d.h > kSize) {
            atlas_full_ = true;
            return;
        }
        at = atlas_.emplace(&d, std::pair{shelf_x_, shelf_y_}).first;
        shelf_x_ += d.w;
        shelf_h_ = std::max(shelf_h_, d.h);
    } else if (!d.live) {
        return;
    }
    LitFrame::Upload up{at->second.first, at->second.second, d.w, d.h,
                        std::vector<std::uint8_t>(static_cast<std::size_t>(d.w) * d.h * 4)};
    for (int i = 0; i < d.w * d.h; ++i) {
        up.rgba[i * 4] = d.color[i] >= 0 ? 255 : 0;
        up.rgba[i * 4 + 1] = static_cast<std::uint8_t>(d.nx[i] + 128);
        up.rgba[i * 4 + 2] = static_cast<std::uint8_t>(d.ny[i] + 128);
        up.rgba[i * 4 + 3] = 255;
    }
    frame.uploads.push_back(std::move(up));
}

// The frame for the GPU: per pixel codes, items, lights, occluders, puffs.
// @orig none: port lighting (GPU)
bool WorldLighting::shade_gpu(const Surface8& screen, const LightingOptions& opt, std::uint32_t* argb,
                              bool overlap) {
    if (list_.size() >= LitFrame::kMaxItems) return false;
    const Clock::time_point t0 = Clock::now();
    LitFrame& f = frame_;
    for (int attempt = 0; attempt < 2; ++attempt) {
        f.uploads.clear();
        f.atlas_reset = atlas_reset_;
        atlas_full_ = false;
        if (atlas_reset_) {
            atlas_.clear();
            shelf_x_ = shelf_y_ = shelf_h_ = 0;
            atlas_reset_ = false;
        }
        f.items.assign(list_.size() * 16, 0.0f);
        for (std::size_t i = 0; i < list_.size(); ++i) {
            const DrawItem& d = list_[i];
            const Decoded& dec = decoded(d.frame);
            atlas_place(dec, f);
            const auto it = atlas_.find(&dec);
            const std::pair<int, int> at = it != atlas_.end() ? it->second : std::pair{0, 0};
            float* o = &f.items[i * 16];
            o[0] = float(d.x_left), o[1] = float(d.x), o[2] = float(d.y_far), o[3] = float(d.y);
            o[4] = float(d.z), o[5] = float(d.z_top);
            o[6] = float((actor_[i] ? LitFrame::kActor : 0) | (d.mirrored ? LitFrame::kMirrored : 0) |
                         (liquid_[i] ? LitFrame::kLiquid : 0) | (lying_[i] ? LitFrame::kLying : 0));
            o[7] = float(d.item->id);
            o[8] = float(at.first), o[9] = float(at.second), o[10] = float(dec.w), o[11] = float(dec.h);
            o[12] = float(view_left_ + d.left), o[13] = float(view_top_ + d.top);
        }
        f.boxes.assign(boxes_.size() * 16, 0.0f);
        for (std::size_t i = 0; i < boxes_.size(); ++i) {
            const Box& b = boxes_[i];
            float* o = &f.boxes[i * 16];
            o[0] = b.lo.x, o[1] = b.lo.y, o[2] = b.lo.z, o[3] = float(b.owner);
            o[4] = b.hi.x, o[5] = b.hi.y, o[6] = b.hi.z, o[7] = b.mirrored ? 1.0f : 0.0f;
            if (!b.sprite) continue;
            atlas_place(*b.sprite, f);
            if (const auto it = atlas_.find(b.sprite); it != atlas_.end()) {
                o[8] = float(it->second.first), o[9] = float(it->second.second);
                o[10] = float(b.sprite->w), o[11] = float(b.sprite->h);
                o[12] = float(b.left), o[13] = float(b.top), o[14] = 1.0f;
                o[15] = b.plane >= 0 ? 2.0f + float(b.plane) : b.actor ? 1.0f : 0.0f;
            }
        }
        if (!atlas_full_) break;
        atlas_reset_ = true;  // full: start it again with this frame's sprites
    }
    if (atlas_full_) return false;
    f.width = width_;
    f.height = height_;
    f.view_left = view_left_;
    f.view_top = view_top_;
    f.time = ticks_ / 60.0f;
    f.screen = screen.pixels.data();
    f.options = opt;
    for (int i = 0; i < 256; ++i) f.palette[i] = flat_[i] & 0xFFFFFFu;
    f.code.resize(static_cast<std::size_t>(width_) * height_);
    pool_->run(static_cast<std::size_t>(height_), [&](std::size_t row) {
        for (std::size_t j = row * width_; j < (row + 1) * width_; ++j) {
            if (screen.pixels[j] != world_[j]) f.code[j] = LitFrame::kFlat;
            else if (emissive_[j]) f.code[j] = LitFrame::kEmissive;
            else if (owner_[j] < 0) f.code[j] = LitFrame::kAmbient;
            else f.code[j] = static_cast<std::uint16_t>(owner_[j]);
        }
    });
    f.lights.assign(lights_.size() * 24, 0.0f);
    for (std::size_t l = 0; l < lights_.size(); ++l) {
        const PointLight& L = lights_[l];
        float* o = &f.lights[l * 24];
        o[0] = L.pos.x, o[1] = L.pos.y, o[2] = L.pos.z, o[3] = L.radius;
        o[4] = L.color.x, o[5] = L.color.y, o[6] = L.color.z, o[7] = float(L.owner);
        o[10] = L.liquid ? 1.0f : 0.0f;
        o[11] = L.cos_inner;
        o[12] = L.dir.x, o[13] = L.dir.y, o[14] = L.dir.z, o[15] = L.cos_outer;
        o[16] = L.halo, o[17] = L.halo_gain, o[18] = L.dim;
        o[20] = L.area_x, o[21] = L.area_y;
    }
    // By tile, the lights reaching it and their occluders, the halos and the
    // puffs over it: each pixel goes through those only, not through every
    // light with all its occluders, every halo and every puff (No Remorse
    // issue #35: the liquids' wide lights, each with hundreds of boxes in
    // reach, and their steam made the shader slow).
    screen_discs();
    constexpr int kTileSize = LitFrame::kTile;
    const int tiles_x = (width_ + kTileSize - 1) / kTileSize, tiles_y = (height_ + kTileSize - 1) / kTileSize;
    const std::size_t tiles = static_cast<std::size_t>(tiles_x) * tiles_y;
    tiles_.resize(tiles);
    pool_->run(tiles, [&](std::size_t t) {
        const int x0 = static_cast<int>(t % tiles_x) * kTileSize, y0 = static_cast<int>(t / tiles_x) * kTileSize;
        const int x1 = std::min(x0 + kTileSize, width_), y1 = std::min(y0 + kTileSize, height_);
        tile_lights(x0, y0, x1, y1, false, opt, tiles_[t]);
        tile_overlays(x0, y0, x1, y1, tiles_[t]);
    });
    std::size_t size = tiles * LitFrame::kTileHeader;
    f.max_tile_lights = 0;
    for (const TileLights& tile : tiles_) {
        size += tile.ids.size() * 3 + tile.halos.size() + tile.puffs.size() + tile.boxes.size();
        f.max_tile_lights = std::max(f.max_tile_lights, static_cast<int>(tile.ids.size()));
    }
    for (const auto& lights : puff_lights_) size += lights.size();
    f.tiles_x = tiles_x;
    f.tiles.resize(size);
    std::int32_t at = static_cast<std::int32_t>(tiles * LitFrame::kTileHeader);
    const auto put = [&](std::uint32_t v) { f.tiles[at++] = static_cast<std::int32_t>(v); };
    for (std::size_t t = 0; t < tiles; ++t) {
        const TileLights& tile = tiles_[t];
        std::int32_t* head = &f.tiles[t * LitFrame::kTileHeader];
        head[0] = at, head[1] = static_cast<std::int32_t>(tile.ids.size());
        std::int32_t box = at + static_cast<std::int32_t>(tile.ids.size() * 3 + tile.halos.size() + tile.puffs.size());
        for (std::size_t k = 0; k < tile.ids.size(); ++k) {
            const std::size_t count = tile.occluders(k).size();
            put(tile.ids[k]);
            put(static_cast<std::uint32_t>(box));
            put(static_cast<std::uint32_t>(count));
            box += static_cast<std::int32_t>(count);
        }
        head[2] = at, head[3] = static_cast<std::int32_t>(tile.halos.size());
        for (std::uint32_t h : tile.halos) put(h);
        head[4] = at, head[5] = static_cast<std::int32_t>(tile.puffs.size());
        for (std::uint32_t p : tile.puffs) put(p);
        for (std::uint32_t b : tile.boxes) put(b);
    }
    f.puffs.assign(puff_now_.size() * 16, 0.0f);
    for (std::size_t i = 0; i < puff_now_.size(); ++i) {
        const PuffState& p = puff_now_[i];
        float* o = &f.puffs[i * 16];
        o[0] = p.centre.x, o[1] = p.centre.y, o[2] = p.centre.z, o[3] = p.radius;
        o[4] = p.density, o[5] = p.heat, o[6] = p.grey, o[7] = p.seed, o[8] = p.time, o[9] = p.feature;
        o[10] = p.emit, o[11] = p.floor;
        // The lights reaching it.
        o[12] = float(at), o[13] = float(puff_lights_[i].size());
        for (std::uint32_t l : puff_lights_[i]) put(l);
    }
    times_.prepare = ms_since(t0);
    times_.max_tile_lights = f.max_tile_lights;
    // Overlapped: handed over (the picture comes later); else waited for.
    submitted_ = overlap && gpu_->submit(f);
    const bool shaded = submitted_ || gpu_->shade(f, argb);
    times_.gpu = gpu_->last_times();
    if (!shaded) {
        atlas_reset_ = true;  // the GPU may have lost it
        return false;
    }
    return true;
}

// @orig none: port lighting
std::optional<Vec3> WorldLighting::surface_at(int x, int y) const {
    if (x < 0 || y < 0 || x >= width_ || y >= height_) return std::nullopt;
    if (owner_[static_cast<std::size_t>(y) * width_ + x] < 0) return std::nullopt;
    Vec3 p, n;
    point_at(x, y, p, n);
    return p;
}

// @orig none: port lighting
std::optional<Vec3> WorldLighting::light_spot(int x, int y, float height) const {
    if (x < 0 || y < 0 || x >= width_ || y >= height_) return std::nullopt;
    if (owner_[static_cast<std::size_t>(y) * width_ + x] < 0) return std::nullopt;
    Vec3 p, n;
    point_at(x, y, p, n);
    const Vec3 off = std::abs(n.z) > 0.7f ? Vec3{} : normalize(Vec3{n.x, n.y, 0}) * 40.0f;
    return p + off + Vec3{0, 0, height * kLightZScale};
}

// @orig none: port lighting (diagnostics)
void WorldLighting::probe(const World& world, int x, int y) {
    if (x < 0 || y < 0 || x >= width_ || y >= height_) return;
    const std::size_t j = static_cast<std::size_t>(y) * width_ + x;
    if (owner_[j] < 0) {
        std::printf("probe (%d, %d): %s\n", x, y, emissive_[j] ? "flash" : "background");
        return;
    }
    const DrawItem& d = list_[owner_[j]];
    Vec3 p, n;
    point_at(x, y, p, n);
    std::printf("probe (%d, %d): item %u shape %u frame %u box x[%d..%d] y[%d..%d] z[%d..%d]\n"
                "  surface (%.0f %.0f %.1f) normal (%.2f %.2f %.2f)\n",
                x, y, d.item->id, d.item->shape, d.item->frame, d.x_left, d.x, d.y_far, d.y, d.z, d.z_top, p.x, p.y,
                p.z / kLightZScale, n.x, n.y, n.z);
    for (std::size_t l = 0; l < lights_.size(); ++l) {
        const PointLight& L = lights_[l];
        std::printf("  light %zu (item %u) at (%.0f %.0f %.1f) distance %.0f\n", l, L.owner, L.pos.x, L.pos.y,
                    L.pos.z / kLightZScale, std::sqrt(dot(L.pos - p, L.pos - p)));
        if (L.dir.x != 0 || L.dir.y != 0 || L.dir.z != 0)
            std::printf("    spot towards (%.2f %.2f %.2f), cone %.2f here\n", L.dir.x, L.dir.y, L.dir.z,
                        spot(L, L.pos - p, std::sqrt(dot(L.pos - p, L.pos - p))));
        for (std::uint32_t bi : per_light_[l]) {
            const std::uint32_t one[] = {bi};
            if (!occluded(p, n, d.item->id, l, true, one)) continue;
            const Box& b = boxes_[bi];
            const Item* it = world.get(b.owner);
            std::printf("    blocked by item %u shape %u frame %u box (%.0f %.0f %.1f)-(%.0f %.0f %.1f)\n", b.owner,
                        it ? it->shape : 0, it ? it->frame : 0, b.lo.x, b.lo.y, b.lo.z / kLightZScale, b.hi.x,
                        b.hi.y, b.hi.z / kLightZScale);
        }
    }
}

// The frame a character shows when it faces `steps` sixteenths of a turn
// further: the animation frame (action, direction, index) that gives its
// current frame is found in ANIM.DAT, then taken in the new direction. The
// current frame when no animation has it.
// @orig none: port lighting (experiment)
std::pair<const ShapeFrame*, bool> WorldLighting::turned_frame(const DrawItem& d, int steps) {
    const std::pair<const ShapeFrame*, bool> same{d.frame, d.mirrored};
    if (!anims_ || steps % 16 == 0) return same;
    const std::uint16_t shape = d.item->shape, frame = d.item->frame;
    const std::uint32_t key = std::uint32_t{shape} << 17 | std::uint32_t{frame} << 1 | (d.mirrored ? 1u : 0u);
    auto it = anim_of_frame_.find(key);
    if (it == anim_of_frame_.end()) {
        std::optional<AnimPose> found;
        for (std::uint16_t a = 0; a < AnimDat::kActions && !found; ++a) {
            const AnimAction* action = anims_->action(shape, a);
            if (!action) continue;
            for (std::size_t dir = 0; dir < action->directions() && !found; ++dir)
                for (std::size_t i = 0; i < action->frame_count(); ++i) {
                    const AnimFrame& af = action->frames[dir * action->frame_count() + i];
                    if (af.frame == frame && af.mirrored == d.mirrored) {
                        found = AnimPose{a, static_cast<int>(action->sixteen_directions() ? dir : dir * 2), i};
                        break;
                    }
                }
        }
        it = anim_of_frame_.emplace(key, found).first;
    }
    if (!it->second) return same;
    const AnimPose& pose = *it->second;
    const int dir = ((pose.dir16 - steps) % 16 + 16) % 16;
    const AnimAction* action = anims_->action(shape, pose.action);
    const AnimFrame* af = action ? action->frame(dir, pose.index) : nullptr;
    const Shape* sh = shapes_.get(shape);
    if (!af || !sh || af->frame >= sh->frames().size()) return same;
    return {&sh->frames()[af->frame], af->mirrored};
}

// Every pixel of every sprite around the view (not only those left on top)
// becomes a lit point, splatted with a depth buffer from the turned camera.
// Characters face it with the frame of their direction; the far faces of
// boxes, never drawn, repeat the near ones mirrored through the box.
// @orig none: port lighting (experiment)
void WorldLighting::reproject(const World& world, const Camera& centre, const LightingOptions& opt,
                              std::uint32_t* argb) {
    constexpr float kDeg = 3.14159265f / 180.0f;
    const float phi = (45.0f + opt.yaw) * kDeg, theta = (30.0f + opt.pitch) * kDeg;
    const Vec3 f{std::cos(theta) * std::cos(phi), std::cos(theta) * std::sin(phi), std::sin(theta)};
    const Vec3 r{std::sin(phi), -std::cos(phi), 0.0f};
    const Vec3 u{-std::sin(theta) * std::cos(phi), -std::sin(theta) * std::sin(phi), std::cos(theta)};
    const Vec3 c{float(centre.x), float(centre.y), centre.z * kLightZScale};
    const int w = width_, h = height_;
    constexpr int kMargin = 320;
    const auto around =
        build_display_list(world, shapes_, View{view_left_ - kMargin, view_top_ - kMargin}, w + 2 * kMargin,
                           h + 2 * kMargin);
    const int steps = static_cast<int>(std::lround(opt.yaw / 22.5f));
    std::vector<std::pair<const ShapeFrame*, bool>> sprite(around.size());
    std::vector<std::uint8_t> actor(around.size());
    for (std::size_t k = 0; k < around.size(); ++k) {
        const DrawItem& d = around[k];
        actor[k] = is_actor(*d.item, world.shape_info(d.item->shape));
        sprite[k] = {d.frame, d.mirrored};
        if (actor[k] && opt.turn_actors) sprite[k] = turned_frame(d, steps);
        decode(*d.frame);
        decode(*sprite[k].first);
    }
    std::fill(argb, argb + static_cast<std::size_t>(w) * h, 0xFFFF00FFu);
    std::vector<float> depth(static_cast<std::size_t>(w) * h, -1e30f);
    std::vector<std::mutex> row_locks(h);
    std::vector<std::uint32_t> all(lights_.size());
    for (std::uint32_t l = 0; l < all.size(); ++l) all[l] = l;
    auto splat = [&](float sx, float sy, float z, int col, const Vec3& p, const Vec3& n, ObjId self, bool flash) {
        const int x0 = static_cast<int>(std::floor(sx)), y0 = static_cast<int>(std::floor(sy));
        if (x0 < -1 || y0 < -1 || x0 >= w || y0 >= h) return;
        std::uint32_t value = 0;
        bool shaded = false;
        for (int dy = 0; dy < 2; ++dy) {
            const int y = y0 + dy;
            if (y < 0 || y >= h) continue;
            std::lock_guard<std::mutex> lock(row_locks[y]);
            for (int dx = 0; dx < 2; ++dx) {
                const int x = x0 + dx;
                if (x < 0 || x >= w) continue;
                const std::size_t j = static_cast<std::size_t>(y) * w + x;
                if (z <= depth[j]) continue;
                if (!shaded) {
                    value = flash ? pack(lin_[col]) : pack(shade_point(col, p, n, self, opt, all, nullptr));
                    shaded = true;
                }
                depth[j] = z;
                argb[j] = value;
            }
        }
    };
    pool_->run(around.size(), [&](std::size_t k) {
        const DrawItem& d = around[k];
        if (d.shape_flags & ShapeInfo::kTranslucent) return;
        if (actor[k] || d.item->sprite_only) {
            // A sprite facing the turned camera, standing on the box centre.
            const ShapeFrame& frame = *sprite[k].first;
            const bool mirrored = sprite[k].second;
            const Decoded& fr = decoded(&frame);
            const float xc = (d.x + d.x_left) * 0.5f, yc = (d.y + d.y_far) * 0.5f;
            const Vec3 base{xc, yc, d.z * kLightZScale};
            // Where the centre falls in the sprite, from its anchor (the box corner).
            const float cx = (xc - yc) * 0.25f - (d.x - d.y) * 0.25f;
            const float cy = (xc + yc) * 0.125f - (d.x + d.y) * 0.125f;
            const Vec3 q0 = base - c;
            const float base_z = dot(q0, f);
            const float csx = kPixelScale * dot(q0, r) + w / 2.0f, csy = -kPixelScale * dot(q0, u) + h / 2.0f;
            for (int fy = 0; fy < fr.h; ++fy)
                for (int fx = 0; fx < fr.w; ++fx) {
                    const int col = fr.color[fy * fr.w + fx];
                    if (col < 0) continue;
                    const float ox = (mirrored ? frame.xoff - fx : fx - frame.xoff) - cx;
                    const float oy = (fy - frame.yoff) - cy;
                    float nx = fr.nx[fy * fr.w + fx] / 127.0f, ny = fr.ny[fy * fr.w + fx] / 127.0f;
                    if (mirrored) nx = -nx;
                    const float nz = std::sqrt(std::max(0.05f, 1 - nx * nx - ny * ny));
                    const Vec3 n = normalize(r * nx + u * ny + f * nz);
                    const Vec3 p = base + r * (ox / kPixelScale) - u * (oy / kPixelScale) + f * (nz * 12.0f);
                    splat(csx + ox, csy + oy, base_z + nz * 12.0f, col, p, n, d.item->id, d.item->sprite_only);
                }
            return;
        }
        const Decoded& fr = decoded(d.frame);
        // DrawItem screen positions are relative to the wider view.
        const int left = d.left + view_left_ - kMargin, top = d.top + view_top_ - kMargin;
        for (int fy = 0; fy < fr.h; ++fy)
            for (int fx = 0; fx < fr.w; ++fx) {
                const int col = fr.color[fy * fr.w + fx];
                if (col < 0) continue;
                const int ax = d.mirrored ? left + fr.w - 1 - fx : left + fx;
                Vec3 p, n;
                int face = 0;
                surface(d, false, false, ax + 0.5f, top + fy + 0.5f, fx, fy, opt.bump, p, n, &face);
                const Vec3 q = p - c;
                splat(kPixelScale * dot(q, r) + w / 2.0f, -kPixelScale * dot(q, u) + h / 2.0f, dot(q, f), col, p, n,
                      d.item->id, false);
                if (!opt.back_faces || (face != 1 && face != 2)) continue;
                // The far side of the box, never drawn: the near side mirrored through it.
                Vec3 pb = p, nb = n;
                if (face == 1) {
                    pb.x = d.x_left - (p.x - d.x);
                    nb.x = -n.x;
                } else {
                    pb.y = d.y_far - (p.y - d.y);
                    nb.y = -n.y;
                }
                const Vec3 qb = pb - c;
                splat(kPixelScale * dot(qb, r) + w / 2.0f, -kPixelScale * dot(qb, u) + h / 2.0f, dot(qb, f), col, pb,
                      nb, d.item->id, false);
            }
    });
}

}  // namespace crusader
