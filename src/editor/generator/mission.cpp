#include "editor/generator/mission.hpp"

#include "editor/generator/campaign.hpp"
#include "editor/item_semantics.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <tuple>

namespace crusader::editor::gen {

namespace {

constexpr std::int32_t kCell = 16;
constexpr std::int32_t kUnitW = 16;            // wall thickness
constexpr std::int32_t kMargin = 64;           // between a room and anything else
constexpr std::int32_t kStepDown = 9;          // a floor this much under its storey bears it
constexpr std::int32_t kOriginX = 16384, kOriginY = 16384;
constexpr std::int32_t kMapMin = 1024, kMapMax = 31744;
constexpr std::uint16_t kShapeDoorN = 0x0A9, kShapeDoorE = 0x046;  // MDOOR_N, MDOOR_E
constexpr std::uint16_t kShapeCardNS = 0x31D, kShapeCardEW = 0x31E, kShapeKeycard = 0x111;
constexpr std::uint16_t kShapeTelepad = 0x1DB;
constexpr std::uint8_t kDoorEggType = 0x0A, kDoorEggZone = 0x44, kExitZone = 0x22;
constexpr std::uint8_t kTriggerOff = 7;
constexpr std::uint8_t kTriggerEquip = 6;  // map number bits: action 2 (equip), bit 2
constexpr std::uint8_t kTriggerState1 = 8;  // map number bit 3: acts in state 1 (a valve turned back)
constexpr std::uint16_t kShapeAlarmBox = 0x477;
constexpr std::uint16_t kShapePanelNS = 0x0A1, kShapePanelEW = 0x0A2;  // PANELNS, PANELEW: use calls TRIGGER
constexpr std::uint16_t kShapePipeBlock = 0x03C;  // a valve stands on it
constexpr std::uint16_t kShapeBlack8 = 0x003;     // a black tile (128 x 128), the void's
constexpr std::uint16_t kShapeRelay = 0x4B1;      // 2 x 2 x 0, invisible: TRIGGER's second state
constexpr std::uint16_t kShapeSwitchNS = 0x2A3, kShapeSwitchEW = 0x061;  // SWITCHNS 2 x 1 x 4, SWITCHEW 1 x 2 x 4
constexpr std::uint16_t kShapeEwallNS = 0x32A, kShapeEwallEW = 0x329;    // EWALLNS 6 x 0, EWALLEW 0 x 6
constexpr std::uint16_t kShapeKeypadNS = 0x44B, kShapeKeypadEW = 0x44C;  // 1 x 1 x 2
constexpr std::uint16_t kShapeValueBox = 0x251;                          // the code (0: drawn as the map loads)
constexpr std::uint16_t kShapeMonitorNS = 0x102, kShapeMonitorEW = 0x165;  // 4 x 2 x 3, 2 x 4 x 3
constexpr std::uint8_t kCodeMessages[] = {10, 18, 19};  // TEXTFILE texts that give a code
// TRIGGER (and a monitor's search for its VALUEBOX) looks no farther than
// global 0x40 * 32 = 3,200 units (docs/GENERATEUR.md, milestone 2).
constexpr std::int32_t kTriggerReach = 3000;
// Lifts (map 5, as the rule levels build them): the platform and its pad,
// call boxes, railings round the shaft at the top.
constexpr std::uint16_t kShapeLiftPlatform = 0x12F;  // ELEVPLAT, 8 x 8 x 1
constexpr std::uint16_t kShapeLiftPad = 0x4CD;       // TRIGPAD, 8 x 8 x 0, on the platform
constexpr std::uint16_t kShapeCallBoxNS = 0x081, kShapeCallBoxEW = 0x080;  // BOX_NS 2 x 1 x 4, BOX_EW 1 x 2 x 4
constexpr std::uint16_t kRailings[2][4] = {{0x08B, 0x08C, 0x08D, 0x093}, {0x091, 0x092, 0x070, 0x093}};
constexpr std::int32_t kLiftSize = 128, kLiftBottom = 1, kLiftCorridor = 512;
constexpr int kFirstLink = 32;

bool is_door_shape(std::uint16_t s) {
    switch (s) {
        case 0x005: case 0x046: case 0x07B: case 0x095: case 0x099: case 0x0A9: case 0x0C3: case 0x0C4:
        case 0x0C5: case 0x0C6: case 0x0C7: case 0x30A: case 0x30B: case 0x3F8: case 0x3FF:
            return true;
        default:
            return false;
    }
}

bool starts(const std::string& s, const char* prefix) { return s.rfind(prefix, 0) == 0; }

// Scripted objects that make no sense away from their map: teleporters and
// eggs, map events, lifts (their other storey is not taken along).
bool dropped_class(const std::string& name) {
    for (const char* p : {"TELEPAD", "RTELEPAD", "MTELEPAD", "STELEPAD", "GTELEPAD", "SPIDPAD", "NPC_ONLY", "EVENT",
                          "TIMER", "TRIGPAD", "CRUZTRIG", "PPLATE", "UPPLATE", "LWPLATE", "SFXTRIG", "MUSIC",
                          "SECRTEGG", "ONCEEGG", "TRIGEGG", "ELEVPLAT", "ELEVATOR", "ELEVAT", "LIFT", "MISS",
                          "CAMERA", "ALRMTRIG"}) {
        if (starts(name, p)) return true;
    }
    return false;
}

int opposite(int side) { return (side + 2) % 4; }

struct Rect {
    std::int32_t x0, y0, x1, y1;
    bool overlaps(const Rect& o, std::int32_t margin) const {
        return x0 < o.x1 + margin && o.x0 < x1 + margin && y0 < o.y1 + margin && o.y0 < y1 + margin;
    }
};

// A room of the library placed on the new map.
struct Placed {
    const RoomPiece* piece = nullptr;
    std::int32_t dx = 0, dy = 0;
    std::vector<bool> used;  // by opening
    int in = -1;             // the opening its parent's joint comes in by
    Rect box() const { return {piece->x0 + dx, piece->y0 + dy, piece->x1 + dx, piece->y1 + dy}; }
    Opening opening(std::size_t k) const {
        Opening o = piece->openings[k];
        const bool along_x = o.side == kNorth || o.side == kSouth;
        o.from += along_x ? dx : dy;
        o.to += along_x ? dx : dy;
        o.edge += along_x ? dy : dx;
        return o;
    }
};

// Where a room opens into its parent, as on the original maps: their
// openings face each other across one line of wall (16 units), and a door
// stands in it.
struct Joint {
    int parent = 0, child = 0;
    int side = kEast;              // of the parent's opening
    std::int32_t line = 0;         // the wall's cells: [line, line + 16) across
    std::int32_t centre = 0;       // the door's centre, along the wall
    std::int32_t from = 0, to = 0; // the two openings together, along the wall
    // Storeys: a lift corridor (its length, kLiftCorridor) between the
    // parent's wall line and the child's, the child upstairs; `from` and
    // `to` are then the parent's opening, `cfrom` and `cto` the child's.
    std::int32_t corridor = 0;
    std::int32_t cfrom = 0, cto = 0;
    bool along_x() const { return side == kNorth || side == kSouth; }
    // The child's wall line, past the corridor.
    std::int32_t child_line() const {
        if (!corridor) return line;
        return side == kEast || side == kSouth ? line + kUnitW + corridor : line - kUnitW - corridor;
    }
};

// A door fits in: an opening of the original map 96 to 224 units wide, or a
// wall piece where one can be cut (128 or 256).
bool usable(const Opening& o) { return o.width() >= 96 && (o.cut || o.width() <= 224); }

int usable_openings(const RoomPiece& r) {
    return static_cast<int>(std::count_if(r.openings.begin(), r.openings.end(), usable));
}

// How well a room suits a purpose (higher is better; < 0: not at all).
int suits(const RoomPiece& r, Purpose p, int openings_needed) {
    const int open = usable_openings(r);
    if (open < openings_needed) return -1;
    // A dead end on its own map (doors cut in its walls aside).
    const int natural = static_cast<int>(
        std::count_if(r.openings.begin(), r.openings.end(), [](const Opening& o) { return usable(o) && !o.cut; }));
    const bool dead_end = natural <= 1;
    const int area = r.area / 64;  // walkable, in 128 x 128 squares
    // Rooms big enough for their purpose (bounding box, in 128 x 128
    // squares: 16 is 512 x 512), the furnished ones first.
    const int box = (r.x1 - r.x0) / 128 * ((r.y1 - r.y0) / 128);
    int least = 16;
    if (p == Purpose::kKeyRoom || p == Purpose::kContact) least = 12;
    if (p == Purpose::kLocked) least = 16;
    if (p == Purpose::kClimax) least = 24;
    if (p == Purpose::kExtraction || p == Purpose::kSupplies) least = 9;
    if (box < least) return -1;
    // An armoury (weapons, ammunition, explosives lying about by the dozen,
    // racks and booths) is where a mission starts or stocks up, not every
    // mission's meeting place: the same two armouries stood in a mission out
    // of three as its contact or climax.
    if (r.weapons >= 12 && p != Purpose::kArrival && p != Purpose::kSupplies) return -1;
    // A room, not a fragment of a larger space: its border closed on the
    // original map but for a fifth at most (an open side, a balcony).
    if (r.open_border * 5 > r.border) return -1;
    // Nor a balcony or a catwalk: railings along a tenth of its border.
    if (r.low_border * 10 > r.border) return -1;
    // Square (a rectangle or an L): not a room that had to grow by a
    // quarter for it, nor one whose square has cells with no floor.
    if (r.squared > 25 || r.unfloored > 0) return -1;
    // Furnished rooms: their furniture per 512 x 512 (16 squares), what hangs
    // on the walls aside; below 4,
    // a bare hall.
    const int density = r.furniture * 16 / std::max(box, 1);
    if (density < 4) return -1;
    // The key lies in a furnished office, not in a bare corridor.
    if (p == Purpose::kKeyRoom && density < 8) return -1;
    const int furnished = 2 * std::min(density, 20);
    // What a room holds counts up to a point: a few crates make a store.
    std::array<int, kTagCount> tags{};
    for (int t = 0; t < kTagCount; ++t) tags[static_cast<std::size_t>(t)] = std::min(r.tags[static_cast<std::size_t>(t)], 5);
    return furnished + [&] {
    switch (p) {
        case Purpose::kArrival: return 10 * tags[kStorage] + area / 2 - 4 * tags[kSecurity];
        case Purpose::kContact: return 20 + area - tags[kSecurity];
        case Purpose::kKeyRoom:
            return dead_end ? 40 + 10 * tags[kOffice] - std::max(0, area - 40) : 5 * tags[kOffice];
        case Purpose::kLocked: return 8 * (tags[kOffice] + tags[kSecurity]) + area / 2 + 5 * r.npcs;
        case Purpose::kTransit: return 10 * tags[kMachines] + area / 3 + 2 * r.npcs;
        case Purpose::kClimax: return 2 * area + 6 * r.npcs + 3 * tags[kSecurity];
        case Purpose::kExtraction: return (dead_end ? 60 : 0) - area + 2 * (tags[kMachines] + tags[kOffice]);
        case Purpose::kSupplies: return (dead_end ? 40 : 0) + 10 * tags[kStorage] - area / 2 - 4 * tags[kSecurity];
    }
    return 0;
    }();
}

// A wall run along `axis` (0: x, 1: y), its far side at `fixed`, with the
// biome's walls of that side.
void wall_run(Level& level, const Biome& biome, int side, int axis, std::int32_t fixed, std::int32_t from,
              std::int32_t to, std::int32_t z, std::vector<std::pair<std::int32_t, std::int32_t>> gaps = {}) {
    std::sort(gaps.begin(), gaps.end());
    auto run = [&](std::int32_t a, std::int32_t b) {
        std::int32_t pos = a;
        for (int i = 4; i >= 0; --i) {
            const Piece& p = biome.walls[side][axis][i];
            const std::int32_t len = kWallLengths[i] * kUnit;
            if (!p.valid()) continue;
            while (b - pos >= len) {
                LevelItem w;
                w.uid = new_uid();
                w.shape = p.shape;
                w.frame = p.frame;
                w.x = axis == kAlongX ? pos + len - 1 : fixed;
                w.y = axis == kAlongX ? fixed : pos + len - 1;
                w.z = z;
                level.items.push_back(w);
                pos += len;
            }
        }
    };
    std::int32_t pos = from;
    for (const auto& [a, b] : gaps) {
        run(pos, a);
        pos = b;
    }
    run(pos, to);
}

LevelItem make_item(std::uint16_t shape, std::uint8_t frame, std::int32_t x, std::int32_t y, std::int32_t z) {
    LevelItem i;
    i.uid = new_uid();
    i.shape = shape;
    i.frame = frame;
    i.x = x;
    i.y = y;
    i.z = z;
    return i;
}

}  // namespace

std::vector<int> look_alike_maps(const GameData& data, int source_map) {
    // A map's look: the share of each floor tile and wall shape among its
    // floors and walls (black void tiles aside).
    auto look = [&](int m) {
        std::map<std::uint16_t, double> share;
        if (m < 0 || static_cast<std::size_t>(m) >= data.maps.size()) return share;
        double total = 0;
        for (const LevelItem& i : flatten(data.maps[static_cast<std::size_t>(m)], data)) {
            if (i.shape >= data.shapes.size()) continue;
            const ShapeInfo& s = data.shapes[i.shape];
            int axis = 0, length = 0;
            const bool piece = is_floor_tile(s) || wall_kind(s, axis, length);
            if (!piece || (i.shape < data.class_names.size() && data.class_names[i.shape].rfind("BLACK", 0) == 0)) continue;
            share[i.shape] += 1;
            total += 1;
        }
        for (auto& [shape, v] : share) v /= total;
        return share;
    };
    const auto base = look(source_map);
    std::vector<std::pair<double, int>> alike;
    // Among the 63 maps of the missions (beyond them: maps the designers did
    // not ship in the game's missions).
    for (int m = 1; m < std::min(64, static_cast<int>(data.maps.size())); ++m) {
        if (m == source_map) continue;
        const auto other = look(m);
        double shared = 0;
        for (const auto& [shape, v] : other) {
            const auto it = base.find(shape);
            if (it != base.end()) shared += std::min(v, it->second);
        }
        if (shared >= 0.75) alike.push_back({shared, m});
    }
    std::sort(alike.begin(), alike.end(), std::greater<>());
    std::vector<int> maps{source_map};
    for (std::size_t k = 0; k < alike.size() && maps.size() < 5; ++k) maps.push_back(alike[k].second);
    return maps;
}

const std::vector<int>& no_limit_sources() {
    static const std::vector<int> maps{1, 3, 9, 13, 29};
    return maps;
}

int no_limit_source(std::uint32_t seed) {
    const std::vector<int>& maps = no_limit_sources();
    return maps[((seed * 2246822519u) >> 16) % maps.size()];
}

int no_limit_second_source(std::uint32_t seed, int source_map) {
    if (((seed * 0x9E3779B1u) >> 20) % 3 != 0) return 0;
    std::vector<int> others;
    for (const int m : no_limit_sources()) {
        if (m != source_map) others.push_back(m);
    }
    return others.empty() ? 0 : others[((seed * 0x85EBCA6Bu) >> 12) % others.size()];
}

int no_limit_upstairs_override = -1;

bool no_limit_upstairs(std::uint32_t seed) {
    if (no_limit_upstairs_override >= 0) return no_limit_upstairs_override != 0;
    // One seed in two (from bits of its own, not the plan's nor the
    // source's); the way out goes upstairs when a lift corridor fits.
    return ((seed * 0x2C1B3C6Du) >> 17) % 2 == 0;
}

const char* purpose_name(Purpose p) {
    switch (p) {
        case Purpose::kArrival: return "arrival";
        case Purpose::kContact: return "contact";
        case Purpose::kKeyRoom: return "key room";
        case Purpose::kLocked: return "behind the locked door";
        case Purpose::kTransit: return "transit";
        case Purpose::kClimax: return "climax";
        case Purpose::kExtraction: return "extraction";
        case Purpose::kSupplies: return "supplies";
    }
    return "?";
}

std::vector<MissionStep> demo_mission() {
    return {
        // purpose, parent, locked, max guards, other parent, min guards
        {Purpose::kArrival, -1, false, 0, -1, 0},
        {Purpose::kContact, 0, false, 2, -1, 1},
        {Purpose::kKeyRoom, 0, false, 1, 1, 1},
        {Purpose::kLocked, 1, true, 3, -1, 2},
        {Purpose::kTransit, 3, false, 2, -1, 1},
        {Purpose::kClimax, 4, false, 6, -1, 4},
        {Purpose::kExtraction, 5, false, 0, -1, 0},
    };
}

std::vector<MissionStep> mission_steps(std::uint32_t seed, std::string* name) {
    // The plan from the seed's own bits, not its low ones: the attempts of a
    // layout (seed + attempt * 7919) keep the same plan.
    const std::uint32_t plan = (seed * 2654435761u) >> 29;  // 0 to 7
    auto step = [](Purpose p, int parent, bool locked, int max_guards, int min_guards, int key = -1, int alt = -1) {
        MissionStep s;
        s.purpose = p, s.parent = parent, s.locked = locked, s.max_guards = max_guards, s.min_guards = min_guards;
        s.key = key;
        s.alt_parent = alt;
        return s;
    };
    if (plan == 1) {
        if (name) *name = "two cards";
        return {
            step(Purpose::kArrival, -1, false, 0, 0),
            step(Purpose::kContact, 0, false, 2, 1),
            step(Purpose::kKeyRoom, 1, false, 1, 1),        // the first card
            step(Purpose::kTransit, 1, false, 2, 1),
            step(Purpose::kLocked, 3, true, 3, 2, 2),       // behind the first door
            step(Purpose::kKeyRoom, 4, false, 2, 1),        // the second card, guarded
            step(Purpose::kClimax, 4, true, 6, 4, 5),       // behind the second door
            step(Purpose::kExtraction, 6, false, 0, 0),
        };
    }
    if (plan == 2) {
        if (name) *name = "crossing";
        return {
            step(Purpose::kArrival, -1, false, 0, 0),
            step(Purpose::kTransit, 0, false, 1, 0),        // a quiet way in
            step(Purpose::kContact, 1, false, 2, 1),
            step(Purpose::kKeyRoom, 2, false, 1, 1),        // the card, in a dead end half-way
            step(Purpose::kContact, 2, false, 3, 2),        // a second, harder fight
            step(Purpose::kLocked, 4, true, 3, 2, 3),
            step(Purpose::kClimax, 5, false, 6, 4),
            step(Purpose::kExtraction, 6, false, 0, 0),
        };
    }
    if (plan == 3 || plan == 4) {
        if (name) *name = "wings";
        return {
            step(Purpose::kArrival, -1, false, 0, 0),
            step(Purpose::kContact, 0, false, 2, 1),        // the hall, three ways out of it
            step(Purpose::kSupplies, 1, false, 0, 0, -1, 0),  // a store off it (else off the arrival)
            step(Purpose::kKeyRoom, 1, false, 1, 1),
            step(Purpose::kLocked, 1, true, 3, 2, 3),
            step(Purpose::kTransit, 4, false, 2, 1),
            step(Purpose::kClimax, 5, false, 6, 4),
            step(Purpose::kExtraction, 6, false, 0, 0),
        };
    }
    if (plan == 5 || plan == 6) {
        if (name) *name = "gauntlet";
        return {
            step(Purpose::kArrival, -1, false, 0, 0),
            step(Purpose::kSupplies, 0, false, 0, 0),       // a store by the way in
            step(Purpose::kContact, 0, false, 2, 1),
            step(Purpose::kContact, 2, false, 2, 2),
            step(Purpose::kKeyRoom, 3, false, 1, 1),        // off the second fight
            step(Purpose::kContact, 3, false, 3, 2),        // the third, harder
            step(Purpose::kClimax, 5, true, 6, 4, 4),       // behind the last door
            step(Purpose::kExtraction, 6, false, 0, 0),
        };
    }
    if (name) *name = "demo";
    return demo_mission();
}

namespace {
// A piece of the source map, by its storey and origin.
using PieceKey = std::tuple<std::int32_t, std::int32_t, std::int32_t>;
Result build_mission(const GameData& data, const std::vector<MissionStep>& steps, const MissionOptions& options,
                     const std::set<PieceKey>& banned, const std::set<PieceKey>& unarmed);
}  // namespace

std::string check_walkable(const Result& r, const GameData& data, int* failed_room, bool* failed_panel) {
    if (failed_panel) *failed_panel = false;
    if (r.rooms.empty()) return "no room";
    // A grid by storey (z 0, 96), joined by the lifts.
    const int storeys = r.storeys >= 2 ? 2 : 1;
    std::vector<WalkGrid> grids;
    for (int s = 0; s < storeys; ++s) grids.push_back(walk_grid(r.level.items, data, s * kStorey));
    // Both grids over the same extent (the items').
    const int W = grids[0].W, H = grids[0].H;
    const std::size_t N = static_cast<std::size_t>(W) * static_cast<std::size_t>(H);
    auto storey_of = [&](std::int32_t z) { return std::min(storeys - 1, z >= kStorey - 8 ? 1 : 0); };
    // A lock's barrier (a door, an energy wall) is a way through once open.
    auto barrier_cells = [&](const Lock& lock, auto each) {
        if (lock.barrier_shape >= data.shapes.size()) return;
        const ShapeInfo& s = data.shapes[lock.barrier_shape];
        const std::size_t base = static_cast<std::size_t>(storey_of(lock.barrier.z)) * N;
        const int c1 = lock.barrier.x / kCell, r1 = lock.barrier.y / kCell;
        for (int rr = std::max(0, r1 - std::max(1, int{s.footpad_y}) + 1); rr <= r1 && rr < H; ++rr) {
            for (int cc = std::max(0, c1 - std::max(1, int{s.footpad_x}) + 1); cc <= c1 && cc < W; ++cc) {
                each(base + static_cast<std::size_t>(rr * W + cc));
            }
        }
    };
    std::vector<std::uint8_t> walk(N * storeys), door(N * storeys);
    for (int s = 0; s < storeys; ++s) {
        std::copy(grids[s].walk.begin(), grids[s].walk.end(), walk.begin() + static_cast<std::ptrdiff_t>(s * N));
        std::copy(grids[s].door.begin(), grids[s].door.end(), door.begin() + static_cast<std::ptrdiff_t>(s * N));
    }
    for (const Lock& lock : r.locks) barrier_cells(lock, [&](std::size_t k) { door[k] = 1; });
    // A conveyor (`ROLL*`: its rollers carry what stands on them one way;
    // walked against, the player stays where he is: the bot was held in
    // front of a card reader, seeds 5 and 39) is not a way.
    for (const LevelItem& i : r.level.items) {
        if (i.shape >= data.class_names.size() || data.class_names[i.shape].rfind("ROLL", 0) != 0) continue;
        const ShapeInfo& s = data.shapes[i.shape];
        const std::size_t base = static_cast<std::size_t>(storey_of(i.z)) * N;
        const bool turned = i.flags & 0x20;
        const int fx = std::max(1, int{turned ? s.footpad_y : s.footpad_x}), fy = std::max(1, int{turned ? s.footpad_x : s.footpad_y});
        for (int rr = std::max(0, i.y / kCell - fy + 1); rr <= i.y / kCell && rr < H; ++rr) {
            for (int cc = std::max(0, i.x / kCell - fx + 1); cc <= i.x / kCell && cc < W; ++cc) walk[base + static_cast<std::size_t>(rr * W + cc)] = 0;
        }
    }
    // A floor mine (1 high, a step) is not walked over: it blows up.
    for (const Spot& m : r.mines) {
        const std::size_t base = static_cast<std::size_t>(storey_of(m.z)) * N;
        for (int rr = m.y / kCell - 1; rr <= m.y / kCell; ++rr) {
            for (int cc = m.x / kCell - 1; cc <= m.x / kCell; ++cc) {
                if (rr >= 0 && cc >= 0 && rr < H && cc < W) walk[base + static_cast<std::size_t>(rr * W + cc)] = 0;
            }
        }
    }
    // Cells where the player's box fits, with a margin: their 4 x 4 cells
    // (the player is 48 units wide; the engine's moves need a little more
    // than the grid's cells say) walkable or doors (they open), unless shut
    // (card doors not opened).
    std::vector<std::uint8_t> shut(walk.size());
    auto open = [&](int s, int row, int col) {
        if (row < 1 || col < 1 || row >= H - 2 || col >= W - 2) return false;
        for (int dr = -1; dr <= 2; ++dr) {
            for (int dc = -1; dc <= 2; ++dc) {
                const std::size_t k = static_cast<std::size_t>(s) * N + static_cast<std::size_t>((row + dr) * W + col + dc);
                if ((!walk[k] && !door[k]) || shut[k]) return false;
            }
        }
        return true;
    };
    // The open cell nearest a spot (the player's far corner), within 3 cells.
    struct Cell {
        int s = 0, row = -1, col = -1;
    };
    auto cell_of = [&](const Spot& at) -> Cell {
        const int s = storey_of(at.z), row = (at.y - 24) / kCell, col = (at.x - 24) / kCell;
        for (int d = 0; d <= 3; ++d) {
            for (int dr = -d; dr <= d; ++dr) {
                for (int dc = -d; dc <= d; ++dc) {
                    if (open(s, row + dr, col + dc)) return {s, row + dr, col + dc};
                }
            }
        }
        return {};
    };
    // A lift takes the player from where he stands in front of it below to
    // where he stands above, and back.
    std::vector<std::pair<Cell, Cell>> lifts;
    for (const Lift& l : r.lifts) lifts.push_back({cell_of(l.bottom), cell_of(l.top)});
    std::vector<std::uint8_t> seen(walk.size());
    auto walk_from = [&](const Cell& start) {
        std::fill(seen.begin(), seen.end(), std::uint8_t{0});
        std::deque<Cell> queue{start};
        seen[static_cast<std::size_t>(start.s) * N + static_cast<std::size_t>(start.row * W + start.col)] = 1;
        auto visit = [&](const Cell& c) {
            std::uint8_t& v = seen[static_cast<std::size_t>(c.s) * N + static_cast<std::size_t>(c.row * W + c.col)];
            if (!v) v = 1, queue.push_back(c);
        };
        while (!queue.empty()) {
            const Cell c = queue.front();
            queue.pop_front();
            const int dr[4] = {-1, 0, 1, 0}, dc[4] = {0, 1, 0, -1};
            for (int d = 0; d < 4; ++d) {
                const int nr = c.row + dr[d], nc = c.col + dc[d];
                if (open(c.s, nr, nc)) visit({c.s, nr, nc});
            }
            for (const auto& [lo, hi] : lifts) {
                if (lo.row < 0 || hi.row < 0) continue;
                if (c.s == lo.s && c.row == lo.row && c.col == lo.col) visit(hi);
                if (c.s == hi.s && c.row == hi.row && c.col == hi.col) visit(lo);
            }
        }
    };
    const Cell start = cell_of(r.start);
    if (start.row < 0) return "the start stands on no open floor";
    for (std::size_t q = 0; q < lifts.size(); ++q) {
        if (lifts[q].first.row < 0 || lifts[q].second.row < 0) return "lift " + std::to_string(q) + " has no open floor in front of it";
    }
    walk_from(start);
    auto reached = [&](const Spot& at) {
        const std::size_t base = static_cast<std::size_t>(storey_of(at.z)) * N;
        const int row = (at.y - 24) / kCell, col = (at.x - 24) / kCell;
        for (int d = 0; d <= 3; ++d) {
            for (int dr = -d; dr <= d; ++dr) {
                for (int dc = -d; dc <= d; ++dc) {
                    const int rr = row + dr, cc = col + dc;
                    if (rr >= 0 && cc >= 0 && rr < H && cc < W && seen[base + static_cast<std::size_t>(rr * W + cc)]) {
                        return true;
                    }
                }
            }
        }
        return false;
    };
    for (std::size_t k = 1; k < r.rooms.size(); ++k) {
        if (!reached(entry(r, static_cast<int>(k)))) {
            if (failed_room) *failed_room = static_cast<int>(k);
            return "room " + std::to_string(k) + " cannot be walked to";
        }
    }
    if (!reached(r.exit)) {
        std::string lift;
        for (const Lift& l : r.lifts) {
            lift += std::string(" (lift: below ") + (reached(l.bottom) ? "reached" : "not reached") + ", above " +
                    (reached(l.top) ? "reached" : "not reached") + ")";
        }
        return "the exit cannot be walked to" + lift;
    }
    // Each key, where it lies (a room's cells may hold a corner that the
    // player's box cannot get into).
    for (const Lock& lock : r.locks) {
        if (!reached(lock.front.x ? lock.front : lock.key)) {
            if (failed_room) *failed_room = lock.key_room;
            return "the key of room " + std::to_string(lock.room) + " cannot be walked to";
        }
    }
    // Each panel that switches a gun off.
    for (const Turret& t : r.turrets) {
        if (!reached(t.front)) {
            if (failed_room) *failed_room = t.room;
            if (failed_panel) *failed_panel = true;
            return "the gun panel of room " + std::to_string(t.room) + " cannot be walked to";
        }
    }
    // Each supply laid for the player.
    for (const Spot& at : r.supplies) {
        if (!reached({at.x + 16, at.y + 16, at.z})) return "a supply at (" + std::to_string(at.x) + ", " + std::to_string(at.y) + ") cannot be walked to";
    }
    // Each valve that shuts a jet of steam.
    for (const Steam& s : r.steams) {
        if (!reached(s.front)) {
            if (failed_room) *failed_room = s.valve_room;
            return "the steam valve of room " + std::to_string(s.valve_room) + " cannot be walked to";
        }
    }
    // With its card door shut, the room behind it must be out of reach (no
    // other way round, through rooms that ended up side by side).
    for (const Lock& lock : r.locks) {
        std::fill(shut.begin(), shut.end(), std::uint8_t{0});
        barrier_cells(lock, [&](std::size_t k) { shut[k] = 1; });
        walk_from(start);
        if (reached(entry(r, lock.room))) {
            if (failed_room) *failed_room = lock.room;
            return "room " + std::to_string(lock.room) + " can be walked to round its card door";
        }
    }
    return {};
}

Result generate_mission(const GameData& data, const std::vector<MissionStep>& steps, const MissionOptions& options) {
    // A layout whose floor does not join up (an opening that a room's own
    // furniture blocks) is drawn again, without the room that failed.
    std::vector<std::string> refused;
    std::set<PieceKey> banned;
    // Rooms whose gun panel could not be walked to: drawn again without their
    // guns, not left out (map 29 has few rooms: seeds 15 and 41 found no
    // climax once two were left out).
    std::set<PieceKey> unarmed;
    for (int attempt = 0; attempt < 40; ++attempt) {
        MissionOptions o = options;
        o.seed = options.seed + static_cast<std::uint32_t>(attempt) * 7919u;
        Result r = build_mission(data, steps, o, banned, unarmed);
        if (r.rooms.empty()) {
            std::vector<MissionStep> other = steps;
            for (MissionStep& s : other) {
                if (s.alt_parent >= 0) s.parent = s.alt_parent;
            }
            r = build_mission(data, other, o, banned, unarmed);
        }
        if (r.rooms.empty()) {
            refused.push_back(r.notes.empty() ? "no layout" : r.notes.front());
            continue;
        }
        int failed = -1;
        bool panel = false;
        const std::string problem = check_walkable(r, data, &failed, &panel);
        if (failed >= 0) {
            const Spot src = r.rooms[static_cast<std::size_t>(failed)].source;
            (panel ? unarmed : banned).insert({src.z, src.x, src.y});
        }
        if (problem.empty()) {
            for (const std::string& p : refused) r.notes.push_back("  layout drawn again: " + p);
            return r;
        }
        refused.push_back(problem + (r.storeys > 1 ? " (the way out upstairs)" : ""));
    }
    Result none;
    none.notes.push_back("no layout of the mission can be walked through: " + refused.back());
    for (const std::string& p : refused) none.notes.push_back("  tried: " + p);
    return none;
}

namespace {

Result build_mission(const GameData& data, const std::vector<MissionStep>& steps, const MissionOptions& options,
                     const std::set<PieceKey>& banned, const std::set<PieceKey>& unarmed) {
    Result r;
    Rng rng(options.seed);
    // The rooms of the source map and of the maps that look like it (those
    // of their upper storeys brought down to z 0), each room once.
    // Milestone 6: the rooms behind the first locked door from another look
    // (area 1), in one mission out of three.
    const int second_source = no_limit_second_source(options.seed, options.source_map);
    std::vector<RoomPiece> library;
    std::vector<int> library_area;
    const std::vector<int> maps_a = look_alike_maps(data, options.source_map);
    std::vector<int> maps_b;
    if (second_source) {
        for (const int m : look_alike_maps(data, second_source)) {
            if (std::find(maps_a.begin(), maps_a.end(), m) == maps_a.end()) maps_b.push_back(m);
        }
    }
    for (const int area : {0, 1}) {
        for (int m : area ? maps_b : maps_a) {
            for (std::int32_t z : {0, kStorey}) {
                for (RoomPiece& piece : extract_rooms(data, m, z)) {
                    // The same room on a variant of the map (map 60 repeats map 1).
                    const bool twin = std::any_of(library.begin(), library.end(), [&](const RoomPiece& o) {
                        return o.z == piece.z && std::abs(o.x0 - piece.x0) <= 64 && std::abs(o.y0 - piece.y0) <= 64 &&
                               std::abs(o.x1 - piece.x1) <= 64 && std::abs(o.y1 - piece.y1) <= 64;
                    });
                    if (!twin) {
                        library.push_back(std::move(piece));
                        library_area.push_back(area);
                    }
                }
            }
        }
    }
    auto name = [&](std::uint16_t s) { return s < data.class_names.size() ? data.class_names[s] : std::string(); };
    auto scripted = [&](std::uint16_t s) { return s < data.scripted.size() && data.scripted[s]; };
    const std::size_t n = steps.size();
    // Variety (issue #52, "the same rooms come back"): each seed rests about
    // a third of the library, so that the rooms that suit a step best are not
    // drawn in every mission (on 30 seeds of map 3's look, the six most used
    // rooms came back in 19 to 29 of them). When the steps cannot be laid out
    // without them, they come back.
    std::vector<bool> resting(library.size());
    {
        Rng rest(options.seed ^ 0x5EED5EEDu);
        for (std::size_t i = 0; i < library.size(); ++i) resting[i] = rest.below(100) < 35;
    }
    std::vector<int> children(n);
    for (const MissionStep& s : steps) {
        if (s.parent >= 0) ++children[static_cast<std::size_t>(s.parent)];
    }
    // Each step's area: behind the first locked door, and on, the second
    // look's (a step comes after its parent).
    std::vector<int> step_area(n);
    for (std::size_t k = 1; k < n && !maps_b.empty(); ++k) {
        step_area[k] = steps[k].locked || (steps[k].parent >= 0 && step_area[static_cast<std::size_t>(steps[k].parent)]);
    }

    // Layout: each step in turn, a room that suits it joined by a corridor
    // to an opening of its parent's room, without overlapping; a step that
    // finds none goes back to the one before (depth-first search).
    std::vector<Placed> placed(n);
    std::vector<Joint> joints(n);
    std::vector<bool> taken(library.size());
    // The placed rooms' cells, on the whole map: a room keeps a wall's width
    // (a cell) from the others.
    constexpr int kGridCells = 32768 / kCell;
    std::vector<std::uint8_t> occupied(static_cast<std::size_t>(kGridCells) * kGridCells);
    auto mark = [&](const Placed& p, std::uint8_t v) {
        const RoomPiece& piece = *p.piece;
        for (int row = 0; row < piece.rows; ++row) {
            for (int col = 0; col < piece.cols; ++col) {
                if (!piece.outline[static_cast<std::size_t>(row * piece.cols + col)]) continue;
                const int gr = (piece.y0 + p.dy) / kCell + row, gc = (piece.x0 + p.dx) / kCell + col;
                occupied[static_cast<std::size_t>(gr * kGridCells + gc)] = v;
            }
        }
    };
    auto fits = [&](const Placed& p, int radius = 1) {
        const RoomPiece& piece = *p.piece;
        for (int row = 0; row < piece.rows; ++row) {
            for (int col = 0; col < piece.cols; ++col) {
                if (!piece.outline[static_cast<std::size_t>(row * piece.cols + col)]) continue;
                const int gr = (piece.y0 + p.dy) / kCell + row, gc = (piece.x0 + p.dx) / kCell + col;
                for (int dr = -radius; dr <= radius; ++dr) {
                    for (int dc = -radius; dc <= radius; ++dc) {
                        if (occupied[static_cast<std::size_t>((gr + dr) * kGridCells + gc + dc)]) return false;
                    }
                }
            }
        }
        return true;
    };
    // A lift corridor's cells (with its two wall lines, `lines`): free with
    // a cell's margin (between its lines, which touch the rooms), then
    // marked as a room's.
    auto corridor_cells = [&](const Joint& j, auto each, bool lines = true) {
        const bool along_x = j.along_x();
        const std::int32_t w = lines ? 0 : kUnitW;
        const std::int32_t u0 = std::min(j.line, j.child_line()) + w, u1 = std::max(j.line, j.child_line()) + kUnitW - w;
        const std::int32_t c = j.centre - 128;
        for (std::int32_t u = u0; u < u1; u += kCell) {
            for (std::int32_t v = c; v < c + 256; v += kCell) {
                const int gr = (along_x ? u : v) / kCell, gc = (along_x ? v : u) / kCell;
                if (!each(gr, gc)) return false;
            }
        }
        return true;
    };
    auto corridor_free = [&](const Joint& j) {
        return corridor_cells(j, [&](int gr, int gc) {
            for (int dr = -1; dr <= 1; ++dr) {
                for (int dc = -1; dc <= 1; ++dc) {
                    if (occupied[static_cast<std::size_t>((gr + dr) * kGridCells + gc + dc)]) return false;
                }
            }
            return true;
        }, false);
    };
    auto mark_corridor = [&](const Joint& j, std::uint8_t v) {
        corridor_cells(j, [&](int gr, int gc) {
            occupied[static_cast<std::size_t>(gr * kGridCells + gc)] = v;
            return true;
        });
    };
    int tries = 0;
    std::size_t deepest = 0;  // the furthest step reached, for the note when it fails
    std::function<bool(std::size_t)> place = [&](std::size_t k) -> bool {
        if (k == n) return true;
        deepest = std::max(deepest, k);
        if (++tries > 20000) return false;
        const MissionStep& step = steps[k];
        const int needed = children[k] + (step.parent >= 0 ? 1 : 0);
        std::vector<std::pair<int, std::size_t>> scored;
        int best_score = 0;
        for (std::size_t i = 0; i < library.size(); ++i) {
            if (taken[i] || resting[i] || banned.count({library[i].z, library[i].x0, library[i].y0})) continue;
            if (library_area[i] != step_area[k]) continue;
            const int score = suits(library[i], step.purpose, needed);
            if (score >= 0) scored.push_back({score, i}), best_score = std::max(best_score, score);
        }
        // The score orders the rooms that suit; chance, as large as half the
        // best score, decides among the good ones, so that seeds give other
        // levels.
        std::vector<std::pair<int, std::size_t>> candidates;
        for (const auto& [score, i] : scored) candidates.push_back({score + rng.below(std::max(40, best_score * 3 / 4)), i});
        std::sort(candidates.begin(), candidates.end(), std::greater<>());
        if (candidates.size() > 8) candidates.resize(8);
        // Storeys: the way out upstairs, by a lift corridor, when one fits
        // (mode 0); else joined as the others (mode 1).
        const bool up_step = options.upstairs && k + 1 == n && step.purpose == Purpose::kExtraction && !step.locked &&
                             step.parent >= 0 && children[k] == 0;
        // (Its draws undone when no corridor fits: the mission is then the
        // one the seed gave before storeys, item for item.)
        const Rng before_lift = rng;
        for (int mode = up_step ? 0 : 1; mode < 2; ++mode) {
        if (mode == 1 && up_step) rng = before_lift;
        for (const auto& [score, i] : candidates) {
            const RoomPiece& piece = library[i];
            Placed p;
            p.piece = &piece;
            p.used.assign(piece.openings.size(), false);
            if (step.parent < 0) {
                p.dx = kOriginX - piece.x0;
                p.dy = kOriginY - piece.y0;
                taken[i] = true;
                placed[k] = p;
                mark(p, 1);
                if (place(k + 1)) return true;
                mark(p, 0);
                taken[i] = false;
                continue;
            }
            Placed& parent = placed[static_cast<std::size_t>(step.parent)];
            std::vector<std::size_t> order(parent.used.size());
            for (std::size_t q = 0; q < order.size(); ++q) order[q] = q;
            for (std::size_t q = order.size(); q > 1; --q) std::swap(order[q - 1], order[rng.below(static_cast<int>(q))]);
            // The designers' openings first, then the doors cut in walls.
            std::stable_partition(order.begin(), order.end(),
                                  [&](std::size_t q) { return !parent.piece->openings[q].cut; });
            std::vector<std::size_t> child_order(piece.openings.size());
            for (std::size_t q = 0; q < child_order.size(); ++q) child_order[q] = q;
            std::stable_partition(child_order.begin(), child_order.end(),
                                  [&](std::size_t q) { return !piece.openings[q].cut; });
            for (const std::size_t po : order) {
                if (parent.used[po] || !usable(parent.piece->openings[po])) continue;
                const Opening a = parent.opening(po);
                // A card door's reader goes on the face of the wall the camera
                // sees (south, east): the parent must lie south or east of it.
                if (step.locked && a.side != kNorth && a.side != kWest) continue;
                for (const std::size_t co : child_order) {
                    const Opening& b = piece.openings[co];
                    if (!usable(b) || b.side != opposite(a.side)) continue;
                    Joint j;
                    j.parent = step.parent;
                    j.child = static_cast<int>(k);
                    j.side = a.side;
                    j.line = a.side == kEast || a.side == kSouth ? a.edge : a.edge - kUnitW;
                    // The child's border on the far side of the wall, its
                    // opening facing the parent's (past a lift corridor and
                    // its own wall line, upstairs).
                    const bool lift = mode == 0;
                    // Upstairs north or west of its parent: the raised landing
                    // behind the corridor's lower part, not between it and the
                    // camera (seed 2: the player at the lift's foot hidden).
                    if (lift && a.side != kNorth && a.side != kWest) continue;
                    const std::int32_t extra = lift ? kLiftCorridor + kUnitW : 0;
                    const std::int32_t far =
                        a.side == kEast || a.side == kSouth ? a.edge + kUnitW + extra : a.edge - kUnitW - extra;
                    const std::int32_t along = (a.centre() - b.centre()) / kCell * kCell;
                    if (a.side == kEast || a.side == kWest) p.dx = far - b.edge, p.dy = along;
                    else p.dx = along, p.dy = far - b.edge;
                    // Both openings take the door (96 units); a lift
                    // corridor, 256 wide, is closed at its ends by the
                    // wall lines, across the openings.
                    const std::int32_t lo = std::max(a.from, b.from + along), hi = std::min(a.to, b.to + along);
                    if (hi - lo < 96) continue;
                    j.centre = std::clamp((lo + hi) / 2 / kCell * kCell, lo + 48, hi - 48);
                    j.from = std::min(a.from, b.from + along);
                    j.to = std::max(a.to, b.to + along);
                    j.corridor = 0;
                    if (lift) {
                        j.corridor = kLiftCorridor;
                        j.from = std::min(a.from, j.centre - 128);
                        j.to = std::max(a.to, j.centre + 128);
                        j.cfrom = std::min(b.from + along, j.centre - 128);
                        j.cto = std::max(b.to + along, j.centre + 128);
                    }
                    const Rect box = p.box();
                    if (box.x0 < kMapMin || box.y0 < kMapMin || box.x1 > kMapMax || box.y1 > kMapMax) continue;
                    // (Upstairs, clear of the others by 5 cells: what is
                    // raised with it is what lies within 2.)
                    if (!fits(p, lift ? 5 : 1) || (lift && !corridor_free(j))) continue;
                    p.used.assign(piece.openings.size(), false);
                    p.used[co] = true;
                    p.in = static_cast<int>(co);
                    parent.used[po] = true;
                    taken[i] = true;
                    placed[k] = p;
                    joints[k] = j;
                    mark(p, 1);
                    if (lift) mark_corridor(j, 1);
                    if (place(k + 1)) return true;
                    if (lift) mark_corridor(j, 0);
                    mark(p, 0);
                    taken[i] = false;
                    parent.used[po] = false;
                }
            }
        }
        }
        return false;
    };
    bool laid = !library.empty() && place(0);
    if (!laid && !library.empty()) {
        // Without the rooms at rest.
        resting.assign(library.size(), false);
        tries = 0;
        deepest = 0;
        laid = place(0);
    }
    if (!laid && !maps_b.empty()) {
        // With one look: the second's rooms left out.
        for (std::size_t i = 0; i < library.size(); ++i) {
            if (library_area[i]) taken[i] = true;
        }
        std::fill(step_area.begin(), step_area.end(), 0);
        tries = 0;
        deepest = 0;
        laid = place(0);
        if (laid) r.notes.push_back("  one look: the steps could not be laid out with the second");
    }
    const bool two_looks = laid && std::find(step_area.begin(), step_area.end(), 1) != step_area.end();
    if (!laid) {
        int suitable = 0;
        if (deepest < n) {
            const int needed = children[deepest] + (steps[deepest].parent >= 0 ? 1 : 0);
            for (const RoomPiece& piece : library) suitable += suits(piece, steps[deepest].purpose, needed) >= 0;
        }
        r.notes.push_back("the mission's rooms cannot be laid out from map " + std::to_string(options.source_map) +
                          ": no room for step " + std::to_string(deepest) + " (" +
                          purpose_name(steps[std::min(deepest, n - 1)].purpose) + ", " + std::to_string(suitable) +
                          " rooms suit it)");
        return r;
    }

    // The look of the walls added (joints, openings walled up): the biome whose
    // pieces the rooms use most.
    std::map<std::uint16_t, int> uses;
    for (const Placed& p : placed) {
        for (const LevelItem& i : p.piece->items) ++uses[i.shape];
    }
    int best = 0, best_score = -1;
    for (std::size_t b = 0; b < data.biomes.size(); ++b) {
        const Biome& biome = data.biomes[b];
        int score = 0;
        for (const Piece& f : biome.floor_variants) score += uses[f.shape];
        for (const auto& side : biome.walls) {
            for (const auto& axis : side) {
                for (const Piece& w : axis) score += w.valid() ? uses[w.shape] : 0;
            }
        }
        if (score > best_score) best_score = score, best = static_cast<int>(b);
    }
    r.biome = best;
    const Biome& biome = data.biomes[static_cast<std::size_t>(best)];
    // The second look's walls, from its own rooms (the walls added in the
    // rooms of each area, and at their joints, are their area's).
    int best_b = best;
    if (two_looks) {
        std::map<std::uint16_t, int> uses_b;
        for (std::size_t k = 0; k < n; ++k) {
            if (!step_area[k]) continue;
            for (const LevelItem& i : placed[k].piece->items) ++uses_b[i.shape];
        }
        int best_b_score = -1;
        for (std::size_t b = 0; b < data.biomes.size(); ++b) {
            const Biome& bb = data.biomes[b];
            int score = 0;
            for (const Piece& f : bb.floor_variants) score += uses_b[f.shape];
            for (const auto& side : bb.walls) {
                for (const auto& axis : side) {
                    for (const Piece& w : axis) score += w.valid() ? uses_b[w.shape] : 0;
                }
            }
            if (score > best_b_score) best_b_score = score, best_b = static_cast<int>(b);
        }
    }
    auto biome_of = [&](std::size_t k) -> const Biome& {
        return data.biomes[static_cast<std::size_t>(step_area[k] ? best_b : best)];
    };

    // The locks (docs/GENERATEUR.md, "Locks"): each locked step's kind,
    // drawn, as milestone 2 builds them: a card door, a keypad door whose
    // code a monitor of the key room shows (one the designers put on a
    // desk there), a door that a wall panel of the key room opens, an
    // energy wall that a switch of the key room cuts. A panel, switch or
    // monitor must lie within TRIGGER's reach of the barrier, and the key
    // room must have the wall or the monitor for it: else a panel, else a
    // card.
    std::vector<LockKind> lock_kind(n, LockKind::kCardDoor);
    std::vector<int> key_room_of(n, -1);
    for (std::size_t k = 0; k < n; ++k) {
        if (!steps[k].locked) continue;
        int key = steps[k].key;
        for (std::size_t q = 0; q < n && key < 0; ++q) {
            if (steps[q].purpose == Purpose::kKeyRoom) key = static_cast<int>(q);
        }
        key_room_of[k] = key;
        constexpr LockKind kKinds[] = {LockKind::kCardDoor, LockKind::kKeypadDoor, LockKind::kPanelDoor,
                                       LockKind::kSwitchWall};
        lock_kind[k] = kKinds[rng.below(4)];
    }
    // A locked step's barrier: the door's far corner in its joint.
    auto barrier_at = [&](std::size_t k) {
        const Joint& j = joints[k];
        return j.along_x() ? Spot{j.centre + 47, j.line + kUnitW - 1, 0} : Spot{j.line + kUnitW - 1, j.centre + 47, 0};
    };
    auto in_reach = [](const Spot& a, const Spot& b) {
        return std::abs(a.x - b.x) <= kTriggerReach && std::abs(a.y - b.y) <= kTriggerReach;
    };
    // By locked step: its switch, panel or monitor (level coordinates), and
    // where the player stands to use it.
    struct Control {
        LevelItem item;
        Spot front;
        std::uint32_t monitor = 0;  // a keypad door: the uid of the monitor that shows its code
        int room = -1;              // a keypad door: the monitor's room
    };
    std::vector<std::optional<Control>> control(n);
    // By room: its designers' monitors, as copied (uid), where they stand and
    // where the player uses them.
    struct MonitorSpot {
        std::uint32_t uid;
        Spot at, front;
    };
    std::vector<std::vector<MonitorSpot>> monitors_of(n);

    // The rooms, their items moved, thinned out and relinked.
    int next_link = kFirstLink;
    // By room: where a valve can stand on a pipe block of its own (the
    // block, the player's spot in front of it), for the steam.
    std::vector<std::vector<std::pair<LevelItem, Spot>>> valve_spots(n);
    std::vector<std::uint8_t> alarm_link(n, 0);  // by room: the link of its cameras and the guards they call
    std::vector<std::pair<std::size_t, std::size_t>> room_items(n);  // by room: its items in level.items
    std::vector<std::set<decltype(LevelItem{}.uid)>> room_uids(n);    // by room: its items, as copied (they move)
    int next_card = options.first_card;
    int weapons_left = 4, loose_left_behind = 0;
    Level& level = r.level;
    for (std::size_t k = 0; k < n; ++k) {
        const Placed& p = placed[k];
        const RoomPiece& piece = *p.piece;
        const MissionStep& step = steps[k];
        Room room;
        room.x0 = p.box().x0, room.y0 = p.box().y0, room.x1 = p.box().x1, room.y1 = p.box().y1;
        room.z = 0;
        room.depth = step.parent < 0 ? 0 : r.rooms[static_cast<std::size_t>(step.parent)].depth + 1;
        room.source = {piece.x0, piece.y0, piece.z};
        r.rooms.push_back(room);

        // Doors in the openings go (a corridor's own door replaces them, or
        // a wall); the openings left are walled up.
        auto in_opening = [&](const LevelItem& i) {
            const ShapeInfo* s = i.shape < data.shapes.size() ? &data.shapes[i.shape] : nullptr;
            const std::int32_t cx = i.x - (s ? s->footpad_x * 8 : 0), cy = i.y - (s ? s->footpad_y * 8 : 0);
            for (std::size_t q = 0; q < piece.openings.size(); ++q) {
                const Opening& o = piece.openings[q];
                if (o.cut && !p.used[q]) continue;
                const bool along_x = o.side == kNorth || o.side == kSouth;
                const std::int32_t a = along_x ? cx : cy, d = along_x ? cy : cx;
                if (a >= o.from - 32 && a < o.to + 32 && std::abs(d - o.edge) <= 64) return true;
            }
            return false;
        };
        // A door cut in a wall: its wall piece goes, with what hangs on it
        // (the joint makes the wall whole again round its door).
        auto in_cut = [&](const LevelItem& i) {
            const ShapeInfo* s = i.shape < data.shapes.size() ? &data.shapes[i.shape] : nullptr;
            if (!s) return false;
            int axis = 0, length = 0;
            const bool wall = wall_kind(*s, axis, length);
            const bool thin = s->footpad_x <= 1 || s->footpad_y <= 1;
            // What stands flat against it: a sign, a panel, a fake lift door.
            const bool hung = thin && !wall && !is_floor_tile(*s) && s->footpad_z > 0;
            if (!wall && !hung) return false;
            const std::int32_t x0 = i.x - std::max(1, int{s->footpad_x}) * kCell + 1, y0 = i.y - std::max(1, int{s->footpad_y}) * kCell + 1;
            for (std::size_t q = 0; q < piece.openings.size(); ++q) {
                const Opening& o = piece.openings[q];
                if (!o.cut || !p.used[q]) continue;
                const bool along_x = o.side == kNorth || o.side == kSouth;
                if (wall && (axis == kAlongX) != along_x) continue;
                const std::int32_t a0 = along_x ? x0 : y0, a1 = along_x ? i.x : i.y;
                const std::int32_t c0 = along_x ? y0 : x0, c1 = along_x ? i.y : i.x;
                if (a1 < o.from || a0 >= o.to) continue;
                // The wall's cell, and the room's first cell for what hangs on it.
                const bool far = o.side == kNorth || o.side == kWest;
                const std::int32_t l0 = far ? o.edge - kCell : o.edge - (hung ? kCell : 0);
                const std::int32_t l1 = far ? o.edge + (hung ? kCell : 0) - 1 : o.edge + kCell - 1;
                if (c1 >= l0 && c0 <= l1) return true;
            }
            return false;
        };
        // The guard posts kept: MONSTER places and their kinds.
        std::vector<const LevelItem*> places;
        for (const LevelItem& i : piece.items) {
            if (i.shape == kShapeMonster && i.frame == 0) places.push_back(&i);
        }
        for (std::size_t a = places.size(); a > 1; --a) std::swap(places[a - 1], places[rng.below(static_cast<int>(a))]);
        if (static_cast<int>(places.size()) > step.max_guards) places.resize(static_cast<std::size_t>(step.max_guards));
        std::map<std::uint8_t, std::uint8_t> relink;  // old link -> new
        for (std::uint8_t l : piece.local_links) {
            if (next_link < 250) relink[l] = static_cast<std::uint8_t>(next_link++);
        }
        std::set<std::uint8_t> guard_links;
        for (const LevelItem* pl : places) guard_links.insert(pl->quality_low());
        std::set<std::uint8_t> door_links;  // doors kept inside the room, with their DOOREGG
        for (const LevelItem& i : piece.items) {
            if (is_door_shape(i.shape) && !in_opening(i) && i.quality_low()) {
                const bool egg = std::any_of(piece.items.begin(), piece.items.end(), [&](const LevelItem& e) {
                    return e.shape == kShapeTriggerEgg && e.quality == kDoorEggType && e.map_number == i.quality_low();
                });
                if (egg) door_links.insert(i.quality_low());
            }
        }
        std::map<std::uint8_t, std::uint8_t> door_relink;
        for (std::uint8_t l : door_links) door_relink[l] = static_cast<std::uint8_t>(next_link++);
        auto is_camera = [&](const LevelItem& i) {
            const std::string cls = name(i.shape);
            return starts(cls, "CAMERANS") || starts(cls, "CAMERAEW") || starts(cls, "CAMERACO");
        };
        // The room's alarm, when it has a camera: the camera equips the
        // room's alarm box (the alert: the map's alarm lights and sound; the
        // player can switch it off at the box), which equips the guards'
        // places; with no box, the camera equips them itself. One link.
        // (Not where the player comes in: the alarm would ring at once, the
        // doors shut before the first step.)
        const bool arrival = step.purpose == Purpose::kArrival;
        const bool has_camera = !arrival && std::any_of(piece.items.begin(), piece.items.end(), is_camera);
        const bool has_box = has_camera && std::any_of(piece.items.begin(), piece.items.end(), [&](const LevelItem& i) {
                                 return i.shape == kShapeAlarmBox && !in_cut(i);
                             });
        if (has_camera && next_link < 250) alarm_link[k] = static_cast<std::uint8_t>(next_link++);
        // The room's wall guns, armed, and a wall panel in the room that
        // switches them off (docs/GENERATEUR.md, "Turrets"). A gun's mode is
        // its NPC number (WALLGUN): 6 is off, as most stand on the original
        // maps until a trigger egg on the way in equips them with their
        // mode (TRIGGER passes its quality high). Here a gun has that mode
        // from the start, and fires once in the fast area; the panel
        // equips it with mode 6. Guns of one shape (a panel acts on one);
        // not where the player comes in, nor with no wall for the panel.
        std::uint16_t gun_shape = 0;
        auto live_gun = [&](const LevelItem& i) {
            return is_wall_gun(name(i.shape)) && i.quality_high() != 99 && i.quality_high() != 199 && !in_cut(i);
        };
        const bool may_arm = !arrival && !unarmed.count({piece.z, piece.x0, piece.y0});
        for (const LevelItem& i : piece.items) {
            if (may_arm && live_gun(i)) {
                gun_shape = i.shape;
                break;
            }
        }
        // The mode the designers' triggers equip it with (else its own, or 2).
        auto armed_mode = [&](const LevelItem& gun) -> std::uint8_t {
            std::map<int, int> votes;
            if (gun.quality_low() && piece.map >= 0 && piece.map < static_cast<int>(data.maps.size())) {
                for (const LevelItem& t : data.maps[static_cast<std::size_t>(piece.map)].items) {
                    if (trigger_target(t) != gun.shape || (t.map_number & 0x1F) != kTriggerEquip ||
                        t.quality_low() != gun.quality_low()) {
                        continue;
                    }
                    const int m = t.quality_high();
                    if (m != 6 && (m < 90 || m > 99)) ++votes[m];
                }
            }
            int best = -1, most = 0;
            for (const auto& [m, v] : votes) {
                if (v > most) most = v, best = m;
            }
            if (best >= 0) return static_cast<std::uint8_t>(best);
            return gun.npc_number != 6 ? gun.npc_number : std::uint8_t{2};
        };
        std::uint8_t gun_link = 0;
        LevelItem panel;
        Spot panel_front;
        // Spots on the middle of a straight wall piece of the room's north
        // wall (along x) or west wall, the faces the camera sees, for what
        // hangs on it or stands against it `depth` cells deep and `half`
        // cells to each side of the middle: the wall's cells out of the
        // room, the room walkable 3 cells deep in front of the thing, and
        // nothing else hanging or standing there (`make` gives the thing at
        // the wall's far corner, along_x, the middle's far edge).
        auto floor_cell = [](std::int32_t v) { return v >= 0 ? v / kCell : -((-v + kCell - 1) / kCell); };
        auto inside = [&](int row, int col) {
            return row >= 0 && col >= 0 && row < piece.rows && col < piece.cols &&
                   piece.outline[static_cast<std::size_t>(row * piece.cols + col)];
        };
        auto walkable_cell = [&](int row, int col) { return piece.cell(piece.x0 + col * kCell, piece.y0 + row * kCell); };
        // The player's box (48 units, its far corner at `f`, in the piece's
        // units) wholly on walkable cells: a panel between two crates, its two
        // cells clear in front of it, could not be walked to (seed 24).
        auto player_fits_at = [&](const Spot& f) {
            for (int a = 0; a < 4; ++a) {
                for (int b = 0; b < 4; ++b) {
                    if (!piece.cell(f.x - 47 + std::min(a * kCell, 47), f.y - 47 + std::min(b * kCell, 47))) return false;
                }
            }
            return true;
        };
        auto wall_spots = [&](int half, int depth, std::int32_t above, auto make) {
            std::vector<std::pair<LevelItem, Spot>> found;
            for (const LevelItem& w : piece.items) {
                const ShapeInfo* s = w.shape < data.shapes.size() ? &data.shapes[w.shape] : nullptr;
                int axis = 0, length = 0;
                if (!s || !wall_kind(*s, axis, length) || s->footpad_z * 8 < 64 || w.z < piece.z - 8 ||
                    w.z > piece.z + 8 || in_cut(w) || in_opening(w)) {
                    continue;
                }
                const bool along_x = axis == kAlongX;
                const int c1 = floor_cell(w.x - piece.x0), r1 = floor_cell(w.y - piece.y0);
                const int c0 = c1 - s->footpad_x + 1, r0 = r1 - s->footpad_y + 1;
                const int mid = along_x ? (c0 + c1 + 1) / 2 : (r0 + r1 + 1) / 2;  // cells mid - half .. mid + half - 1
                if (half > 1 && (mid - half < (along_x ? c0 : r0) || mid + half - 1 > (along_x ? c1 : r1))) continue;
                bool clear = true;
                for (int t = mid - half; t <= mid + half - 1 && clear; ++t) {
                    // The wall's cell out of the room, the room south (east) of it.
                    clear = along_x ? !inside(r1, t) : !inside(t, c1);
                    for (int d = 1; d <= depth + 3 && clear; ++d) {
                        clear = along_x ? walkable_cell(r1 + d, t) : walkable_cell(t, c1 + d);
                    }
                }
                // Seen: a near wall (east of a thing on the north wall, south
                // of one on the west wall), as high as the room, hides what
                // stands less than about 112 units behind it at its height:
                // the room goes on 8 cells past it.
                for (int d = half; d < half + 8 && clear; ++d) {
                    clear = along_x ? inside(r1 + 1, mid + d) : inside(mid + d, c1 + 1);
                }
                if (!clear) continue;
                const std::int32_t wall_far = along_x ? piece.y0 + (r1 + 1) * kCell - 1 : piece.x0 + (c1 + 1) * kCell - 1;
                const std::int32_t edge = (along_x ? piece.x0 : piece.y0) + (mid + half) * kCell - 1;
                const auto [thing, front] = make(along_x, wall_far, edge);
                const ShapeInfo& ts = data.shapes[thing.shape];
                const std::int32_t tx0 = thing.x - ts.footpad_x * kCell, ty0 = thing.y - ts.footpad_y * kCell;
                const std::int32_t tz0 = thing.z, tz1 = thing.z + ts.footpad_z * 8 + above;  // and room above it
                bool free = true;
                for (const LevelItem& o : piece.items) {
                    const ShapeInfo* os = o.shape < data.shapes.size() ? &data.shapes[o.shape] : nullptr;
                    if (!os || &o == &w || o.z + os->footpad_z * 8 <= piece.z + kStepDown) continue;
                    const std::int32_t ox0 = o.x - std::max(1, int{os->footpad_x}) * kCell;
                    const std::int32_t oy0 = o.y - std::max(1, int{os->footpad_y}) * kCell;
                    if (ox0 < thing.x && tx0 < o.x && oy0 < thing.y && ty0 < o.y && o.z < tz1 &&
                        tz0 < o.z + std::max(1, int{os->footpad_z}) * 8) {
                        free = false;
                        break;
                    }
                }
                // What stands on the floor (`above` > 0) must not hide behind
                // anything taller than it in front of it, toward the camera
                // (a wall of the room's own inside, a machine).
                for (const LevelItem& o : piece.items) {
                    if (!free || above == 0) break;
                    const ShapeInfo* os = o.shape < data.shapes.size() ? &data.shapes[o.shape] : nullptr;
                    if (!os || os->is(ShapeInfo::kEditor) || &o == &w || o.z + os->footpad_z * 8 <= tz1 - above + 16) continue;
                    const std::int32_t ox0 = o.x - os->footpad_x * kCell, oy0 = o.y - os->footpad_y * kCell;
                    free = !(ox0 < thing.x + 112 && tx0 < o.x && oy0 < thing.y + 112 && ty0 < o.y);
                }
                if (free) found.push_back({thing, front});
            }
            return found;
        };
        if (gun_shape && next_link < 250) {
            // The panel: on the wall, 16 units out from its line, 40 up.
            std::vector<std::pair<LevelItem, Spot>> spots =
                wall_spots(1, 0, 0, [&](bool along_x, std::int32_t wall_far, std::int32_t edge) {
                    const std::int32_t px = along_x ? edge : wall_far + 16, py = along_x ? wall_far + 16 : edge;
                    LevelItem pn = make_item(along_x ? kShapePanelNS : kShapePanelEW, 0, px, py, piece.z + 40);
                    const Spot front = along_x ? Spot{px + 8, py + 64, 0} : Spot{px + 64, py + 8, 0};
                    return std::pair{pn, front};
                });
            // Away from the guns (192 units at least) when the room allows it,
            // as the designers put them: the player crosses their fire.
            std::vector<std::pair<LevelItem, Spot>> away;
            for (const auto& sp : spots) {
                const bool far = std::all_of(piece.items.begin(), piece.items.end(), [&](const LevelItem& g) {
                    return g.shape != gun_shape || std::abs(g.x - sp.first.x) + std::abs(g.y - sp.first.y) >= 192;
                });
                if (far) away.push_back(sp);
            }
            if (!away.empty()) spots = std::move(away);
            std::erase_if(spots, [&](const auto& sp) { return !player_fits_at(sp.second); });
            if (!spots.empty()) {
                const auto& [pn, front] = spots[static_cast<std::size_t>(rng.below(static_cast<int>(spots.size())))];
                panel = pn;
                panel_front = front;
                gun_link = static_cast<std::uint8_t>(next_link++);
            }
        }
        // The designers' monitors of the room (MONITNS, MONITEW, on a desk)
        // where the player's box fits in front: its 4 x 4 cells walkable,
        // within 96 units of the monitor's footprint. A keypad door's code
        // may show on one (below, the keypads).
        std::map<const LevelItem*, std::size_t> monitor_index;  // src -> in monitors_of[k]
        for (const LevelItem& i : piece.items) {
            if ((i.shape != kShapeMonitorNS && i.shape != kShapeMonitorEW) || in_cut(i) || in_opening(i) ||
                i.z > piece.z + 64 || i.z < piece.z + 16 || i.frame > 1) {  // on a desk, not on the floor
                continue;
            }
            // (Not one of two at the same place, a screen on a screen: the
            // player would use the other.)
            const bool twin = std::any_of(piece.items.begin(), piece.items.end(), [&](const LevelItem& o) {
                return &o != &i && (o.shape == kShapeMonitorNS || o.shape == kShapeMonitorEW) && std::abs(o.x - i.x) < 64 &&
                       std::abs(o.y - i.y) < 64;
            });
            if (twin) continue;
            const ShapeInfo& ms = data.shapes[i.shape];
            const std::int32_t mx0 = i.x - ms.footpad_x * kCell, my0 = i.y - ms.footpad_y * kCell;
            const int mc = floor_cell((mx0 + i.x) / 2 - piece.x0), mr = floor_cell((my0 + i.y) / 2 - piece.y0);
            std::int64_t best_d = -1;
            Spot front;
            for (int row = mr - 8; row <= mr + 8; ++row) {
                for (int col = mc - 8; col <= mc + 8; ++col) {
                    bool fits_here = true;
                    for (int dr = -1; dr <= 2 && fits_here; ++dr) {
                        for (int dc = -1; dc <= 2 && fits_here; ++dc) fits_here = walkable_cell(row + dr, col + dc);
                    }
                    if (!fits_here) continue;
                    // The cell's middle, to the monitor's footprint.
                    const std::int32_t cx = piece.x0 + col * kCell + 8, cy = piece.y0 + row * kCell + 8;
                    const std::int32_t ddx = std::max({mx0 - cx, 0, cx - i.x}), ddy = std::max({my0 - cy, 0, cy - i.y});
                    const std::int64_t d = std::int64_t{ddx} * ddx + std::int64_t{ddy} * ddy;
                    if (d > 96 * 96 || std::abs(cx + 24 - i.x) > 112 || std::abs(cy + 24 - i.y) > 112) continue;
                    if (best_d < 0 || d < best_d) best_d = d, front = {cx + 24 + p.dx, cy + 24 + p.dy, 0};
                }
            }
            if (best_d < 0) continue;
            monitor_index[&i] = monitors_of[k].size();
            monitors_of[k].push_back({0, {i.x + p.dx, i.y + p.dy, i.z - piece.z}, front});
        }
        // The controls of the locks whose key lies in this room: a panel or a
        // switch on the room's north or west wall (the faces the camera
        // sees), 48 units up, away from the room's other controls; for a
        // keypad door, a panel in case no monitor shows its code.
        std::vector<Spot> controls_here;
        if (gun_link) controls_here.push_back({panel.x, panel.y, 0});
        for (std::size_t q = 0; q < n; ++q) {
            if (key_room_of[q] != static_cast<int>(k) || lock_kind[q] == LockKind::kCardDoor) continue;
            const Spot barrier = barrier_at(q);
            const bool wall_switch = lock_kind[q] == LockKind::kSwitchWall;
            std::vector<std::pair<LevelItem, Spot>> spots;
            for (const auto& sp : wall_spots(1, 0, 0, [&](bool along_x, std::int32_t wall_far, std::int32_t edge) {
                     const std::int32_t px = along_x ? edge : wall_far + 16, py = along_x ? wall_far + 16 : edge;
                     const std::uint16_t shape = wall_switch ? (along_x ? kShapeSwitchNS : kShapeSwitchEW)
                                                             : (along_x ? kShapePanelNS : kShapePanelEW);
                     LevelItem c = make_item(shape, 0, px, py, piece.z + 48);
                     const Spot front = along_x ? Spot{px + 8, py + 64, 0} : Spot{px + 64, py + 8, 0};
                     return std::pair{c, front};
                 })) {
                const Spot at{sp.first.x + p.dx, sp.first.y + p.dy, 0};
                if (!in_reach(at, barrier) || !player_fits_at(sp.second)) continue;
                const bool apart = std::all_of(controls_here.begin(), controls_here.end(), [&](const Spot& o) {
                    return std::abs(o.x - sp.first.x) + std::abs(o.y - sp.first.y) >= 128;
                });
                if (apart) spots.push_back(sp);
            }
            if (spots.empty()) {
                if (lock_kind[q] != LockKind::kKeypadDoor) lock_kind[q] = LockKind::kCardDoor;
                continue;
            }
            auto [item, front] = spots[static_cast<std::size_t>(rng.below(static_cast<int>(spots.size())))];
            controls_here.push_back({item.x, item.y, 0});
            item.x += p.dx;
            item.y += p.dy;
            item.z -= piece.z;
            front.x += p.dx;
            front.y += p.dy;
            control[q] = Control{item, front};
        }
        // Valve spots: a pipe block (64 x 64 x 32) against the north wall
        // (frame 2) or the west wall (frame 1), as the designers' lone
        // blocks stand, the valve on it (docs/GENERATEUR.md, "Steam").
        for (auto [block, front] : wall_spots(2, 4, 64, [&](bool along_x, std::int32_t wall_far, std::int32_t edge) {
                 const std::int32_t bx = along_x ? edge : wall_far + 64, by = along_x ? wall_far + 64 : edge;
                 LevelItem b = make_item(kShapePipeBlock, along_x ? 2 : 1, bx, by, piece.z);
                 const Spot f = along_x ? Spot{bx - 8, by + 48, 0} : Spot{bx + 48, by - 8, 0};
                 return std::pair{b, f};
             })) {
            const bool near_control = std::any_of(controls_here.begin(), controls_here.end(), [&](const Spot& c) {
                return std::abs(block.x - 32 - c.x) + std::abs(block.y - 32 - c.y) < 128;
            });
            if (near_control) continue;
            block.x += p.dx;
            block.y += p.dy;
            block.z -= piece.z;
            front.x += p.dx;
            front.y += p.dy;
            valve_spots[k].push_back({block, front});
        }
        room_items[k].first = level.items.size();
        for (const LevelItem& src : piece.items) {
            if (in_cut(src)) continue;
            LevelItem i = src;
            const std::string cls = name(i.shape);
            if (arrival && (is_camera(i) || i.shape == kShapeAlarmBox)) continue;
            if (is_wall_gun(cls)) {
                if (!gun_link || i.shape != gun_shape || !live_gun(i)) continue;
                i.npc_number = armed_mode(src);
                i.quality = static_cast<std::uint16_t>((i.quality & 0xFF00) | gun_link);
                r.turrets.push_back({static_cast<int>(k), {i.x + p.dx, i.y + p.dy, i.z - piece.z}, {}, {}, i.shape,
                                     gun_link});
            } else if (is_camera(i) || (i.shape == kShapeAlarmBox && has_box)) {
                if (!alarm_link[k]) continue;
                // Quality high as the designers set it: 1 for a camera that
                // rings a box, else 0 (TRIGGER reads it; with a camera's own,
                // 0x65 on one of map 1, it never acted).
                const bool calls_box = is_camera(i) && has_box;
                i.quality = static_cast<std::uint16_t>((calls_box ? 1 << 8 : 0) | alarm_link[k]);
                set_trigger_target(i, calls_box ? kShapeAlarmBox : kShapeMonster);
                i.map_number = static_cast<std::uint8_t>((i.map_number & 0xE0) | kTriggerEquip);
            } else if (i.shape == kShapeMonster) {
                // A kind goes with a kept place of its link within 64 units.
                const bool kept = std::any_of(places.begin(), places.end(), [&](const LevelItem* pl) {
                    return pl->quality_low() == i.quality_low() && std::abs(pl->x - i.x) <= 64 &&
                           std::abs(pl->y - i.y) <= 64;
                });
                if (!kept) continue;
                if (!relink.count(i.quality_low())) relink[i.quality_low()] = static_cast<std::uint8_t>(next_link++);
                i.quality = static_cast<std::uint16_t>((i.quality & 0xFF00) | relink[i.quality_low()]);
                if (i.frame == 0) i.map_number = static_cast<std::uint8_t>(i.map_number | 8);  // appears on approach
            } else if (is_door_shape(i.shape)) {
                if (in_opening(i) || !door_links.count(i.quality_low())) continue;
                i.quality = static_cast<std::uint16_t>((i.quality & 0xFF00) | door_relink[i.quality_low()]);
            } else if (i.shape == kShapeTriggerEgg) {
                if (i.quality != kDoorEggType || !door_links.count(i.map_number)) continue;
                i.map_number = door_relink[i.map_number];
            } else if (i.shape == kShapeTeleportEgg || i.shape == kShapeMonsterEgg || dropped_class(cls)) {
                continue;
            } else if ((scripted(i.shape) || i.shape == kShapeRelay || i.shape == kShapeMarker) && i.quality_low()) {
                // The TRIGGER relays and the markers of what a TRIGGER switched
                // off have no script, but a link all the same: kept with the
                // number they had, they answered a new link that drew it (on
                // seed 75, map 1's relay 0x22, an action 3 that switches
                // objects off, sat on the link of a camera's called guards).
                const auto it = relink.find(i.quality_low());
                if (it == relink.end()) continue;  // linked to something outside the room
                i.quality = static_cast<std::uint16_t>((i.quality & 0xFF00) | it->second);
            }
            i.uid = new_uid();
            i.x += p.dx;
            i.y += p.dy;
            i.z -= piece.z;
            if (i.z < 0) {
                // Below the storey (a map's z is one byte): its floors a few
                // units lower go to z 0, what stood lower down stays behind.
                const ShapeInfo* s = i.shape < data.shapes.size() ? &data.shapes[i.shape] : nullptr;
                if (!s || s->footpad_z != 0 || i.z < -kStepDown) continue;
                i.z = 0;
            }
            i.next = 0;
            if (const auto it = monitor_index.find(&src); it != monitor_index.end()) monitors_of[k][it->second].uid = i.uid;
            level.items.push_back(i);
        }
        // What lies loose for the player to take, within bounds (the
        // review: map 9's armoury put a dozen weapons and their clips on one
        // floor): 2 weapons (family 10), 3 ammunition (11) and 2 explosives
        // (12) a room, 4 weapons in the mission; the others stay on their map.
        {
            constexpr int kCaps[3] = {2, 3, 2};
            std::array<std::vector<std::size_t>, 3> loose;
            for (std::size_t q = room_items[k].first; q < level.items.size(); ++q) {
                const LevelItem& i = level.items[q];
                if (i.shape >= data.shapes.size()) continue;
                const int f = data.shapes[i.shape].family;
                if (f >= 10 && f <= 12) loose[static_cast<std::size_t>(f - 10)].push_back(q);
            }
            std::set<std::size_t> extra;
            for (std::size_t f = 0; f < 3; ++f) {
                auto& v = loose[f];
                for (std::size_t a = v.size(); a > 1; --a) std::swap(v[a - 1], v[static_cast<std::size_t>(rng.below(static_cast<int>(a)))]);
                const int cap = f == 0 ? std::min(kCaps[0], std::max(0, weapons_left)) : kCaps[f];
                for (std::size_t a = static_cast<std::size_t>(cap); a < v.size(); ++a) extra.insert(v[a]);
                if (f == 0) weapons_left -= std::min(static_cast<int>(v.size()), cap);
            }
            loose_left_behind += static_cast<int>(extra.size());
            for (auto it = extra.rbegin(); it != extra.rend(); ++it) {
                level.items.erase(level.items.begin() + static_cast<std::ptrdiff_t>(*it));
            }
        }
        if (gun_link) {
            // The panel: TRIGGER equips the guns of its link with its
            // quality high, mode 6 (off), every time it is used.
            set_trigger_target(panel, gun_shape);
            panel.map_number = static_cast<std::uint8_t>((panel.map_number & 0xE0) | kTriggerEquip);
            panel.quality = static_cast<std::uint16_t>(6 << 8 | gun_link);
            panel.x += p.dx;
            panel.y += p.dy;
            panel.z -= piece.z;
            panel_front.x += p.dx;
            panel_front.y += p.dy;
            level.items.push_back(panel);
            for (Turret& t : r.turrets) {
                if (t.link == gun_link) t.panel = {panel.x, panel.y, panel.z}, t.front = panel_front;
            }
        }
        // The room closed: along its border, every cell outside it that
        // nothing solid stands on (an opening to a room left behind, a side
        // open on the original map) gets a wall, but where a corridor comes in.
        {
            const int cols = piece.cols + 2, rows = piece.rows + 2;  // one cell round the room
            std::vector<std::uint8_t> solid(static_cast<std::size_t>(cols * rows));
            for (const LevelItem& i : level.items) {
                if (i.shape >= data.shapes.size()) continue;
                const ShapeInfo& s = data.shapes[i.shape];
                if (!s.is(ShapeInfo::kSolid) || s.footpad_z * 8 < 16 || i.z >= 48) continue;
                const int c1 = (i.x - p.dx - piece.x0) / kCell + 1, r1 = (i.y - p.dy - piece.y0) / kCell + 1;
                for (int rr = std::max(0, r1 - s.footpad_y + 1); rr <= std::min(rows - 1, r1); ++rr) {
                    for (int cc = std::max(0, c1 - s.footpad_x + 1); cc <= std::min(cols - 1, c1); ++cc) {
                        solid[static_cast<std::size_t>(rr * cols + cc)] = 1;
                    }
                }
            }
            // Its outline (pieces.hpp): a dent narrower than a doorway is
            // walled straight across its mouth, not round its sides.
            auto in_room = [&](int rr, int cc) {
                return rr >= 0 && cc >= 0 && rr < piece.rows && cc < piece.cols &&
                       piece.outline[static_cast<std::size_t>(rr * piece.cols + cc)];
            };
            const int dr[4] = {-1, 0, 1, 0}, dc[4] = {0, 1, 0, -1};  // N E S W
            for (int d = 0; d < 4; ++d) {
                const bool along_x = d == kNorth || d == kSouth;
                // Runs of open border cells, by border line.
                std::map<int, std::vector<std::pair<int, int>>> runs;  // line -> [from, to) in cells
                for (int rr = 0; rr < piece.rows; ++rr) {
                    for (int cc = 0; cc < piece.cols; ++cc) {
                        if (!in_room(rr, cc) || in_room(rr + dr[d], cc + dc[d])) continue;
                        const int orr = rr + dr[d] + 1, occ = cc + dc[d] + 1;  // the cell outside, in `solid`
                        if (solid[static_cast<std::size_t>(orr * cols + occ)]) continue;
                        // Its outer border only: furniture within the room
                        // has the room again past it.
                        bool within = false;
                        for (int m = 2; m <= 8 && !within; ++m) within = in_room(rr + dr[d] * m, cc + dc[d] * m);
                        if (within) continue;
                        // A corridor's opening stays open.
                        const std::int32_t along = along_x ? piece.x0 + cc * kCell : piece.y0 + rr * kCell;
                        const std::int32_t edge = (d == kNorth) ? piece.y0 + rr * kCell
                                                  : (d == kSouth) ? piece.y0 + (rr + 1) * kCell
                                                  : (d == kWest) ? piece.x0 + cc * kCell
                                                                 : piece.x0 + (cc + 1) * kCell;
                        bool corridor = false;
                        for (std::size_t o = 0; o < piece.openings.size(); ++o) {
                            const Opening& op = piece.openings[o];
                            if (p.used[o] && op.side == d && op.edge == edge && along >= op.from && along < op.to) {
                                corridor = true;
                            }
                        }
                        if (corridor) continue;
                        const int line = along_x ? rr : cc, at = along_x ? cc : rr;
                        auto& v = runs[line];
                        if (!v.empty() && v.back().second == at) v.back().second = at + 1;
                        else v.push_back({at, at + 1});
                    }
                }
                for (const auto& [line, spans] : runs) {
                    const int side = kBack;  // a wall seen from the room beyond, never the black frame of a facade
                    std::int32_t fixed = 0;
                    if (d == kNorth) fixed = piece.y0 + p.dy + line * kCell - 1;
                    if (d == kSouth) fixed = piece.y0 + p.dy + (line + 1) * kCell + kUnitW - 1;
                    if (d == kWest) fixed = piece.x0 + p.dx + line * kCell - 1;
                    if (d == kEast) fixed = piece.x0 + p.dx + (line + 1) * kCell + kUnitW - 1;
                    const std::int32_t base = along_x ? piece.x0 + p.dx : piece.y0 + p.dy;
                    for (const auto& [from, to] : spans) {
                        wall_run(level, biome_of(k), side, along_x ? kAlongX : kAlongY, fixed, base + from * kCell,
                                 base + to * kCell, 0);
                    }
                }
            }
        }
        room_items[k].second = level.items.size();
        for (std::size_t q = room_items[k].first; q < room_items[k].second; ++q) room_uids[k].insert(level.items[q].uid);
    }
    // A wall of the next room on the original map, laid on the line of the
    // room's own wall and running on past its corner: within the room the
    // walls of that line hide it, its end stands in the void (seed 101 from
    // map 15: a 256 wall on the line of the room's north wall, 48 units past
    // its corner post; the wall of that line there was the south wall of the
    // room placed north of it). It goes when other walls of its line, the
    // room's or a neighbour's, cover all of it that lies within the room.
    // A wall of the room's own that runs on into the void (no room there),
    // a stub past the room's corner (seed 2: a 64 wall, 32 units past the
    // east wall; seed 1: a 32 piece of the south wall wholly past the
    // corner): the biome's walls in its place within the room, and a post
    // in the corner cell. (Black walls stay: in the void they do not show.
    // Walls that run on into another room stay: walls between two rooms.)
    std::string overhang_note;
    {
        struct Wall {
            bool wall = false;
            std::int32_t x = 0, y = 0, z = 0, fx = 0, fy = 0;  // far corner, footprint in cells
        };
        std::vector<Wall> walls(level.items.size());
        for (std::size_t q = 0; q < walls.size(); ++q) {
            const LevelItem& i = level.items[q];
            const ShapeInfo* sh = i.shape < data.shapes.size() ? &data.shapes[i.shape] : nullptr;
            int axis = 0, length = 0;
            if (sh && wall_kind(*sh, axis, length)) walls[q] = {true, i.x, i.y, i.z, sh->footpad_x, sh->footpad_y};
        }
        // Along its line: its first and last unit, and its room's.
        struct Run {
            bool along_x;
            std::int32_t a0, a1, b0, b1;
        };
        auto run_of = [&](const Wall& w, const Rect& box) {
            const bool along_x = w.fy == 1;
            const std::int32_t a1 = along_x ? w.x : w.y, a0 = a1 - (along_x ? w.fx : w.fy) * kCell + 1;
            return Run{along_x, a0, a1, along_x ? box.x0 : box.y0, along_x ? box.x1 : box.y1};
        };
        // A cell of room k's outline at (x, y).
        auto outline_cell = [&](std::size_t k, std::int32_t x, std::int32_t y) {
            const RoomPiece& p = *placed[k].piece;
            x -= placed[k].dx + p.x0;
            y -= placed[k].dy + p.y0;
            if (x < 0 || y < 0) return false;
            const std::int32_t col = x / kCell, row = y / kCell;
            return col < p.cols && row < p.rows && p.outline[static_cast<std::size_t>(row * p.cols + col)] != 0;
        };
        // The room along the wall: the run of its outline beside the wall's
        // line (its cell or the next across) that the wall meets, not its
        // bounding box: a wall of an L's long side that runs on along the
        // empty corner stands past the room (seed 202, the arrival from map
        // 1: the west wall ran 80 units past the black south wall, a lit
        // strip hanging into the void).
        auto extent_of = [&](std::size_t k, const Wall& w, const Rect& box) {
            Run span = run_of(w, box);
            const std::int32_t line = span.along_x ? w.y : w.x;
            auto inside = [&](std::int32_t c) {
                for (const std::int32_t d : {0, -kCell, kCell}) {
                    if (outline_cell(k, span.along_x ? c : line + d, span.along_x ? line + d : c)) return true;
                }
                return false;
            };
            std::int32_t seed = span.a0;
            while (seed <= span.a1 && !inside(seed)) seed += kCell;
            if (seed > span.a1) return span;
            std::int32_t b0 = seed, b1 = seed;
            while (b0 - kCell >= span.b0 && inside(b0 - kCell)) b0 -= kCell;
            while (b1 + kCell < span.b1 && inside(b1 + kCell)) b1 += kCell;
            // From cell starts back to the box's units.
            span.b0 = std::max(span.b0, b0 - ((b0 - span.b0) % kCell + kCell) % kCell);
            span.b1 = std::min(span.b1, b1 + kCell - ((b1 - span.b0) % kCell + kCell) % kCell);
            return span;
        };
        // Those that run on past their room (give or take a wall), which
        // cover nothing.
        std::vector<std::uint8_t> over(walls.size());
        for (std::size_t k = 0; k < n; ++k) {
            const Rect box = placed[k].box();
            for (std::size_t q = room_items[k].first; q < room_items[k].second; ++q) {
                if (!walls[q].wall || (walls[q].fx == 1 && walls[q].fy == 1)) continue;
                const Run span = extent_of(k, walls[q], box);
                over[q] = span.a0 < span.b0 - kCell || span.a1 >= span.b1 + kCell;
            }
        }
        std::vector<std::uint8_t> gone(walls.size());
        std::vector<LevelItem> shortened;  // where a wall goes, the biome's within the room
        int covered_count = 0, short_count = 0;
        for (std::size_t k = 0; k < n; ++k) {
            const Rect box = placed[k].box();
            for (std::size_t q = room_items[k].first; q < room_items[k].second; ++q) {
                if (!over[q]) continue;
                const Wall& w = walls[q];
                const Run span = extent_of(k, w, box);
                bool covered = span.a0 < span.b1 && span.a1 >= span.b0;
                for (std::int32_t c = std::max(span.a0, span.b0); c < std::min(span.a1 + 1, span.b1) && covered; c += kCell) {
                    bool by_other = false;
                    for (std::size_t o = 0; o < walls.size() && !by_other; ++o) {
                        const Wall& t = walls[o];
                        if (o == q || !t.wall || over[o] || std::abs(t.z - w.z) > 8) continue;
                        if ((span.along_x ? t.fy : t.fx) != 1 || std::abs(span.along_x ? t.y - w.y : t.x - w.x) >= kCell) continue;
                        const std::int32_t t1 = span.along_x ? t.x : t.y, t0 = t1 - (span.along_x ? t.fx : t.fy) * kCell + 1;
                        by_other = c >= t0 && c <= t1;
                    }
                    covered = by_other;
                }
                if (covered) {
                    gone[q] = 1;
                    ++covered_count;
                    continue;
                }
                const LevelItem& item = level.items[q];
                if (data.black_wall_frames.count({item.shape, item.frame})) continue;
                // Its end(s) past the room and its wall: in no other room.
                bool in_void = false;
                for (std::int32_t c = span.a0; c <= span.a1; c += kCell) {
                    if (c >= span.b0 - kCell && c < span.b1 + kCell) continue;
                    const std::int32_t cx = span.along_x ? c : w.x, cy = span.along_x ? w.y : c;
                    bool other = false;
                    for (std::size_t o = 0; o < n && !other; ++o) {
                        // Its outline within a cell, not its box: the end
                        // over another room's empty corner (an L) is in the
                        // void (seed 202: the extraction's south wall ran
                        // 64 units on over the climax's corner, a lit edge
                        // beside the black walls).
                        for (const std::int32_t ox : {-kCell, 0, kCell}) {
                            for (const std::int32_t oy : {-kCell, 0, kCell}) {
                                other = other || (o != k && outline_cell(o, cx + ox, cy + oy));
                            }
                        }
                    }
                    in_void = in_void || !other;
                }
                if (!in_void) continue;
                const std::int32_t lo = std::max(span.a0, span.b0 - kCell), hi = std::min(span.a1 + 1, span.b1 + kCell);
                const std::int32_t in0 = std::max(lo, span.b0), in1 = std::min(hi, span.b1);
                const int axis = span.along_x ? kAlongX : kAlongY;
                auto buildable = [&](std::int32_t from, std::int32_t to) {
                    return to >= from && (to - from) % kUnit == 0 && biome_of(k).can_build(kBack, axis, (to - from) / kUnit);
                };
                if (hi <= lo || !buildable(lo, in0) || !buildable(in0, std::max(in0, in1)) || !buildable(std::max(in0, in1), hi)) {
                    continue;
                }
                // The corner cells (the room's wall line across) apart: a
                // post there, which the near walls' pass makes black when it
                // faces the void, not the end of a wall seen edge on.
                // (None where a wall of the room across already stands.)
                Level run;
                const std::int32_t line = span.along_x ? w.y : w.x;
                auto held = [&](std::int32_t c) {
                    for (std::size_t o = 0; o < walls.size(); ++o) {
                        const Wall& t = walls[o];
                        if (o == q || !t.wall || gone[o] || std::abs(t.z - w.z) > 8) continue;
                        const std::int32_t cx = span.along_x ? c : line, cy = span.along_x ? line : c;
                        if (cx <= t.x && cx > t.x - t.fx * kCell && cy <= t.y && cy > t.y - t.fy * kCell) return true;
                    }
                    return false;
                };
                if (lo < in0 && !held(lo)) wall_run(run, biome_of(k), kBack, axis, line, lo, in0, w.z);
                if (in0 < in1) wall_run(run, biome_of(k), kBack, axis, line, in0, in1, w.z);
                const std::int32_t past = std::max(in0, in1);
                if (past < hi && !held(past)) wall_run(run, biome_of(k), kBack, axis, line, past, hi, w.z);
                shortened.insert(shortened.end(), run.items.begin(), run.items.end());
                gone[q] = 1;
                ++short_count;
            }
        }
        for (std::size_t q = walls.size(); q-- > 0;) {
            if (gone[q]) level.items.erase(level.items.begin() + static_cast<std::ptrdiff_t>(q));
        }
        level.items.insert(level.items.end(), shortened.begin(), shortened.end());
        if (covered_count || short_count) {
            overhang_note = ", walls past their room: " + std::to_string(covered_count) + " doubled, " +
                            std::to_string(short_count) + " shortened";
        }
    }
    // The keypad doors: their code on a designers' monitor of the key room,
    // else of a room on the way there from the arrival (the player passes it
    // before the door), within reach of the door; else a panel of the key
    // room opens the door, else its card.
    {
        std::set<std::uint32_t> shown;
        for (std::size_t q = 0; q < n; ++q) {
            if (lock_kind[q] != LockKind::kKeypadDoor) continue;
            std::vector<int> rooms{key_room_of[q]};
            for (int up = steps[q].parent; up >= 0; up = steps[static_cast<std::size_t>(up)].parent) rooms.push_back(up);
            bool found = false;
            for (int room : rooms) {
                std::vector<const MonitorSpot*> here;
                for (const MonitorSpot& m : monitors_of[static_cast<std::size_t>(room)]) {
                    if (m.uid && !shown.count(m.uid) && in_reach(m.at, barrier_at(q))) here.push_back(&m);
                }
                if (here.empty()) continue;
                const MonitorSpot& m = *here[static_cast<std::size_t>(rng.below(static_cast<int>(here.size())))];
                shown.insert(m.uid);
                Control c;
                c.monitor = m.uid;
                c.room = room;
                c.front = m.front;
                control[q] = c;
                key_room_of[q] = room;
                found = true;
                break;
            }
            if (!found) {
                lock_kind[q] = control[q] ? LockKind::kPanelDoor : LockKind::kCardDoor;
            }
        }
    }
    // Where the player comes into each room: 80 units inside the opening its
    // corridor reaches (a far corner, as the player's position).
    for (std::size_t k = 1; k < n; ++k) {
        const Placed& p = placed[k];
        if (p.in < 0) continue;
        const std::size_t o = static_cast<std::size_t>(p.in);
        const Opening op = p.opening(o);
        const std::int32_t across = op.centre() + 24;
        Spot& in = r.rooms[k].entrance;
        switch (op.side) {
            case kWest: in = {op.edge + 80 + 47, across, 0}; break;
            case kEast: in = {op.edge - 80, across, 0}; break;
            case kNorth: in = {across, op.edge + 80 + 47, 0}; break;
            default: in = {across, op.edge - 80, 0}; break;
        }
    }
    // The NPCs kept, where the designers put them. Fighters guard and
    // attack on seeing the player (activities 8, 5, 5), facing the way the
    // player comes in: the designers turned them to their room's original
    // doorway, set them to walk or to wait for an alarm. Workers keep their
    // own ways (they loiter, run, surrender). Other kinds (turrets, rare
    // robots) are left out for now.
    auto fighter = [](int type) {
        // Not 10 (THERMATR) nor the squads 16 (GUARDSQ) and 22 (EGRENADE):
        // alone, they never fire; nor the robot 13 (0x383, map 29's): at a
        // guard's post it never fires, even 160 units from the player.
        for (int t : {4, 8, 9, 11, 15, 17, 18, 19}) {
            if (type == t) return true;
        }
        return false;
    };
    auto worker = [](int type) {
        for (int t : {1, 2, 3, 5, 6, 7, 12}) {
            if (type == t) return true;
        }
        return false;
    };
    std::vector<std::uint8_t> unwanted;
    // A kind that two kept posts share (one link): the first NPC made
    // clears the link, the second post never makes its own (seed 28, map
    // 55's room: 3 guards of 4). Each post after the first gets a copy of
    // the kind on a link of its own.
    std::set<std::uint8_t> posted;
    std::set<const LevelItem*> kinds_used;
    std::deque<LevelItem> shared_kinds;  // (a deque: references stay)
    for (LevelItem& post : level.items) {
        if (post.shape != kShapeMonster || post.frame != 0) continue;
        // Its kind: the nearest of its link (a link may have kinds by other
        // posts: the first one found was another post's, seed 2).
        auto nearest_kind = [&](bool unused) {
            const LevelItem* nearest = nullptr;
            for (const LevelItem& k : level.items) {
                if (k.shape != kShapeMonster || k.frame != 1 || k.quality_low() != post.quality_low()) continue;
                if (unused && kinds_used.count(&k)) continue;  // another post's
                const auto d = std::max(std::abs(k.x - post.x), std::abs(k.y - post.y));
                if (!nearest || d < std::max(std::abs(nearest->x - post.x), std::abs(nearest->y - post.y))) nearest = &k;
            }
            return nearest;
        };
        const LevelItem* nearest = nearest_kind(true);
        const bool copy = !nearest;  // every kind of its link already another post's
        if (copy) nearest = nearest_kind(false);
        for (LevelItem& found : level.items) {
            if (&found != nearest) continue;
            LevelItem* kind_item = &found;
            if (!copy) kinds_used.insert(&found);
            if (!posted.insert(post.quality_low()).second && next_link < 250) {
                const auto own = static_cast<std::uint8_t>(next_link++);
                if (copy) {
                    shared_kinds.push_back(found);
                    kind_item = &shared_kinds.back();
                    kind_item->uid = new_uid();
                }
                kind_item->quality = static_cast<std::uint16_t>((kind_item->quality & 0xFF00) | own);
                post.quality = static_cast<std::uint16_t>((post.quality & 0xFF00) | own);
                posted.insert(own);
            }
            LevelItem& kind = *kind_item;
            Guard g;
            for (std::size_t k = 0; k < n; ++k) {
                const Rect b = placed[k].box();
                if (post.x >= b.x0 && post.x < b.x1 + 16 && post.y >= b.y0 && post.y < b.y1 + 16) {
                    g.room = static_cast<int>(k);
                }
            }
            MonsterPair m = read_monster_pair(post, kind);
            if (!fighter(m.npc_type)) {
                if (!worker(m.npc_type)) unwanted.push_back(post.quality_low());
                break;
            }
            const Spot in = entry(r, g.room);
            const std::int32_t dx = in.x - post.x, dy = in.y - post.y;
            const int sx = dx > std::abs(dy) / 2 ? 1 : dx < -std::abs(dy) / 2 ? -1 : 0;
            const int sy = dy > std::abs(dx) / 2 ? 1 : dy < -std::abs(dx) / 2 ? -1 : 0;
            constexpr int kDir[3][3] = {{7, 6, 5}, {0, 0, 4}, {1, 2, 3}};  // [sx + 1][sy + 1]
            m.direction = kDir[sx + 1][sy + 1];
            // Their own ways of fighting that work alone (5 attack, 10 the
            // elites' and enforcers'), from a guard's post. A squad's ways
            // (9, 11) wait for the rest of the squad: alone, the squad member
            // never fires, and attacks instead.
            auto combat = [](int a) { return a == 5 || a == 10; };
            m.activity[0] = 8;
            if (!combat(m.activity[1])) m.activity[1] = 5;
            if (!combat(m.activity[2])) m.activity[2] = m.activity[1];
            m.on_enter = true;
            write_monster_pair(post, kind, m);
            // The NPC is made where its kind lies: on the post, as the
            // generator's own pairs (a designer's kind 64 units off the post
            // put the guard there, seed 28).
            kind.x = post.x, kind.y = post.y, kind.z = post.z;
            g.place = {post.x, post.y, post.z};
            g.npc_type = m.npc_type;
            g.min_difficulty = m.min_difficulty;
            g.direction = m.direction;
            g.link = post.quality_low();
            r.guards.push_back(g);
            break;
        }
    }
    level.items.insert(level.items.end(), shared_kinds.begin(), shared_kinds.end());
    std::erase_if(level.items, [&](const LevelItem& i) {
        return i.shape == kShapeMonster &&
               std::find(unwanted.begin(), unwanted.end(), i.quality_low()) != unwanted.end();
    });
    // The joints: the wall line between the two openings, made whole where
    // neither room has a wall, with a door in it.
    // A wall line (`line`: its cells across) from `from` to `to`, but for
    // the door at `centre` and its cells that a wall already holds.
    auto wall_line = [&](int biome_room, bool along_x, std::int32_t line, std::int32_t from, std::int32_t to,
                         std::int32_t centre) {
        // The line's cells (16 units each) that a wall already holds.
        const int cells = (to - from) / kCell;
        std::vector<std::uint8_t> held(static_cast<std::size_t>(std::max(cells, 0)));
        for (const LevelItem& i : level.items) {
            if (i.shape >= data.shapes.size()) continue;
            const ShapeInfo& sh = data.shapes[i.shape];
            if (!sh.is(ShapeInfo::kSolid) || sh.footpad_z * 8 < 64 || i.z >= 48) continue;
            const std::int32_t a1 = along_x ? i.x : i.y, a0 = a1 - (along_x ? sh.footpad_x : sh.footpad_y) * kCell + 1;
            const std::int32_t c1 = along_x ? i.y : i.x, c0 = c1 - (along_x ? sh.footpad_y : sh.footpad_x) * kCell + 1;
            if (c1 < line || c0 >= line + kUnitW) continue;
            for (int q = 0; q < cells; ++q) {
                const std::int32_t at = from + q * kCell;
                if (at + kCell - 1 >= a0 && at <= a1) held[static_cast<std::size_t>(q)] = 1;
            }
        }
        std::vector<std::pair<std::int32_t, std::int32_t>> gaps{{centre - 48, centre + 48}};
        for (int q = 0; q < cells; ++q) {
            if (held[static_cast<std::size_t>(q)]) gaps.push_back({from + q * kCell, from + (q + 1) * kCell});
        }
        // Gaps merged, so that the runs between them are whole.
        std::sort(gaps.begin(), gaps.end());
        std::vector<std::pair<std::int32_t, std::int32_t>> merged;
        for (const auto& g : gaps) {
            if (!merged.empty() && g.first <= merged.back().second) merged.back().second = std::max(merged.back().second, g.second);
            else merged.push_back(g);
        }
        wall_run(level, biome_of(static_cast<std::size_t>(biome_room)), kBack, along_x ? kAlongX : kAlongY, line + kUnitW - 1, from, to, 0, merged);
    };
    // On the floor of the way through: a room's floor may stand a few
    // units higher (a raised floor), and the door opens up to its top
    // plus 88, over the player's head.
    auto door_floor = [&](bool along_x, std::int32_t line, std::int32_t centre) {
        std::int32_t floor_z = 0;
        for (const LevelItem& i : level.items) {
            if (i.shape >= data.shapes.size()) continue;
            const ShapeInfo& sh = data.shapes[i.shape];
            const std::int32_t top = i.z + sh.footpad_z * 8;
            if (!sh.is(ShapeInfo::kSolid) || sh.footpad_z > 2 || top <= 0 || top > 9) continue;
            const std::int32_t a1 = along_x ? i.x : i.y, a0 = a1 - (along_x ? sh.footpad_x : sh.footpad_y) * kCell + 1;
            const std::int32_t c1 = along_x ? i.y : i.x, c0 = c1 - (along_x ? sh.footpad_y : sh.footpad_x) * kCell + 1;
            if (a1 < centre - 48 || a0 >= centre + 48 || c1 < line - 3 * kCell || c0 >= line + 4 * kCell) continue;
            floor_z = std::max(floor_z, top);
        }
        return floor_z;
    };
    // An automatic door in a wall line, and the egg that opens it: its link.
    auto open_door = [&](bool along_x, std::int32_t line, std::int32_t centre, std::int32_t floor_z) {
        const std::int32_t door_x = along_x ? centre + 47 : line + kUnitW - 1;
        const std::int32_t door_y = along_x ? line + kUnitW - 1 : centre + 47;
        LevelItem door = make_item(along_x ? kShapeDoorN : kShapeDoorE, 0, door_x, door_y, floor_z);
        const auto l = static_cast<std::uint8_t>(next_link++);
        door.quality = l;
        level.items.push_back(door);
        LevelItem egg = make_item(kShapeTriggerEgg, 0, along_x ? door_x - 48 : door_x - kUnitW / 2,
                                  along_x ? door_y - kUnitW / 2 : door_y - 48, floor_z);
        egg.quality = kDoorEggType;
        egg.npc_number = kDoorEggZone;
        egg.map_number = l;
        level.items.push_back(egg);
        return l;
    };
    // Storeys: the lift corridor built flat (the passes that follow see a
    // room there), raised past its lift at the end with the room upstairs.
    struct Upstairs {
        int step = -1, link = -1;
        bool along_x = true, lower_lo = true;  // lower_lo: the lower part at the lower end of u (across the lines)
        std::int32_t u0 = 0, u1 = 0, bu = 0, c = 0;  // the corridor between its lines, the parts' boundary, v from c to c + 256
    };
    std::optional<Upstairs> upstairs;
    for (std::size_t k = 1; k < n; ++k) {
        const Joint& j = joints[k];
        const MissionStep& step = steps[k];
        Link link;
        link.a = j.parent;
        link.b = j.child;
        const bool along_x = j.along_x();
        if (j.corridor) {
            const std::int32_t line2 = j.child_line();
            wall_line(j.parent, along_x, j.line, j.from, j.to, j.centre);
            wall_line(j.child, along_x, line2, j.cfrom, j.cto, j.centre);
            link.door_a = open_door(along_x, j.line, j.centre, door_floor(along_x, j.line, j.centre));
            link.door_b = open_door(along_x, line2, j.centre, door_floor(along_x, line2, j.centre));
            Upstairs u;
            u.step = static_cast<int>(k);
            u.link = static_cast<int>(r.links.size());
            u.along_x = along_x;
            u.lower_lo = j.side == kEast || j.side == kSouth;
            u.u0 = std::min(j.line, line2) + kUnitW;
            u.u1 = std::max(j.line, line2);
            u.bu = u.lower_lo ? u.u0 + 256 : u.u1 - 256;
            u.c = j.centre - 128;
            // Its floor and side walls, each part on its own (no piece
            // across the boundary).
            const Biome& bio = biome_of(static_cast<std::size_t>(j.parent));
            const int axis_u = along_x ? kAlongY : kAlongX;
            for (std::int32_t at = u.u0; at < u.u1; at += 256) {
                level.items.push_back(make_item(bio.floor.shape, bio.floor.frame, along_x ? u.c + 255 : at + 255,
                                                along_x ? at + 255 : u.c + 255, 0));
            }
            for (const auto& [a, b] : {std::pair{u.u0, u.bu}, std::pair{u.bu, u.u1}}) {
                wall_run(level, bio, kBack, axis_u, u.c + kUnitW - 1, a, b, 0);
                wall_run(level, bio, kFront, axis_u, u.c + 255, a, b, 0);
            }
            upstairs = u;
            r.links.push_back(link);
            continue;
        }
        wall_line(j.parent, along_x, j.line, j.from, j.to, j.centre);
        // The door.
        const std::uint16_t door_shape = along_x ? kShapeDoorN : kShapeDoorE;
        const std::int32_t door_x = along_x ? j.centre + 47 : j.line + kUnitW - 1;
        const std::int32_t door_y = along_x ? j.line + kUnitW - 1 : j.centre + 47;
        const std::int32_t floor_z = door_floor(along_x, j.line, j.centre);
        LevelItem door = make_item(door_shape, 0, door_x, door_y, floor_z);
        if (!step.locked) {
            link.door_a = open_door(along_x, j.line, j.centre, floor_z);
        } else {
            Lock lock;
            lock.kind = lock_kind[k];
            if (lock.kind != LockKind::kCardDoor && !control[k]) lock.kind = LockKind::kCardDoor;
            if (lock.kind == LockKind::kKeypadDoor) {
                const bool kept = std::any_of(level.items.begin(), level.items.end(),
                                              [&](const LevelItem& i) { return i.uid == control[k]->monitor; });
                if (!kept) lock.kind = LockKind::kCardDoor;
            }
            lock.link = static_cast<int>(r.links.size());
            lock.room = j.child;
            lock.key_room = key_room_of[k];
            lock.barrier = {door_x, door_y, floor_z};
            // The users act through TRIGGER on the barrier's shape among the
            // items of their link, as on the original maps: turned off at the
            // first use (the door or wall becomes a marker), argument 3 for
            // a door, 1 for an energy wall.
            auto trigger = [&](LevelItem& user, std::uint16_t target, std::uint8_t arg) {
                set_trigger_target(user, target);
                user.map_number = static_cast<std::uint8_t>(user.map_number | kTriggerOff);
                user.quality = static_cast<std::uint16_t>(arg << 8 | lock.number);
            };
            // Beside the door, on the wall's face that the camera sees, in
            // the parent's room (south or east of the wall): a card reader, or
            // a keypad 48 up, as the designers set theirs.
            // Past the door's east (south) end, else its west (north) end,
            // where the parent's floor runs on 4 cells deep in front of it: past
            // the end of a door by a room's corner, it stood in the next wall
            // (seed 12: a keypad, its VALUEBOX tidied away as on no floor).
            auto beside_door = [&](std::int32_t past, std::int32_t z) {
                const Placed& pp = placed[static_cast<std::size_t>(j.parent)];
                auto clear = [&](std::int32_t far) {
                    for (std::int32_t a = far - 31; a <= far + kCell; a += kCell) {
                        for (int d = 0; d < 4; ++d) {
                            const std::int32_t across = j.line + kUnitW + 8 + d * kCell;
                            const std::int32_t x = along_x ? a : across, y = along_x ? across : a;
                            if (!pp.piece->cell(x - pp.dx, y - pp.dy)) return false;
                        }
                    }
                    return true;
                };
                const std::int32_t east = j.centre + 48 + past, west = j.centre - 34 - past;
                const std::int32_t at = clear(east) || !clear(west) ? east : west;
                return along_x ? Spot{at, j.line + 2 * kUnitW - 1, z + floor_z} : Spot{j.line + 2 * kUnitW - 1, at, z + floor_z};
            };
            if (lock.kind == LockKind::kCardDoor) {
                lock.number = static_cast<std::uint8_t>((next_card++ - 1) % 31 + 1);
                door.quality = lock.number;
                level.items.push_back(door);
                lock.barrier_shape = door_shape;
                lock.reader_shape = along_x ? kShapeCardNS : kShapeCardEW;
                lock.reader = beside_door(23, 40);
                LevelItem reader = make_item(lock.reader_shape, 0, lock.reader.x, lock.reader.y, lock.reader.z);
                trigger(reader, door_shape, 3);
                level.items.push_back(reader);
                lock.key_shape = kShapeKeycard;
            } else {
                lock.number = static_cast<std::uint8_t>(next_link++);
                LevelItem user = control[k]->item;
                lock.front = control[k]->front;
                // (By index: the pushes below move the items.)
                std::optional<std::size_t> monitor;
                for (std::size_t q = 0; q < level.items.size() && control[k]->monitor; ++q) {
                    if (level.items[q].uid == control[k]->monitor) monitor = q;
                }
                if (lock.kind == LockKind::kSwitchWall) {
                    lock.barrier_shape = along_x ? kShapeEwallNS : kShapeEwallEW;
                    LevelItem wall = make_item(lock.barrier_shape, 0, door_x, door_y, floor_z);
                    wall.quality = lock.number;
                    level.items.push_back(wall);
                    trigger(user, lock.barrier_shape, 1);
                } else {
                    lock.barrier_shape = door_shape;
                    door.quality = lock.number;
                    level.items.push_back(door);
                    if (lock.kind == LockKind::kPanelDoor) {
                        trigger(user, door_shape, 3);
                    } else {
                        // The keypad, its VALUEBOX (the code, drawn as the map
                        // loads) and the monitor that shows it.
                        lock.reader_shape = along_x ? kShapeKeypadNS : kShapeKeypadEW;
                        lock.reader = beside_door(32, 48);
                        LevelItem keypad = make_item(lock.reader_shape, 0, lock.reader.x, lock.reader.y, lock.reader.z);
                        trigger(keypad, door_shape, 3);
                        level.items.push_back(keypad);
                        lock.code_box = lock.reader;  // as the designers set it, at the keypad's height
                        LevelItem box = make_item(kShapeValueBox, 0, lock.code_box.x, lock.code_box.y, lock.code_box.z);
                        box.quality = lock.number;
                        level.items.push_back(box);
                        lock.message = kCodeMessages[rng.below(3)];
                        // The designers' monitor, its text now the code's (its
                        // map number 0: the message of its quality high).
                        LevelItem& m = level.items[*monitor];
                        m.quality = static_cast<std::uint16_t>(lock.message << 8 | lock.number);
                        m.npc_number = 0;
                        m.map_number = 0;
                        user = m;
                    }
                }
                lock.key_shape = user.shape;
                lock.key = {user.x, user.y, user.z};
                if (!monitor) level.items.push_back(user);
            }
            link.lock = static_cast<int>(r.locks.size());
            r.locks.push_back(lock);
        }
        r.links.push_back(link);
    }

    // Free spots of a room: cells with `clear` cells around them all in the
    // room, the one that `better` prefers.
    auto spot = [&](std::size_t k, int clear, auto better) {
        const Placed& p = placed[k];
        const RoomPiece& piece = *p.piece;
        Spot best_spot{-1, -1, 0};
        for (int row = clear; row < piece.rows - clear; ++row) {
            for (int col = clear; col < piece.cols - clear; ++col) {
                bool ok = true;
                for (int dr = -clear; dr <= clear && ok; ++dr) {
                    for (int dc = -clear; dc <= clear && ok; ++dc) {
                        ok = piece.cells[static_cast<std::size_t>((row + dr) * piece.cols + col + dc)];
                    }
                }
                if (!ok) continue;
                const Spot s{piece.x0 + p.dx + col * kCell + 8, piece.y0 + p.dy + row * kCell + 8, 0};
                if (best_spot.x < 0 || better(s, best_spot)) best_spot = s;
            }
        }
        if (best_spot.x < 0) {
            const Rect b = p.box();
            best_spot = {(b.x0 + b.x1) / 2, (b.y0 + b.y1) / 2, 0};
        }
        return best_spot;
    };
    auto centre_of = [&](std::size_t k) {
        const Rect b = placed[k].box();
        return Spot{(b.x0 + b.x1) / 2, (b.y0 + b.y1) / 2, 0};
    };
    auto dist2 = [](const Spot& a, const Spot& b) {
        const std::int64_t dx = a.x - b.x, dy = a.y - b.y;
        return dx * dx + dy * dy;
    };
    // How much of a thing lying on the floor with its far corner at (x, y)
    // is drawn over by what stands in front of it (issue #52: cards at the back
    // of a room, behind its near wall, were never found). The game draws a
    // point at screen (x - y) / 2, (x + y) / 4 - z (usecode units): a box
    // standing nearer the camera (south, east) covers what lies on the floor
    // up to four times its height behind it, along the screen's columns
    // (192 units behind a near wall 96 high). Every corner of the thing's
    // footprint widened by 8 units (its sprite is a little wider: a card
    // was seen half under the end of a counter), and its middle, must be
    // clear; it returns how many of those 5 points are covered.
    const ShapeInfo& card_info = data.shapes[kShapeKeycard];
    auto drawn_over = [&](std::int32_t x, std::int32_t y) {
        const std::int32_t w = std::max(1, int{card_info.footpad_x}) * kCell;
        const std::int32_t d = std::max(1, int{card_info.footpad_y}) * kCell;
        const std::pair<std::int32_t, std::int32_t> points[5] = {
            {x + 8, y + 8}, {x - w - 8, y + 8}, {x + 8, y - d - 8}, {x - w - 8, y - d - 8}, {x - w / 2, y - d / 2}};
        bool covered[5] = {};
        for (const LevelItem& i : level.items) {
            if (i.shape >= data.shapes.size()) continue;
            const ShapeInfo& s = data.shapes[i.shape];
            const std::int32_t top = i.z + s.footpad_z * 8;
            // Markers, floors and black tiles aside; not the invisible walls
            // (0x0E9...): a near one becomes the biome's black wall below.
            int axis = 0, length = 0;
            if (s.is(ShapeInfo::kEditor) && !wall_kind(s, axis, length)) continue;
            const bool mirrored = i.flags & 0x20;  // its footprint turned (render.cpp)
            const std::int32_t fx = mirrored ? s.footpad_y : s.footpad_x, fy = mirrored ? s.footpad_x : s.footpad_y;
            const std::int32_t ax1 = i.x, ay1 = i.y, ax0 = ax1 - fx * kCell, ay0 = ay1 - fy * kCell;
            if (top <= 4) {
                // A flat piece laid on the floor (a hazard stripe, z 1) is
                // drawn over a card under it (seed 80, map 23's store).
                if (i.z < 1) continue;
                for (int q = 0; q < 5; ++q) {
                    const auto [px, py] = points[q];
                    covered[q] = covered[q] || (px > ax0 && px <= ax1 && py > ay0 && py <= ay1);
                }
                continue;
            }
            for (int q = 0; q < 5; ++q) {
                const auto [px, py] = points[q];
                // The box's points on the screen column of (px, py): x - y = c.
                const std::int32_t c = px - py;
                const std::int32_t from = std::max(ax0, ay0 + c), to = std::min(ax1, ay1 + c);
                if (from > to) continue;
                const std::int32_t nearest = 2 * from - c;  // its least x + y on that column
                const std::int32_t sum = px + py;
                covered[q] = covered[q] || (sum < nearest && sum >= nearest - 4 * top);
            }
        }
        return static_cast<int>(std::count(std::begin(covered), std::end(covered), true));
    };
    // The key card: at the back of the key room, as far as can be from its
    // door, where it can be seen: else 16 units from the walls rather than
    // 32, else where it is the least covered.
    for (Lock& lock : r.locks) {
        if (lock.kind != LockKind::kCardDoor) continue;
        const std::size_t k = static_cast<std::size_t>(lock.key_room);
        const Opening door = placed[k].opening(static_cast<std::size_t>(std::max(placed[k].in, 0)));
        const bool along_x = door.side == kNorth || door.side == kSouth;
        const Spot at_door = along_x ? Spot{door.centre(), door.edge, 0} : Spot{door.edge, door.centre(), 0};
        std::map<std::pair<std::int32_t, std::int32_t>, int> covered_at;
        auto covered = [&](const Spot& s) {
            const auto [it, added] = covered_at.try_emplace({s.x, s.y}, 0);
            if (added) it->second = drawn_over(s.x + 16, s.y + 16);
            return it->second;
        };
        auto card_spot = [&](int clear) {
            return spot(k, clear, [&](const Spot& a, const Spot& b) {
                if (covered(a) != covered(b)) return covered(a) < covered(b);
                return dist2(a, at_door) > dist2(b, at_door);
            });
        };
        Spot key = card_spot(2);
        if (covered(key) > 0) {
            const Spot closer = card_spot(1);
            if (covered(closer) < covered(key)) key = closer;
        }
        lock.key = {key.x + 16, key.y + 16, 0};  // the card's far corner, on the cell
        LevelItem card = make_item(kShapeKeycard, 0, lock.key.x, lock.key.y, 0);
        card.quality = lock.number;
        level.items.push_back(card);
    }
    // Supplies (milestone 5): the store's shelves stocked for the fights to
    // come, 2 medikits, 2 clips of the BA-40 (the kit's rifle) and a
    // battery, where they can be seen; with no store, a medikit and a clip
    // in the room before the climax, unless the rooms already hold 2
    // medikits. Each on a free cell of the floor (clear 16 units round it),
    // apart from the others, the keys, the guards and the doorway.
    {
        constexpr std::uint16_t kShapeMedikit = 0x351, kShapeClip = 0x33D, kShapeBattery = 0x3A2;
        int medikits = 0;
        for (const LevelItem& i : level.items) medikits += i.shape == kShapeMedikit;
        std::vector<std::pair<std::size_t, std::vector<std::uint16_t>>> stock;
        for (std::size_t k = 0; k < n; ++k) {
            if (steps[k].purpose == Purpose::kSupplies) {
                stock.push_back({k, {kShapeMedikit, kShapeClip, kShapeMedikit, kShapeClip, kShapeBattery}});
            }
        }
        if (stock.empty() && medikits < 2) {
            for (std::size_t k = 0; k < n; ++k) {
                if (steps[k].purpose == Purpose::kClimax && steps[k].parent > 0) {
                    stock.push_back({static_cast<std::size_t>(steps[k].parent), {kShapeMedikit, kShapeClip}});
                }
            }
        }
        std::vector<Spot> keep_off;
        for (const Lock& lock : r.locks) keep_off.push_back(lock.front.x ? lock.front : lock.key);
        for (const Guard& g : r.guards) keep_off.push_back(g.place);
        for (const auto& [k, shapes] : stock) {
            const Placed& p = placed[k];
            const RoomPiece& piece = *p.piece;
            const Opening door = p.opening(static_cast<std::size_t>(std::max(p.in, 0)));
            const bool along_x = door.side == kNorth || door.side == kSouth;
            const Spot at_door = along_x ? Spot{door.centre(), door.edge, 0} : Spot{door.edge, door.centre(), 0};
            // The free cells (2 x 2 cells clear round), the least covered and
            // the farthest from the doorway first.
            std::vector<std::tuple<int, std::int64_t, Spot>> cells;
            for (int row = 2; row < piece.rows - 2; ++row) {
                for (int col = 2; col < piece.cols - 2; ++col) {
                    bool ok = true;
                    for (int dr = -2; dr <= 2 && ok; ++dr) {
                        for (int dc = -2; dc <= 2 && ok; ++dc) ok = piece.cells[static_cast<std::size_t>((row + dr) * piece.cols + col + dc)];
                    }
                    if (!ok) continue;
                    const Spot s{piece.x0 + p.dx + col * kCell + 16, piece.y0 + p.dy + row * kCell + 16, 0};
                    cells.push_back({drawn_over(s.x, s.y), -dist2(s, at_door), s});
                }
            }
            std::sort(cells.begin(), cells.end(), [](const auto& a, const auto& b) {
                return std::get<0>(a) != std::get<0>(b) ? std::get<0>(a) < std::get<0>(b) : std::get<1>(a) < std::get<1>(b);
            });
            for (const std::uint16_t shape : shapes) {
                for (const auto& [covered, far, s] : cells) {
                    (void)far;
                    if (dist2(s, at_door) < 160 * 160) continue;
                    const bool apart = std::all_of(keep_off.begin(), keep_off.end(), [&](const Spot& o) {
                        return dist2(s, o) >= 64 * 64;
                    });
                    if (!apart) continue;
                    LevelItem item = make_item(shape, 0, s.x, s.y, 0);
                    if (shape == kShapeClip) item.quality = 1;  // one clip, as the designers lay them
                    level.items.push_back(item);
                    r.supplies.push_back({s.x, s.y, 0});
                    keep_off.push_back(s);
                    break;
                }
            }
        }
    }
    // Start and exit: the room's most central clear spots.
    r.start_room = 0;
    for (std::size_t k = 0; k < n; ++k) {
        if (steps[k].purpose == Purpose::kExtraction) r.exit_room = static_cast<int>(k);
    }
    const Spot c0 = centre_of(0);
    const Spot s0 = spot(0, 3, [&](const Spot& a, const Spot& b) { return dist2(a, c0) < dist2(b, c0); });
    r.start = {s0.x + 24, s0.y + 24, 0};
    LevelItem arrival = make_item(kShapeTeleportEgg, 1, r.start.x, r.start.y, 0);
    arrival.quality = kStartEgg;
    level.items.push_back(arrival);
    const std::size_t xr = static_cast<std::size_t>(r.exit_room);
    const Spot ce = centre_of(xr);
    const Spot se = spot(xr, 5, [&](const Spot& a, const Spot& b) { return dist2(a, ce) < dist2(b, ce); });
    r.exit = {se.x, se.y, 0};
    level.items.push_back(make_item(kShapeTelepad, 0, r.exit.x + 56, r.exit.y + 56, 0));
    if (options.next_map > 0) {
        LevelItem departure = make_item(kShapeTeleportEgg, 0, r.exit.x, r.exit.y, 0);
        departure.quality = static_cast<std::uint16_t>(options.next_egg | 0x100);
        departure.npc_number = kExitZone;
        departure.map_number = static_cast<std::uint8_t>(options.next_map);
        level.items.push_back(departure);
    }

    // Guards added where the room's own posts fall short of its step: the
    // source map's most common fighter, away from the doorway, facing it.
    int map_fighter = 4;
    int guards_added = 0, guards_by_cover = 0;
    {
        std::map<int, int> kinds;
        for (const LevelItem& i : data.maps[static_cast<std::size_t>(options.source_map)].items) {
            if (i.shape == kShapeMonster && i.frame == 1 && fighter(i.npc_number)) ++kinds[i.npc_number];
        }
        int most = 0;
        for (const auto& [type, count] : kinds) {
            if (count > most) most = count, map_fighter = type;
        }
    }
    for (std::size_t k = 0; k < n; ++k) {
        int have = static_cast<int>(std::count_if(r.guards.begin(), r.guards.end(),
                                                  [&](const Guard& g) { return g.room == static_cast<int>(k); }));
        // A room with a camera: two guards it calls (the second from
        // difficulty 2), waiting off the map until it sees the player.
        // (None in a quiet step, the arrival or the way out: its camera
        // only rings the alarm.)
        const int calls = alarm_link[k] && steps[k].max_guards > 0 ? 2 : 0;
        if (have >= steps[k].min_guards && !calls) continue;
        const Spot in = k == 0 ? r.start : entry(r, static_cast<int>(k));
        std::vector<Spot> taken_spots{in, r.start, {r.exit.x + 56, r.exit.y + 56, 0}};
        for (const Lock& lock : r.locks) taken_spots.push_back(lock.front.x ? lock.front : lock.key);
        for (const Guard& g : r.guards) taken_spots.push_back(g.place);
        const Placed& p = placed[k];
        const RoomPiece& piece = *p.piece;
        std::vector<Spot> free;
        for (int row = 3; row < piece.rows - 3; row += 2) {
            for (int col = 3; col < piece.cols - 3; col += 2) {
                bool ok = true;
                for (int dr = -3; dr <= 3 && ok; ++dr) {
                    for (int dc = -3; dc <= 3 && ok; ++dc) {
                        ok = piece.cells[static_cast<std::size_t>((row + dr) * piece.cols + col + dc)];
                    }
                }
                if (!ok) continue;
                const Spot s{piece.x0 + p.dx + col * kCell + 8 + 24, piece.y0 + p.dy + row * kCell + 8 + 24, 0};
                if (dist2(s, in) < 256 * 256) continue;
                if (std::any_of(taken_spots.begin(), taken_spots.end(),
                                [&](const Spot& t) { return dist2(s, t) < 112 * 112; })) {
                    continue;
                }
                free.push_back(s);
            }
        }
        // Cover: what stands on the floor, solid, at least 24 high (a crate,
        // a machine, not a wall), within 96 units of the guard's middle; a
        // guard stands by it rather than in the middle of the floor, as the
        // designers post theirs.
        const Rect room_box = p.box();
        std::vector<std::array<std::int32_t, 4>> covers;
        for (const LevelItem& i : level.items) {
            if (i.shape >= data.shapes.size() || i.z > 8) continue;
            const ShapeInfo& s = data.shapes[i.shape];
            int axis = 0, length = 0;
            if (!s.is(ShapeInfo::kSolid) || s.footpad_z * 8 < 24 || wall_kind(s, axis, length)) continue;
            if (i.x < room_box.x0 || i.y < room_box.y0 || i.x > room_box.x1 + 64 || i.y > room_box.y1 + 64) continue;
            const bool mirrored = i.flags & 0x20;
            const std::int32_t fx = (mirrored ? s.footpad_y : s.footpad_x) * kCell, fy = (mirrored ? s.footpad_x : s.footpad_y) * kCell;
            covers.push_back({i.x - fx, i.y - fy, i.x, i.y});
        }
        auto covered = [&](const Spot& s) {
            const std::int32_t cx = s.x - 24, cy = s.y - 24;
            return std::any_of(covers.begin(), covers.end(), [&](const auto& b) {
                const std::int32_t dx = std::max({b[0] - cx, 0, cx - b[2]}), dy = std::max({b[1] - cy, 0, cy - b[3]});
                return dx * dx + dy * dy <= 96 * 96;
            });
        };
        for (; have < steps[k].min_guards && !free.empty() && next_link < 250; ++have) {
            std::vector<std::size_t> by_cover;
            for (std::size_t q = 0; q < free.size(); ++q) {
                if (covered(free[q])) by_cover.push_back(q);
            }
            const std::size_t pick = by_cover.empty() ? static_cast<std::size_t>(rng.below(static_cast<int>(free.size())))
                                                      : by_cover[static_cast<std::size_t>(rng.below(static_cast<int>(by_cover.size())))];
            ++guards_added;
            guards_by_cover += !by_cover.empty();
            Guard g;
            g.room = static_cast<int>(k);
            g.place = free[pick];
            g.npc_type = map_fighter;
            const std::int32_t dx = in.x - g.place.x, dy = in.y - g.place.y;
            const int sx = dx > std::abs(dy) / 2 ? 1 : dx < -std::abs(dy) / 2 ? -1 : 0;
            const int sy = dy > std::abs(dx) / 2 ? 1 : dy < -std::abs(dx) / 2 ? -1 : 0;
            constexpr int kDir[3][3] = {{7, 6, 5}, {0, 0, 4}, {1, 2, 3}};  // [sx + 1][sy + 1]
            g.direction = kDir[sx + 1][sy + 1];
            g.link = static_cast<std::uint8_t>(next_link++);
            auto [post, kind] = make_monster_pair(g.place.x, g.place.y, 0, g.npc_type, g.link);
            MonsterPair m = read_monster_pair(post, kind);
            m.direction = g.direction;
            m.on_enter = true;
            write_monster_pair(post, kind, m);
            level.items.push_back(post);
            level.items.push_back(kind);
            r.guards.push_back(g);
            const Spot placed_at = g.place;
            std::erase_if(free, [&](const Spot& s) { return dist2(s, placed_at) < 112 * 112; });
        }
        for (int c = 0; c < calls && !free.empty(); ++c) {
            // The farthest from the doorway: they come from the back.
            std::size_t pick = 0;
            for (std::size_t q = 1; q < free.size(); ++q) {
                if (dist2(free[q], in) > dist2(free[pick], in)) pick = q;
            }
            Guard g;
            g.room = static_cast<int>(k);
            g.place = free[pick];
            g.npc_type = map_fighter;
            g.min_difficulty = 1 + c;
            const std::int32_t dx = in.x - g.place.x, dy = in.y - g.place.y;
            const int sx = dx > std::abs(dy) / 2 ? 1 : dx < -std::abs(dy) / 2 ? -1 : 0;
            const int sy = dy > std::abs(dx) / 2 ? 1 : dy < -std::abs(dx) / 2 ? -1 : 0;
            constexpr int kDir[3][3] = {{7, 6, 5}, {0, 0, 4}, {1, 2, 3}};  // [sx + 1][sy + 1]
            g.direction = kDir[sx + 1][sy + 1];
            g.link = alarm_link[k];
            auto [post, kind] = make_monster_pair(g.place.x, g.place.y, 0, g.npc_type, g.link);
            MonsterPair m = read_monster_pair(post, kind);
            m.direction = g.direction;
            m.min_difficulty = g.min_difficulty;
            m.on_enter = false;  // called by the camera
            write_monster_pair(post, kind, m);
            level.items.push_back(post);
            level.items.push_back(kind);
            r.reinforcements.push_back(g);
            const Spot placed_at = g.place;
            std::erase_if(free, [&](const Spot& s) { return dist2(s, placed_at) < 112 * 112; });
        }
    }

    // Steam (docs/GENERATEUR.md, "Steam"): a jet at a door, on the side of
    // its wall that the camera sees (in front of the door, or just past
    // it), where the player walks through; the valve that shuts it on a
    // pipe block of a room reached before the door, as the designers set
    // theirs: a valve (frame 0) on the block's top, 16 units in from its
    // far corner, that acts in state 1 (turned back: equip the STEAMBOX of
    // its link with 1, the steam on), with the TRIGGER item 0x4B1 on it
    // that acts in state 0 (turned: equip with 0, the steam off).
    {
        const WalkGrid grid = walk_grid(level.items, data, 0);
        auto walkable = [&](int row, int col) {
            return row >= 0 && col >= 0 && row < grid.H && col < grid.W &&
                   grid.walk[static_cast<std::size_t>(row * grid.W + col)];
        };
        // Where the player's box fits (check_walkable's margin).
        auto player_fits = [&](const Spot& at) {
            const int row = (at.y - 24) / kCell, col = (at.x - 24) / kCell;
            for (int dr = -1; dr <= 2; ++dr) {
                for (int dc = -1; dc <= 2; ++dc) {
                    if (!walkable(row + dr, col + dc)) return false;
                }
            }
            return true;
        };
        auto in_room = [&](std::size_t q, std::int32_t x, std::int32_t y) {
            return placed[q].piece->cell(x - placed[q].dx, y - placed[q].dy);
        };
        auto room_at = [&](std::int32_t x, std::int32_t y) {
            for (std::size_t q = 0; q < n; ++q) {
                if (in_room(q, x, y)) return static_cast<int>(q);
            }
            return -1;
        };
        // What stands over a rectangle of the floor, under `height` (the
        // editor's markers, floors and what hangs higher aside).
        auto stands_over = [&](std::int32_t x0, std::int32_t y0, std::int32_t x1, std::int32_t y1, std::int32_t z0,
                               std::int32_t height, const LevelItem* except) {
            for (const LevelItem& i : level.items) {
                if (&i == except || i.shape >= data.shapes.size()) continue;
                const ShapeInfo& s = data.shapes[i.shape];
                const bool marker = s.is(ShapeInfo::kEditor);
                if (marker && i.shape != kShapeMonster) continue;
                const std::int32_t top = i.z + s.footpad_z * 8;
                if (!marker && (top <= z0 + kStepDown || i.z >= z0 + height)) continue;
                const std::int32_t margin = marker ? 48 : 0;  // a guard's post: the guard's width
                if (i.x - s.footpad_x * kCell < x1 + margin && x0 - margin <= i.x && i.y - s.footpad_y * kCell < y1 + margin &&
                    y0 - margin <= i.y) {
                    return true;
                }
            }
            return false;
        };
        // Seen: nothing taller than `height` stands within 112 units in
        // front of a rectangle, toward the camera (south and east), as a
        // room's near wall does, drawn as a black frame.
        auto hidden = [&](std::int32_t x0, std::int32_t y0, std::int32_t x1, std::int32_t y1, std::int32_t height,
                          const LevelItem* except) {
            for (const LevelItem& i : level.items) {
                if (&i == except || i.shape >= data.shapes.size()) continue;
                const ShapeInfo& s = data.shapes[i.shape];
                if (s.is(ShapeInfo::kEditor) || i.z + s.footpad_z * 8 <= height) continue;
                if (i.x - s.footpad_x * kCell < x1 + 112 && x0 <= i.x && i.y - s.footpad_y * kCell < y1 + 112 && y0 <= i.y) {
                    return true;
                }
            }
            return false;
        };
        constexpr std::uint16_t kShapeSteam = 0x511, kShapeSteamBox = 0x500, kShapeValve = 0x030;
        constexpr std::uint16_t kShapeTrigger = 0x4B1;
        constexpr std::int32_t kJet = 80;  // STEAM2: 5 x 5 x 10 (80 x 80 x 80)
        struct Option {
            int link, room, valve_room;
            bool along_x;
            Spot jet, block, front;
            std::optional<LevelItem> new_block;  // a pipe block of its own, to stand on
        };
        std::vector<Option> options_found;
        for (std::size_t k = 1; k < n; ++k) {
            const Joint& j = joints[k];
            if (steps[k].locked || j.corridor || k - 1 >= r.links.size()) continue;
            const bool along_x = j.along_x();
            // The jet: centred on the door, against the wall's face or a
            // little off it (the walls beside a doorway may be thicker).
            std::int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
            int room = -1;
            bool clear = false;
            for (std::int32_t off = 0; off <= 48 && !clear; off += kCell) {
                const std::int32_t a0 = j.centre - kJet / 2, face = j.line + kUnitW + off;
                x0 = along_x ? a0 : face;
                y0 = along_x ? face : a0;
                x1 = x0 + kJet;
                y1 = y0 + kJet;
                room = room_at((x0 + x1) / 2, (y0 + y1) / 2);
                if (room <= 0) break;  // the arrival room stays calm
                clear = true;
                for (std::int32_t y = y0; y < y1 && clear; y += kCell) {
                    for (std::int32_t x = x0; x < x1 && clear; x += kCell) {
                        clear = walkable(y / kCell, x / kCell) && in_room(static_cast<std::size_t>(room), x, y);
                    }
                }
                clear = clear && !stands_over(x0, y0, x1, y1, 0, 80, nullptr) && !hidden(x0, y0, x1, y1, 80, nullptr);
            }
            if (!clear) continue;
            // Nor by the exit pad (seed 8 in version 34: the jet beside the
            // pad, who walked into it went out of the level).
            {
                const std::int32_t px = r.exit.x, py = r.exit.y;  // the pad's middle (its far corner 56 past)
                if (std::abs((x0 + x1) / 2 - px) < 192 && std::abs((y0 + y1) / 2 - py) < 192) continue;
            }
            // No hazard of the room's own by the jet: a force floor
            // (`FFFLOOR`, striking in turn) or a death floor hurts whoever
            // walks through the jet, the steam shut or not (seeds 16 and 39,
            // map 9's rooms: a strip of force floor before a door).
            const bool hazard = std::any_of(level.items.begin(), level.items.end(), [&](const LevelItem& i) {
                if (i.shape >= data.shapes.size() || i.shape >= data.class_names.size()) return false;
                const std::string& cls = data.class_names[i.shape];
                const ShapeInfo& s = data.shapes[i.shape];
                // (Nor a shock trap at the door, WSHOCK* and its arcs SHOCK*,
                // nor anything that hurts by touch: seed 36.)
                if (cls.rfind("FFFLOOR", 0) != 0 && cls.rfind("DEATH", 0) != 0 && cls.rfind("WSHOCK", 0) != 0 &&
                    cls.rfind("SHOCK", 0) != 0 && !s.is(ShapeInfo::kDamaging)) {
                    return false;
                }
                const std::int32_t ix0 = i.x - std::max(1, int{s.footpad_x}) * kCell + 1, iy0 = i.y - std::max(1, int{s.footpad_y}) * kCell + 1;
                return ix0 <= x1 + 128 && x0 - 128 <= i.x && iy0 <= y1 + 128 && y0 - 128 <= i.y;
            });
            if (hazard) continue;
            auto by_jet = [&](std::int32_t bx0, std::int32_t by0, std::int32_t bx1, std::int32_t by1) {
                return bx0 <= x1 + 64 && x0 - 64 <= bx1 && by0 <= y1 + 64 && y0 - 64 <= by1;
            };
            // The valve: on a free pipe block of the nearest room before
            // the door (the door's parent, else the room before it), else
            // on a block of its own against a wall of it.
            int q = j.parent;
            for (int up = 0; up < 2 && q >= 0; ++up, q = q > 0 ? joints[static_cast<std::size_t>(q)].parent : -1) {
                bool found = false;
                for (const LevelItem& b : level.items) {
                    if (b.shape != kShapePipeBlock || b.z > kStepDown) continue;
                    const ShapeInfo& s = data.shapes[b.shape];
                    const std::int32_t bx0 = b.x - s.footpad_x * kCell + 1, by0 = b.y - s.footpad_y * kCell + 1;
                    if (!in_room(static_cast<std::size_t>(q), (bx0 + b.x) / 2, (by0 + b.y) / 2)) continue;
                    if (by_jet(bx0, by0, b.x, b.y)) continue;
                    const std::int32_t top = b.z + s.footpad_z * 8;
                    if (stands_over(bx0, by0, b.x + 1, b.y + 1, top - kStepDown - 1, 48, &b) ||
                        hidden(bx0, by0, b.x + 1, b.y + 1, top + 16, &b)) {
                        continue;
                    }
                    // Where the player turns it: beside the block, the
                    // camera's side first.
                    const std::int32_t cx = (bx0 + b.x) / 2, cy = (by0 + b.y) / 2;
                    const Spot fronts[] = {{cx + 24, b.y + 1 + 48, 0}, {b.x + 1 + 48, cy + 24, 0},
                                           {cx + 24, by0 - 16, 0}, {bx0 - 16, cy + 24, 0}};
                    for (const Spot& f : fronts) {
                        if (!player_fits(f)) continue;
                        options_found.push_back({static_cast<int>(k - 1), room, q, along_x, {x1 - 1, y1 - 1, 0},
                                                 {b.x, b.y, top}, f, std::nullopt});
                        found = true;
                        break;
                    }
                    if (found) break;
                }
                for (const auto& [b, f] : valve_spots[static_cast<std::size_t>(q)]) {
                    if (found) break;
                    const std::int32_t bx0 = b.x - 63, by0 = b.y - 63;
                    if (by_jet(bx0, by0, b.x, b.y) || stands_over(bx0, by0, b.x + 1, b.y + 1, 0, 48, nullptr) ||
                        !player_fits(f)) {
                        continue;
                    }
                    options_found.push_back({static_cast<int>(k - 1), room, q, along_x, {x1 - 1, y1 - 1, 0},
                                             {b.x, b.y, b.z + 32}, f, b});
                    found = true;
                }
                if (found) break;
            }
        }
        if (!options_found.empty() && next_link < 250) {
            // A room's own block first, as the designers set theirs.
            std::vector<Option> own;
            for (const Option& o : options_found) {
                if (!o.new_block) own.push_back(o);
            }
            if (!own.empty()) options_found = std::move(own);
            const Option& o = options_found[static_cast<std::size_t>(rng.below(static_cast<int>(options_found.size())))];
            Steam st;
            st.link = o.link;
            st.room = o.room;
            st.valve_room = o.valve_room;
            st.along_x = o.along_x;
            st.number = static_cast<std::uint8_t>(next_link++);
            st.jet = o.jet;
            st.valve = {o.block.x - 16, o.block.y - 16, o.block.z};
            st.front = o.front;
            if (o.new_block) level.items.push_back(*o.new_block);
            LevelItem jet = make_item(kShapeSteam, 0, st.jet.x, st.jet.y, st.jet.z);
            jet.quality = st.number;
            level.items.push_back(jet);
            LevelItem box = make_item(kShapeSteamBox, 0, st.jet.x, st.jet.y, st.jet.z);
            box.quality = st.number;
            level.items.push_back(box);
            LevelItem valve = make_item(kShapeValve, 0, st.valve.x, st.valve.y, st.valve.z);
            set_trigger_target(valve, kShapeSteamBox);
            valve.map_number = static_cast<std::uint8_t>(valve.map_number | kTriggerEquip | kTriggerState1);
            valve.quality = static_cast<std::uint16_t>(1 << 8 | st.number);
            level.items.push_back(valve);
            LevelItem off = make_item(kShapeTrigger, 0, st.valve.x, st.valve.y, st.valve.z + 4);
            set_trigger_target(off, kShapeSteamBox);
            off.map_number = static_cast<std::uint8_t>(off.map_number | kTriggerEquip);
            off.quality = st.number;
            level.items.push_back(off);
            r.steams.push_back(st);
        }
    }

    // Mines and barrels (lot 4d): a field of 3 to 5 floor mines (FLORMINE,
    // 2 x 2 x 1: walked onto or shot, they blow up) in a room crossed on the
    // way, off its lanes (the shortest walks between its doorways and to
    // what the player comes for: 5 cells clear of them), where they can be
    // seen; explosive barrels (BARRELUP, 3 x 3 x 6, they blow up when shot)
    // near the guards of the climax and of some rooms crossed, that the
    // player can shoot to hurt them. Drawn on their own draw of the seed.
    {
        constexpr std::uint16_t kShapeMine = 0x29F, kShapeBarrel = 0x0AA;
        Rng hazards(options.seed ^ 0x4D494E45u);
        std::vector<Spot> keep_off{r.start, {r.exit.x + 56, r.exit.y + 56, 0}};
        for (const Lock& lock : r.locks) {
            keep_off.push_back(lock.front.x ? lock.front : lock.key);
            keep_off.push_back(lock.barrier);
        }
        for (const Spot& s : r.supplies) keep_off.push_back(s);
        for (const Turret& t : r.turrets) keep_off.push_back(t.front);
        for (const Steam& s : r.steams) {
            keep_off.push_back(s.jet);
            keep_off.push_back(s.front);
        }
        std::vector<Spot> guard_spots;
        for (const Guard& g : r.guards) guard_spots.push_back(g.place);
        for (const Guard& g : r.reinforcements) guard_spots.push_back(g.place);
        // A room's cells, by how far (in cells, any way) each lies from its
        // lanes; the number of doorways in use.
        auto lanes = [&](std::size_t k) {
            const Placed& p = placed[k];
            const RoomPiece& piece = *p.piece;
            const int C = piece.cols, R = piece.rows;
            auto walkable = [&](int row, int col) {
                return row >= 0 && col >= 0 && row < R && col < C && piece.cells[static_cast<std::size_t>(row * C + col)];
            };
            // The lanes go where the player's box fits (4 x 4 cells, as
            // check_walkable): a gap of 3 cells between two walls is no way
            // (seed 31 of version 36: map 16's contact room, its lane through
            // such a gap, its minefield on the only way round).
            auto fits = [&](int row, int col) {
                for (int dr = -1; dr <= 2; ++dr) {
                    for (int dc = -1; dc <= 2; ++dc) {
                        if (!walkable(row + dr, col + dc)) return false;
                    }
                }
                return true;
            };
            auto cell_at = [&](std::int32_t x, std::int32_t y) {
                const int col = (x - piece.x0 - p.dx) / kCell, row = (y - piece.y0 - p.dy) / kCell;
                int best = -1, best_d = 0;
                for (int rr = 0; rr < R; ++rr) {
                    for (int cc = 0; cc < C; ++cc) {
                        if (!fits(rr, cc)) continue;
                        const int d = (rr - row) * (rr - row) + (cc - col) * (cc - col);
                        if (best < 0 || d < best_d) best = rr * C + cc, best_d = d;
                    }
                }
                return best;
            };
            std::vector<int> ends;
            int doorways = 0;
            for (std::size_t o = 0; o < p.used.size(); ++o) {
                if (!p.used[o] && static_cast<int>(o) != p.in) continue;
                const Opening op = p.opening(o);
                const bool along_x = op.side == kNorth || op.side == kSouth;
                const std::int32_t inside = op.side == kNorth || op.side == kWest ? op.edge + 8 : op.edge - 8;
                ends.push_back(along_x ? cell_at(op.centre(), inside) : cell_at(inside, op.centre()));
                ++doorways;
            }
            const Rect b = p.box();
            for (const Spot& s : keep_off) {
                if (s.x > b.x0 && s.x <= b.x1 + 24 && s.y > b.y0 && s.y <= b.y1 + 24) ends.push_back(cell_at(s.x - 16, s.y - 16));
            }
            std::erase(ends, -1);
            std::vector<int> far(static_cast<std::size_t>(R * C), 1 << 20);
            if (ends.empty()) return std::pair{far, doorways};
            std::vector<int> from(static_cast<std::size_t>(R * C), -2);
            std::deque<int> queue{ends[0]};
            from[static_cast<std::size_t>(ends[0])] = -1;
            while (!queue.empty()) {
                const int at = queue.front();
                queue.pop_front();
                const int dr[4] = {-1, 0, 1, 0}, dc[4] = {0, 1, 0, -1};
                for (int d = 0; d < 4; ++d) {
                    const int rr = at / C + dr[d], cc = at % C + dc[d];
                    if (!fits(rr, cc) || from[static_cast<std::size_t>(rr * C + cc)] != -2) continue;
                    from[static_cast<std::size_t>(rr * C + cc)] = at;
                    queue.push_back(rr * C + cc);
                }
            }
            std::deque<int> lane;
            for (const int e : ends) {
                for (int at = e; at >= 0 && from[static_cast<std::size_t>(at)] != -2; at = from[static_cast<std::size_t>(at)]) {
                    if (far[static_cast<std::size_t>(at)] == 0) break;
                    far[static_cast<std::size_t>(at)] = 0;
                    lane.push_back(at);
                }
            }
            while (!lane.empty()) {
                const int at = lane.front();
                lane.pop_front();
                for (int dr = -1; dr <= 1; ++dr) {
                    for (int dc = -1; dc <= 1; ++dc) {
                        const int rr = at / C + dr, cc = at % C + dc;
                        if (rr < 0 || cc < 0 || rr >= R || cc >= C) continue;
                        int& f = far[static_cast<std::size_t>(rr * C + cc)];
                        if (f <= far[static_cast<std::size_t>(at)] + 1) continue;
                        f = far[static_cast<std::size_t>(at)] + 1;
                        lane.push_back(rr * C + cc);
                    }
                }
            }
            return std::pair{far, doorways};
        };
        // A room's free places for a thing of `size` cells (its far corner
        // at the end of a cell), its cells and a ring round them on the
        // floor, `clear` cells off the lanes; their far corners.
        auto places_for = [&](std::size_t k, int size, int clear, const std::vector<int>& far) {
            const Placed& p = placed[k];
            const RoomPiece& piece = *p.piece;
            std::vector<Spot> out;
            for (int row = size; row < piece.rows - 1; ++row) {
                for (int col = size; col < piece.cols - 1; ++col) {
                    bool ok = true;
                    for (int rr = row - size; rr <= row + 1 && ok; ++rr) {
                        for (int cc = col - size; cc <= col + 1 && ok; ++cc) {
                            const std::size_t c = static_cast<std::size_t>(rr * piece.cols + cc);
                            ok = piece.cells[c];
                            const bool own = rr > row - size && rr <= row && cc > col - size && cc <= col;
                            if (own && far[c] < clear) ok = false;
                        }
                    }
                    if (ok) out.push_back({piece.x0 + p.dx + (col + 1) * kCell - 1, piece.y0 + p.dy + (row + 1) * kCell - 1, 0});
                }
            }
            return out;
        };
        auto off_doors = [&](std::size_t k, const Spot& s, std::int32_t gap) {
            const Placed& p = placed[k];
            for (std::size_t o = 0; o < p.used.size(); ++o) {
                const Opening op = p.opening(o);
                const bool along_x = op.side == kNorth || op.side == kSouth;
                const Spot d = along_x ? Spot{op.centre(), op.edge, 0} : Spot{op.edge, op.centre(), 0};
                if (dist2(s, d) < std::int64_t{gap} * gap) return false;
            }
            return true;
        };
        auto apart_from = [&](const Spot& s, const std::vector<Spot>& others, std::int32_t gap) {
            return std::all_of(others.begin(), others.end(), [&](const Spot& o) { return dist2(s, o) >= std::int64_t{gap} * gap; });
        };
        // The minefield, in 3 missions out of 5.
        std::vector<std::size_t> crossed;
        for (std::size_t k = 1; k < n; ++k) {
            if (steps[k].purpose == Purpose::kContact || steps[k].purpose == Purpose::kTransit) crossed.push_back(k);
        }
        for (std::size_t q = crossed.size(); q > 1; --q) std::swap(crossed[q - 1], crossed[static_cast<std::size_t>(hazards.below(static_cast<int>(q)))]);
        const bool minefield = hazards.chance(60);
        const int wanted = hazards.range(3, 5);
        for (const std::size_t k : crossed) {
            if (!minefield) break;
            const auto [far, doorways] = lanes(k);
            if (doorways < 2) continue;
            std::vector<Spot> spots;
            for (const Spot& s : places_for(k, 2, 5, far)) {
                const Spot centre{s.x - 16, s.y - 16, 0};
                if (!off_doors(k, centre, 96) || !apart_from(centre, keep_off, 80) || !apart_from(centre, guard_spots, 80)) continue;
                if (drawn_over(s.x, s.y) > 0) continue;
                spots.push_back(s);
            }
            if (static_cast<int>(spots.size()) < wanted) continue;
            const Spot middle = spots[static_cast<std::size_t>(hazards.below(static_cast<int>(spots.size())))];
            std::stable_sort(spots.begin(), spots.end(), [&](const Spot& a, const Spot& b) { return dist2(a, middle) < dist2(b, middle); });
            std::vector<Spot> field;
            for (const Spot& s : spots) {
                if (static_cast<int>(field.size()) == wanted || dist2(s, middle) > 224 * 224) break;
                if (apart_from(s, field, 96)) field.push_back(s);  // one blast does not set off the next
            }
            if (field.size() < 3) continue;
            for (const Spot& s : field) {
                level.items.push_back(make_item(kShapeMine, 0, s.x, s.y, 0));
                r.mines.push_back(s);
                keep_off.push_back({s.x - 16, s.y - 16, 0});
            }
            break;
        }
        // The barrels: one or two in the climax, one in half the rooms
        // crossed, 48 to 112 units from a guard of the room.
        for (std::size_t k = 1; k < n; ++k) {
            int count = 0;
            if (steps[k].purpose == Purpose::kClimax) count = hazards.range(1, 2);
            else if (steps[k].purpose == Purpose::kContact || steps[k].purpose == Purpose::kTransit) count = hazards.below(2);
            std::vector<Spot> near_guards;
            for (const Guard& g : r.guards) {
                if (g.room == static_cast<int>(k)) near_guards.push_back(g.place);
            }
            if (!count || near_guards.empty()) continue;
            const auto [far, doorways] = lanes(k);
            (void)doorways;
            std::vector<Spot> spots;
            for (const Spot& s : places_for(k, 3, 4, far)) {
                const Spot centre{s.x - 24, s.y - 24, 0};
                if (!off_doors(k, centre, 96) || !apart_from(centre, keep_off, 80) || !apart_from(centre, guard_spots, 48)) continue;
                if (apart_from(centre, near_guards, 112)) continue;
                spots.push_back(s);
            }
            for (int c = 0; c < count && !spots.empty(); ++c) {
                const Spot s = spots[static_cast<std::size_t>(hazards.below(static_cast<int>(spots.size())))];
                level.items.push_back(make_item(kShapeBarrel, 0, s.x, s.y, 0));
                r.barrels.push_back(s);
                const Spot centre{s.x - 24, s.y - 24, 0};
                keep_off.push_back(centre);
                std::erase_if(spots, [&](const Spot& o) { return dist2({o.x - 24, o.y - 24, 0}, centre) < 96 * 96; });
            }
        }
    }

    // The cells in front of a lit wall's face where it looks over the void
    // (a black post there hides it, with the corner posts below).
    // (With the lit wall's piece, whose top the post's cap matches.)
    std::map<std::pair<int, int>, std::pair<std::uint16_t, std::uint8_t>> lit_over_void;
    // A room's near walls (south, east) with nothing past them show the
    // black frame that the designers drew on a building's near side, not a
    // face to the void (a room whose neighbour on its map stayed behind).
    {
        const std::map<std::uint16_t, std::uint8_t>& black = data.black_frames;
        auto outlined = [&](int gr, int gc) {
            return gr >= 0 && gc >= 0 && gr < kGridCells && gc < kGridCells &&
                   occupied[static_cast<std::size_t>(gr * kGridCells + gc)];
        };
        // A black piece of the designers' standing where lit walls of its
        // line stand too, over all its cells: on its map they hid it; here
        // the game's sorting can draw it in front of them, a black slab in
        // a lit wall (seed 304: map 13's 0x177 in a transit room's west
        // wall, beside a 0x04F).
        {
            std::map<std::pair<int, int>, std::uint8_t> lit;  // cell -> axes of the lit walls there (1: x, 2: y)
            auto cells_of = [&](const LevelItem& i, auto&& f) {
                const ShapeInfo& sh = data.shapes[i.shape];
                const int c1 = i.x / kCell, r1 = i.y / kCell;
                for (int rr = r1 - sh.footpad_y + 1; rr <= r1; ++rr) {
                    for (int cc = c1 - sh.footpad_x + 1; cc <= c1; ++cc) f(rr, cc);
                }
            };
            auto axes_of = [&](const ShapeInfo& sh) {
                const bool is_post = sh.footpad_x == 1 && sh.footpad_y == 1;
                return static_cast<std::uint8_t>((is_post || sh.footpad_y == 1 ? 1 : 0) | (is_post || sh.footpad_x == 1 ? 2 : 0));
            };
            auto is_black = [&](const LevelItem& i) {
                const auto b = black.find(i.shape);
                return data.black_wall_frames.count({i.shape, i.frame}) || (b != black.end() && b->second == i.frame);
            };
            for (const LevelItem& i : level.items) {
                int axis = 0, length = 0;
                if (i.shape >= data.shapes.size() || i.z > 24 || !wall_kind(data.shapes[i.shape], axis, length) || is_black(i)) continue;
                if (data.shapes[i.shape].is(ShapeInfo::kEditor)) continue;  // (an invisible wall hides nothing)
                const std::uint8_t a = axes_of(data.shapes[i.shape]);
                cells_of(i, [&](int rr, int cc) { lit[{rr, cc}] |= a; });
            }
            std::erase_if(level.items, [&](const LevelItem& i) {
                int axis = 0, length = 0;
                if (i.shape >= data.shapes.size() || i.z > 24 || !wall_kind(data.shapes[i.shape], axis, length) || !is_black(i)) {
                    return false;
                }
                const ShapeInfo& sh = data.shapes[i.shape];
                if (sh.footpad_x == 1 && sh.footpad_y == 1) return false;  // (a post: the corner of two lines)
                const std::uint8_t a = axes_of(sh);
                bool covered = true;
                cells_of(i, [&](int rr, int cc) {
                    const auto f = lit.find({rr, cc});
                    covered = covered && f != lit.end() && (f->second & a);
                });
                return covered;
            });
        }
        std::vector<std::uint8_t> bare(level.items.size());  // a post with no black frame, facing the void
        for (std::size_t q = 0; q < level.items.size(); ++q) {
            LevelItem& i = level.items[q];
            if (i.shape >= data.shapes.size() || i.z > 24) continue;  // (some rooms' walls stand on a 16-unit step)
            const auto it = black.find(i.shape);
            const ShapeInfo& sh = data.shapes[i.shape];
            int axis = 0, length = 0;
            if (!wall_kind(sh, axis, length)) continue;
            const int wc1 = i.x / kCell, wr1 = i.y / kCell, wc0 = wc1 - sh.footpad_x + 1, wr0 = wr1 - sh.footpad_y + 1;
            // A room in front of it, along the screen's columns through it
            // (south-east: x and y growing together keep the screen's x,
            // (x - y) / 2), within 192 units on each axis, for more than half
            // of its cells: that room's far wall hides the void between them
            // (a wall 96 high hides the floor 384 units of x + y behind it),
            // but not the top of this wall, which rises above that far wall.
            // Black, it read as a black band between two walls (issue #52);
            // with its face over the void, as a slab floating in it.
            constexpr int kAhead = 192 / kCell;
            auto clear_ahead = [&](bool along_x) {
                int cells = 0, covered = 0;
                for (int t = along_x ? wc0 : wr0; t <= (along_x ? wc1 : wr1); ++t) {
                    const int r = along_x ? wr1 : t, c = along_x ? t : wc1;
                    ++cells;
                    for (int k = 1; k <= kAhead; ++k) {
                        if (outlined(r + k, c + k)) {
                            ++covered;
                            break;
                        }
                    }
                }
                return covered * 2 <= cells;
            };
            auto facing = [&](bool along_x) {
                // The room on its far side (north or west), none in front.
                bool room = false;
                for (int t = along_x ? wc0 : wr0; t <= (along_x ? wc1 : wr1); ++t) {
                    room = room || (along_x ? outlined(wr0 - 1, t) : outlined(t, wc0 - 1));
                }
                return room && clear_ahead(along_x);
            };
            const bool post = sh.footpad_x == 1 && sh.footpad_y == 1;
            if (data.black_wall_frames.count({i.shape, i.frame})) {
                // Black on its own map (the near side of a building there):
                // it shows its face when a room now stands in front of it,
                // the face being two frames before (0x01C: 0 and 3 for 2
                // and 5).
                const bool ahead = !clear_ahead(post || axis == kAlongX);
                if (ahead) i.frame = i.frame >= 2 && !data.black_wall_frames.count({i.shape, static_cast<std::uint8_t>(i.frame - 2)})
                                         ? static_cast<std::uint8_t>(i.frame - 2)
                                         : 0;
                continue;
            }
            // A post at a room's near corner: the room north-west of it,
            // nothing south nor east.
            // Or the room south-west of it (north-east of it): the end of a
            // far wall at the corner where the near wall turns off black,
            // lit, it stood alone in the void (seed 206: the extraction's
            // north-east corner, a 0x01B post).
            auto corner = [&] {
                return (outlined(wr0 - 1, wc0 - 1) || outlined(wr1 + 1, wc0 - 1) || outlined(wr0 - 1, wc1 + 1)) &&
                       clear_ahead(true);
            };
            // (A post has one screen column: no room in front of it.)
            if (!post && !facing(axis == kAlongX)) {
                if (sh.is(ShapeInfo::kEditor)) continue;  // (invisible: no face)
                // Lit, a room in front of most of it: where a cell of it has
                // none, its face showed over the void, a lit pillar hanging
                // below the room (seed 301: a wall 128 long whose last 16
                // units ran past the corner of the room in front of it).
                const bool along_x = axis == kAlongX;
                bool room = false;
                for (int t = along_x ? wc0 : wr0; t <= (along_x ? wc1 : wr1); ++t) {
                    room = room || (along_x ? outlined(wr0 - 1, t) : outlined(t, wc0 - 1));
                }
                for (int t = along_x ? wc0 : wr0; room && t <= (along_x ? wc1 : wr1); ++t) {
                    const int wr = along_x ? wr1 : t, wc = along_x ? t : wc1;
                    bool ahead = false;
                    for (int k = 1; k <= kAhead && !ahead; ++k) ahead = outlined(wr + k, wc + k);
                    const int fr = along_x ? wr + 1 : wr, fc = along_x ? wc : wc + 1;
                    if (!ahead && !outlined(fr, fc)) lit_over_void.emplace(std::pair{fr, fc}, std::pair{i.shape, i.frame});
                }
                continue;
            }
            if (post && !(clear_ahead(true) && (facing(true) || facing(false) || corner()))) continue;
            if (it != black.end()) {
                i.frame = it->second;
                continue;
            }
            // A shape with no black frame (a lattice panel, a pillar of the
            // face that the next room saw): the biome's black frame of the
            // same length in its place, else nothing.
            const Piece& front = biome.walls[kFront][post ? kAlongX : axis][length];
            const auto fb = front.valid() ? black.find(front.shape) : black.end();
            if (fb != black.end() && fb->second == front.frame) {
                i.shape = front.shape;
                i.frame = front.frame;
            } else if (post) {
                bare[q] = 1;
            } else if (const auto other = std::find_if(black.begin(), black.end(),
                                                       [&](const auto& b) {
                                                           const ShapeInfo& bs = data.shapes[b.first];
                                                           return bs.footpad_x == sh.footpad_x && bs.footpad_y == sh.footpad_y &&
                                                                  bs.footpad_z == sh.footpad_z;
                                                       });
                       other != black.end()) {
                // Else any black wall of its size: left with its face, it
                // hung in the void below the room's floor edge, the rest of
                // the wall black (seed 206: the extraction's east side, from
                // map 5, a 0x029 and a 0x009 among 0x01C and 0x027 frames 2).
                i.shape = other->first;
                i.frame = other->second;
            }
        }
        for (std::size_t q = level.items.size(); q-- > 0;) {
            if (bare[q]) level.items.erase(level.items.begin() + static_cast<std::ptrdiff_t>(q));
        }
    }
    // A room's corner where a black near wall meets the end of the wall
    // across it, with neither standing in the corner cell: through the gap
    // the end of the other wall showed, a light sliver below the black
    // wall's top (seed 207: map 16's transit, its north wall ending at a
    // marble post, its east side black). A black post closes it, as the
    // designers' corners are.
    int corner_posts = 0;
    std::set<decltype(LevelItem{}.uid)> corner_uids;  // black tiles go under them
    {
        const Piece post = biome.walls[kFront][kAlongX][0];
        auto black_of = [&](std::uint16_t shape) -> int {
            const auto it = data.black_frames.find(shape);
            return it == data.black_frames.end() ? -1 : it->second;
        };
        LevelItem filler;
        filler.shape = 0;
        if (post.valid() && black_of(post.shape) >= 0) {
            filler = make_item(post.shape, static_cast<std::uint8_t>(black_of(post.shape)), 0, 0, 0);
        } else if (black_of(0x028) >= 0) {
            filler = make_item(0x028, static_cast<std::uint8_t>(black_of(0x028)), 0, 0, 0);
        }
        // The wall cells on the floor's storey: along x or y (a post both),
        // black or not.
        struct Cell {
            bool x = false, y = false, black_x = false, black_y = false, lit_x = false, lit_y = false;
            std::pair<std::uint16_t, std::uint8_t> black{};  // a black piece there
        };
        std::map<std::pair<int, int>, Cell> cells;
        for (const LevelItem& i : level.items) {
            if (i.shape >= data.shapes.size() || i.z > 24) continue;
            const ShapeInfo& sh = data.shapes[i.shape];
            int axis = 0, length = 0;
            if (!wall_kind(sh, axis, length)) continue;
            const bool black = data.black_wall_frames.count({i.shape, i.frame}) || black_of(i.shape) == i.frame;
            const bool is_post = sh.footpad_x == 1 && sh.footpad_y == 1;
            const bool drawn = !sh.is(ShapeInfo::kEditor);
            const int c1 = i.x / kCell, r1 = i.y / kCell;
            for (int rr = r1 - sh.footpad_y + 1; rr <= r1; ++rr) {
                for (int cc = c1 - sh.footpad_x + 1; cc <= c1; ++cc) {
                    Cell& c = cells[{rr, cc}];
                    const bool ax = is_post || sh.footpad_y == 1, ay = is_post || sh.footpad_x == 1;
                    c.x = c.x || ax;
                    c.y = c.y || ay;
                    c.black_x = c.black_x || (ax && black);
                    c.black_y = c.black_y || (ay && black);
                    c.lit_x = c.lit_x || (ax && !black && drawn);
                    c.lit_y = c.lit_y || (ay && !black && drawn);
                    if (black && !c.black.first) c.black = {i.shape, i.frame};
                }
            }
        }
        auto at = [&](int rr, int cc) {
            const auto it = cells.find({rr, cc});
            return it == cells.end() ? Cell{} : it->second;
        };
        std::set<std::pair<int, int>> gaps;
        // Posts that may stand in a black wall's cells (black in black).
        std::set<std::pair<int, int>> in_black;
        for (const auto& [rc, c] : cells) {
            const auto [rr, cc] = rc;
            // A lit wall doubled by a longer black one (two rooms' walls on
            // one line, the room beside ending first): the lit one's end,
            // 16 units seen edge on, showed in front of the black one, the
            // game's sorting drawing them either way (seed 302: a 0x04F
            // ending in a 0x009's black frame, a thin lit pole below the
            // corner). A black post past its end, in the black wall, hides it.
            // (Doubled: a black wall of its axis in its last cell too; a
            // corner post past its end is drawn in front of it anyway.)
            if (c.lit_y && c.black_y && !at(rr + 1, cc).lit_y && at(rr + 1, cc).black_y) in_black.insert({rr + 1, cc});
            if (c.lit_x && c.black_x && !at(rr, cc + 1).lit_x && at(rr, cc + 1).black_x) in_black.insert({rr, cc + 1});
            // The cell past the end of a black wall along y (north of it)
            // with a wall along x ending west of it: a north-east corner;
            // past a black wall along x (west of it) with a wall along y
            // ending north of it: a south-west corner; both black: the
            // south-east corner.
            // (The wall across may stand a cell further off, the black wall
            // starting a cell into the room: seed 203, map 3's marble room,
            // its west wall's last 16 units seen through the corner cell.)
            auto in_room = [&](int r, int k) {
                return r >= 0 && k >= 0 && r < kGridCells && k < kGridCells &&
                       occupied[static_cast<std::size_t>(r * kGridCells + k)];
            };
            // (A post there with a room in front of it, along the screen's
            // column, 8 cells: a black pillar seen from that room.)
            auto room_ahead = [&](int r, int k) {
                for (int t = 1; t <= 8; ++t) {
                    if (in_room(r + t, k + t)) return true;
                }
                return false;
            };
            if (c.black_y && !at(rr - 1, cc).y && !at(rr - 1, cc).x &&
                (at(rr - 1, cc - 1).x || ((at(rr - 2, cc).x || at(rr - 2, cc - 1).x) && !room_ahead(rr - 1, cc)))) {
                gaps.insert({rr - 1, cc});
            }
            if (c.black_x && !at(rr, cc - 1).x && !at(rr, cc - 1).y &&
                (at(rr - 1, cc - 1).y || ((at(rr, cc - 2).y || at(rr - 1, cc - 2).y) && !room_ahead(rr, cc - 1)))) {
                gaps.insert({rr, cc - 1});
            }
            // The wall across standing in the corner cell itself, lit, and
            // ending there: its end, 16 units seen edge on, showed past the
            // black wall's end, a thin lit line hanging below the corner
            // (seed 202: the climax's north wall over the black east wall of
            // its empty corner; the far wall's end below a south-west
            // corner, map 1's toilets). A black post past its end hides it.
            auto empty_cell = [&](int r, int k) {
                const Cell e = at(r, k);
                return !e.x && !e.y;
            };
            // So with no black wall there, the room's side open on the void
            // (seed 206: the west wall's end below the corner of a south
            // side with no wall). Its end faces the void when no room lies
            // past it, beside it or across.
            if (c.x && !c.black_x && empty_cell(rr, cc + 1) && empty_cell(rr + 1, cc + 1) && !in_room(rr - 1, cc + 1) &&
                !in_room(rr, cc + 1) && !in_room(rr + 1, cc + 1) && !room_ahead(rr, cc + 1)) {
                gaps.insert({rr, cc + 1});
            }
            if (c.y && !c.black_y && empty_cell(rr + 1, cc) && empty_cell(rr + 1, cc + 1) && !in_room(rr + 1, cc - 1) &&
                !in_room(rr + 1, cc) && !in_room(rr + 1, cc + 1) && !room_ahead(rr + 1, cc)) {
                gaps.insert({rr + 1, cc});
            }
            // The south-east corner, both walls black, one of them ending a
            // cell or more short of the other (its corner post had no black
            // frame and went with the near walls' pass): through the slot
            // between the two black walls, 96 high, a strip of floor and
            // what stood behind it showed, a grey and red pole hanging below
            // the room (seed 211: map 29's deck corner 0x4C7).
            auto empty = [&](int r, int k) {
                const Cell e = at(r, k);
                return !e.x && !e.y;
            };
            for (int k = 1; k <= 3; ++k) {
                bool clear = true;
                for (int t = 1; t <= k && clear; ++t) clear = empty(rr, cc + t);
                if (!clear) break;
                if (c.black_x && at(rr - 1, cc + k).black_y) {  // the wall along x short
                    for (int t = 1; t <= k; ++t) gaps.insert({rr, cc + t});
                    break;
                }
            }
            for (int k = 1; k <= 3; ++k) {
                bool clear = true;
                for (int t = 1; t <= k && clear; ++t) clear = empty(rr + t, cc);
                if (!clear) break;
                if (c.black_y && at(rr + k, cc - 1).black_x) {  // the wall along y short
                    for (int t = 1; t <= k; ++t) gaps.insert({rr + t, cc});
                    break;
                }
            }
            // A gap in a black near wall's line, to the void (an opening of
            // the original room that leads nowhere now): the floor past the
            // room showed through it, a pole hanging below the room (seed
            // 211, map 29's east side under a lintel).
            auto room_at = [&](int r, int k) {
                return r >= 0 && k >= 0 && r < kGridCells && k < kGridCells &&
                       occupied[static_cast<std::size_t>(r * kGridCells + k)];
            };
            for (int k = 1; k <= 3 && c.black_y; ++k) {
                bool clear = true;
                for (int t = 1; t <= k && clear; ++t) clear = empty(rr + t, cc) && !room_at(rr + t, cc + 1);
                if (!clear) break;
                if (at(rr + k + 1, cc).black_y) {
                    for (int t = 1; t <= k; ++t) gaps.insert({rr + t, cc});
                    break;
                }
            }
            for (int k = 1; k <= 3 && c.black_x; ++k) {
                bool clear = true;
                for (int t = 1; t <= k && clear; ++t) clear = empty(rr, cc + t) && !room_at(rr + 1, cc + t);
                if (!clear) break;
                if (at(rr, cc + k + 1).black_x) {
                    for (int t = 1; t <= k; ++t) gaps.insert({rr, cc + t});
                    break;
                }
            }
        }
        // The black post whose top edge is nearest in colour to the black
        // wall beside the gap: the biome's post, or the marble 0x028, showed
        // a light grey cap between brown-topped stone walls (seed 211).
        std::vector<std::pair<std::uint16_t, std::uint8_t>> posts;
        for (const auto& [piece, rgb] : data.black_tops) {
            const ShapeInfo& sh = data.shapes[piece.first];
            int axis = 0, length = 0;
            if (sh.footpad_x == 1 && sh.footpad_y == 1 && wall_kind(sh, axis, length)) posts.push_back(piece);
        }
        auto nearest_post = [&](const Rgb& a, LevelItem& p) {
            int best = -1;
            for (const auto& post : posts) {
                const Rgb& b = data.black_tops.at(post);
                const int d = (a.r - b.r) * (a.r - b.r) + (a.g - b.g) * (a.g - b.g) + (a.b - b.b) * (a.b - b.b);
                if (best < 0 || d < best) {
                    best = d;
                    p = make_item(post.first, post.second, 0, 0, 0);
                }
            }
        };
        auto matching = [&](int rr, int cc) {
            LevelItem p = filler;
            // In front of a lit wall: the blackest cap, the wall's own top
            // edge showing above it (a light cap, a cell out from that top,
            // read as a bar floating in the void: seed 301).
            if (lit_over_void.count({rr, cc})) {
                nearest_post(Rgb{0, 0, 0}, p);
                return p;
            }
            for (const auto& [dr, dc] : {std::pair{0, 0}, std::pair{-1, 0}, std::pair{0, -1}, std::pair{1, 0}, std::pair{0, 1}}) {
                const auto beside = at(rr + dr, cc + dc).black;
                const auto top = data.black_tops.find(beside);
                if (!beside.first || top == data.black_tops.end()) continue;
                nearest_post(top->second, p);
                break;
            }
            return p;
        };
        for (const auto& [cell, piece] : lit_over_void) gaps.insert(cell);
        if (filler.shape || !posts.empty()) {
            for (const auto& [rr, cc] : in_black) {
                if (rr < 0 || cc < 0 || rr >= kGridCells || cc >= kGridCells || gaps.count({rr, cc}) ||
                    occupied[static_cast<std::size_t>(rr * kGridCells + cc)]) {
                    continue;
                }
                LevelItem p = matching(rr, cc);
                if (!p.shape) continue;
                p.uid = new_uid();
                p.x = (cc + 1) * kCell - 1;
                p.y = (rr + 1) * kCell - 1;
                corner_uids.insert(p.uid);
                level.items.push_back(p);
                ++corner_posts;
            }
            for (const auto& [rr, cc] : gaps) {
                // Not on a room's floor.
                if (rr < 0 || cc < 0 || rr >= kGridCells || cc >= kGridCells ||
                    occupied[static_cast<std::size_t>(rr * kGridCells + cc)]) {
                    continue;
                }
                // Nor where something stands (a door in a joint).
                bool stands = false;
                for (const LevelItem& i : level.items) {
                    if (stands || i.shape >= data.shapes.size() || i.z > 24) continue;
                    const ShapeInfo& sh = data.shapes[i.shape];
                    if (sh.footpad_z == 0) continue;
                    const int c1 = i.x / kCell, r1 = i.y / kCell;
                    stands = rr <= r1 && rr > r1 - sh.footpad_y && cc <= c1 && cc > c1 - sh.footpad_x;
                }
                if (stands) continue;
                LevelItem p = matching(rr, cc);
                if (!p.shape) continue;
                p.uid = new_uid();
                p.x = (cc + 1) * kCell - 1;
                p.y = (rr + 1) * kCell - 1;
                corner_uids.insert(p.uid);
                level.items.push_back(p);
                ++corner_posts;
            }
        }
    }

    // Floor past the rooms (a tile of 256 or 128 units under a room's border
    // runs on where its neighbour was): black tiles (BLACK8, 128 units, laid
    // a unit above the floor, at any 16-unit place) hide it, as the void
    // round a building, without touching a room.
    std::string mask_note;
    {
        const int span = 128 / kCell;
        // A thing (not a wall, no script, low) through a black near wall:
        // cut at the room's edge, its last cells in the wall's, it drew in
        // front of the black wall (their boxes cross), a brown bar in the
        // void (seed 213: the bottom rail 0x14F of a laser gate of map 15,
        // from its key room to the gate past it).
        std::set<std::pair<int, int>> black_cells;
        for (const LevelItem& i : level.items) {
            if (i.shape >= data.shapes.size() || i.z > 24) continue;
            const ShapeInfo& sh = data.shapes[i.shape];
            int axis = 0, length = 0;
            if (!wall_kind(sh, axis, length)) continue;
            const auto bf = data.black_frames.find(i.shape);
            if (!data.black_wall_frames.count({i.shape, i.frame}) && !(bf != data.black_frames.end() && bf->second == i.frame)) {
                continue;
            }
            const int c1 = i.x / kCell, r1 = i.y / kCell;
            for (int rr = r1 - sh.footpad_y + 1; rr <= r1; ++rr) {
                for (int cc = c1 - sh.footpad_x + 1; cc <= c1; ++cc) black_cells.insert({rr, cc});
            }
        }
        int strays = 0;
        std::erase_if(level.items, [&](const LevelItem& i) {
            if (i.shape >= data.shapes.size() || i.npc_number || i.z > 8 || scripted(i.shape)) return false;
            const ShapeInfo& sh = data.shapes[i.shape];
            int axis = 0, length = 0;
            if (sh.footpad_z == 0 || sh.is(ShapeInfo::kEditor) || wall_kind(sh, axis, length)) return false;
            const int fc1 = i.x / kCell, fr1 = i.y / kCell;
            for (int fr = fr1 - std::max<int>(sh.footpad_y, 1) + 1; fr <= fr1; ++fr) {
                for (int fc = fc1 - std::max<int>(sh.footpad_x, 1) + 1; fc <= fc1; ++fc) {
                    if (black_cells.count({fr, fc})) {
                        ++strays;
                        return true;
                    }
                }
            }
            return false;
        });
        // Where something stands (a wall, a door, a railing): the line of a
        // room's walls stays bare there, a black tile never under it.
        std::set<std::pair<int, int>> standing;
        for (const LevelItem& i : level.items) {
            if (i.shape >= data.shapes.size() || i.shape == kShapeBlack8) continue;
            // A black corner post stands in the void: the floor past the
            // room under it showed beside its foot (seed 206).
            if (corner_uids.count(i.uid)) continue;
            const ShapeInfo& sh = data.shapes[i.shape];
            if (sh.footpad_z == 0 || sh.is(ShapeInfo::kEditor) || i.z > 96) continue;
            const int fc1 = i.x / kCell, fr1 = i.y / kCell;
            for (int fr = fr1 - std::max<int>(sh.footpad_y, 1) + 1; fr <= fr1; ++fr) {
                for (int fc = fc1 - std::max<int>(sh.footpad_x, 1) + 1; fc <= fc1; ++fc) standing.insert({fr, fc});
            }
        }
        // Floor cells past the rooms, with the height of the highest floor
        // there: a raised floor (a dais at z 16, map 15's) runs on past its
        // room as the others do, and a black tile under it hid nothing
        // (seed 308: a square of floor floating in the void).
        std::map<std::pair<int, int>, int> over;
        for (const LevelItem& i : level.items) {
            if (i.shape >= data.shapes.size()) continue;
            const ShapeInfo& sh = data.shapes[i.shape];
            if (!sh.is(ShapeInfo::kSolid) || sh.footpad_z > 0 || i.z > 24 || !sh.footpad_x || !sh.footpad_y) continue;
            const int fc1 = i.x / kCell, fr1 = i.y / kCell;
            for (int fr = fr1 - sh.footpad_y + 1; fr <= fr1; ++fr) {
                for (int fc = fc1 - sh.footpad_x + 1; fc <= fc1; ++fc) {
                    bool near = false;  // a room's outline, or the line of its walls
                    for (int a = -1; a <= 1 && !near; ++a) {
                        for (int e = -1; e <= 1 && !near; ++e) {
                            const int gr = fr + a, gc = fc + e;
                            near = gr >= 0 && gc >= 0 && gr < kGridCells && gc < kGridCells &&
                                   occupied[static_cast<std::size_t>(gr * kGridCells + gc)];
                        }
                    }
                    if (occupied[static_cast<std::size_t>(fr * kGridCells + fc)]) continue;
                    if (!near || !standing.count({fr, fc})) {
                        int& top = over[{fr, fc}];
                        top = std::max(top, int{i.z});
                    }
                }
            }
        }
        // The cell past a masked floor's near edges (south, east): a black
        // tile, a unit above the floor, left its edge's last row of pixels
        // showing, a thin line in the void (seed 205).
        {
            std::map<std::pair<int, int>, int> rim;
            for (const auto& [cell, z] : over) {
                const auto [orow, ocol] = cell;
                for (const auto& [rr, cc] : {std::pair{orow + 1, ocol}, std::pair{orow, ocol + 1}, std::pair{orow + 1, ocol + 1}}) {
                    if (rr >= kGridCells || cc >= kGridCells || over.count({rr, cc})) continue;
                    if (occupied[static_cast<std::size_t>(rr * kGridCells + cc)] || standing.count({rr, cc})) continue;
                    int& top = rim[{rr, cc}];
                    top = std::max(top, z);
                }
            }
            over.insert(rim.begin(), rim.end());
        }
        auto free_square = [&](int sr0, int sc0) {  // no room nor its wall line under it
            for (int sr = sr0 - 1; sr <= sr0 + span; ++sr) {
                for (int sc = sc0 - 1; sc <= sc0 + span; ++sc) {
                    if (sr < 0 || sc < 0 || sr >= kGridCells || sc >= kGridCells) return false;
                    if (occupied[static_cast<std::size_t>(sr * kGridCells + sc)]) return false;
                }
            }
            return true;
        };
        std::set<std::pair<int, int>> hidden;
        int masks = 0;
        // A unit above the highest floor the square covers.
        auto mask_z = [&](int br0, int bc0) {
            int top = 0;
            for (int rr = br0; rr < br0 + span; ++rr) {
                for (int cc = bc0; cc < bc0 + span; ++cc) {
                    if (const auto f = over.find({rr, cc}); f != over.end()) top = std::max(top, f->second);
                }
            }
            return top + 1;
        };
        for (const auto& [cell, z] : over) {
            const auto [orow, ocol] = cell;
            if (hidden.count({orow, ocol})) continue;
            // A square that holds the cell, the nearest to its top left.
            bool laid = false;
            for (int a = 0; a < span && !laid; ++a) {
                for (int e = 0; e < span && !laid; ++e) {
                    const int br0 = orow - a, bc0 = ocol - e;
                    if (!free_square(br0, bc0)) continue;
                    LevelItem black = make_item(kShapeBlack8, 0, (bc0 + span) * kCell - 1, (br0 + span) * kCell - 1, mask_z(br0, bc0));
                    level.items.push_back(black);
                    for (int rr = br0; rr < br0 + span; ++rr) {
                        for (int cc = bc0; cc < bc0 + span; ++cc) hidden.insert({rr, cc});
                    }
                    laid = true;
                    ++masks;
                }
            }
        }
        // What a narrow gap between two rooms leaves (no square with a cell's
        // margin fits in it), and the line of the walls where no wall stands
        // (the notch of an L, past a railing; issue #52: slivers of a floor
        // tile in the void): a square beside what stands, never on a room.
        auto clear_square = [&](int sr0, int sc0) {
            for (int sr = sr0; sr < sr0 + span; ++sr) {
                for (int sc = sc0; sc < sc0 + span; ++sc) {
                    if (sr < 0 || sc < 0 || sr >= kGridCells || sc >= kGridCells) return false;
                    if (occupied[static_cast<std::size_t>(sr * kGridCells + sc)] || standing.count({sr, sc})) return false;
                }
            }
            return true;
        };
        for (const auto& [cell, z] : over) {
            const auto [orow, ocol] = cell;
            if (hidden.count({orow, ocol})) continue;
            bool laid = false;
            for (int a = 0; a < span && !laid; ++a) {
                for (int e = 0; e < span && !laid; ++e) {
                    const int br0 = orow - a, bc0 = ocol - e;
                    if (!clear_square(br0, bc0)) continue;
                    level.items.push_back(make_item(kShapeBlack8, 0, (bc0 + span) * kCell - 1, (br0 + span) * kCell - 1, mask_z(br0, bc0)));
                    for (int rr = br0; rr < br0 + span; ++rr) {
                        for (int cc = bc0; cc < bc0 + span; ++cc) hidden.insert({rr, cc});
                    }
                    laid = true;
                    ++masks;
                }
            }
        }
        // Cells left that the camera sees: nothing standing in front of them
        // along the screen's column (a wall 96 high hides 192 units behind it).
        int left = 0, seen = 0;
        for (const auto& [c, z] : over) {
            if (hidden.count(c)) continue;
            ++left;
            bool behind = false;
            for (int k = 1; k <= 192 / kCell && !behind; ++k) behind = standing.count({c.first + k, c.second + k}) != 0;
            seen += behind ? 0 : 1;
        }
        char t[192];
        std::snprintf(t, sizeof t,
                      "  floor past the rooms: %d things through a black wall gone, %zu cells, %d black tiles over it, %d cells left "
                      "(%d seen)",
                      strays, over.size(), masks, left, seen);
        mask_note = t;
    }

    // Tidying up what the cutting left: what stands on no floor, and what
    // hangs on no wall (a sign, a poster, a lamp whose wall stayed on the
    // original map).
    int tidied = 0;
    {
        const WalkGrid grid = walk_grid(level.items, data, 0);
        std::vector<std::uint8_t> walls(grid.support.size());
        for (const LevelItem& i : level.items) {
            if (i.shape >= data.shapes.size()) continue;
            const ShapeInfo& s = data.shapes[i.shape];
            int axis = 0, length = 0;
            if (!wall_kind(s, axis, length) && !(s.is(ShapeInfo::kSolid) && s.footpad_z * 8 >= 64)) continue;
            const int c1 = i.x / kCell, r1 = i.y / kCell;
            for (int rr = std::max(0, r1 - s.footpad_y + 1); rr <= r1 && rr < grid.H; ++rr) {
                for (int cc = std::max(0, c1 - s.footpad_x + 1); cc <= c1 && cc < grid.W; ++cc) {
                    walls[static_cast<std::size_t>(rr * grid.W + cc)] = 1;
                }
            }
        }
        auto cell_set = [&](const std::vector<std::uint8_t>& g, int rr, int cc) {
            return rr >= 0 && cc >= 0 && rr < grid.H && cc < grid.W && g[static_cast<std::size_t>(rr * grid.W + cc)];
        };
        std::vector<LevelItem> gone_items;
        // A thin thing up high that rests on another (whose top its foot
        // touches) stands, wall or not: the boards and sides of a shelf in
        // the middle of a room, what lies on them (seed 80, map 23's store:
        // 78 pieces of shelves taken out, the shelves left bare).
        auto box_of = [&](const LevelItem& i, std::int32_t& x0, std::int32_t& y0, std::int32_t& top) {
            const ShapeInfo& s = data.shapes[i.shape];
            x0 = i.x - std::max(1, int{s.footpad_x}) * 16;
            y0 = i.y - std::max(1, int{s.footpad_y}) * 16;
            top = i.z + s.footpad_z * 8;
        };
        std::vector<std::uint8_t> rests(level.items.size());
        for (std::size_t k = 0; k < level.items.size(); ++k) {
            const LevelItem& i = level.items[k];
            if (i.shape >= data.shapes.size() || i.z < 16) continue;
            const ShapeInfo& s = data.shapes[i.shape];
            if (!(s.footpad_x <= 1 || s.footpad_y <= 1) || s.footpad_z > 6) continue;
            std::int32_t x0, y0, top;
            box_of(i, x0, y0, top);
            for (const LevelItem& o : level.items) {
                if (&o == &i || o.shape >= data.shapes.size() || o.shape == kShapeMonster) continue;
                std::int32_t ox0, oy0, otop;
                box_of(o, ox0, oy0, otop);
                if (o.z < i.z && otop >= i.z - 2 && otop <= i.z + 2 && ox0 < i.x && x0 < o.x && oy0 < i.y && y0 < o.y) {
                    rests[k] = 1;
                    break;
                }
            }
        }
        const LevelItem* const first = level.items.data();
        std::erase_if(level.items, [&](const LevelItem& i) {
            if (i.shape >= data.shapes.size() || i.shape == kShapeMonster || i.shape == kShapeTriggerEgg ||
                i.shape == kShapeTeleportEgg || i.shape == kShapeKeycard || i.shape == kShapeValueBox || is_door_shape(i.shape) ||
                i.shape == kShapeEwallNS || i.shape == kShapeEwallEW) {
                return false;
            }
            const ShapeInfo& s = data.shapes[i.shape];
            int axis = 0, length = 0;
            // (Nor the black tiles over the void: past a masked floor's edge,
            // they stand on no floor.)
            if (is_floor_tile(s) || wall_kind(s, axis, length) || i.shape == kShapeBlack8) return false;
            // (Flat ones, a decal or a sign, count one cell.)
            const int c1 = i.x / kCell, r1 = i.y / kCell;
            const int c0 = c1 - std::max(1, int{s.footpad_x}) + 1, r0 = r1 - std::max(1, int{s.footpad_y}) + 1;
            bool borne = false, backed = false;
            for (int rr = r0 - 1; rr <= r1 + 1; ++rr) {
                for (int cc = c0 - 1; cc <= c1 + 1; ++cc) {
                    const bool on = rr >= r0 && rr <= r1 && cc >= c0 && cc <= c1;
                    if (on && cell_set(grid.support, rr, cc)) borne = true;
                    if (cell_set(walls, rr, cc)) backed = true;
                }
            }
            const bool thin = s.footpad_x <= 1 || s.footpad_y <= 1;
            const bool hung = i.z >= 16 && thin && s.footpad_z <= 6;
            // (remove_if reads each item where it stood: its index holds.)
            const bool resting = rests[static_cast<std::size_t>(&i - first)] != 0;
            const bool gone = hung ? !backed && !resting : (i.z <= 8 && !borne);
            tidied += gone;
            if (gone) gone_items.push_back(i);
            return gone;
        });
        // And what stood on what went (a crate on a crate left behind), in
        // turn: higher up, a thing stands on another whose top it touches.
        for (bool again = true; again;) {
            again = false;
            auto box = [&](const LevelItem& i, std::int32_t& x0, std::int32_t& y0, std::int32_t& top) {
                const ShapeInfo& s = data.shapes[i.shape];
                x0 = i.x - std::max(1, int{s.footpad_x}) * 16;
                y0 = i.y - std::max(1, int{s.footpad_y}) * 16;
                top = i.z + s.footpad_z * 8;
            };
            std::vector<std::uint8_t> drop(level.items.size());
            for (std::size_t k = 0; k < level.items.size(); ++k) {
                const LevelItem& i = level.items[k];
                if (i.shape >= data.shapes.size() || i.z <= 8 || i.shape == kShapeMonster ||
                    i.shape == kShapeTriggerEgg || i.shape == kShapeTeleportEgg || i.shape == kShapeKeycard ||
                    is_door_shape(i.shape)) {
                    continue;
                }
                const ShapeInfo& s = data.shapes[i.shape];
                int axis = 0, length = 0;
                const bool thin = s.footpad_x <= 1 || s.footpad_y <= 1;
                if (is_floor_tile(s) || wall_kind(s, axis, length) || (thin && s.footpad_z <= 6) ||
                    !s.is(ShapeInfo::kSolid)) {
                    continue;
                }
                std::int32_t x0, y0, top;
                box(i, x0, y0, top);
                auto on = [&](const LevelItem& o) {
                    if (&o == &i || o.shape >= data.shapes.size()) return false;
                    std::int32_t ox0, oy0, otop;
                    box(o, ox0, oy0, otop);
                    return otop >= i.z - 2 && otop <= i.z + 2 && ox0 < i.x && x0 < o.x && oy0 < i.y && y0 < o.y;
                };
                // Only what stood on something taken out (a sink on its
                // wall, a lamp, stand on nothing by design).
                if (std::none_of(gone_items.begin(), gone_items.end(), on)) continue;
                if (std::any_of(level.items.begin(), level.items.end(), on)) continue;
                drop[k] = 1;
            }
            for (std::size_t k = level.items.size(); k-- > 0;) {
                if (!drop[k]) continue;
                gone_items.push_back(level.items[k]);
                level.items.erase(level.items.begin() + static_cast<std::ptrdiff_t>(k));
                ++tidied;
                again = true;
            }
        }
    }

    // Storeys (docs/GENERATEUR.md, "Storeys in missions"): the room upstairs
    // and the corridor's upper part raised a storey, closed underneath on
    // the sides the camera sees; the lift at the end of the lower part, as
    // the rule levels build theirs (generator.cpp).
    if (upstairs) {
        const Upstairs& u = *upstairs;
        const std::size_t k = static_cast<std::size_t>(u.step);
        const Placed& p = placed[k];
        const RoomPiece& piece = *p.piece;
        const Joint& j = joints[k];
        const bool along_x = u.along_x;
        auto x_of = [&](std::int32_t uu, std::int32_t v) { return along_x ? v : uu; };
        auto y_of = [&](std::int32_t uu, std::int32_t v) { return along_x ? uu : v; };
        auto spot_at = [&](std::int32_t uu, std::int32_t v, std::int32_t z) { return Spot{x_of(uu, v), y_of(uu, v), z}; };
        const std::int32_t line2 = j.child_line();
        // The corridor's inside clear but for its floor: what the rooms
        // brought past their edges (seed 7922: a 64 wall of the room
        // upstairs across the landing's first row).
        int cleared = 0;
        std::erase_if(level.items, [&](const LevelItem& i) {
            if (i.shape >= data.shapes.size()) return false;
            const ShapeInfo& sh = data.shapes[i.shape];
            if (is_floor_tile(sh) || !sh.is(ShapeInfo::kSolid) || !sh.footpad_z || !sh.footpad_x || !sh.footpad_y) return false;
            const std::int32_t ia1 = along_x ? i.y : i.x, iv1 = along_x ? i.x : i.y;
            const std::int32_t ia0 = ia1 - std::max(1, int{along_x ? sh.footpad_y : sh.footpad_x}) * kCell + 1;
            const std::int32_t iv0 = iv1 - std::max(1, int{along_x ? sh.footpad_x : sh.footpad_y}) * kCell + 1;
            const bool inside = ia1 >= u.u0 && ia0 < u.u1 && iv1 >= u.c + kUnitW && iv0 < u.c + 256 - kUnitW;
            cleared += inside;
            return inside;
        });
        // The upper part, across: [up0, up1).
        const std::int32_t up0 = u.lower_lo ? u.bu : u.u0, up1 = u.lower_lo ? u.u1 : u.bu;
        std::set<std::pair<int, int>> up;  // (row, column): the room's outline, its wall line, the upper part
        for (int row = 0; row < piece.rows; ++row) {
            for (int col = 0; col < piece.cols; ++col) {
                if (piece.outline[static_cast<std::size_t>(row * piece.cols + col)]) {
                    up.insert({(piece.y0 + p.dy) / kCell + row, (piece.x0 + p.dx) / kCell + col});
                }
            }
        }
        std::set<std::pair<int, int>> passage;  // of them, the wall line and the upper part
        for (std::int32_t a = j.cfrom; a < j.cto; a += kCell) passage.insert({y_of(line2, a) / kCell, x_of(line2, a) / kCell});
        for (std::int32_t uu = up0; uu < up1; uu += kCell) {
            for (std::int32_t v = u.c; v < u.c + 256; v += kCell) passage.insert({y_of(uu, v) / kCell, x_of(uu, v) / kCell});
        }
        up.insert(passage.begin(), passage.end());
        // In the corridor's strip, the lower part's side of the boundary
        // stays down.
        auto lower_side = [&](std::int32_t x, std::int32_t y) {
            const std::int32_t uu = along_x ? y : x, v = along_x ? x : y;
            const bool strip = v >= u.c - 2 * kCell && v < u.c + 256 + 2 * kCell;
            return strip && (u.lower_lo ? uu < u.bu : uu >= u.bu);
        };
        // What stands within 2 cells of them (by its footprint's middle).
        auto raised = [&](std::int32_t x, std::int32_t y) {
            if (lower_side(x, y)) return false;
            const int gr = y / kCell, gc = x / kCell;
            for (int dr = -2; dr <= 2; ++dr) {
                for (int dc = -2; dc <= 2; ++dc) {
                    if (up.count({gr + dr, gc + dc})) return true;
                }
            }
            return false;
        };
        int lifted = 0;
        for (LevelItem& i : level.items) {
            if (i.shape >= data.shapes.size()) continue;
            const ShapeInfo& sh = data.shapes[i.shape];
            const std::int32_t mx = i.x - std::max(1, int{sh.footpad_x}) * kCell / 2;
            const std::int32_t my = i.y - std::max(1, int{sh.footpad_y}) * kCell / 2;
            // (All that the room brought: its floor past its walls too, 3
            // cells and more on seed 3.)
            if (!raised(mx, my) && !(room_uids[k].count(i.uid) && !lower_side(mx, my))) continue;
            i.z += kStorey;
            ++lifted;
        }
        // The black tiles over the floor past the rooms, on the storey of
        // the floor under them (the room's floor past its walls went up
        // with it, the tiles a few cells off did not), on both if need be.
        {
            struct Box {
                std::int32_t x0, y0, x1, y1;
            };
            std::vector<Box> floors[2];
            for (const LevelItem& i : level.items) {
                if (i.shape >= data.shapes.size() || i.shape == kShapeBlack8) continue;
                const ShapeInfo& sh = data.shapes[i.shape];
                if (!sh.is(ShapeInfo::kSolid) || sh.footpad_z > 0 || !sh.footpad_x || !sh.footpad_y) continue;
                if (i.z > 24 && (i.z < kStorey - 8 || i.z > kStorey + 24)) continue;
                const int s = i.z >= kStorey - 8 ? 1 : 0;
                floors[s].push_back({i.x - sh.footpad_x * kCell, i.y - sh.footpad_y * kCell, i.x, i.y});
            }
            std::vector<LevelItem> copies;
            // (A cell off a floor too: the tiles past a masked floor's near
            // edges hide its last row of pixels.)
            auto over = [&](const LevelItem& i, int s) {
                const std::int32_t x0 = i.x - 128 - kCell, y0 = i.y - 128 - kCell, x1 = i.x + kCell, y1 = i.y + kCell;
                return std::any_of(floors[s].begin(), floors[s].end(),
                                   [&](const Box& f) { return x0 < f.x1 && f.x0 < x1 && y0 < f.y1 && f.y0 < y1; });
            };
            for (LevelItem& i : level.items) {
                if (i.shape != kShapeBlack8 || i.z < 1 || i.z > 25 || !over(i, 1)) continue;
                if (over(i, 0)) copies.push_back(make_item(kShapeBlack8, 0, i.x, i.y, i.z + kStorey));
                else i.z = static_cast<decltype(i.z)>(i.z + kStorey);
                ++lifted;
            }
            level.items.insert(level.items.end(), copies.begin(), copies.end());
            // The floor upstairs past the room and the corridor that no tile
            // hides yet (seed 3: the room's floor past its door line, beside
            // the landing): black tiles over it, in the void only (above a
            // room or the corridor, they would hide it).
            std::set<std::pair<int, int>> hidden, bare;
            for (const LevelItem& i : level.items) {
                if (i.shape != kShapeBlack8 || i.z != kStorey + 1) continue;
                for (int rr = (i.y - 127) / kCell; rr <= i.y / kCell; ++rr) {
                    for (int cc = (i.x - 127) / kCell; cc <= i.x / kCell; ++cc) hidden.insert({rr, cc});
                }
            }
            // (The room's outline, squared, may run on past its door line, on
            // the corridor's side: its floor there is no room's, seed 3.)
            const int gr0 = (piece.y0 + p.dy) / kCell, gc0 = (piece.x0 + p.dx) / kCell;
            auto in_outline = [&](int rr, int cc) {
                const int lr = rr - gr0, lc = cc - gc0;
                return lr >= 0 && lc >= 0 && lr < piece.rows && lc < piece.cols &&
                       piece.outline[static_cast<std::size_t>(lr * piece.cols + lc)];
            };
            auto past_line = [&](int rr, int cc) {
                const std::int32_t uu = (along_x ? rr : cc) * kCell;
                return u.lower_lo ? uu < line2 : uu > line2;
            };
            auto taken_cell = [&](int rr, int cc) {
                if (rr < 0 || cc < 0 || rr >= kGridCells || cc >= kGridCells) return true;
                if (passage.count({rr, cc})) return true;
                if (in_outline(rr, cc)) return !past_line(rr, cc);
                return occupied[static_cast<std::size_t>(rr * kGridCells + cc)] != 0;
            };
            for (const Box& f : floors[1]) {
                for (int rr = f.y0 / kCell; rr < f.y1 / kCell + (f.y1 % kCell ? 1 : 0); ++rr) {
                    for (int cc = f.x0 / kCell; cc < f.x1 / kCell + (f.x1 % kCell ? 1 : 0); ++cc) {
                        if (!taken_cell(rr, cc) && !hidden.count({rr, cc})) bare.insert({rr, cc});
                    }
                }
            }
            for (const auto& [orow, ocol] : bare) {
                if (hidden.count({orow, ocol})) continue;
                bool laid = false;
                for (int a = 0; a < 8 && !laid; ++a) {
                    for (int e = 0; e < 8 && !laid; ++e) {
                        const int br0 = orow - a, bc0 = ocol - e;
                        bool clear = true;
                        for (int rr = br0; rr < br0 + 8 && clear; ++rr) {
                            for (int cc = bc0; cc < bc0 + 8 && clear; ++cc) clear = !taken_cell(rr, cc);
                        }
                        if (!clear) continue;
                        level.items.push_back(make_item(kShapeBlack8, 0, (bc0 + 8) * kCell - 1, (br0 + 8) * kCell - 1, kStorey + 1));
                        for (int rr = br0; rr < br0 + 8; ++rr) {
                            for (int cc = bc0; cc < bc0 + 8; ++cc) hidden.insert({rr, cc});
                        }
                        laid = true;
                    }
                }
            }
        }
        auto lift_spot = [&](Spot& at) {
            if ((at.x || at.y) && raised(at.x - 8, at.y - 8)) at.z += kStorey;
        };
        r.rooms[k].z = kStorey;
        lift_spot(r.rooms[k].entrance);
        lift_spot(r.exit);
        for (std::vector<Spot>* spots : {&r.supplies, &r.mines, &r.barrels}) {
            for (Spot& at : *spots) lift_spot(at);
        }
        for (std::vector<Guard>* gs : {&r.guards, &r.reinforcements}) {
            for (Guard& g : *gs) lift_spot(g.place);
        }
        for (Turret& t : r.turrets) lift_spot(t.gun), lift_spot(t.panel), lift_spot(t.front);
        for (Steam& st : r.steams) lift_spot(st.jet), lift_spot(st.valve), lift_spot(st.front);
        for (Lock& l : r.locks) {
            for (Spot* at : {&l.barrier, &l.key, &l.reader, &l.code_box, &l.desk, &l.front}) lift_spot(*at);
        }
        // Closed underneath: black walls under the south and east edges of
        // what was raised (the near side of a building), but where the
        // corridor's lower part goes on.
        const Biome& bio = biome_of(k);
        auto lower_part = [&](int gr, int gc) {
            const std::int32_t x = gc * kCell, y = gr * kCell;
            const std::int32_t uu = along_x ? y : x, v = along_x ? x : y;
            return v >= u.c && v < u.c + 256 && uu >= std::min(u.u0, u.u1) && uu < std::max(u.u0, u.u1) &&
                   (u.lower_lo ? uu < u.bu : uu >= u.bu);
        };
        auto south_edge = [&](int gr, int gc) {
            return up.count({gr, gc}) && !up.count({gr + 1, gc}) && !lower_part(gr + 1, gc);
        };
        auto east_edge = [&](int gr, int gc) {
            return up.count({gr, gc}) && !up.count({gr, gc + 1}) && !lower_part(gr, gc + 1) && !south_edge(gr, gc);
        };
        int under = 0;
        const std::size_t first_under = level.items.size();
        for (const auto& [gr, gc] : up) {
            // Runs from their first cell.
            if (south_edge(gr, gc) && !south_edge(gr, gc - 1)) {
                int end = gc;
                while (south_edge(gr, end + 1)) ++end;
                wall_run(level, bio, kFront, kAlongX, (gr + 1) * kCell - 1, gc * kCell, (end + 1) * kCell, 0);
                ++under;
            }
            if (east_edge(gr, gc) && !east_edge(gr - 1, gc)) {
                int end = gr;
                while (east_edge(end + 1, gc)) ++end;
                wall_run(level, bio, kFront, kAlongY, (gc + 1) * kCell - 1, gr * kCell, (end + 1) * kCell, 0);
                ++under;
            }
        }
        // Black, as the designers drew a building's near side (some looks'
        // front walls are lit: seed 3, lattices hanging in the void): the
        // black frame of the shape, else any black wall of its size.
        for (std::size_t q = first_under; q < level.items.size(); ++q) {
            LevelItem& w = level.items[q];
            if (w.shape >= data.shapes.size() || data.black_wall_frames.count({w.shape, w.frame})) continue;
            if (const auto it = data.black_frames.find(w.shape); it != data.black_frames.end()) {
                w.frame = it->second;
                continue;
            }
            const ShapeInfo& sh = data.shapes[w.shape];
            const auto other = std::find_if(data.black_frames.begin(), data.black_frames.end(), [&](const auto& b) {
                const ShapeInfo& bs = data.shapes[b.first];
                return bs.footpad_x == sh.footpad_x && bs.footpad_y == sh.footpad_y && bs.footpad_z == sh.footpad_z;
            });
            if (other != data.black_frames.end()) w.shape = other->first, w.frame = other->second;
        }
        // The lower part closed under the upper one: a black wall under the
        // upper floor's edge, its face lit where the camera sees it (the
        // lower part south or east of it).
        const int across = along_x ? kAlongX : kAlongY;
        if (u.lower_lo) wall_run(level, bio, kFront, across, u.bu + kUnitW - 1, u.c + kUnitW, u.c + 256 - kUnitW, 0);
        else wall_run(level, biome_of(static_cast<std::size_t>(j.parent)), kBack, across, u.bu - 1, u.c + kUnitW, u.c + 256 - kUnitW, 0);
        // The lift: the platform against the upper part, its pad, railings
        // round the shaft at the top, a call box (and its relay) below and
        // above on the corridor's far wall.
        Lift lift;
        lift.link = u.link;
        lift.lower_room = j.parent;
        lift.upper_room = static_cast<int>(k);
        lift.number = static_cast<std::uint8_t>(next_link++);
        const std::int32_t pu0 = u.lower_lo ? u.bu - kLiftSize : u.bu, pu1 = pu0 + kLiftSize;
        const std::int32_t pv0 = u.c + 64, pv1 = pv0 + kLiftSize;
        lift.x0 = x_of(pu0, pv0), lift.y0 = y_of(pu0, pv0);
        lift.x1 = x_of(pu1, pv1), lift.y1 = y_of(pu1, pv1);
        lift.platform = {lift.x1 - 1, lift.y1 - 1, kLiftBottom};
        auto lift_trigger = [&](LevelItem& item) {
            set_trigger_target(item, kShapeLiftPlatform);
            item.map_number = static_cast<std::uint8_t>(item.map_number | kTriggerEquip);
            item.quality = lift.number;
        };
        LevelItem platform = make_item(kShapeLiftPlatform, 0, lift.x1 - 1, lift.y1 - 1, kLiftBottom);
        platform.quality = lift.number;
        level.items.push_back(platform);
        LevelItem pad = make_item(kShapeLiftPad, 0, lift.x1 - 1, lift.y1 - 1, kLiftBottom + 8);
        lift_trigger(pad);
        level.items.push_back(pad);
        const int axis_u = along_x ? kAlongY : kAlongX;
        // A railing filling [ua, ub) x [va, vb), one unit thick, along u or v.
        auto railing = [&](bool along_u, std::int32_t ua, std::int32_t ub, std::int32_t va, std::int32_t vb) {
            const int axis = along_u ? axis_u : across;
            const std::int32_t x0 = x_of(ua, va), y0 = y_of(ua, va), x1 = x_of(ub, vb), y1 = y_of(ub, vb);
            std::int32_t pos = axis == kAlongX ? x0 : y0;
            const std::int32_t end = axis == kAlongX ? x1 : y1;
            for (int q = 0; q < 4; ++q) {
                const std::int32_t len = (8 >> q) * kCell;
                while (end - pos >= len) {
                    if (axis == kAlongX) level.items.push_back(make_item(kRailings[axis][q], 0, pos + len - 1, y1 - 1, kStorey));
                    else level.items.push_back(make_item(kRailings[axis][q], 0, x1 - 1, pos + len - 1, kStorey));
                    pos += len;
                }
            }
        };
        const std::int32_t ru0 = u.lower_lo ? u.bu - kLiftSize - kCell : u.bu, ru1 = ru0 + kLiftSize + kCell;
        railing(true, ru0, ru1, pv0 - kCell, pv0);
        railing(true, ru0, ru1, pv1, pv1 + kCell);
        const std::int32_t end_u = u.lower_lo ? ru0 : ru1 - kCell;
        railing(false, end_u, end_u + kCell, pv0, pv1);
        const std::int32_t edge_u = u.lower_lo ? u.bu : u.bu - kCell;
        railing(false, edge_u, edge_u + kCell, u.c + kUnitW, pv0 - kCell);
        railing(false, edge_u, edge_u + kCell, pv1 + kCell, u.c + 256 - kUnitW);
        lift.box_shape = along_x ? kShapeCallBoxEW : kShapeCallBoxNS;
        const int dir = u.lower_lo ? 1 : -1;
        const std::int32_t bottom_u = u.bu - dir * (kLiftSize + kCell) - (u.lower_lo ? 2 * kCell : 0);
        const std::int32_t top_u = u.bu + dir * 3 * kCell - (u.lower_lo ? 0 : 2 * kCell);
        auto call_box = [&](std::int32_t uu, std::int32_t z) {
            const Spot at = spot_at(uu + 2 * kCell - 1, u.c + 2 * kUnitW - 1, z);
            LevelItem box = make_item(lift.box_shape, 0, at.x, at.y, at.z);
            lift_trigger(box);
            level.items.push_back(box);
            LevelItem relay = make_item(kShapeRelay, 0, at.x, at.y, at.z + 2 * kCell);
            lift_trigger(relay);
            relay.map_number = static_cast<std::uint8_t>(relay.map_number | kTriggerState1);
            level.items.push_back(relay);
            return at;
        };
        lift.bottom_box = call_box(bottom_u, 48);
        lift.top_box = call_box(top_u, kStorey + 48);
        const std::int32_t v_mid = u.c + 128 + 24;
        lift.bottom = spot_at(u.lower_lo ? pu0 - kCell : pu1 + kCell + 47, v_mid, 0);
        lift.top = spot_at(u.lower_lo ? u.bu + kCell + 47 : u.bu - kCell, v_mid, kStorey);
        r.links[static_cast<std::size_t>(u.link)].lift = static_cast<int>(r.lifts.size());
        r.lifts.push_back(lift);
        r.storeys = 2;
        char t[160];
        std::snprintf(t, sizeof t, "  upstairs: room %d, %d things raised, %d walls under it, %d things out of its corridor, a lift at (%d, %d)",
                      u.step, lifted, under, cleared, lift.platform.x, lift.platform.y);
        r.notes.push_back(t);
    }

    char note[640];
    std::string sources;
    for (int m : look_alike_maps(data, options.source_map)) sources += (sources.empty() ? "" : " ") + std::to_string(m);
    if (two_looks) {
        sources += ", behind the first locked door";
        for (int m : maps_b) sources += " " + std::to_string(m);
    }
    std::snprintf(note, sizeof note,
                  "mission%s%s (seed %u) from map %d (rooms of maps %s): %zu rooms, %zu locks, %zu items (%d left behind: "
                  "on no floor, on no wall; %d loose weapons, clips, explosives left on their maps; %zu supplies)",
                  options.plan.empty() ? "" : " ", options.plan.c_str(), options.seed, options.source_map, sources.c_str(), r.rooms.size(), r.locks.size(),
                  level.record_count(), tidied, loose_left_behind, r.supplies.size());
    r.notes.push_back(note);
    r.notes.push_back(mask_note + overhang_note + (corner_posts ? ", " + std::to_string(corner_posts) + " corner posts" : std::string()));
    for (std::size_t k = 0; k < n; ++k) {
        int guards = 0;
        for (const LevelItem& i : level.items) {
            const Rect b = placed[k].box();
            if (i.shape == kShapeMonster && i.frame == 0 && i.x >= b.x0 && i.x < b.x1 && i.y >= b.y0 && i.y < b.y1) ++guards;
        }
        const Rect b = placed[k].box();
        const int called = static_cast<int>(std::count_if(r.reinforcements.begin(), r.reinforcements.end(),
                                                          [&](const Guard& g) { return g.room == static_cast<int>(k); }));
        std::string behind;
        for (const Lock& lock : r.locks) {
            if (lock.room == static_cast<int>(k)) behind = std::string(", behind a ") + lock_name(lock.kind);
        }
        const int armed = static_cast<int>(std::count_if(r.turrets.begin(), r.turrets.end(),
                                                         [&](const Turret& t) { return t.room == static_cast<int>(k); }));
        std::snprintf(note, sizeof note, "  %d %-22s at (%d..%d, %d..%d): %s, %d guard(s)%s%s%s", static_cast<int>(k),
                      purpose_name(steps[k].purpose), b.x0, b.x1, b.y0, b.y1, placed[k].piece->describe().c_str(),
                      guards - called, called ? (", camera calling " + std::to_string(called)).c_str() : "",
                      armed ? (", " + std::to_string(armed) + " gun(s) armed, a panel").c_str() : "",
                      behind.c_str());
        r.notes.push_back(note);
    }
    if (!r.supplies.empty()) {
        std::string line = "  supplies at";
        for (const Spot& at : r.supplies) line += " (" + std::to_string(at.x) + ", " + std::to_string(at.y) + ")";
        r.notes.push_back(line);
    }
    if (guards_added) {
        r.notes.push_back("  guards added: " + std::to_string(guards_added) + ", " + std::to_string(guards_by_cover) +
                          " of them by cover");
    }
    for (const auto& [things, what] : {std::pair{&r.mines, "mines"}, std::pair{&r.barrels, "barrels"}}) {
        if (things->empty()) continue;
        std::string line = std::string("  ") + what + " at";
        for (const Spot& at : *things) line += " (" + std::to_string(at.x) + ", " + std::to_string(at.y) + ")";
        r.notes.push_back(line);
    }
    for (const Steam& st : r.steams) {
        const Link& l = r.links[static_cast<std::size_t>(st.link)];
        r.notes.push_back("  steam at the door of rooms " + std::to_string(l.a) + " and " + std::to_string(l.b) +
                          ", in room " + std::to_string(st.room) + ", its valve in room " + std::to_string(st.valve_room));
    }
    return r;
}

}  // namespace

}  // namespace crusader::editor::gen
