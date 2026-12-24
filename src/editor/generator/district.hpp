#pragma once
// Crusader: No Limit, districts (docs/GENERATEUR.md, "Expeditions"): the
// original maps are made of islands in the void, each a closed piece of
// building with its rooms, its storeys, its catwalks, its lifts, its doors
// and the switches that work them, joined to each other by teleporters. A
// district is one of those islands, taken whole: nothing is cut, so that
// nothing has to be mended, and its scripts keep their links.
//
// To build a level from districts, the generator must know where the player
// can go in them. DistrictNav walks a district as the engine does (the
// player's box, 48 x 48 x 80, steps of 8 or 9 units up, 9 down: ITEMFIND.C
// 162F), over every storey, rides its lifts (ELEVPLAT and their pads), and
// knows its barriers: what opens each door or energy wall, and from where.

#include "editor/level.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace crusader::editor::gen {

struct GameData;

struct District {
    int map = 0;
    int index = 0;  // on its map, the largest first
    std::int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;  // its floors' bounding box
    int cells = 0;          // 16-unit cells with a floor (whatever the storey)
    int npcs = 0;           // MONSTER places
    int furniture = 0;      // things with a height that are neither walls nor scripts of the editor
    int storeys = 0;        // floors 48 units apart at least, a tenth of the district each
    std::vector<LevelItem> items;  // at their places on the original map, globs replaced by their pieces
    double squares() const { return cells / 1024.0; }  // of 512 x 512 units
    std::string name() const;
};

// The islands of a map with `min_squares` squares of 512 units at least.
// `strays`: receives what is on none of them (smaller islands, lone pieces).
std::vector<District> extract_districts(const GameData& data, int map, double min_squares = 4, std::vector<LevelItem>* strays = nullptr);

// A place where the player stands: his position (far corner; x and y are 15
// past a multiple of 16) and the height of his feet.
struct NavSpot {
    std::int32_t x = 0, y = 0, z = 0;
};

class DistrictNav {
public:
    DistrictNav(const GameData& data, const std::vector<LevelItem>& items);

    // What may bar the way: a door, an energy wall.
    struct Barrier {
        std::size_t item = 0;  // index in the items
        bool wall = false;     // an energy wall
        bool automatic = false;  // a DOOREGG opens it
        std::int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0, z = 0;  // its box (x1, y1 excluded)
        std::uint8_t link = 0;
        std::vector<std::size_t> controls;  // switches, panels, plates, readers that open it
    };
    struct Lift {
        std::size_t item = 0;
        std::int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        std::int32_t z[2] = {0, 0};  // the height of a player on it, at its place on the map and at its other end
        bool callable = false;       // a call box at its other end
    };
    const std::vector<Barrier>& barriers() const { return barriers_; }
    const std::vector<Lift>& lifts() const { return lifts_; }

    // Where the player can go from a spot. `opened`: barriers open from the
    // beginning, by index, over the automatic ones.
    struct Reach {
        std::vector<NavSpot> spots;       // the nearest first
        std::vector<int> steps;           // steps of 16 units from the start, by spot
        std::vector<int> from;            // the spot before, by spot (-1: the start)
        std::vector<int> turn;            // by spot, how many rounds of openings came before it
        std::vector<int> opened_in;       // by barrier: the round it opens in (0: from the beginning), -1 shut
        std::vector<int> opened_by;       // by barrier: index of the item used, -1 none
        int find(const NavSpot& s) const;  // index of the spot, -1
        double squares() const;            // of 512 x 512 units, storeys above each other counted once
        std::vector<std::pair<std::uint64_t, int>> index;  // sorted keys
    };
    // Without `use`, the player uses nothing: only what is opened is.
    // `strict`: the automatic doors are shut too, but for those of `opened`.
    Reach reach(const NavSpot& start, const std::set<int>& opened = {}, bool use = true, bool strict = false) const;
    // Nothing tall between the spot's floor and the camera (which looks from
    // the south-east): what lies there is seen.
    bool in_view(const NavSpot& s) const;
    // He would stand on a lift there, at either of its ends.
    bool on_lift(const NavSpot& s) const;
    // Something solid at a point.
    bool solid_at(std::int32_t x, std::int32_t y, std::int32_t z) const;

    // The zones of `min_squares` at least: what can be walked in one piece
    // with every barrier open, the largest first.
    std::vector<Reach> zones(double min_squares) const;

    // The spot nearest to (x, y, z), within `range` units; false when none.
    bool stand(std::int32_t x, std::int32_t y, std::int32_t z, std::int32_t range, NavSpot& out) const;
    // The barriers that stand across a spot.
    std::vector<int> across(const NavSpot& s) const;
    // The player's box fits, and something bears it.
    bool free_at(const NavSpot& s) const;
    // Nothing solid (nor a barrier) over a square of `half` units around the
    // spot's middle, on a level floor.
    bool clear(const NavSpot& s, std::int32_t half) const;
    // Whether the player reaches the item from one of the spots.
    bool touches(const Reach& r, std::size_t item, int* spot = nullptr) const;
    // Whether nothing stands between a player there and the item: the rule of
    // the game's realistic reach (engine/world/reach.hpp), the barriers that
    // `r` has not opened being shut (without `r`: all of them).
    // `shot`: whether a level shot reaches it, standing or kneeling.
    bool clear_way(const NavSpot& s, std::size_t item, const Reach* r, bool shot = false) const;

private:
    // Whether the player could stand somewhere with a clear way to the item;
    // if not, the game lets him use it through what hides it.
    bool ever_clear(std::size_t item) const;
    struct Solid {
        std::int16_t z0, z1;
        std::int32_t item;
        bool stand;  // the player walks on it
        bool block;  // it stops him (a lift's other end only bears him)
    };
    int step(int c, int r, int z, int dc, int dr) const;
    bool blocked(int c, int r, int z) const;
    int ground(int c, int r, int z) const;  // the gap to the ground, 0 to 9, -1 none
    const GameData& data_;
    const std::vector<LevelItem>& items_;
    int c0_ = 0, r0_ = 0, w_ = 0, h_ = 0;
    std::vector<std::vector<Solid>> solids_;
    std::vector<std::vector<int>> barred_;  // barriers by cell
    std::vector<Barrier> barriers_;
    std::vector<Lift> lifts_;
    mutable std::map<std::array<std::int32_t, 4>, bool> ever_clear_;  // by shape and place
};

}  // namespace crusader::editor::gen
