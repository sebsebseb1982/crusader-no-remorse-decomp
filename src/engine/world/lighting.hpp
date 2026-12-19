#pragma once
// Port addition: dynamic lighting of the isometric world (GameConfig::lighting,
// the lightview tool; docs/LIGHTVIEW.md).
//
// The world is drawn as usual (render.hpp); `capture` then records which item
// shows at each pixel. A pixel's 3D point and normal come from that item:
// where the view ray through the pixel enters the item's box (top, +x or +y
// face; the top's plane for things lying on the floor, past the box too), or,
// for characters and other pixels off their box, a billboard through the
// box centre with a normal rounded from the sprite's silhouette, bumped by
// the sprite's own shading. `shade` lights those points with point lights
// (items with colour-cycled pixels, flashes and explosions, a lamp over the
// Silencer's lamp, extra ones) and shadows cast by the item boxes cut by their
// sprites; light fixtures (lamps, tubes, screens: a list of shapes and the
// frames where they are whole) light too, from their bulb. It then adds the
// smoke of explosions and shots (volumes of noise,
// lit by the same lights). Liquids glow a faint radioactive green, light
// what stands around them and give off a thin steam. Pixels drawn over the world afterwards (status
// bar, cursor, menus) are left as they are.
//
// The shading runs on a GPU when one is given (LightingGpu, implemented by
// the platform layer with OpenGL), else on the processor's cores.
//
// Lighting works in a "metric" space: the projection is a 2:1 dimetric view
// (camera 45 degrees round, 30 down), where one z unit is kLightZScale x/y
// units.
//
// `reproject` (experiment, lightview only) shows the scene from a turned
// camera: every sprite pixel around the view becomes a lit 3D point.

#include "core/anim_dat.hpp"
#include "core/palette.hpp"
#include "core/surface.hpp"
#include "core/xform.hpp"
#include "engine/world/render.hpp"
#include "engine/world/world.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace crusader {

// A liquid's surface (the acid pools, their strips and edges, the puddles):
// it glows (the lighting) and swallows the debris (debris_physics.hpp).
bool is_liquid(std::uint16_t shape);

struct Vec3 {
    float x = 0, y = 0, z = 0;
};

// One z unit in x/y units of the lighting space.
constexpr float kLightZScale = 3.266f;

struct PointLight {
    Vec3 pos;  // lighting space
    Vec3 color;
    float radius = 700;
    ObjId owner = 0;  // the item giving the light: never shadows it
    bool liquid = false;  // the glow of a liquid: lights what is around, not the liquid itself
    // A spot (the Silencer's lamp): only within a cone round `dir` (unit),
    // full inside cos_inner, nothing outside cos_outer. Zero: all round.
    Vec3 dir;
    float cos_inner = 1, cos_outer = 0;
    // A lamp's glow in the air round its bulb (radius, lighting space; zero:
    // none), seen over what is behind the light, hidden by what is in front.
    float halo = 0;
    float halo_gain = 1;  // the halo's brightness, times the light's colour
    // A liquid's: how much (0..1) it lowers the ambient light round it, so
    // that its glow lights the place (liquid_dim).
    float dim = 0;
    // A source spread level round `pos`: its half sizes in x and y (lighting
    // space; zero: a point). Its shadows are soft: a point is lit by the share
    // of the source it sees (kAreaSamples points of it), a liquid's glow.
    float area_x = 0, area_y = 0;
};

// Whether a box (lo, hi) can hide part of a level rectangle source (centre
// c, half sizes ax, ay) from o: conservative, it leaves out the boxes beside
// the beam before each segment is tested (soft shadows).
bool beam_meets(const Vec3& lo, const Vec3& hi, const Vec3& o, const Vec3& c, float ax, float ay);

// Points of a spread source a shadow is tested against (PointLight::area_x):
// the first kAreaFirst, then the others only where those disagree. These are
// the medium quality's; LightingQualityParams gives each quality's, never
// more than kMaxAreaSamples (a bit each in a 32-bit mask).
constexpr int kAreaSamples = 12;
constexpr int kAreaFirst = 4;
constexpr int kMaxAreaSamples = 32;

// How much work the lighting does for its picture (GameConfig::
// lighting_quality, No Remorse issue #35): low for old GPUs, high for those
// that have time to spare.
enum class LightingQuality : std::uint8_t { kLow, kMedium, kHigh };

// What a quality changes. Medium is the lighting as it was before qualities.
struct LightingQualityParams {
    int area_samples = kAreaSamples;  // soft shadows: points of a spread source (seen_share)
    int area_first = kAreaFirst;      // of which tested first
    int smoke_steps = 8;              // samples along a view ray through a puff (a steam's: half)
    int smoke_octaves = 3;            // of the smoke's noise (smoke_noise)
    bool steam_lit_per_step = false;  // a liquid's steam lit at each sample, not at its centre
    // Lamps (point lights) given a small round source of this half size, so
    // that their shadows are soft too (0: points, hard shadows).
    float lamp_size = 0;
    // GPU: the shadows found at one pixel of each 2 x 2 block, then spread to
    // the others of the same surface (the lighting itself stays per pixel).
    bool half_res_shadows = false;
    // Faster trig approximation for liquid glow instead of 3D value noise (liquid_glow).
    bool simple_liquid_glow = false;
};
LightingQualityParams lighting_quality_params(LightingQuality quality);

// `pos` (lighting space) moved along `ahead` (unit, level) out of the box of
// `item` (TYPEFLAG footpads), a little beyond its face, when it is in it; as
// it is otherwise. A muzzle flash's place: its shooter casts its shadow, and
// a light in a box would be hidden by it from everything (the box's sprite
// over the light on screen).
Vec3 out_of_box(const World& world, ObjId item, Vec3 pos, const Vec3& ahead);

struct LightingOptions {
    float ambient = 0.45f;
    bool shadows = true;
    bool sprite_shadows = true;  // occluders cut by their sprite (else whole boxes)
    bool bump = true;
    bool glow_lights = true;     // items with colour-cycled pixels give light
    bool fixture_lights = true;  // lamps and screens give light while whole (not their broken frames)
    bool flash_lights = true;    // flashes, explosions, shots give light
    bool player_lamp = true;     // the Silencer's lamp (item 1): a beam in front of him
    std::optional<float> player_lamp_heading;  // continuous direction units, 16 per turn
    bool smoke = true;           // explosions and shots leave smoke, broken electric things smoulder
    bool jet_steam = true;       // the game's jets of steam are volumetric fog instead of their
                                 // sprites (issue #37: the sprites' box faces shaded badly)
    bool liquids = true;         // liquids glow green and steam (the steam with smoke)
    // Port addition (christmas_rockets.hpp): the rockets in flight are
    // Christmas baubles, without exhaust light nor trail of smoke, and the
    // energy shots candy canes, without glow nor trail.
    bool christmas_rockets = false;
    LightingQuality quality = LightingQuality::kMedium;
    bool show_normals = false;
    // Turned camera (reproject).
    float yaw = 0, pitch = 0;
    bool turn_actors = true;     // characters show the frame of the direction they face the camera with
    bool back_faces = true;      // far box faces made from the near ones
};

// A puff of smoke: a ball of noise that drifts, rises, grows and thins out.
struct SmokePuff {
    // Explosion: a dark cloud. Barrel: the thin thread rising straight up
    // from the muzzle of a firearm hot from a burst. Impact: dust where a
    // shot hits something. Trail: behind a bright shot in flight. Fire: the
    // dark smoke of a burning pool of fuel (barrel_leaks.hpp), hot at its
    // foot. Smoulder: the grey wisp of a piece of debris that burnt out
    // (scenery_debris.hpp).
    enum Kind : std::uint8_t { kExplosion, kBarrel, kImpact, kTrail, kFire, kSmoulder };
    Vec3 pos;                 // centre at birth, lighting space
    Vec3 drift;               // lighting-space units a second at birth, slowed by `drag`
    float drag = 0;           // per second (0: the drift keeps up)
    float rise = 0;           // lighting-space units a second, upwards
    float radius0 = 40, radius1 = 80;  // at birth, at the end
    float density = 1;        // at birth
    float life = 3;           // seconds
    float feature = 45;       // size of the noise's features
    float seed = 0;
    std::uint32_t born = 0;   // game tick
    Kind kind = kImpact;
};

// Smoke puff state at a time, as the shaders take it.
struct PuffState {
    Vec3 centre;
    float radius;
    float density;  // extinction at the centre, per lighting-space unit
    float heat;     // 0..1: glow of a young explosion
    float grey;     // albedo
    float seed;
    float time;     // seconds since birth (noise animation)
    float feature;  // size of the noise's features
    float emit = 0; // green glow of a liquid's steam
    float floor = 0; // least of the noise: steam without holes (the jets')
};

// Everything a GPU needs to shade a frame (WorldLighting::shade).
struct LitFrame {
    // Per pixel: the item index, or one of the codes.
    static constexpr std::uint16_t kFlat = 0xFFFF;      // drawn over the world: as it is
    static constexpr std::uint16_t kAmbient = 0xFFFE;   // background: ambient only
    static constexpr std::uint16_t kEmissive = 0xFFFD;  // flash, explosion: as it is, under the smoke
    static constexpr std::uint16_t kMaxItems = 0xFFF0;

    int width = 0, height = 0;
    int view_left = 0, view_top = 0;
    float time = 0;  // seconds of game clock (the liquids' glow)
    const std::uint8_t* screen = nullptr;  // palette indices
    std::vector<std::uint16_t> code;
    std::array<std::uint32_t, 256> palette{};  // 0x00RRGGBB
    // 16 floats an item: box (x_left, x, y_far, y), (z, z_top, flags, id),
    // atlas rectangle (x, y, w, h), frame rectangle (left, top, 0, 0) on screen.
    std::vector<float> items;
    // 24 floats a light: position, radius; colour, owner; 0, 0, liquid,
    // spot cos_inner; spot direction (zero: all round), cos_outer; halo, halo gain, dim, 0;
    // source half sizes x, y (zero: a point), 0, 0.
    std::vector<float> lights;
    // 16 floats a box: lo, owner; hi, mirrored; atlas rectangle; sprite left, top, has sprite,
    // how it is cut (0 a thing, 1 a character, 2 + z lying on the plane z: a body).
    std::vector<float> boxes;
    // By kTile x kTile tile of the screen (tiles_x a row), what shade_cpu
    // keeps for it too: the lights that reach its points with, for each, the
    // occluders between; the lamps whose halo shows over it; the puffs over
    // it. kTileHeader ints a tile: first and count of its entries (three
    // ints each: light, first occluder, occluders), of its halos (a light
    // each), of its puffs (a puff each, far to near). Then the lists, and the
    // lights reaching each puff.
    static constexpr int kTile = 32, kTileHeader = 6;
    int tiles_x = 0;
    int max_tile_lights = 0;  // the most lights a tile has (diagnostics)
    std::vector<std::int32_t> tiles;
    // 16 floats a puff (PuffState: centre, radius, density, heat, grey, seed, time, feature, emit, 0;
    // first and count of the lights reaching it in `tiles`, 0, 0), far to near.
    std::vector<float> puffs;
    // Sprites to add to the atlas: RGBA, R opaque, G / B the silhouette normal + 128.
    struct Upload {
        int x, y, w, h;
        std::vector<std::uint8_t> rgba;
    };
    std::vector<Upload> uploads;
    bool atlas_reset = false;
    static constexpr int kAtlasSize = 4096;
    LightingOptions options;
    // Item flags.
    static constexpr int kActor = 1, kMirrored = 2, kLiquid = 4, kLying = 8;
};

// A GPU that shades frames (platform layer).
class LightingGpu {
public:
    virtual ~LightingGpu() = default;
    // The lit frame in `argb` (0xAARRGGBB). False on failure: the caller
    // shades it itself.
    virtual bool shade(const LitFrame& frame, std::uint32_t* argb) = 0;
    // Overlapped shading: the frame handed over, its picture read back by
    // collect, while the processor makes the next one. False when it is not
    // (the caller shades it otherwise).
    virtual bool submit(const LitFrame&) { return false; }
    // The picture of the oldest frame submitted and not collected yet,
    // waited for when it is not ready, in `argb` (resized). False when there
    // is none, or when it failed.
    virtual bool collect(std::vector<std::uint32_t>&) { return false; }
    // Where the last shade's time went, in milliseconds: handing the frame
    // over, the shaders running (waited for), reading the picture back.
    struct Times {
        double upload = 0, draw = 0, readback = 0;
    };
    virtual Times last_times() const { return {}; }
};

// Where the time of the last lit frame went, in milliseconds (the game's
// performance overlay, lightview --bench), and what it had to light.
struct LightingTimes {
    double capture = 0;  // the world's pixels recorded (capture)
    double gather = 0;   // lights, occluders, smoke found (shade)
    double prepare = 0;  // GPU: the frame and its tiles' lists built
    double cpu = 0;      // processor: the shading itself
    LightingGpu::Times gpu;
    bool used_gpu = false;
    std::size_t lights = 0, boxes = 0, puffs = 0;
    int max_tile_lights = 0;
};

class WorldLighting {
public:
    WorldLighting(ShapeCache& shapes, const XformTable& xform, const AnimDat* anims = nullptr);
    ~WorldLighting();
    WorldLighting(const WorldLighting&) = delete;
    WorldLighting& operator=(const WorldLighting&) = delete;

    // Shade on this GPU (null: on the processor).
    void set_gpu(LightingGpu* gpu) { gpu_ = gpu; }
    bool used_gpu() const { return used_gpu_; }
    // Where the time of the last capture and shade went.
    const LightingTimes& times() const { return times_; }

    // The world just drawn on `screen` from `list` (in draw order), with the
    // view's top-left corner at (view_left, view_top), at game tick `ticks`
    // (the smoke's clock).
    void capture(const World& world, const std::vector<DrawItem>& list, const Surface8& screen, int view_left,
                 int view_top, const Palette& palette, const LightingOptions& opt, std::uint32_t ticks);
    bool captured() const { return width_ > 0; }
    void forget() { width_ = height_ = 0; }

    // Takes the jets of steam out of a display list: with opt.jet_steam their
    // volumetric steam replaces their sprites (issue #37). Before drawing
    // the list, so that no frame shows a sprite (the first after a load).
    static void drop_jet_sprites(std::vector<DrawItem>& list);

    // The lit picture (0xAARRGGBB, `screen` size) of `screen`: its pixels
    // still showing the captured world are lit, the others shown as they are.
    // False (nothing written) when the capture does not fit `screen`.
    // With `overlap`, on a GPU that can: the frame handed over (submitted()
    // true), `argb` not written; its picture comes from the GPU's collect,
    // while the processor makes the next frame.
    bool shade(const World& world, const Surface8& screen, const Palette& palette, const LightingOptions& opt,
               std::vector<PointLight> extra, std::uint32_t* argb, bool overlap = false);
    bool submitted() const { return submitted_; }
    // The GPU lost a frame submitted: its atlas is sent again.
    void gpu_failed() { atlas_reset_ = true; }

    // A puff of smoke of `kind` centred at `at` (lighting space), now.
    void add_puff(const Vec3& at, SmokePuff::Kind kind, float scale = 1);
    void clear_smoke() {
        puffs_.clear();
        barrels_.clear();
    }
    // Pixels drawn over the captured world that glow as they are, as flashes
    // do (screen index, the colour drawn there): those still showing that
    // colour (flames, barrel_leaks.hpp).
    void glow(const std::vector<std::pair<std::uint32_t, std::uint8_t>>& pixels);

    // A shot of `fire_type` fired by `shooter` from its muzzle at (x, y, z)
    // (usecode units) towards `dir` (0..15) at game tick `ticks`: firearms
    // and the grenade launcher light a short flash there (World hooks
    // shot_fired). Energy weapons and rockets need none: their shot glows.
    // A firearm's barrel also heats up: after a burst, it smokes. `minigun`:
    // the shot is the minigun's, which flashes bigger and longer than the
    // rifles'.
    void shot_fired(ObjId shooter, std::int32_t x, std::int32_t y, std::int32_t z, int dir, int fire_type,
                    std::uint32_t ticks, bool minigun = false);
    std::size_t muzzle_flash_count() const { return flashes_.size(); }
    // How hot the barrel of `shooter` is at game tick `ticks`, in shots
    // (0: cold); it smokes from kBarrelSmokeFrom, once the shooter has
    // stopped firing.
    float barrel_heat(ObjId shooter, std::uint32_t ticks) const;
    // The muzzles of the weapons drawn this frame, by shooter (usecode
    // units), before capture: a hot barrel smokes from there only, so never
    // from a weapon not drawn (the NPCs' are part of their frames: theirs
    // never smoke).
    void set_gun_tips(std::vector<std::pair<ObjId, World::Point>> tips) { gun_tips_ = std::move(tips); }
    static constexpr float kBarrelSmokeFrom = 10;
    std::size_t puff_count() const { return puffs_.size(); }
    // The smoke of the last shade (steam, smouldering, puffs), far to near.
    const std::vector<PuffState>& puffs_shown() const { return puff_now_; }

    // Experiment: the captured scene from a turned camera (opt.yaw, opt.pitch)
    // around `centre` (world units), lit as by the last shade. Holes in magenta.
    void reproject(const World& world, const Camera& centre, const LightingOptions& opt, std::uint32_t* argb);

    // Lighting-space point shown at a screen pixel, if any.
    std::optional<Vec3> surface_at(int x, int y) const;
    // Where a light goes for a pointer on a pixel: off the surface along its
    // normal, `height` z units up.
    std::optional<Vec3> light_spot(int x, int y, float height) const;
    const std::vector<PointLight>& lights() const { return lights_; }
    // Prints what a pixel shows and, light by light, what shadows it.
    void probe(const World& world, int x, int y);

private:
    struct Decoded;
    struct Box;
    class Pool;
    // The lights reaching a tile of the screen and, for each, the occluders
    // that can stand between (tile_lights); kept from frame to frame for
    // their memory.
    struct TileLights {
        std::vector<std::uint32_t> ids;
        std::vector<std::uint32_t> ends;  // by light: one past its last occluder in `boxes`
        std::vector<std::uint32_t> boxes;
        std::vector<std::uint32_t> halos;  // the lamps whose halo shows over it
        std::vector<std::uint32_t> puffs;  // the puffs over it, far to near
        std::span<const std::uint32_t> occluders(std::size_t k) const {
            const std::uint32_t first = k ? ends[k - 1] : 0;
            return {boxes.data() + first, ends[k] - first};
        }
    };

    const Decoded& decode(const ShapeFrame& frame);
    const Decoded& decoded(const ShapeFrame* frame) const { return *decoded_.at(frame); }
    void surface(const DrawItem& d, bool actor, bool flat, float sx, float sy, int fx, int fy, bool bump, Vec3& p,
                 Vec3& n, int* face = nullptr) const;
    void point_at(int x, int y, Vec3& p, Vec3& n) const;
    void geometry(const LightingOptions& opt);
    void gather_lights(const World& world, const LightingOptions& opt, std::vector<PointLight>& lights);
    void gather_occluders(const World& world);
    void gather_liquids(const World& world);
    void liquid_lights(std::vector<PointLight>& lights) const;
    void gather_jets(const World& world, const LightingOptions& opt);
    // Whether `p` (lighting space) is by one of the game's jets of steam, or
    // of the flame traps' that burn.
    bool by_jet(const Vec3& p) const;
    void steam(std::vector<PuffState>& out) const;
    void jet_steam(std::vector<PuffState>& out) const;
    void smoulder(std::vector<PuffState>& out) const;
    std::optional<std::pair<float, float>> hole(std::uint16_t shape, std::uint32_t frame, std::uint32_t whole) const;
    void spawn_smoke(const World& world);
    bool on_surface(const Vec3& p) const;
    void puff_states(std::vector<PuffState>& out) const;
    bool occluded(const Vec3& p, const Vec3& n, ObjId self, std::size_t light, bool sprite_cut,
                  std::span<const std::uint32_t> boxes, const Vec3* at = nullptr) const;
    static bool box_hides(const Box& b, const Vec3& o, const Vec3& dir, const Vec3& inv, bool sprite_cut);
    float seen_share(const Vec3& p, const Vec3& n, ObjId self, std::size_t light, bool sprite_cut,
                     std::span<const std::uint32_t> boxes, float jitter) const;
    Vec3 shade_point(int c, const Vec3& p, const Vec3& n, ObjId self, const LightingOptions& opt,
                     const std::vector<std::uint32_t>& ids, const TileLights* tile, bool liquid = false,
                     float jitter = 0.5f) const;
    Vec3 halo_over(Vec3 colour, int px, int py, bool clip, float surface_s, ObjId self, bool billboard,
                   const std::vector<std::uint32_t>& ids) const;
    Vec3 smoke_over(Vec3 colour, int px, int py, bool clip, float surface_s, const LightingOptions& opt,
                    const std::vector<std::uint32_t>& puffs) const;
    void tile_lights(int x0, int y0, int x1, int y1, bool computed, const LightingOptions& opt,
                     TileLights& out) const;
    void screen_discs();
    void tile_overlays(int x0, int y0, int x1, int y1, TileLights& out) const;
    void shade_cpu(const Surface8& screen, const LightingOptions& opt, std::uint32_t* argb);
    bool shade_gpu(const Surface8& screen, const LightingOptions& opt, std::uint32_t* argb, bool overlap);
    void atlas_place(const Decoded& d, LitFrame& frame);
    std::uint32_t pack(const Vec3& c) const;
    void set_palette(const Palette& palette);
    std::pair<const ShapeFrame*, bool> turned_frame(const DrawItem& d, int steps);

    ShapeCache& shapes_;
    const XformTable& xform_;
    const AnimDat* anims_;
    LightingGpu* gpu_ = nullptr;
    bool used_gpu_ = false;
    bool submitted_ = false;
    LightingTimes times_;
    LightingQualityParams quality_;  // the last shade's
    std::unique_ptr<Pool> pool_;
    std::unordered_map<const ShapeFrame*, std::unique_ptr<Decoded>> decoded_;

    // Capture.
    std::vector<DrawItem> list_;
    std::vector<DrawItem> around_;        // the items just off screen (their lights only)
    int view_left_ = 0, view_top_ = 0, width_ = 0, height_ = 0;
    std::uint32_t ticks_ = 0;
    bool christmas_rockets_ = false;      // LightingOptions::christmas_rockets of the capture
    std::vector<std::uint8_t> world_;     // the world picture
    std::vector<std::int32_t> owner_;     // index in list_, -1 none
    std::vector<std::uint8_t> actor_;     // per list_ item: a character (billboard)
    std::vector<std::uint8_t> lying_;     // per list_ item: lies on the floor (its top's plane)
    std::vector<std::uint8_t> liquid_;    // per list_ item: a liquid's surface (glows)
    std::vector<std::uint8_t> glows_;     // per list_ item: a light itself (an arc), drawn as it is
    std::vector<std::uint8_t> flames_;    // per list_ item: a body in flames, its flames drawn as they are
    std::vector<std::uint8_t> emissive_;  // flash / explosion pixel
    std::vector<Vec3> pos_, nrm_;         // CPU shading only

    // Shading.
    std::array<Vec3, 256> lin_{};
    std::array<float, 256> lum_{};
    std::array<std::uint32_t, 256> flat_{};  // palette colours as they are
    std::array<std::uint8_t, 4096> out_lut_{};
    std::vector<PointLight> lights_;
    std::vector<Box> boxes_;
    std::vector<std::vector<std::uint32_t>> per_light_;
    // By tile of the last shade (shade_cpu's or shade_gpu's), kept from frame
    // to frame for their memory.
    std::vector<TileLights> tiles_;
    std::vector<std::uint32_t> lit_;  // last shaded picture, for reproject

    // Liquids around the view: their surface box (lighting space), steam or not.
    struct Liquid {
        Vec3 lo, hi;
        bool steams;
    };
    std::vector<Liquid> liquids_;
    // The game's jets of steam around the view, open or shut: their boxes
    // (lighting space), their item, and the sprite it shows (the frame of its
    // animation, its anchor in world units), when drawn.
    struct Jet {
        Vec3 lo, hi;
        ObjId id = 0;
        bool shown = false;
        bool mirrored = false;
        std::uint16_t shape = 0;
        std::uint32_t frame = 0;
        std::int32_t x = 0, y = 0, z = 0;
    };
    std::vector<Jet> jets_;
    // The flame traps' jets around the view (is_flame_jet), while they burn:
    // their boxes (lighting space). The pierced pipes they come out of do
    // not leak.
    struct FlameJet {
        Vec3 lo, hi;
    };
    std::vector<FlameJet> flame_jets_;
    // A jet's sprite frame cut in cells of kJetCell pixels (jet_cells): each
    // cell's covered share and the middle of its covered pixels, from the
    // anchor (unmirrored), and their brightness.
    struct JetCell {
        float x, y, cover, lum;
    };
    const std::vector<JetCell>& jet_cells(std::uint16_t shape, std::uint32_t frame) const;
    mutable std::unordered_map<std::uint32_t, std::vector<JetCell>> jet_cells_;
    // The ids of the jets of the capture, their sprites left out of it (opt.jet_steam)
    // when the list still has them (drop_jet_sprites).
    std::vector<ObjId> hidden_jets_;

    // Smoke.
    std::vector<SmokePuff> puffs_;
    std::vector<PuffState> puff_now_;  // far to near
    // By puff of puff_now_: the lights whose reach meets it (shade_cpu).
    std::vector<std::vector<std::uint32_t>> puff_lights_;
    // Screen circles (absolute screen coordinates) of the puffs of puff_now_
    // and of the lights' halos (radius 0: none), for the tiles (screen_discs).
    struct Disc {
        float x, y, r;
    };
    std::vector<Disc> puff_discs_, halo_discs_;
    std::unordered_map<ObjId, std::uint16_t> sprites_seen_;  // sprite item -> shape
    // A leak's hole by shape << 16 | frame << 8 | whole frame (hole()).
    mutable std::unordered_map<std::uint32_t, std::optional<std::pair<float, float>>> holes_;
    // The firearms that fired lately, by shooter: their barrel's heat (in
    // shots, at game tick `at`) and the tick of their last thread puff.
    struct HotBarrel {
        float heat = 0;
        std::uint32_t at = 0;
        std::uint32_t puffed = 0;
    };
    std::unordered_map<ObjId, HotBarrel> barrels_;
    std::vector<std::pair<ObjId, World::Point>> gun_tips_;  // set_gun_tips
    std::uint32_t puff_serial_ = 0;

    // Muzzle flashes: light for `life` ticks from `born`, fading.
    struct MuzzleFlash {
        Vec3 pos;
        Vec3 ahead;  // the shot's way (unit, level)
        Vec3 colour;
        float radius;
        std::uint32_t born;
        std::uint32_t life;
        ObjId owner;
    };
    std::vector<MuzzleFlash> flashes_;

    // GPU atlas: where each decoded frame is (x, y), shelf packing.
    std::unordered_map<const Decoded*, std::pair<int, int>> atlas_;
    int shelf_x_ = 0, shelf_y_ = 0, shelf_h_ = 0;
    bool atlas_reset_ = true;
    bool atlas_full_ = false;
    LitFrame frame_;

    struct AnimPose {
        std::uint16_t action;
        int dir16;
        std::size_t index;
    };
    std::unordered_map<std::uint32_t, std::optional<AnimPose>> anim_of_frame_;
};

// The smoke's noise (value noise, three octaves; two to four with `octaves`),
// shared with the shaders: 0..1 at lighting-space point p for a puff of seed
// `seed` at time t, with features of about `feature` units.
float smoke_noise(const Vec3& p, float seed, float t, float feature, int octaves = 3);

// How much a liquid glows (about 0.3..1.3) at lighting-space point p at time
// t (seconds), shared with the shaders: slow patches that drift and breathe.
// With `simple`, a cheaper trig formula (LightingQuality::kLow).
float liquid_glow(const Vec3& p, float t, bool simple = false);

// How much the liquid lights `ids` (all of `lights` when null) lower the
// ambient light at lighting-space point p: the factor (kLiquidDim..1) on it.
float liquid_dim(const std::vector<PointLight>& lights, const std::vector<std::uint32_t>* ids, const Vec3& p);

}  // namespace crusader
