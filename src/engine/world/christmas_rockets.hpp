#pragma once
// Christmas rockets (port addition, the Christmas mode: 24 to 31 December,
// christmas_hat.hpp, unless the CHRISTMAS MODE option is off and until Ctrl+M
// turns it off for the session: Game::christmas_on).
//
// The original has nothing like it. While the Christmas mode is on:
//  - a rocket in flight (fire types 3, 9 and 10: the projectile's frames
//    0x11..0x20) is drawn as a Christmas bauble, red, gold, blue or green by
//    its item number, shaded in the game palette (dress); the 3D lighting
//    gives it neither the rocket's exhaust light nor its trail of smoke;
//  - the shot of an energy weapon in flight (PA-21 and PA-31, fire type 5:
//    frames 1..0x10; PL-1, 6: 0x46; UV-9, 0xE: 0x47..0x4B; EM-4, 0xF: 0x4C)
//    is a candy cane, red and white, that spins as it flies (dress); the 3D
//    lighting gives it neither the shot's glow nor its trail;
//  - sleigh bells ring while baubles fly (xmas_bells.hpp, a loop on a
//    looping voice), as loud as the nearest of them by the rule of the
//    sound sources (SoundSources::volume_for), and stop with the last;
//  - where a rocket lands (WorldHooks::shot_landed), a firework bursts over
//    its explosion: a shell of sparks of one or two colours that fly out,
//    slow down, fall, fade and twinkle, then crackle in glittering flashes,
//    each flash on a pop of the crackle heard with it (crackle_pops). The
//    sparks are drawn in true colour over the scene, lit or not (draw), and
//    with the 3D lighting the burst lights what is round it (lights).
// Nothing changes in the game: the rockets fly, hit and blow up as they did;
// the explosion and its sound stay. The sparks use their own numbers, never
// the game's random generators.

#include "core/palette.hpp"
#include "core/shape.hpp"
#include "core/sound_flex.hpp"
#include "engine/world/lighting.hpp"
#include "engine/world/render.hpp"
#include "engine/world/world.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace crusader {

class Audio;

// The Christmas mode's art (the baubles, the candy canes, the trees of
// christmas_trees.hpp): the nearest colour of the game palette to (r, g, b)
// (0..255), not one of the cycled entries 1..14 nor 255; a frame of
// `width` x `height` colours (-1 transparent) as uncompressed runs kept in
// `data`, its anchor at (xoff, yoff).
int christmas_nearest_colour(const Palette& palette, double r, double g, double b);
void christmas_encode_frame(const std::vector<int>& grid, int width, int height, int xoff, int yoff,
                            std::vector<std::uint8_t>& data, ShapeFrame& f);

// A rocket in flight: the projectile's frames 0x11..0x20 (fire types 3, 9, 10).
bool is_rocket_sprite(const Item& item);
// A fire type that flies as a rocket.
bool is_rocket_fire_type(int fire_type);
// The shot of an energy weapon in flight: the projectile's frames 1..0x10
// (fire type 5) and 0x46..0x4C (fire types 6, 0xE, 0xF).
bool is_energy_shot_sprite(const Item& item);

// The crackle of a firework, mono, signed 8 bits at kCrackleRate (made once,
// from crackle_pops), and the moments of its pops (seconds from the burst).
constexpr int kCrackleRate = 22050;
const std::vector<std::int8_t>& crackle_sound();
const std::vector<double>& crackle_pops();

class ChristmasRockets {
public:
    static constexpr int kBaubleColours = 4;
    static constexpr int kCaneTurns = 16;  // the candy cane's angles, a 16th of a turn apart
    static constexpr int kCaneSize = 21;   // its frames' width and height, the anchor in the middle
    static constexpr int kSparks = 140;  // per burst
    static constexpr std::size_t kMaxBursts = 12;
    // Sound numbers of the port's voices (outside SOUND.FLX's 1..0x200).
    static constexpr int kBellsTag = 0x7001;
    static constexpr int kCrackleTag = 0x7002;

    struct Spark {
        double x, y, z;     // usecode units
        double vx, vy, vz;  // usecode units a second
        double life;        // seconds
        int colour;         // index in Burst::colours
    };
    struct Burst {
        double x, y, z;     // where the rocket landed
        double age = 0;     // seconds
        std::uint32_t seed = 0;
        std::array<Vec3, 2> colours{};
        std::vector<Spark> sparks;
        std::size_t next_pop = 0;  // crackle_pops not yet shown
    };
    // A flash of the crackle.
    struct Glitter {
        double x, y, z;
        double age = 0;
    };

    // The bauble drawn for the rocket `item` (by its number); the frames are
    // made from `palette` at the first call.
    const ShapeFrame& bauble(ObjId item, const Palette& palette);
    // The candy cane turned `turn` 16ths of a turn clockwise (any number:
    // modulo kCaneTurns); the frames are made from `palette` at the first call.
    const ShapeFrame& candy_cane(int turn, const Palette& palette);
    // The angle of the candy cane `item` at game tick `ticks`: a turn and a
    // quarter a second, each cane from its own angle.
    static int cane_turn(ObjId item, std::uint32_t ticks);
    // The rockets of `list` drawn as baubles, the energy shots as candy
    // canes at game tick `ticks`.
    void dress(std::vector<DrawItem>& list, const Palette& palette, std::uint32_t ticks = 0);

    // The bells follow the rockets in flight (`rockets`: their sprites).
    void ring(const World& world, Audio* audio, const std::vector<ObjId>& rockets);
    // A firework where a rocket landed; its crackle plays with `audio`.
    void burst(const World& world, Audio* audio, World::Point at);
    // `dt` seconds of game time.
    void advance(double dt);
    void clear(Audio* audio);
    bool active() const { return !bursts_.empty() || !glitter_.empty(); }
    const std::vector<Burst>& bursts() const { return bursts_; }
    const std::vector<Glitter>& glitter() const { return glitter_; }
    bool ringing() const { return bells_ >= 0; }

    // Adds the sparks to `argb` (width x height, 0x00RRGGBB), the view's top
    // left at (view_left, view_top) in screen units. Where `final_layer`
    // differs from `world_layer` (the status bar, windows, cursor) nothing
    // is drawn.
    void draw(std::uint32_t* argb, int width, int height, int view_left, int view_top,
              const std::uint8_t* world_layer, const std::uint8_t* final_layer) const;
    // draw, of `bursts` and `glitter` (kept to be drawn later: the lit
    // picture of a frame comes back from the GPU while the next one is made).
    static void draw(const std::vector<Burst>& bursts, const std::vector<Glitter>& glitter, std::uint32_t* argb,
                     int width, int height, int view_left, int view_top, const std::uint8_t* world_layer,
                     const std::uint8_t* final_layer);
    // The light of the bursts, for the 3D lighting.
    std::vector<PointLight> lights() const;

private:
    void make_art(const Palette& palette);
    void make_canes(const Palette& palette);

    std::array<ShapeFrame, kBaubleColours> frames_{};
    std::array<std::vector<std::uint8_t>, kBaubleColours> data_{};
    bool art_ = false;
    std::array<ShapeFrame, kCaneTurns> cane_frames_{};
    std::array<std::vector<std::uint8_t>, kCaneTurns> cane_data_{};
    bool canes_ = false;
    std::vector<Burst> bursts_;
    std::vector<Glitter> glitter_;
    std::uint32_t seed_ = 0x24122026u;
    std::int32_t bells_ = -1;  // SoundManager::Handle of the bells, -1 when silent
    SoundSample bells_sample_{};
    SoundSample crackle_sample_{};
};

}  // namespace crusader
