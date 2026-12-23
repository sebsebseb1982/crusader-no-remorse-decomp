#pragma once
// The editor's room kit (docs/EDITEUR.md, "Rooms"): whole rooms to drop on a
// map and tweak there, instead of tiles and walls one by one.
//
//   room_from_piece  a room of the original maps (pieces.hpp), closed: its
//                    openings walled up, its near walls black;
//   generate_room    a new rectangle in a biome's floor and walls, of the
//                    size asked, furnished with the things of an original
//                    room laid out for that size: what stood along a wall
//                    stands along the same wall, what stood in the middle
//                    stays there, and what no longer fits is left out;
//   place_room       puts it on a level: a wall it shares with the room
//                    beside it is kept once, and a door joins the two;
//   cut_door         opens a door anywhere in a straight wall.
//
// No SDL: the editor and the tests build on this.

#include "editor/generator/campaign.hpp"
#include "editor/generator/pieces.hpp"
#include "editor/level.hpp"
#include "editor/level_tools.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace crusader::editor::gen {

// The pieces of a glob, by number: the project's globs, which may differ
// from the original data's.
using GlobSource = std::function<const Glob&(std::uint16_t glob)>;

// A room ready to be placed. Its walls stand outside (x0, y0) - (x1, y1).
struct KitRoom {
    std::int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0, z = 0;
    std::vector<LevelItem> items;
    int furniture = 0, guards = 0;
    bool valid() const { return !items.empty(); }
    void move(std::int32_t dx, std::int32_t dy, std::int32_t dz);
};

// A whole room of its map, not a fragment of a larger space (an open side, a
// balcony, a floor with holes).
bool complete_room(const RoomPiece& piece);

// Its floor at z 0, at its place on its map. `guards`: its designers' NPCs
// too, who then appear when the player comes near.
KitRoom room_from_piece(const GameData& data, const RoomPiece& piece, bool guards);

struct RoomSpec {
    std::uint32_t seed = 1;
    int biome = 0;                     // index in GameData::biomes
    int tiles_x = 3, tiles_y = 3;      // outer size, in floor tiles of 256 units (kMinTiles to kMaxTiles)
    int theme = -1;                    // a PieceTag, -1: any
    int furniture = 100;               // share of the furniture kept, in %; 0: a bare room
    int guards = 0;
    std::array<bool, 4> doors{};       // by PieceSide: a clear way is kept there
    bool operator==(const RoomSpec&) const = default;
};
constexpr int kMinTiles = 2, kMaxTiles = 8;

// The original maps whose rooms furnish a biome: those that use it most.
std::vector<int> donor_maps(const GameData& data, int biome);
KitRoom generate_room(const GameData& data, const std::vector<RoomPiece>& donors, const RoomSpec& spec);

// A wall of a level (96 high, 16 thick), of its own or from a glob.
struct WallPiece {
    std::uint32_t uid = 0;  // the item, or the glob egg that brings it
    bool in_glob = false;
    std::uint16_t shape = 0;
    std::uint8_t frame = 0;
    std::int32_t x = 0, y = 0, z = 0;   // far corner
    int units_x = 1, units_y = 1;
    bool black = false;                 // a near side's black frame
    bool post() const { return units_x == 1 && units_y == 1; }
    bool on_axis(bool along_x) const { return post() || (along_x ? units_y == 1 : units_x == 1); }
    // Its line: its coordinate across. Its span along: [from, to).
    std::int32_t line(bool along_x) const { return along_x ? y : x; }
    std::int32_t to(bool along_x) const { return (along_x ? x : y) + 1; }
    std::int32_t from(bool along_x) const { return to(along_x) - (along_x ? units_x : units_y) * kUnit; }
};
std::vector<WallPiece> level_walls(const Level& level, const GameData& data, const GlobSource& globs);

// The move (x, y) of at most `reach` units that brings the room's walls on
// the lines of walls beside it; 0 on an axis where there is none.
std::pair<std::int32_t, std::int32_t> snap_room(const std::vector<WallPiece>& walls, const KitRoom& room,
                                                std::int32_t reach = 48);

// One of its walls is on the line of a wall beside it already.
bool beside_wall(const std::vector<WallPiece>& walls, const KitRoom& room);

enum class DoorKind {
    kAutomatic,  // opens as the player comes (a door and its DOOREGG)
    kClosed,     // to be linked to a switch, a panel, a card reader...
    kOpening,    // no door
};
constexpr std::int32_t kDoorSpan = 96;

// A place for a door, in the wall whose far edge is at `line`.
struct DoorSpot {
    bool along_x = true;
    std::int32_t line = 0, centre = 0, z = 0;
};
// The place nearest `at` (along the wall) in the unbroken wall that holds
// `wall`; none when that wall is shorter than a door.
std::optional<DoorSpot> door_spot(const std::vector<WallPiece>& walls, const WallPiece& wall, std::int32_t at);

struct DoorResult {
    bool cut = false;
    std::uint32_t door = 0;        // the door's uid (0 for an opening)
    std::uint8_t link = 0;         // its quality low
    bool clear_before = true, clear_behind = true;  // the player can stand on the low side, on the high side
    int removed = 0;               // things that hung on the wall there
};
// The walls there (two back to back included) make way for the door; globs
// that hold them are replaced by their pieces.
DoorResult cut_door(Level& level, const GameData& data, const GlobSource& globs, const LevelInfo& info,
                    const DoorSpot& spot, DoorKind kind);

struct RoomReport {
    std::vector<std::uint32_t> uids;  // the room's items on the level, its doors included
    int shared_walls = 0;             // pieces of wall kept once instead of twice
    int doors = 0;
    int doors_failed = 0;             // asked for, with no clear place for them
    int blocked = 0;                  // rooms beside it left with no door: furniture all along
    int covered = 0;                  // the level's own things standing where the room goes
};
// `doors`: sides that get one (PieceSide); `connect`: one also on each side
// where another room lies right behind the wall, unless it has one there.
RoomReport place_room(Level& level, const GameData& data, const GlobSource& globs, const LevelInfo& info, KitRoom room,
                      const std::array<bool, 4>& doors, bool connect);

// Where the player can stand in the room (a far corner), nearest its middle;
// none when it is packed.
std::optional<std::pair<std::int32_t, std::int32_t>> standing_place(const Level& level, const GameData& data,
                                                                     const GlobSource& globs, const KitRoom& room);

}  // namespace crusader::editor::gen
