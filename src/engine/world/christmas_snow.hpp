#pragma once
// Snow (port addition, the Christmas mode: 24 to 31 December,
// christmas_hat.hpp, unless the CHRISTMAS MODE option is off and until Ctrl+M
// turns it off for the session: Game::christmas_on).
//
// The original has nothing like it. While the Christmas mode is on, it snows
// over the levels, inside as outside (the bases are all but indoors):
//  - flakes fall over the scene, each one onto a spot of the top of what is
//    drawn there (a floor, a desk, a crate, the top of a wall), where it
//    settles and melts (fall). They are drawn in true colour over the
//    scene, lit or not, dimmer where the scene is dark, never over the status
//    bar or a window (draw). None fall over the black of the void;
//  - the snow settles on the tops of the fixed things (floors, furniture,
//    crates, the tops of the walls), in drifts that grow for a few minutes
//    from the arrival on a map (a load, a new map: clear). It is painted in
//    the game palette over each item as it is drawn (cover), so what stands
//    in front hides it and the 3D lighting lights it;
//  - the Silencer and the NPCs leave tracks in it, which fill up again.
// Neither the snow nor the flakes go on the actors, the liquids, the glass,
// the black floors over the rooms not entered yet, or anything that is not
// fixed (what can be picked up stays in sight).
// Nothing changes in the game: the snow is only drawn. It uses its own
// numbers, never the game's random generators.

#include "core/palette.hpp"
#include "core/shape.hpp"
#include "core/surface.hpp"
#include "engine/world/render.hpp"
#include "engine/world/world.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <random>
#include <unordered_map>
#include <vector>

namespace crusader {

class ChristmasSnow {
public:
    static constexpr std::uint16_t kSlab = 538;  // the black slab over the rooms not entered yet
    static constexpr double kGrowSeconds = 100;   // the cover grows as 1 - exp(-t / kGrowSeconds)...
    static constexpr double kMaxCover = 0.6;      // ... to this share of the tops
    static constexpr int kLevels = 4;             // how white a pixel of snow is: 1..kLevels
    static constexpr double kFlakesPerPixel = 0.0016;  // flakes in view, per pixel of the view
    static constexpr std::size_t kMaxFlakes = 5000;
    static constexpr int kFallHeight = 240;       // highest start of a flake over its spot, pixels
    static constexpr double kMeltSeconds = 1.6;   // a flake settled melts in this time
    static constexpr int kTrackStep = 26;         // world units walked between two tracks
    static constexpr int kTrackRadius = 9;        // world units
    static constexpr double kTrackSeconds = 50;   // a track fills up again in this time
    static constexpr std::size_t kMaxTracks = 600;

    // A point on the top of an item, world units (x, y twice the usecode's;
    // z in z units).
    struct Spot {
        std::int32_t x, y, z;
    };
    // A flake: it falls from h0 pixels over the spot it lands on, the spot
    // shown at (ax, ay) in projected coordinates (the view's corner added).
    struct Flake {
        double ax = 0, ay = 0;
        double h0 = 0;
        double t0 = 0;      // seconds of game time, when it starts
        double speed = 30;  // pixels a second
        double sway = 0, phase = 0, freq = 1;  // pixels; radians; turns a second
        double radius = 0.6;  // pixels
        double bright = 1;
        bool spot = true;   // lands on a spot seen (not below the view)
    };
    struct Track {
        std::int32_t x, y, z;
        std::uint32_t tick;
    };

    // `d` holds snow: a fixed thing that is not an actor, a liquid, glass, a
    // black slab, debris, nor a sprite taller than its box.
    static bool holds_snow(const World& world, const DrawItem& d);
    // The point of the top of `d`'s box shown at screen pixel (x, y), the
    // view's corner at (view_left, view_top); none off that top.
    static std::optional<Spot> top_at(const DrawItem& d, int x, int y, int view_left, int view_top);

    // Before the items are drawn: the map and the time (game tick `ticks`),
    // the palette's snow colours, the actors' tracks in `list`.
    void prepare(const World& world, const std::vector<DrawItem>& list, std::uint32_t ticks, int view_left,
                 int view_top);
    // Right after `d` is drawn on `screen` (prepare's view): the snow on its top.
    void cover(Surface8& screen, const DrawItem& d) const;
    // The snow at the point (x, y) of a top at height z, now: 0 (none) to
    // kLevels.
    int level(std::int32_t x, std::int32_t y, std::int32_t z) const;
    // The share of the tops the snow covers now (0..kMaxCover).
    double cover_share() const { return share_; }

    // After the items are drawn on `screen` from `list` (prepare's view):
    // the flakes gone out of view or melted dropped, new ones onto the tops
    // shown, as many as the view holds.
    void fall(const std::vector<DrawItem>& list, const Surface8& screen);
    // Adds the flakes to `argb` (width x height, 0x00RRGGBB), the view's top
    // left at (view_left, view_top). Where `final_layer` differs from
    // `world_layer` (the status bar, windows, cursor) nothing is drawn.
    void draw(std::uint32_t* argb, int width, int height, int view_left, int view_top,
              const std::uint8_t* world_layer, const std::uint8_t* final_layer) const;

    // Where flake `f` is now (projected coordinates), and whether it has settled.
    struct Place {
        double x, y;
        bool settled;
        double alpha;  // 0: gone
    };
    Place place(const Flake& f) const;
    // A flake as draw shows it now: kept to be drawn later (the lit picture
    // of a frame comes back from the GPU while the next one is made).
    struct Shown {
        Place place;
        double ax, ay;  // where it lands
        double radius, bright;
    };
    std::vector<Shown> shown() const;
    // draw, of the flakes `shown`.
    static void draw(const std::vector<Shown>& shown, std::uint32_t* argb, int width, int height, int view_left,
                     int view_top, const std::uint8_t* world_layer, const std::uint8_t* final_layer);
    const std::vector<Flake>& flakes() const { return flakes_; }
    const std::vector<Track>& tracks() const { return tracks_; }
    bool active() const { return !flakes_.empty(); }
    // Tests: as if the snow had been falling `seconds` longer on this map.
    void age(double seconds) { start_ -= seconds; }
    // Forgets the map: no snow, no flakes, no tracks (a load, a new map).
    void clear();

private:
    // The pixels of an item's top: runs along the screen's rows, offsets from
    // its sprite's corner, with the noise at each, and its glints (rare
    // pixels that twinkle where the snow lies deep).
    struct Run {
        std::int16_t dy, dx;
        std::uint16_t len;
        std::uint32_t first;  // in Top::noise
    };
    struct Glint {
        std::int16_t dx, dy;
        std::uint8_t noise;
        std::uint32_t phase;
    };
    struct Top {
        const ShapeFrame* frame = nullptr;
        bool mirrored = false;
        std::int32_t x = 0, y = 0, z_top = 0;
        std::uint32_t used = 0;
        std::vector<Run> runs;
        std::vector<std::uint8_t> noise;
        std::vector<Glint> glints;
    };
    static constexpr std::uint32_t kGlintRarity = 53;
    static std::uint32_t glint_hash(std::int32_t x, std::int32_t y, std::int32_t z);
    std::uint8_t noise_at(std::int32_t x, std::int32_t y) const;
    Top make_top(const DrawItem& d) const;
    static constexpr int kTrackCellShift = 7;  // the tracks by cells of 128 world units
    static std::uint64_t track_cell(std::int32_t cx, std::int32_t cy) {
        return static_cast<std::uint64_t>(static_cast<std::uint32_t>(cx)) << 32 | static_cast<std::uint32_t>(cy);
    }
    void make_noise();
    void make_colours(const Palette& palette);
    const std::vector<std::uint8_t>& mask(const ShapeFrame& frame) const;
    bool dark(const ShapeFrame& frame) const;
    std::optional<Flake> spawn(const std::vector<DrawItem>& list, const Surface8& screen);

    const World* world_ = nullptr;
    bool started_ = false;  // on map_ since start_
    int map_ = 0;
    double now_ = 0;    // game time, seconds
    double start_ = 0;  // when the snow began to fall on this map
    double share_ = 0;
    int threshold_ = 256;  // noise over it holds snow
    std::array<std::uint8_t, 256> level_of_{};  // the level of the snow by noise, now
    std::uint32_t glint_turn_ = 0;
    std::uint32_t frame_ = 0;
    mutable std::unordered_map<std::uint64_t, Top> tops_;  // by picture and place
    int view_left_ = 0, view_top_ = 0;
    std::vector<std::uint8_t> noise_;  // kNoise x kNoise, every value as often
    std::array<std::array<std::uint8_t, 256>, kLevels + 2> colours_{};  // by level (+1: a glint)
    Palette colours_of_{};
    bool colours_ready_ = false;
    std::array<bool, 256> black_{};
    std::vector<Flake> flakes_;
    std::vector<Track> tracks_;
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> track_cells_;
    std::unordered_map<ObjId, std::pair<std::int32_t, std::int32_t>> walked_;  // last track by actor
    std::unordered_map<ObjId, int> foot_;  // the foot of its next track
    mutable std::unordered_map<const ShapeFrame*, std::vector<std::uint8_t>> masks_;
    mutable std::unordered_map<const ShapeFrame*, bool> dark_;
    static constexpr int kCellShift = 5;  // fall's cells of the screen: 32 x 32 pixels
    std::vector<std::vector<std::uint32_t>> cells_;
    int cells_wide_ = 0;
    std::mt19937 random_{0x5E0F1A4E};
};

}  // namespace crusader
