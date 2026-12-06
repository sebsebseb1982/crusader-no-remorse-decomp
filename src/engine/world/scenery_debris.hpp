#pragma once
// Scenery debris (port addition; Enhancements screen,
// GameConfig::scenery_debris): the scenery that breaks bursts into pieces of
// what it was made of and what it held, which fly, bounce, slide and lie on
// the floor, and which blasts blow about.
//
// In the original, scenery breaks by its DAMAGE.FLX record (damage_item,
// item_damage.hpp): it takes another frame or shape, blows up, or goes. With
// this option, at that moment (WorldHooks::item_breaking):
//  - pieces of its own sprite, as it was before it broke, fly off it: its
//    frame broken into a few chunks big enough to tell what they were
//    (about kChunkPixels pixels each), along ragged lines darkened and
//    frayed, each thrown from where it shows on the item (its box seen from
//    the front); all of them for what goes or blows up, two thirds for
//    what blows up and stays, three to five smaller ones for what only
//    breaks;
//  - and what it was made of or held, little sprites drawn for the purpose in
//    the game's palette: cans from the drinks machines, bottles and cans from
//    the fridges, circuit boards, chips and wires from the crates, the
//    computers and the consoles, keys from the keyboards, screen glass from
//    the monitors, papers from the desks, the boards and the books, leaves,
//    soil and pot shards from the plants, stuffing from the seats and the
//    beds, porcelain from the toilets, stone from the statues and pillars,
//    blades and bolts from the fans, wood splinters from the tables,
//    clothes and papers from the luggage (the catalogue: recipe_of).
// Some scenery has no DAMAGE.FLX record and its usecode breaks it (the
// luggage, the metal crates): hit, it is watched a moment (watch()); gone or
// another shape, it bursts as it was when hit.
// They fly out of the item, away from its middle, and the way the shot that
// broke it went (an explosive one twice as hard; a blast, away from it); an
// item that blows up throws them twice as hard. Each kind flies its own way:
// papers, leaves and stuffing sway down slowly, cans roll on, soil stops at
// once (debris_physics.hpp).
//
// Every blast throws them again, the nearer the harder and the lighter the
// further: a splashing fire type's (as for the glass, glass_debris.hpp) and
// an explosion that deals no splash damage (WorldHooks::quiet_explosion);
// but those of a break the same tick, which the break threw already (the
// item's own explosion, or a blast that breaks it). A shot that lands among
// them kicks those round it.
//
// The robots (the NPCs bullets do not fully hurt) burst into metal too when
// they blow up or die: pieces of their sprite, bolts, plates, wires, chips
// and circuit boards. The casings on the floor (casings.hpp) a blast reaches
// leave the floor and fly as pieces of their own, which later blasts throw
// again.
//
// What a blast breaks or blows up burns: its chunks, and what of its contents
// burns (wood, paper, stuffing, leaves, some wires and boards), catch fire
// for a few seconds (each its own time), flames over the piece that light
// what is round it; then it goes out, charred, and smokes a few seconds more.
//
// The pieces are not items and are not saved: a load or a map change forgets
// them. Only the shapes of the catalogue and those with a DAMAGE.FLX record
// that breaks; weapons and mines that blow up leave nothing. They only read
// the world and use their own numbers, never the game's random generators.

#include "core/palette.hpp"
#include "engine/world/debris_physics.hpp"
#include "engine/world/lighting.hpp"
#include "engine/world/render.hpp"
#include "engine/world/world.hpp"

#include <array>
#include <cstdint>
#include <deque>
#include <map>
#include <vector>

namespace crusader {

class SceneryDebris {
public:
    static constexpr std::size_t kMaxPieces = 1500;
    static constexpr int kChunkPixels = 320;  // pixels a chunk of a sprite covers, about
    static constexpr int kMinChunks = 3, kMaxChunks = 9;
    static constexpr double kContentShare = 0.5;  // of a recipe's contents, thrown (at least one of each)

    // What a piece is.
    enum class Bit : std::uint8_t {
        Fragment,  // a piece of the item's own sprite
        Can,
        Bottle,
        Circuit,
        Chip,
        Wire,
        Key,
        Bolt,
        Plate,
        Paper,
        Splinter,
        Leaf,
        Soil,
        Pot,
        Stuffing,
        Glass,
        Porcelain,
        Stone,
        Casing,  // a casing a blast took off the floor (casings.hpp)
        Shell,   // a shotgun shell, the same
        Count
    };

    struct Content {
        Bit bit = Bit::Fragment;
        std::uint8_t count = 0;
    };
    // What a shape breaks into: a share of its sprite's pieces (1 the usual
    // share) and what it was made of or held.
    struct Recipe {
        float fragments = 1;
        std::array<Content, 4> contents{};
    };
    // The shape's recipe; null for a shape that leaves no debris.
    static const Recipe* recipe_of(std::uint16_t shape);

    struct Piece : debris::Body {
        Bit bit = Bit::Fragment;
        const debris::Art* art = nullptr;
        std::uint16_t source = 0;  // the shape it came from
        std::uint32_t burst = 0;   // the break it came from
        std::uint32_t born = 0;    // the game tick of that break
        std::uint32_t seed = 0;    // its own numbers (flames, smoke)
        // On fire from `born` to `burn_until`, then smoking to `smoke_until`
        // (game ticks; 0: never).
        std::uint32_t burn_until = 0, smoke_until = 0;
        bool charred = false;      // burnt out: `art` is its charred copy
        const debris::Art* lying = nullptr;  // a chunk at rest: its art lying flat
        mutable Item proxy;        // stands for it in the display list
    };

    // The colours of the little sprites (the game's palette).
    void set_palette(const Palette& palette);

    // WorldHooks::item_breaking (and item_exploding, npc_wounded): `id`
    // breaks, still as it was; a robot that dies or blows up bursts into
    // metal. Its sprite comes from `shapes`. `blown_up`: it blows up
    // (WorldHooks::item_exploding): its pieces burn.
    void breaking(const World& world, ShapeCache& shapes, ObjId id, std::uint32_t now, bool blown_up = false);
    // Scenery its own usecode breaks (no DAMAGE.FLX record: luggage, metal
    // crates): hit() keeps it as it was; gone or another shape soon after,
    // it bursts (as what goes, or what blows up and stays).
    void watch(const World& world, ShapeCache& shapes, std::uint32_t now);
    // A casing (or a shell) a blast takes off the floor at `at`, as a piece
    // lying there, for the blast to throw (DamageMarks::lift_casings).
    void add_casing(const World& world, const World::Point& at, bool shell);
    // The reach of a blast of `fire_type` (as the glass's).
    static double blast_reach(int fire_type);
    // Drops the scenery's pieces without `scenery`, the casings without `casings`.
    void keep(bool scenery, bool casings);

    // WorldHooks::item_hit: the way the shot or the blast that breaks an
    // item went; a blast throws the pieces in its reach.
    void hit(const World& world, const ItemHit& hit, std::uint32_t now);
    // A blast at `at` reaching `reach` units (WorldHooks::quiet_explosion).
    void blast(const World::Point& at, double reach, std::uint32_t now);
    // WorldHooks::shot_landed: a shot that is not explosive kicks the pieces
    // round where it landed.
    void shot_landed(const World::Point& at, int fire_type);

    // Moves the pieces on to game tick `now`.
    void advance(const World& world, std::uint32_t now);

    // The pieces to draw among the items.
    void extras(DisplayExtras& out) const;
    // The flames over `d` if it is a burning piece (after it is drawn, among
    // the items: DisplayExtras are drawn as items are). The pixels of fire
    // it drew go to glowing().
    void draw_fire(Surface8& screen, const DrawItem& d) const;
    // The flames' pixels drawn since extras() (screen index, colour), for
    // the 3D lighting (WorldLighting::glow).
    const std::vector<std::pair<std::uint32_t, std::uint8_t>>& glowing() const { return glowing_; }
    // The light of the burning pieces (the 3D lighting), the brightest ones.
    std::vector<PointLight> lights() const;
    // Where smoke rose from game tick `since` on (lighting space): off the
    // flames (true) or off what smoulders (false).
    std::vector<std::pair<Vec3, bool>> smoke_since(std::uint32_t since) const;
    // How strongly `p` burns at game tick `now`, 0..1.
    static float fire_strength(const Piece& p, std::uint32_t now);

    void clear();
    bool empty() const { return pieces_.empty(); }
    const std::deque<Piece>& pieces() const { return pieces_; }
    std::size_t art_count(Bit bit) const { return bits_[static_cast<std::size_t>(bit)].size(); }
    std::size_t moving() const;

private:
    struct LastHit {
        ObjId item = 0;
        double ux = 0, uy = 0;  // the way it went (unit), 0 for none
        double strength = 1;
        bool fiery = false;  // a blast, an explosive shot
        std::uint32_t tick = 0;
    };
    struct Watch {
        ObjId id = 0;
        Item item;     // as it was when hit
        LastHit hit;
    };
    double unit();  // 0..1, the debris' own numbers
    // `item` (`id`) bursts: `stays` -1 as its DAMAGE.FLX record says, 0 it
    // goes, 1 it stays as another shape; `given`, the hit that broke it.
    void burst(const World& world, ShapeCache& shapes, const Item& item, ObjId id, std::uint32_t now, bool blown_up,
               int stays, const LastHit* given);
    void new_map(const World& world);
    const std::vector<const debris::Art*>& sprite_pieces(ShapeCache& shapes, std::uint16_t shape,
                                                         std::uint16_t frame, bool small);
    const debris::Art* charred(const debris::Art* art);
    const debris::Art* flat(const debris::Art* art);
    void blow(const World::Point& at, double reach, std::uint32_t now);

    std::deque<debris::Art> art_;
    std::array<std::vector<const debris::Art*>, static_cast<std::size_t>(Bit::Count)> bits_{};
    std::map<std::uint32_t, std::vector<const debris::Art*>> cut_;  // (shape << 16 | frame) -> its chunks
    std::map<std::uint32_t, std::vector<const debris::Art*>> cut_small_;  // the same, small (only broken)
    std::map<const debris::Art*, const debris::Art*> charred_, flat_;
    // The colours: a break's edge and the row in from it, burnt, the flames
    // (white, yellow, orange, deep, red, dark, smoke).
    std::array<std::uint8_t, 256> edge_{}, inner_{}, scorched_{}, burnt_{};
    std::array<std::array<std::uint8_t, 256>, 7> flame_{};
    bool palette_ready_ = false;
    // Drawing: the burning pieces drawn this frame (their proxies, sorted),
    // the flames' pixels.
    mutable std::vector<std::pair<const Item*, const Piece*>> burning_;
    mutable std::vector<std::pair<std::uint32_t, std::uint8_t>> glowing_;
    std::deque<Piece> pieces_;
    std::vector<LastHit> hits_;
    std::vector<Watch> watches_;
    std::vector<ObjId> broken_;  // broken this tick
    std::vector<std::pair<ObjId, std::uint32_t>> robots_;  // robots burst, and when
    std::uint32_t broken_tick_ = 0;
    std::uint32_t bursts_ = 0;
    int map_ = -1;
    std::uint32_t tick_ = 0;
    std::uint32_t next_seed_ = 0x3B1D5E27u;
    World::Point last_blast_{};
    std::uint32_t last_blast_tick_ = 0xFFFFFFFFu;
};

}  // namespace crusader
