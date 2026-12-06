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
//    frame cut into irregular pieces of about 6 x 5 pixels, each thrown from
//    where it shows on the item (its box seen from the front), a share of
//    them, all for what goes or blows up;
//  - and what it was made of or held, little sprites drawn for the purpose in
//    the game's palette: cans from the drinks machines, bottles and cans from
//    the fridges, circuit boards, chips and wires from the crates, the
//    computers and the consoles, keys from the keyboards, screen glass from
//    the monitors, papers from the desks, the boards and the books, leaves,
//    soil and pot shards from the plants, stuffing from the seats and the
//    beds, porcelain from the toilets, stone from the statues and pillars,
//    blades and bolts from the fans, wood splinters from the tables
//    (the catalogue: recipe_of).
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
// The pieces are not items and are not saved: a load or a map change forgets
// them. Only the shapes of the catalogue and those with a DAMAGE.FLX record
// that breaks; weapons and mines that blow up leave nothing. They only read
// the world and use their own numbers, never the game's random generators.

#include "core/palette.hpp"
#include "engine/world/debris_physics.hpp"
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
    static constexpr std::size_t kMaxPieces = 3000;
    static constexpr int kChunkW = 6, kChunkH = 5;  // pixels a piece of a sprite covers, about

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
        mutable Item proxy;        // stands for it in the display list
    };

    // The colours of the little sprites (the game's palette).
    void set_palette(const Palette& palette);

    // WorldHooks::item_breaking (and item_exploding, npc_wounded): `id`
    // breaks, still as it was; a robot that dies or blows up bursts into
    // metal. Its sprite comes from `shapes`.
    void breaking(const World& world, ShapeCache& shapes, ObjId id, std::uint32_t now);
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
        std::uint32_t tick = 0;
    };
    double unit();  // 0..1, the debris' own numbers
    void new_map(const World& world);
    const std::vector<const debris::Art*>& sprite_pieces(ShapeCache& shapes, std::uint16_t shape,
                                                         std::uint16_t frame);
    void blow(const World::Point& at, double reach, std::uint32_t now);

    std::deque<debris::Art> art_;
    std::array<std::vector<const debris::Art*>, static_cast<std::size_t>(Bit::Count)> bits_{};
    std::map<std::uint32_t, std::vector<const debris::Art*>> cut_;  // (shape << 16 | frame) -> its pieces
    std::deque<Piece> pieces_;
    std::vector<LastHit> hits_;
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
