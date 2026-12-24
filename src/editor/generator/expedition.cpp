#include "editor/project.hpp"
#include "editor/generator/expedition.hpp"

#include "core/dtable.hpp"
#include "editor/generator/campaign.hpp"
#include "editor/generator/district.hpp"
#include "editor/item_semantics.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <set>
#include <tuple>

namespace crusader::editor::gen {

// The islands of a map, as the generator takes them, and the zones of each.
struct ZoneCache {
    struct Island {
        District district;
        bool walked = false;
        std::vector<DistrictNav::Reach> zones;  // those worth a visit
        std::string bare;                       // the others
    };
    std::map<int, std::vector<Island>> maps;
    std::map<int, std::vector<LevelItem>> strays;  // by map, what is on no island
};

namespace {

constexpr std::uint16_t kPad = 0x1DB, kCab = 0x21E, kCard = 0x111, kEgg = 0x194;
constexpr std::uint16_t kReaderNS = 0x31D, kReaderEW = 0x31E;
constexpr std::uint16_t kAlarmBox = 0x477;  // on a wall along x: frame 0, along y: 1
constexpr std::uint16_t kSwitchNS = 0x2A3, kSwitchEW = 0x061;  // 2 x 1 x 4, 1 x 2 x 4 cells
constexpr std::uint16_t kEwallNS = 0x32A, kEwallEW = 0x329;    // 6 x 0, 0 x 6 cells
constexpr std::uint16_t kMedikit = 0x351, kClip = 0x33D, kBattery = 0x3A2;
constexpr double kFurnished = 2.5;       // things by square, for a zone without enemies of its own
constexpr std::int32_t kApart = 3264;   // between zones: past TRIGGER's reach (3,200), links never meet
constexpr std::int32_t kMargin = 1024;  // what is seen past a zone's edge goes with it
constexpr std::int32_t kBackdrop = 1536;  // and the building round it, as scenery: past the edge of a large view
constexpr std::size_t kMostItems = 7600;  // of the 9,984 slots of the item table (created items need some)

// The maps whose places differ (the others are later states of the same
// buildings: 4 of 3, 6 of 5, 60 of 1, 42, 55 and 56 of 9...).
// 64, that no mission leads to, is half other than 17; so are 2, 245, 248 and
// 249, places finished and furnished that have no enemies: they get some. 28,
// 47, 69 and 149 are drafts (bare rooms, holes in the floor). A map comes as
// often as it has places to give.
constexpr int kMaps[] = {1, 1, 1, 2, 2, 3, 4, 5, 5, 7, 7, 9, 10, 11, 11, 13, 13, 15, 15, 15, 15, 17, 19, 21, 23, 24, 25, 25, 27, 27, 27, 29, 29, 29,
                         64, 116, 116, 141, 141, 170, 245, 245, 245, 248, 248, 248, 249, 249};

// The places, one by one (a survey of 480 missions): their box, x then y, and
// the maps that show them, in one state or another.
struct Place {
    std::int32_t x0, x1, y0, y1;
    int maps[3];
};
constexpr Place kPlaces[] = {
    {15360, 21504, 16768, 19968, {1, 248}}, {20480, 22016, 9600, 12800, {1}}, {22528, 24576, 13824, 18944, {1}}, {22912, 31232, 2048, 5632, {1, 248}},
    {23552, 32256, 9728, 32256, {1}}, {15296, 23552, 20352, 31232, {2}}, {15360, 21504, 12672, 15872, {2}}, {20480, 23040, 13312, 19968, {3, 4}},
    {26112, 31232, 9472, 25088, {3, 4}}, {4608, 7680, 3328, 9216, {5, 116, 245}}, {12928, 14848, 28160, 30720, {5}},
    {13312, 18944, 18944, 28672, {5, 116, 245}}, {15360, 22016, 10512, 17920, {5, 116, 245}}, {2560, 14848, 12288, 17920, {7, 170}},
    {6144, 15360, 1392, 9728, {7}}, {1024, 6656, 8064, 14336, {9}}, {6976, 14336, 5632, 8192, {9}}, {15360, 20480, 8064, 13824, {10}},
    {2048, 8704, 10240, 18432, {11}}, {10752, 14336, 4096, 7680, {11}}, {12800, 14336, 6656, 10240, {13}}, {16384, 22016, 9728, 18432, {13}},
    {22528, 31232, 21504, 30720, {13}}, {16896, 20480, 3072, 8704, {15}}, {19328, 22016, 26112, 28672, {15}}, {19456, 22528, 16896, 22528, {15}},
    {22016, 25600, 7168, 12288, {15}}, {23552, 26112, 15872, 19456, {15}}, {23936, 26624, 23936, 26624, {15}}, {23936, 26624, 28032, 30720, {15}},
    {28032, 30720, 28160, 30720, {15}}, {10752, 17408, 2560, 15360, {17}}, {18688, 31232, 12288, 17920, {19}}, {24576, 31232, 13312, 31232, {21}},
    {1536, 7680, 10560, 15360, {23}}, {6400, 11264, 15360, 18944, {23}}, {8192, 13312, 3072, 9728, {24}}, {9728, 11776, 21504, 25088, {25, 141}},
    {11264, 13824, 15872, 17920, {25, 141}}, {13312, 17920, 17408, 28672, {25, 141}}, {18944, 20480, 19968, 21504, {25, 141}},
    {24064, 31744, 12288, 24064, {25, 141}}, {1536, 10752, 2560, 14848, {27}}, {10240, 16880, 20992, 27648, {27}}, {12672, 18432, 15360, 19456, {27}},
    {25088, 31232, 26080, 31744, {27}}, {1536, 8192, 2048, 9216, {29}}, {14720, 16384, 2560, 6656, {29}}, {15232, 17408, 15360, 17408, {29}},
    {23040, 27136, 26112, 30208, {29}}, {28672, 31232, 1024, 6656, {29}}, {10752, 18944, 2560, 15360, {64}}, {9728, 11776, 3584, 5120, {116}},
    {5632, 15360, 1408, 10752, {170}}, {19456, 22016, 23552, 26112, {248}}, {25088, 32256, 6656, 32256, {248}}, {26624, 31744, 7168, 31232, {249}},
};
// Drawn at random, two missions in five had a place in common, and one place
// came back in 28 missions of 100. So the places are dealt as cards: the seeds
// 8 k to 8 k + 7 share a pack, that k shuffles, and each has its own hand (the
// menu goes on from the last seed: Game::start_no_limit).
constexpr int kHands = kHandsOfPlaces, kHand = static_cast<int>(std::size(kPlaces)) / kHands;

std::vector<int> review_maps;

bool starts(const std::string& s, const char* with) { return s.rfind(with, 0) == 0; }

std::int64_t dist2(std::int32_t ax, std::int32_t ay, std::int32_t bx, std::int32_t by) {
    const std::int64_t dx = ax - bx, dy = ay - by;
    return dx * dx + dy * dy;
}

LevelItem item(std::uint16_t shape, std::uint8_t frame, std::int32_t x, std::int32_t y, std::int32_t z) {
    LevelItem i;
    i.uid = new_uid();
    i.shape = shape, i.frame = frame, i.x = x, i.y = y, i.z = z;
    return i;
}

// How hard an NPC type is to fight, by its hit points (DTABLE.FLX); 0 for
// who does not fight.
int threat(int type) {
    switch (type) {
        case 4: case 11: case 16: return 1;  // guards (20 to 35), the roaming one
        case 9: case 22: return 3;           // soldiers, grenadiers (100 to 130)
        case 8: return 4;                    // storm troopers (140 to 160)
        case 13: case 15: return 5;          // androids, elites (180 to 200)
        case 10: case 17: return 6;          // thermatrons, enforcers (180 to 250)
        case 19: return 12;                  // the vetron (425 to 625)
        default: return 0;
    }
}
// The gates that DOOR moves without being doors of the walk grid: shapes open
// at the start (a door drawn up, 88 units higher), bars and sliding walls
// (game.cpp's kTriggerDoorShapes, those without a door's class).
constexpr std::uint16_t kGates[] = {0x033, 0x06C, 0x09C, 0x0C2, 0x0CB, 0x0D0, 0x100, 0x107, 0x189, 0x193, 0x1AB, 0x1C7, 0x1ED, 0x1EE,
                                    0x215, 0x289, 0x28F, 0x2D5, 0x2D6, 0x2DA, 0x2DB, 0x30E, 0x312, 0x368, 0x36B, 0x393, 0x394, 0x3AD,
                                    0x3B9, 0x3BA, 0x3BD, 0x3BE, 0x3C6, 0x3C7, 0x400, 0x415, 0x428, 0x43F, 0x440, 0x46A, 0x46B, 0x46C,
                                    0x4D8, 0x53B, 0x53C, 0x53D, 0x53E};
// Characters of the original story: they stay in it.
bool in_story(int type) {
    return type == 3 || type == 6 || type == 12 || type == 14 || type == 18 || type == 20 || type == 21 || type >= 23;
}

// TELEPAD itself is not drawn: it lies 8 units up, on a pad that is. The
// pads of each map (the most used on it), as far from it in x and y.
struct PadLook {
    std::uint16_t shape;
    std::int32_t past;
};
PadLook pad_look(int map) {
    switch (map) {
        case 3: case 7: case 15: case 25: return {0x18E, 0};         // MTELEPAD
        case 10: case 19: case 21: case 29: case 62: return {0x0EF, 16};  // STELEPAD
        case 11: case 17: case 24: return {0x10D, 16};               // GTELEPAD
        default: return {0x188, 16};                                 // RTELEPAD
    }
}

// BLACK8, BLACK16 and the black tile that a TRIGGER takes away.
bool is_cover(std::uint16_t shape) { return shape == 0x003 || shape == 0x00F || shape == 0x21A; }

LevelItem* pad_under(std::vector<LevelItem>& items, const NavSpot& at) {
    for (LevelItem& i : items) {
        if (i.shape == kPad && at.x > i.x - 112 && at.x - 47 <= i.x && at.y > i.y - 112 && at.y - 47 <= i.y && std::abs(i.z - at.z) <= 9) return &i;
    }
    return nullptr;
}

struct Stage {
    District district;                       // its items, those kept
    std::unique_ptr<DistrictNav> nav;        // of the district's own items
    DistrictNav::Reach walk;                 // from its start, as it plays
    std::int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;  // the zone
    NavSpot in, out;
    double squares = 0, furniture = 0;
    int threats = 0, npcs = 0, workers = 0, called = 0, spiders = 0, squad = 0, storeys = 1;
    int always = 0;                          // of the npcs: those there at any difficulty
    std::map<std::uint16_t, double> look;
    int converted = 0, removed = 0, cards = 0, native = 0, locked = 0, switches = 0, boxes = 0, fields = 0, posted = 0;
    std::set<std::uint32_t> sealed;          // doors that stay shut: the zone's bounds in its building
    std::vector<NavSpot> route;              // from in to out, by what it needs
    std::vector<std::pair<std::size_t, std::size_t>> uses;  // (place in route, item in the district's items)
    std::vector<LevelItem> used;             // the items of `uses`
    std::vector<std::pair<LevelItem, std::vector<NavSpot>>> targets;  // the machines he can come to, whole, and from where
    std::vector<LevelItem> backdrop;         // the building round the zone, inert
    std::vector<LevelItem> covers;           // the dark over the rooms of its map
    std::set<std::uint32_t> lone;            // those of `covers` that are on none of its islands
    int patches = 0;                         // small black tiles laid for a large one that went
    std::vector<LevelItem> veil;             // what of it hides rooms until he comes to their door, and what takes it away
    int veiled = 0;                          // those rooms
    std::int32_t dx = 0, dy = 0;
};

class Builder {
public:
    Builder(const GameData& d, const ExpeditionOptions& o) : data(d), options(o), rng(o.seed) {}
    Result build();

private:
    const std::string& cls(std::uint16_t s) const {
        static const std::string none;
        return s < data.class_names.size() && data.scripted[s] ? data.class_names[s] : none;
    }
    void carve(Stage& s, DistrictNav::Reach& zone);
    bool choose(Stage& s, const DistrictNav::Reach& zone);
    bool lock(Stage& s, int barrier);
    int fighters(const Stage& s, const DistrictNav::Reach& zone, int most) const;
    double furniture(const Stage& s, const DistrictNav::Reach& zone) const;
    std::vector<LevelItem> new_posts(const Stage& s, const std::vector<std::pair<std::int32_t, std::int32_t>>& taken, int wanted);
    bool open_ways(Stage& s);
    bool plan_route(Stage& s) const;
    bool slides_on_route(const Stage& s) const;
    bool add_lock(Stage& s);
    // A place on a wall for something a cell or two wide.
    struct OnWall {
        bool along_x;  // the wall's run
        std::int32_t x, y, z;
        int id;  // the spot before it
    };
    std::vector<OnWall> on_walls(const Stage& s);
    bool add_switch(Stage& s, const std::vector<std::size_t>& walls);
    void add_alarm_box(Stage& s);
    bool add_wall(Stage& s, std::size_t had);
    bool add_field(Stage& s);
    void hide_rooms(Stage& s);
    bool behind_black(const Stage& s, std::int32_t x, std::int32_t y, int z) const;
    void find_targets(Stage& s);
    void set_objective(const std::vector<Stage>& stages, std::vector<Objective::Target> cards);
    void scrub(Stage& s);
    void thin_out(Stage& s, int cap, int rank, bool last);
    bool pick(std::vector<Stage>& stages, int wanted);
    int free_link(const std::vector<LevelItem>& items, int from, int to) const;
    std::vector<int> places(const Stage& s, std::int32_t half) const;

    const GameData& data;
    const ExpeditionOptions& options;
    Rng rng;
    Result r;
    int fields = 0;       // energy fields in the zones taken
    std::string refused;  // the zones looked at and left, and why
};

int Builder::free_link(const std::vector<LevelItem>& items, int from, int to) const {
    std::set<int> used;
    for (const LevelItem& i : items) {
        used.insert(i.quality_low());
        if (i.shape == kShapeTriggerEgg) used.insert(i.quality_high()), used.insert(i.map_number);
    }
    for (int k = from; from < to ? k <= to : k >= to; k += from < to ? 1 : -1) if (!used.count(k)) return k;
    return 0;
}

// Reached spots with a clear floor of `half` units around their middle, on a
// coarse mesh.
std::vector<int> Builder::places(const Stage& s, std::int32_t half) const {
    std::vector<int> out;
    for (const auto& [key, id] : s.walk.index) {
        const NavSpot& at = s.walk.spots[static_cast<std::size_t>(id)];
        if ((at.x / 16 % 3) || (at.y / 16 % 3)) continue;
        if (s.nav->clear(at, half) && !s.nav->on_lift(at)) out.push_back(id);
    }
    // Those the camera sees, when there are some.
    std::vector<int> seen;
    for (int id : out) if (s.nav->in_view(s.walk.spots[static_cast<std::size_t>(id)])) seen.push_back(id);
    if (seen.size() >= 4) return seen;
    return out;
}

// How many enemies the player can meet in a zone, up to `most`.
int Builder::fighters(const Stage& s, const DistrictNav::Reach& zone, int most) const {
    const auto& items = s.district.items;
    int n = 0;
    for (std::size_t k = 0; k < items.size() && n < most; ++k) {
        const LevelItem& place = items[k];
        if (place.shape != kShapeMonster || place.frame != 0 || place.quality_low() == 0 || !s.nav->touches(zone, k)) continue;
        n += std::any_of(items.begin(), items.end(), [&](const LevelItem& kind) {
            return kind.shape == kShapeMonster && kind.frame == 1 && kind.quality_low() == place.quality_low() && threat(kind.npc_number) > 0 &&
                   !in_story(kind.npc_number) && std::abs(kind.x - place.x) <= kMonsterRange && std::abs(kind.y - place.y) <= kMonsterRange;
        });
    }
    return n;
}

// Things that stand or lie in a zone, by square of 512 units: an office has
// ten and more, the top of a wall or a bare plain none.
double Builder::furniture(const Stage& s, const DistrictNav::Reach& zone) const {
    std::map<std::pair<int, int>, std::pair<int, int>> floor;
    for (const NavSpot& at : zone.spots) {
        const auto [it, first] = floor.insert({{at.x / 64, at.y / 64}, {at.z, at.z}});
        it->second = {std::min(it->second.first, at.z), std::max(it->second.second, at.z)};
    }
    int n = 0;
    for (const LevelItem& i : s.district.items) {
        if (i.shape >= data.shapes.size()) continue;
        const ShapeInfo& b = data.shapes[i.shape];
        if (b.is(ShapeInfo::kEditor) || b.footpad_z == 0 || b.footpad_z >= 11) continue;
        const auto it = floor.find({i.x / 64, i.y / 64});
        n += it != floor.end() && i.z >= it->second.first - 8 && i.z <= it->second.second + 48;
    }
    return n / std::max(1.0, zone.squares());
}

// Posts of our own, where the designers left too few or none: most by the
// way, their back to something, apart from each other, never at the arrival
// nor at the pad out.
// Whether the black tiles of the scenery hide that point from the player: the
// tile's point on the same spot of the screen is further along x and y by twice
// the height between them.
bool Builder::behind_black(const Stage& s, std::int32_t x, std::int32_t y, int z) const {
    return std::any_of(s.backdrop.begin(), s.backdrop.end(), [&](const LevelItem& t) {
        if (!is_cover(t.shape) || t.z < z + 10) return false;
        const ShapeInfo& tile = data.shapes[t.shape];
        const std::int32_t tx = x + 2 * (t.z - z), ty = y + 2 * (t.z - z);
        return tx <= t.x && tx > t.x - tile.footpad_x * 16 && ty <= t.y && ty > t.y - tile.footpad_y * 16;
    });
}

std::vector<LevelItem> Builder::new_posts(const Stage& s, const std::vector<std::pair<std::int32_t, std::int32_t>>& taken, int wanted) {
    std::vector<std::pair<int, int>> list;  // (draw, spot)
    std::set<std::pair<int, int>> way;
    for (const NavSpot& at : s.route) way.insert({at.x / 128, at.y / 128});
    for (int id : places(s, 32)) {
        const NavSpot& at = s.walk.spots[static_cast<std::size_t>(id)];
        const std::int32_t x = at.x - 23, y = at.y - 23;
        if (dist2(x, y, s.in.x - 23, s.in.y - 23) < 448 * 448 || dist2(x, y, s.out.x - 23, s.out.y - 23) < 160 * 160 || behind_black(s, at.x - 7, at.y - 7, at.z + 30)) continue;
        bool by = false, on = false;
        for (int c = 0; c < 25; ++c) by = by || way.count({x / 128 + c % 5 - 2, y / 128 + c / 5 - 2});
        on = way.count({x / 128, y / 128}) != 0;
        bool back = false;
        for (std::int32_t d : {48, 64, 80}) back = back || s.nav->solid_at(x - d, y, at.z + 40) || s.nav->solid_at(x, y - d, at.z + 40) || s.nav->solid_at(x + d, y, at.z + 40) || s.nav->solid_at(x, y + d, at.z + 40);
        // (The smaller the draw, the sooner taken.)
        list.push_back({rng.below(1000) + (by ? 0 : 500) + (back ? 0 : 400) + (on ? 200 : 0), id});
    }
    std::sort(list.begin(), list.end());
    std::vector<std::pair<std::int32_t, std::int32_t>> stood = taken;
    std::vector<LevelItem> out;
    for (const auto& [draw, id] : list) {
        if (static_cast<int>(out.size()) >= 2 * wanted) break;
        const NavSpot& at = s.walk.spots[static_cast<std::size_t>(id)];
        const std::int32_t x = at.x - 7, y = at.y - 7;
        if (std::any_of(stood.begin(), stood.end(), [&](const auto& o) { return dist2(x, y, o.first, o.second) < 288 * 288; })) continue;
        // What the zones of the originals have: guards, soldiers, a few of the others.
        constexpr int kTypes[] = {4, 4, 4, 4, 4, 9, 9, 9, 9, 22, 22, 8, 8, 15, 13};
        const auto pair = make_monster_pair(x, y, at.z, kTypes[rng.below(static_cast<int>(std::size(kTypes)))], 1);
        out.push_back(pair.first), out.push_back(pair.second);
        stood.push_back({x, y});
    }
    return out;
}

// A part of a zone too large for a mission: from a place of it, door after
// door, until there is enough. The doors around stay shut: these bounds are
// the building's own, and another seed walks another part of it.
void Builder::carve(Stage& s, DistrictNav::Reach& zone) {
    const double wanted = 12 + rng.below(20);
    if (zone.squares() <= wanted + 6) return;
    auto& items = s.district.items;
    const auto& barriers = s.nav->barriers();
    if (barriers.empty() || zone.index.empty()) return;
    // From where the designers let the player in, else from anywhere open.
    std::vector<int> from;
    s.walk = zone;
    for (const LevelItem& i : items) {
        NavSpot at;
        const std::int32_t mid = i.shape == kPad ? 32 : 0;
        if (i.shape != kPad && !(i.shape == kEgg && i.frame == 1)) continue;
        if (s.nav->stand(i.x - mid, i.y - mid, i.z, 48, at)) if (const int id = zone.find(at); id >= 0) from.push_back(id);
    }
    if (from.empty() || rng.chance(60)) {
        const std::vector<int> open = places(s, 72);
        if (!open.empty()) from.assign(1, open[static_cast<std::size_t>(rng.below(static_cast<int>(open.size())))]);
    }
    if (from.empty()) return;
    const NavSpot start = zone.spots[static_cast<std::size_t>(from[static_cast<std::size_t>(rng.below(static_cast<int>(from.size())))])];
    const auto beside = [&](int a, int b) {
        const auto &p = barriers[static_cast<std::size_t>(a)], &q = barriers[static_cast<std::size_t>(b)];
        return std::abs(p.z - q.z) <= 8 && p.x0 <= q.x1 + 16 && p.x1 >= q.x0 - 16 && p.y0 <= q.y1 + 16 && p.y1 >= q.y0 - 16;
    };
    std::set<int> opened, met;
    DistrictNav::Reach part;
    for (int round = 0; round < 80; ++round) {
        part = s.nav->reach(start, opened, false, true);
        std::vector<int> list;
        for (const NavSpot& at : part.spots) {
            for (int b : s.nav->across(at)) if (!opened.count(b) && std::find(list.begin(), list.end(), b) == list.end()) list.push_back(b);
        }
        met = std::set<int>(list.begin(), list.end());
        if (list.empty() || part.squares() >= wanted) break;
        const int next = list[static_cast<std::size_t>(rng.below(std::min<int>(4, static_cast<int>(list.size()))))];
        for (int b = 0; b < static_cast<int>(barriers.size()); ++b) if (b == next || beside(b, next)) opened.insert(b);
    }
    if (part.squares() < 7 || part.squares() > 48) return;
    std::set<int> shut;
    for (int b : met) for (int o = 0; o < static_cast<int>(barriers.size()); ++o) if ((o == b || beside(o, b)) && !opened.count(o)) shut.insert(o);
    for (int b : shut) {
        LevelItem& i = items[barriers[static_cast<std::size_t>(b)].item];
        i.quality = 0;
        s.sealed.insert(i.uid);
    }
    zone = std::move(part);
    s.nav = std::make_unique<DistrictNav>(data, items);
}

// Where the player comes in and gets out: from a place the designers use for
// that (a pad, a lift cab, an arrival) when the zone has one, to the place
// farthest from it on foot, a lock counting for a long walk.
bool Builder::choose(Stage& s, const DistrictNav::Reach& zone) {
    // The pad of arrival: 7 x 7 cells of clear floor, or one that is there.
    // (Never without one: a pad sets the scripts' "teleporting" flag, that
    // only leaving a pad clears; without it no pad leads anywhere any more.)
    std::vector<int> starts_at;
    const auto& items = s.district.items;
    for (std::size_t k = 0; k < items.size(); ++k) {
        const LevelItem& i = items[k];
        if (i.shape != kPad && !(i.shape == kEgg && i.frame == 1)) continue;
        NavSpot at;
        const std::int32_t mid = i.shape == kPad ? 32 : 0;
        if (s.nav->stand(i.x - mid, i.y - mid, i.z, 48, at)) {
            if (const int id = zone.find(at); id >= 0 && (i.shape == kPad || s.nav->clear(at, 72))) starts_at.push_back(id);
        }
    }
    s.walk = zone;
    const std::vector<int> open = places(s, 72);
    if (open.size() < 2) return false;
    if (starts_at.empty()) {
        // None: an end of the zone, the place farthest from any other.
        int far = open.front();
        for (int id : open) if (zone.steps[static_cast<std::size_t>(id)] > zone.steps[static_cast<std::size_t>(far)]) far = id;
        starts_at.push_back(far);
    }
    std::set<int> all;
    for (std::size_t b = 0; b < s.nav->barriers().size(); ++b) {
        if (!s.sealed.count(items[s.nav->barriers()[b].item].uid)) all.insert(static_cast<int>(b));
    }
    const NavSpot in = zone.spots[static_cast<std::size_t>(starts_at[static_cast<std::size_t>(rng.below(static_cast<int>(starts_at.size())))])];
    s.walk = s.nav->reach(in, all);
    // One of the farthest places: the seed does not always end a zone alike.
    std::vector<std::pair<int, int>> ends;
    for (int id : places(s, 72)) ends.push_back({s.walk.steps[static_cast<std::size_t>(id)], id});
    if (ends.empty()) return false;
    std::sort(ends.rbegin(), ends.rend());
    const int least = ends.front().first * 3 / 4;
    std::size_t n = 0;
    while (n < ends.size() && ends[n].first >= least) ++n;
    int end = ends[static_cast<std::size_t>(rng.below(static_cast<int>(n)))].second;
    // The designers' own pad, when one is about as far.
    std::vector<int> pads;
    for (const LevelItem& i : items) {
        NavSpot at;
        if (i.shape != kPad || !s.nav->stand(i.x - 32, i.y - 32, i.z, 24, at) || std::abs(at.z - i.z) > 1) continue;
        if (const int id = s.walk.find(at); id >= 0 && s.walk.steps[static_cast<std::size_t>(id)] >= least * 3 / 4) pads.push_back(id);
    }
    if (!pads.empty()) end = pads[static_cast<std::size_t>(rng.below(static_cast<int>(pads.size())))];
    if (s.walk.steps[static_cast<std::size_t>(end)] < 160) return false;
    s.in = in;
    s.out = s.walk.spots[static_cast<std::size_t>(end)];
    // The pads: the designers' own where there is one, else one like theirs,
    // on which he stands 8 units higher. (In the items from now on: the way
    // is looked for with them, a lintel too low over them bars it.)
    for (NavSpot* at : {&s.in, &s.out}) {
        if (pad_under(s.district.items, *at)) continue;
        const PadLook look = pad_look(s.district.map);
        s.district.items.push_back(item(look.shape, 0, at->x + 32 + look.past, at->y + 32 + look.past, at->z));
        at->z += 8;
        s.district.items.push_back(item(kPad, 0, at->x + 32, at->y + 32, at->z));
    }
    // The other pads led elsewhere in their building: they go, when there is a
    // floor under them, for a pad in sight to be a way on or back.
    std::set<std::uint32_t> gone;
    const LevelItem* const kept[] = {pad_under(s.district.items, s.in), pad_under(s.district.items, s.out)};
    for (const LevelItem& i : s.district.items) {
        if (i.shape == kPad && &i != kept[0] && &i != kept[1]) gone.insert(i.uid);
        if (i.shape != 0x188 && i.shape != 0x18E && i.shape != 0x0EF && i.shape != 0x10D) continue;
        const std::int32_t x = i.x - data.shapes[i.shape].footpad_x * 8, y = i.y - data.shapes[i.shape].footpad_y * 8;
        const auto over = [&](const LevelItem* p) { return p && std::abs(p->x - 24 - x) < 64 && std::abs(p->y - 24 - y) < 64 && std::abs(p->z - i.z) <= 16; };
        if (over(kept[0]) || over(kept[1])) continue;
        const bool floor = std::any_of(s.district.items.begin(), s.district.items.end(), [&](const LevelItem& f) {
            if (f.shape >= data.shapes.size() || is_cover(f.shape) || data.black_floors.count({f.shape, f.frame})) return false;
            const ShapeInfo& b = data.shapes[f.shape];
            return b.is(ShapeInfo::kSolid) && b.footpad_z == 0 && b.footpad_x >= 4 && f.z == i.z && x <= f.x && x > f.x - b.footpad_x * 16 &&
                   y <= f.y && y > f.y - b.footpad_y * 16;
        });
        if (floor) gone.insert(i.uid);
    }
    std::erase_if(s.district.items, [&](const LevelItem& i) { return i.uid != 0 && gone.count(i.uid); });
    return true;
}

// A card reader for a door that had none, beside it as the designers set
// theirs: on the face of its wall that the camera sees, when the player comes
// from that side.
bool Builder::lock(Stage& s, int barrier) {
    const auto& barriers = s.nav->barriers();
    const auto& b = barriers[static_cast<std::size_t>(barrier)];
    std::vector<LevelItem>& items = s.district.items;
    const LevelItem door = items[b.item];
    const bool along_x = b.x1 - b.x0 > b.y1 - b.y0;
    std::int32_t x0 = b.x0, y0 = b.y0, x1 = b.x1, y1 = b.y1;
    std::vector<std::size_t> leaves;
    for (const auto& o : barriers) {
        if (o.wall || std::abs(items[o.item].z - door.z) > 8 || o.x0 > b.x1 + 16 || o.x1 < b.x0 - 16 || o.y0 > b.y1 + 16 || o.y1 < b.y0 - 16) continue;
        leaves.push_back(o.item);
        if (items[o.item].shape != door.shape) return false;
        x0 = std::min(x0, o.x0), y0 = std::min(y0, o.y0), x1 = std::max(x1, o.x1), y1 = std::max(y1, o.y1);
    }
    const int number = free_link(items, 31, 1);
    if (!number) return false;
    for (int k = 0; k < 8; ++k) {
        const std::int32_t past = 48 + 16 * (k / 2);
        const std::int32_t along = k % 2 == 0 ? (along_x ? x1 : y1) - 1 + past : (along_x ? x0 : y0) - past + 32;
        const std::int32_t rx = along_x ? along : door.x + 16, ry = along_x ? door.y + 16 : along, rz = door.z + 48;
        // The wall behind it, over its whole width; nothing before it.
        bool fits = true;
        for (std::int32_t a : {along - 24, along - 8}) {
            const std::int32_t line = along_x ? door.y - 8 : door.x - 8, front = line + 24;
            for (std::int32_t z : {rz, rz + 24}) fits = fits && s.nav->solid_at(along_x ? a : line, along_x ? line : a, z);
            for (std::int32_t d : {0, 16, 32, 48}) {
                for (std::int32_t z : {door.z + 12, door.z + 40, rz + 16}) fits = fits && !s.nav->solid_at(along_x ? a : front + d, along_x ? front + d : a, z);
            }
        }
        if (!fits) continue;
        LevelItem reader = item(along_x ? kReaderNS : kReaderEW, 0, rx, ry, rz);
        set_trigger_target(reader, door.shape);
        reader.map_number = static_cast<std::uint8_t>(reader.map_number | 7);
        reader.quality = static_cast<std::uint16_t>(3 << 8 | number);
        items.push_back(reader);
        {
            const DistrictNav nav(data, items);
            if (!nav.touches(s.walk, items.size() - 1)) {
                items.pop_back();
                continue;
            }
        }
        for (std::size_t l : leaves) items[l].quality = static_cast<std::uint16_t>(number);
        ++s.locked;
        return true;
    }
    return false;
}

// The zone's barriers: what the designers' switches, panels and cards open
// stays so; a card that stayed on its map is laid where the player can fetch
// it; a door whose opener stayed behind opens on its own; an energy wall that
// nothing cuts any more goes.
bool Builder::open_ways(Stage& s) {
    std::vector<LevelItem>& items = s.district.items;
    std::set<std::uint32_t> seen;
    for (int round = 0; round < 60; ++round) {
        s.nav = std::make_unique<DistrictNav>(data, items);
        s.walk = s.nav->reach(s.in);
        const auto& barriers = s.nav->barriers();
        // The shut barriers met, the nearest first.
        std::vector<int> met;
        for (const NavSpot& at : s.walk.spots) {
            for (int b : s.nav->across(at)) {
                if (s.walk.opened_in[static_cast<std::size_t>(b)] < 0 && !s.sealed.count(items[barriers[static_cast<std::size_t>(b)].item].uid) && std::find(met.begin(), met.end(), b) == met.end()) met.push_back(b);
            }
        }
        if (met.empty()) {
            s.native = 0;
            for (int by : s.walk.opened_by) s.native += by >= 0;
            return s.walk.find(s.out) >= 0 && plan_route(s) && !slides_on_route(s);
        }
        const auto& b = barriers[static_cast<std::size_t>(met.front())];
        // A card reader within reach: its card, far from the way.
        bool done = false;
        for (std::size_t c : b.controls) {
            const int number = items[c].quality_low();
            if (!starts(cls(items[c].shape), "CARD_") || number < 1 || number > 31 || !s.nav->touches(s.walk, c)) continue;
            std::vector<std::pair<std::int64_t, int>> spots;
            for (int id : places(s, 32)) {
                const NavSpot& at = s.walk.spots[static_cast<std::size_t>(id)];
                // (Two cards in one place: he would take the wrong one.)
                if (std::any_of(items.begin(), items.end(), [&](const LevelItem& i) { return i.shape == kCard && dist2(i.x, i.y, at.x - 16, at.y - 16) < 96 * 96; })) continue;
                spots.push_back({s.walk.steps[static_cast<std::size_t>(id)] + std::int64_t{(std::abs(at.x - items[c].x) + std::abs(at.y - items[c].y)) / 16}, id});
            }
            if (spots.empty()) break;
            std::sort(spots.rbegin(), spots.rend());
            const NavSpot at = s.walk.spots[static_cast<std::size_t>(spots[static_cast<std::size_t>(rng.below(std::max<int>(1, static_cast<int>(spots.size()) / 12)))].second)];
            LevelItem card = item(kCard, 0, at.x - 16, at.y - 16, at.z);
            card.quality = static_cast<std::uint16_t>(number);
            items.push_back(card);
            ++s.cards;
            done = true;
            break;
        }
        if (done) continue;
        const LevelItem door = items[b.item];
        if (b.wall) {
            // Its switch stayed behind: another one, on a wall he can reach.
            if (s.switches < 2 && s.walk.squares() >= 2) {
                std::vector<std::size_t> walls;
                for (const auto& o : barriers) {
                    if (o.wall && std::abs(o.z - b.z) <= 8 && o.x0 <= b.x1 + 16 && o.x1 >= b.x0 - 16 && o.y0 <= b.y1 + 16 && o.y1 >= b.y0 - 16) walls.push_back(o.item);
                }
                if (seen.insert(door.uid).second && rng.chance(75) && add_switch(s, walls)) continue;
            }
            items.erase(items.begin() + static_cast<std::ptrdiff_t>(b.item));
            ++s.removed;
            continue;
        }
        // A card door, one in two; not at the very first steps.
        if (seen.insert(door.uid).second && s.locked < 2 && s.walk.squares() >= 3 && rng.chance(65) && lock(s, met.front())) continue;
        // The door's leaves, on a link of their own, and the egg that opens them.
        const int link = free_link(items, 254, 32);
        if (!link) return false;
        std::int32_t x0 = b.x0, y0 = b.y0, x1 = b.x1, y1 = b.y1;
        for (const auto& o : barriers) {
            if (o.wall || std::abs(items[o.item].z - door.z) > 8 || o.x0 > b.x1 + 16 || o.x1 < b.x0 - 16 || o.y0 > b.y1 + 16 || o.y1 < b.y0 - 16) continue;
            items[o.item].quality = static_cast<std::uint16_t>(link);
            x0 = std::min(x0, o.x0), y0 = std::min(y0, o.y0), x1 = std::max(x1, o.x1), y1 = std::max(y1, o.y1);
        }
        LevelItem egg = item(kShapeTriggerEgg, 0, (x0 + x1) / 2, (y0 + y1) / 2, door.z);
        egg.quality = kEggDoor;
        egg.npc_number = 0x44;
        egg.map_number = static_cast<std::uint8_t>(link);
        items.push_back(egg);
        ++s.converted;
    }
    return false;
}

// The walls that face the camera, by the places where the player can stand:
// where nothing hangs yet.
std::vector<Builder::OnWall> Builder::on_walls(const Stage& s) {
    const std::vector<LevelItem>& items = s.district.items;
    std::vector<OnWall> list;
    for (int id : places(s, 24)) {
        const NavSpot& at = s.walk.spots[static_cast<std::size_t>(id)];
        const std::int32_t mx = at.x - 23, my = at.y - 23, z = at.z + 40;
        if (!s.nav->in_view(at)) continue;
        for (const bool along_x : {true, false}) {
            // The wall behind it, the first solid towards the north or the west.
            const std::int32_t x = along_x ? (mx / 16) * 16 + 15 : 0, y = along_x ? 0 : (my / 16) * 16 + 15;
            std::int32_t face = (along_x ? my : mx) / 16 * 16 + 15;
            int far = 0;
            while (far < 7 && !s.nav->solid_at(along_x ? x : face, along_x ? face : y, z)) face -= 16, ++far;
            if (far == 7) continue;
            bool fits = true;
            for (std::int32_t a : {0, -16}) {
                for (std::int32_t h : {-32, -16, 0, 16, 31, 40}) fits = fits && s.nav->solid_at(along_x ? x + a : face, along_x ? face : y + a, z + h);
                for (std::int32_t d : {16, 32, 48, 64}) {
                    for (std::int32_t h : {-28, 0, 16, 31}) fits = fits && !s.nav->solid_at(along_x ? x + a : face + d, along_x ? face + d : y + a, z + h);
                }
            }
            if (!fits) continue;
            const OnWall p{along_x, along_x ? x : face + 16, along_x ? face + 16 : y, z, id};
            // Nothing hangs there yet, nor a door opens there.
            const auto clash = [&](const LevelItem& i) {
                if (i.shape >= data.shapes.size() || std::abs(i.x - p.x) > 320 || std::abs(i.y - p.y) > 320) return false;
                const ShapeInfo& b = data.shapes[i.shape];
                if (b.is(ShapeInfo::kEditor)) return false;
                const bool door = cls(i.shape).find("DOOR") != std::string::npos;
                const std::int32_t w = std::max<int>(1, b.footpad_x) * 16, d = std::max<int>(1, b.footpad_y) * 16, g = door ? 112 : 0;
                // (The wall itself lies behind; the floor below.)
                return i.x - w - g < p.x && i.x + g > p.x - (along_x ? 32 : 16) && i.y - d - g < p.y && i.y + g > p.y - (along_x ? 16 : 32) &&
                       i.z < p.z + 32 && i.z + std::max<int>(b.footpad_z * 8, 24) > p.z;
            };
            if (std::none_of(items.begin(), items.end(), clash)) list.push_back(p);
        }
    }
    return list;
}

// The box that switches the alarm off. The card readers are dead while it
// sounds: a zone has one that the player reaches before anything shut.
void Builder::add_alarm_box(Stage& s) {
    std::vector<LevelItem>& items = s.district.items;
    const DistrictNav::Reach first = s.nav->reach(s.in, {}, false);
    for (std::size_t k = 0; k < items.size(); ++k) if (items[k].shape == kAlarmBox && s.nav->touches(first, k)) return;
    std::vector<OnWall> list = on_walls(s);
    // (It is solid: off the way, that may run along the wall.)
    std::erase_if(list, [&](const OnWall& p) {
        return first.find(s.walk.spots[static_cast<std::size_t>(p.id)]) < 0 || std::any_of(s.route.begin(), s.route.end(), [&](const NavSpot& at) {
                   return at.x > p.x - 16 && at.x - 48 < p.x && at.y > p.y - 16 && at.y - 48 < p.y && at.z < p.z + 24 && at.z + 80 > p.z;
               });
    });
    while (!list.empty()) {
        const auto k = static_cast<std::size_t>(rng.below(static_cast<int>(list.size())));
        const OnWall p = list[k];
        list.erase(list.begin() + static_cast<std::ptrdiff_t>(k));
        items.push_back(item(kAlarmBox, p.along_x ? 0 : 1, p.x, p.y, p.z));
        if (s.nav->touches(first, items.size() - 1)) {
            ++s.boxes;
            return;
        }
        items.pop_back();
    }
}

// The switch of energy walls that lost theirs, or of new ones: on a wall
// that faces the camera, where the player can come before he crosses them.
bool Builder::add_switch(Stage& s, const std::vector<std::size_t>& walls) {
    std::vector<LevelItem>& items = s.district.items;
    const LevelItem wall = items[walls.front()];
    std::set<std::uint16_t> others;
    for (std::size_t w : walls) if (items[w].shape != wall.shape) others.insert(items[w].shape);
    const int link = free_link(items, 200, 33);
    if (!link) return false;
    struct Place : OnWall {
        std::int64_t score;
    };
    std::vector<Place> list;
    for (const OnWall& p : on_walls(s)) {
        const NavSpot& at = s.walk.spots[static_cast<std::size_t>(p.id)];
        const std::int32_t mx = at.x - 23, my = at.y - 23;
        // Not next to what it cuts, nor in the first steps.
        if (std::abs(mx - wall.x) > 2800 || std::abs(my - wall.y) > 2800 || dist2(mx, my, wall.x, wall.y) < 256 * 256) continue;
        // (Two switches side by side: he would try both.)
        if (std::any_of(items.begin(), items.end(), [&](const LevelItem& i) { return (i.shape == kSwitchNS || i.shape == kSwitchEW) && dist2(i.x, i.y, mx, my) < 320 * 320; })) continue;
        list.push_back({p, static_cast<std::int64_t>(s.walk.steps[static_cast<std::size_t>(p.id)]) + rng.below(60)});
    }
    std::sort(list.begin(), list.end(), [](const Place& a, const Place& b) { return a.score != b.score ? a.score > b.score : a.x != b.x ? a.x < b.x : a.y < b.y; });
    // One of the farther half: he goes and looks for it.
    for (int tries = 0; tries < 4 && !list.empty(); ++tries) {
        const auto k = static_cast<std::size_t>(rng.below(std::max<int>(1, static_cast<int>(list.size()) / 2)));
        const Place p = list[k];
        list.erase(list.begin() + static_cast<std::ptrdiff_t>(k));
        LevelItem user = item(p.along_x ? kSwitchNS : kSwitchEW, 0, p.x, p.y, p.z);
        set_trigger_target(user, wall.shape);
        user.map_number = static_cast<std::uint8_t>(user.map_number | 7);
        user.quality = static_cast<std::uint16_t>(1 << 8 | link);
        items.push_back(user);
        if (s.nav->touches(s.walk, items.size() - 1)) {
            // (Those of the other direction go by a relay beside it.)
            for (std::uint16_t shape : others) {
                LevelItem relay = item(0x4B1, 0, p.x, p.y, p.z + 4);
                relay.quality = user.quality;
                set_trigger_target(relay, shape);
                relay.map_number = static_cast<std::uint8_t>(relay.map_number | 7);
                items.push_back(relay);
            }
            for (std::size_t w : walls) items[w].quality = static_cast<std::uint16_t>((items[w].quality & 0xFF00) | link);
            ++s.switches;
            return true;
        }
        items.pop_back();
    }
    return false;
}

// An energy wall across a narrow passage of the way, that the designers left
// open: where walls stand at both its ends, up to 20 cells apart.
bool Builder::add_wall(Stage& s, std::size_t had) {
    struct Gap {
        std::int32_t x, y, z;  // its far end
        int cells;
        bool along_x;
    };
    std::vector<Gap> gaps;
    std::set<std::tuple<std::int32_t, std::int32_t, bool>> met;
    for (std::size_t k = s.route.size() / 4; k < s.route.size() * 9 / 10; ++k) {
        const NavSpot& at = s.route[k];
        if (!s.nav->across(at).empty()) continue;
        const std::int32_t mx = (at.x - 23) / 16 * 16 + 15, my = (at.y - 23) / 16 * 16 + 15;
        for (const bool along_x : {true, false}) {
            const auto solid = [&](std::int32_t a, std::int32_t h) { return s.nav->solid_at(along_x ? a : mx, along_x ? my : a, at.z + h); };
            const std::int32_t mid = along_x ? mx : my;
            std::int32_t lo = mid, hi = mid;
            while (mid - lo < 288 && !solid(lo - 16, 40)) lo -= 16;
            while (hi - mid < 288 && !solid(hi + 16, 40)) hi += 16;
            const int cells = (hi - lo) / 16 + 1;
            if (cells < 5 || cells > 20) continue;
            // (Not beside another one.)
            if (std::any_of(s.nav->barriers().begin(), s.nav->barriers().end(), [&](const auto& o) { return o.wall && dist2(o.x0, o.y0, mx, my) < 480 * 480; })) continue;
            bool fits = true;
            for (std::int32_t h : {8, 24, 40, 56, 72, 84}) {
                fits = fits && solid(lo - 16, h) && solid(hi + 16, h);
                for (std::int32_t a = lo; a <= hi && fits; a += 16) fits = !solid(a, h);
            }
            if (!fits || !met.insert({along_x ? hi : mx, along_x ? my : hi, along_x}).second) continue;
            gaps.push_back({along_x ? hi : mx, along_x ? my : hi, at.z, cells, along_x});
        }
    }
    const std::vector<LevelItem> before = s.district.items;
    const int locked = s.locked, cards = s.cards, converted = s.converted, removed = s.removed, switches = s.switches;
    for (int tries = 0; tries < 8 && !gaps.empty(); ++tries) {
        const auto k = static_cast<std::size_t>(rng.below(static_cast<int>(gaps.size())));
        const Gap g = gaps[k];
        gaps.erase(gaps.begin() + static_cast<std::ptrdiff_t>(k));
        std::vector<LevelItem>& items = s.district.items;
        std::vector<std::size_t> walls;
        // (Pieces of 6 cells side by side; they overlap in a passage between two sizes.)
        const int pieces = (g.cells + 5) / 6;
        for (int p = 0; p < pieces; ++p) {
            const int c = pieces == 1 ? 0 : (g.cells - 6) * p / (pieces - 1);
            items.push_back(item(g.along_x ? kEwallNS : kEwallEW, 0, g.x - (g.along_x ? c * 16 : 0), g.y - (g.along_x ? 0 : c * 16), g.z));
            walls.push_back(items.size() - 1);
        }
        s.nav = std::make_unique<DistrictNav>(data, items);
        s.walk = s.nav->reach(s.in);
        // It must bar the way: no other goes round it.
        if (s.walk.find(s.out) < 0 && s.walk.squares() >= 2 && add_switch(s, walls) && open_ways(s) && s.uses.size() > had) return true;
        items = before;
        s.locked = locked, s.cards = cards, s.converted = converted, s.removed = removed, s.switches = switches;
        if (!open_ways(s)) return false;
    }
    return true;
}

// An energy field round the pad out, in a hall without a door nor a narrow
// passage: a square of 12 cells, but for the sides where a wall stands or the
// floor ends. Its switch is somewhere in the zone.
bool Builder::add_field(Stage& s) {
    constexpr int kSide = 12, kPiece = 6, kPadSide = 7;
    if (fields >= 2) return true;  // (enough of them in the mission)
    const std::vector<LevelItem> before = s.district.items;
    std::vector<LevelItem>& items = s.district.items;
    const LevelItem* pad = pad_under(items, s.out);
    if (!pad) return false;
    const std::int32_t px = pad->x | 15, py = pad->y | 15;
    // The floor round the pad, a step lower as a rule.
    std::int32_t z = s.out.z;
    for (const NavSpot& at : s.walk.spots) if (std::abs(at.x - s.out.x) < 160 && std::abs(at.y - s.out.y) < 160 && at.z >= s.out.z - 16) z = std::min(z, at.z);
    // The cells he walks over there: the others bar the way already.
    std::set<std::pair<int, int>> cells;
    for (const NavSpot& at : s.walk.spots) {
        if (std::abs(at.x - s.out.x) > 320 || std::abs(at.y - s.out.y) > 320 || std::abs(at.z - z) > 9) continue;
        for (int c = 0; c < 9; ++c) cells.insert({at.x / 16 - c % 3, at.y / 16 - c / 3});
    }
    const auto open = [&](std::int32_t x, std::int32_t y) { return cells.count({x / 16, y / 16}) != 0; };
    std::vector<std::vector<LevelItem>> rings;
    for (int o = 0; o < 16; ++o) {
        // (The pad off the field's sides.)
        const std::int32_t x1 = px + (o % 4 + 1) * 16, y1 = py + (o / 4 + 1) * 16;  // the last cells inside
        if (x1 - kSide * 16 > px - kPadSide * 16 || y1 - kSide * 16 > py - kPadSide * 16) continue;
        std::vector<LevelItem> ring;
        bool fits = true;
        for (const bool along_x : {true, false}) {
            for (const std::int32_t line : {(along_x ? y1 : x1) + 16, (along_x ? y1 : x1) - kSide * 16}) {
                for (int p = 0; p < kSide / kPiece; ++p) {
                    const std::int32_t end = (along_x ? x1 : y1) - p * kPiece * 16;
                    int free = 0;
                    for (int c = 0; c < kPiece; ++c) free += along_x ? open(end - c * 16, line) : open(line, end - c * 16);
                    if (free == kPiece) ring.push_back(item(along_x ? kEwallNS : kEwallEW, 0, along_x ? end : line, along_x ? line : end, z));
                    fits = fits && (free == kPiece || free == 0);
                }
            }
        }
        if (fits && ring.size() >= 2) rings.push_back(std::move(ring));
    }
    const int locked = s.locked, cards = s.cards, converted = s.converted, removed = s.removed, switches = s.switches;
    for (int tries = 0; tries < 3 && !rings.empty(); ++tries) {
        const auto k = static_cast<std::size_t>(rng.below(static_cast<int>(rings.size())));
        std::vector<std::size_t> walls;
        for (const LevelItem& i : rings[k]) items.push_back(i), walls.push_back(items.size() - 1);
        rings.erase(rings.begin() + static_cast<std::ptrdiff_t>(k));
        s.nav = std::make_unique<DistrictNav>(data, items);
        s.walk = s.nav->reach(s.in);
        if (s.walk.find(s.out) < 0 && s.walk.squares() >= 2 && add_switch(s, walls) && open_ways(s) && !s.uses.empty()) {
            ++s.fields;
            return true;
        }
        items = before;
        s.locked = locked, s.cards = cards, s.converted = converted, s.removed = removed, s.switches = switches;
        if (!open_ways(s)) return false;
    }
    return true;
}

// A zone whose doors all open by themselves is a walk: one of those on the
// way gets a card reader, and its card lies somewhere before it; or an energy
// wall bars a passage. False when the zone has no way through any more.
bool Builder::add_lock(Stage& s) {
    const std::size_t had = s.uses.size();
    const bool wall_first = rng.chance(40);
    if (wall_first && !add_wall(s, had)) return false;
    if (s.uses.size() > had) return true;
    std::vector<int> doors;
    const auto& barriers = s.nav->barriers();
    for (std::size_t k = 0; k < s.route.size(); ++k) {
        // (Not at the first steps: the card needs somewhere to lie.)
        if (k * 6 < s.route.size()) continue;
        for (int b : s.nav->across(s.route[k])) {
            const auto& door = barriers[static_cast<std::size_t>(b)];
            // (Nor one that something of the zone opens already.)
            if (!door.wall && s.walk.opened_by[static_cast<std::size_t>(b)] < 0 && std::find(doors.begin(), doors.end(), b) == doors.end()) doors.push_back(b);
        }
    }
    const std::vector<LevelItem> items = s.district.items;
    const int locked = s.locked, cards = s.cards, converted = s.converted, removed = s.removed, switches = s.switches;
    for (int tries = 0; tries < 5 && !doors.empty(); ++tries) {
        const auto k = static_cast<std::size_t>(rng.below(static_cast<int>(doors.size())));
        const int door = doors[k];
        doors.erase(doors.begin() + static_cast<std::ptrdiff_t>(k));
        if (lock(s, door) && open_ways(s) && s.uses.size() > had) return true;
        s.district.items = items;
        s.locked = locked, s.cards = cards, s.converted = converted, s.removed = removed, s.switches = switches;
        if (!open_ways(s)) return false;
    }
    if (!wall_first && !add_wall(s, had)) return false;
    return !s.uses.empty() || add_field(s);
}

// A door slides aside by its own length: into a wall, as a rule. One that
// would come to rest across the way (an opening without a wall beside it)
// makes the zone unfit.
bool Builder::slides_on_route(const Stage& s) const {
    const auto& barriers = s.nav->barriers();
    std::set<int> passed;
    for (const NavSpot& at : s.route) for (int b : s.nav->across(at)) passed.insert(b);
    for (int k : passed) {
        const auto& b = barriers[static_cast<std::size_t>(k)];
        if (b.wall) continue;
        const bool along_x = b.x1 - b.x0 > b.y1 - b.y0;
        const std::int32_t length = along_x ? b.x1 - b.x0 : b.y1 - b.y0;
        for (int side : {-1, 1}) {
            const std::int32_t dx = along_x ? side * length : 0, dy = along_x ? 0 : side * length;
            // (Not over the other leaf: the two slide apart.)
            if (std::any_of(barriers.begin(), barriers.end(), [&](const auto& o) {
                    return &o != &b && std::abs(o.z - b.z) <= 8 && o.x0 < b.x1 + dx && o.x1 > b.x0 + dx && o.y0 < b.y1 + dy && o.y1 > b.y0 + dy;
                })) continue;
            for (const NavSpot& at : s.route) {
                if (at.x >= b.x0 + dx && at.x - 47 < b.x1 + dx && at.y >= b.y0 + dy && at.y - 47 < b.y1 + dy && at.z < b.z + 88 && at.z + 80 > b.z) return true;
            }
        }
    }
    return false;
}

// The way from the start to the exit, step by step: first to what opens the
// barriers across it, in the order the player can open them.
bool Builder::plan_route(Stage& s) const {
    const auto& items = s.district.items;
    const DistrictNav::Reach& full = s.walk;
    std::set<int> needed;
    std::vector<int> look_at{full.find(s.out)};
    const auto card_of = [&](std::size_t reader) {
        for (std::size_t q = 0; q < items.size(); ++q) {
            if (items[q].shape == kCard && items[q].quality_low() == items[reader].quality_low() && s.nav->touches(full, q)) return static_cast<int>(q);
        }
        return -1;
    };
    while (!look_at.empty()) {
        int id = look_at.back();
        look_at.pop_back();
        for (; id >= 0; id = full.from[static_cast<std::size_t>(id)]) {
            for (int b : s.nav->across(full.spots[static_cast<std::size_t>(id)])) {
                const int by = full.opened_by[static_cast<std::size_t>(b)];
                if (by < 0 || !needed.insert(b).second) continue;
                int spot = -1;
                if (s.nav->touches(full, static_cast<std::size_t>(by), &spot)) look_at.push_back(spot);
                if (starts(cls(items[static_cast<std::size_t>(by)].shape), "CARD_")) {
                    if (const int card = card_of(static_cast<std::size_t>(by)); card >= 0 && s.nav->touches(full, static_cast<std::size_t>(card), &spot)) look_at.push_back(spot);
                }
            }
        }
    }
    std::vector<int> order(needed.begin(), needed.end());
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return full.opened_in[static_cast<std::size_t>(a)] < full.opened_in[static_cast<std::size_t>(b)]; });
    std::set<int> open;
    std::set<std::size_t> held;
    s.route.assign(1, s.in);
    s.uses.clear();
    const auto go = [&](auto&& target) {
        const DistrictNav::Reach r = s.nav->reach(s.route.back(), open, false);
        int id = target(r);
        if (id < 0) return false;
        std::vector<NavSpot> leg;
        for (; id >= 0; id = r.from[static_cast<std::size_t>(id)]) leg.push_back(r.spots[static_cast<std::size_t>(id)]);
        s.route.insert(s.route.end(), leg.rbegin() + 1, leg.rend());
        return true;
    };
    const auto go_to_item = [&](std::size_t k) {
        const bool ok = go([&](const DistrictNav::Reach& r) {
            int spot = -1;
            return s.nav->touches(r, k, &spot) ? spot : -1;
        });
        if (ok) s.uses.push_back({s.route.size() - 1, k});
        return ok;
    };
    for (int b : order) {
        if (open.count(b)) continue;
        const auto by = static_cast<std::size_t>(full.opened_by[static_cast<std::size_t>(b)]);
        if (starts(cls(items[by].shape), "CARD_")) {
            const int card = card_of(by);
            if (card < 0) return false;
            if (held.insert(static_cast<std::size_t>(card)).second && !go_to_item(static_cast<std::size_t>(card))) return false;
        }
        if (!go_to_item(by)) return false;
        // It opens all the barriers of its link at once.
        for (std::size_t o = 0; o < s.nav->barriers().size(); ++o) {
            const auto& c = s.nav->barriers()[o].controls;
            if (std::find(c.begin(), c.end(), by) != c.end()) open.insert(static_cast<int>(o));
        }
    }
    return go([&](const DistrictNav::Reach& r) { return r.find(s.out); });
}

// On the original maps many a room is dark until its door opens: black tiles
// (0x21A) lie over it, that an egg or a panel of the mission takes away. Tiles
// are laid over rooms behind the zone's doors, at the height of their walls,
// with an egg at each door: a ONCEEGG fires its link, and the relays beside it
// (0x4B1: a shape and what to do, 7) take away the tiles of that link.
void Builder::hide_rooms(Stage& s) {
    const auto& spots = s.walk.spots;
    // The rooms: what is walked in one piece between the doors.
    std::map<std::pair<int, int>, std::vector<int>> at;
    std::vector<int> room(spots.size(), -1);  // -2: in a doorway
    std::vector<std::vector<int>> doors(spots.size());
    for (std::size_t k = 0; k < spots.size(); ++k) {
        at[{spots[k].x >> 4, spots[k].y >> 4}].push_back(static_cast<int>(k));
        for (int b : s.nav->across(spots[k])) if (!s.nav->barriers()[static_cast<std::size_t>(b)].wall) doors[k].push_back(b);
        if (!doors[k].empty()) room[k] = -2;
    }
    struct Dark {
        std::vector<int> spots;
        std::set<int> doors;
        bool lift = false, start = false;
    };
    std::vector<Dark> rooms;
    const int start = s.walk.find(s.in);
    for (std::size_t k = 0; k < spots.size(); ++k) {
        if (room[k] != -1) continue;
        const int id = static_cast<int>(rooms.size());
        Dark d;
        d.spots.push_back(static_cast<int>(k));
        room[k] = id;
        for (std::size_t q = 0; q < d.spots.size(); ++q) {
            const NavSpot& a = spots[static_cast<std::size_t>(d.spots[q])];
            d.lift = d.lift || s.nav->on_lift(a);
            d.start = d.start || d.spots[q] == start;
            for (const auto& [dx, dy] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) {
                const auto it = at.find({(a.x >> 4) + dx, (a.y >> 4) + dy});
                if (it == at.end()) continue;
                for (int o : it->second) {
                    if (std::abs(spots[static_cast<std::size_t>(o)].z - a.z) > 9) continue;
                    if (room[static_cast<std::size_t>(o)] == -2) for (int b : doors[static_cast<std::size_t>(o)]) d.doors.insert(b);
                    if (room[static_cast<std::size_t>(o)] == -1) room[static_cast<std::size_t>(o)] = id, d.spots.push_back(o);
                }
            }
        }
        rooms.push_back(std::move(d));
    }
    // The floors and the walls, cell by cell.
    constexpr int kRound = 24;
    std::int32_t x0 = kMapSize, y0 = kMapSize, x1 = 0, y1 = 0;
    for (const NavSpot& a : spots) x0 = std::min(x0, a.x), y0 = std::min(y0, a.y), x1 = std::max(x1, a.x), y1 = std::max(y1, a.y);
    const int c0 = (x0 >> 4) - kRound, r0 = (y0 >> 4) - kRound, w = (x1 >> 4) - c0 + kRound, h = (y1 >> 4) - r0 + kRound;
    const auto cell = [&](int c, int r) { return static_cast<std::size_t>(r * w + c); };
    std::vector<std::uint8_t> ground(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));  // 1 floor, 2 wall
    for (const LevelItem& i : s.district.items) {
        if (i.shape >= data.shapes.size()) continue;
        const ShapeInfo& b = data.shapes[i.shape];
        const std::string& n = cls(i.shape);
        const bool door = n.find("DOOR") != std::string::npos;
        const bool floor = b.footpad_z == 0 && b.footpad_x >= 4 && b.footpad_y >= 4 && b.is(ShapeInfo::kSolid) && !is_cover(i.shape);
        const bool wall = b.footpad_z >= 8 && (b.is(ShapeInfo::kFixed) || door) && (b.footpad_x <= 2 || b.footpad_y <= 2) && b.is(ShapeInfo::kSolid);
        if (!floor && !wall) continue;
        const bool m = i.flags & kFlagMirrored;
        const int fx = std::max<int>(1, m ? b.footpad_y : b.footpad_x), fy = std::max<int>(1, m ? b.footpad_x : b.footpad_y);
        for (int r = std::max(0, (i.y >> 4) - r0 - fy + 1); r <= std::min(h - 1, (i.y >> 4) - r0); ++r) {
            for (int c = std::max(0, (i.x >> 4) - c0 - fx + 1); c <= std::min(w - 1, (i.x >> 4) - c0); ++c) ground[cell(c, r)] |= floor ? 1 : 2;
        }
    }
    std::vector<int> whose(ground.size(), -1);  // the room walked there; -2 a doorway
    for (std::size_t k = 0; k < spots.size(); ++k) {
        for (int q = 0; q < 9; ++q) {
            int& o = whose[cell((spots[k].x >> 4) - c0 - q % 3, (spots[k].y >> 4) - r0 - q / 3)];
            if (o == -1 || room[k] == -2) o = room[k];
        }
    }
    // The floor that nobody walks, cut off by walls: between a wall and a
    // slanting one, under the roof of a block.
    std::vector<int> pocket(ground.size(), -1);
    std::vector<std::vector<std::pair<int, int>>> pockets;
    for (int r0_ = 0; r0_ < h; ++r0_) {
        for (int c0_ = 0; c0_ < w; ++c0_) {
            if ((ground[cell(c0_, r0_)] & 3) != 1 || whose[cell(c0_, r0_)] != -1 || pocket[cell(c0_, r0_)] != -1) continue;
            const int id = static_cast<int>(pockets.size());
            std::vector<std::pair<int, int>> in{{c0_, r0_}};
            pocket[cell(c0_, r0_)] = id;
            bool shut = true;
            for (std::size_t q = 0; q < in.size(); ++q) {
                for (const auto& [dc, dr] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) {
                    const int c = in[q].first + dc, r = in[q].second + dr;
                    if (c < 0 || r < 0 || c >= w || r >= h || (ground[cell(c, r)] & 3) != 1 || pocket[cell(c, r)] == id) continue;
                    if (whose[cell(c, r)] != -1) shut = false;
                    else pocket[cell(c, r)] = id, in.push_back({c, r});
                }
            }
            if (!shut || in.size() > 1024) in.clear();
            pockets.push_back(std::move(in));
        }
    }
    // The roofs (floors nobody walks) as high as the tiles, that would show.
    std::set<std::pair<int, int>> roofs;
    for (const LevelItem& i : s.district.items) {
        if (i.shape >= data.shapes.size() || is_cover(i.shape) || i.z < 88) continue;
        const ShapeInfo& b = data.shapes[i.shape];
        if (b.footpad_z != 0 || b.footpad_x < 2 || b.footpad_y < 2 || b.is(ShapeInfo::kEditor)) continue;
        for (int q = 0; q < b.footpad_x * b.footpad_y; ++q) roofs.insert({(i.x >> 4) - c0 - q % b.footpad_x, (i.y >> 4) - r0 - q / b.footpad_x});
    }
    for (std::size_t id = 0; id < rooms.size(); ++id) {
        const Dark& d = rooms[id];
        if (d.start || d.lift || d.doors.empty() || d.spots.size() < 60) continue;
        int low = 255, high = 0;
        for (int k : d.spots) low = std::min(low, spots[static_cast<std::size_t>(k)].z), high = std::max(high, spots[static_cast<std::size_t>(k)].z);
        if (high - low > 24 || low > 120) continue;
        // Its floor, up to the walls.
        std::vector<std::uint8_t> area(ground.size());
        std::vector<std::pair<int, int>> cells;
        bool alone = true;
        const auto take = [&](int c, int r) {
            if (c < 0 || r < 0 || c >= w || r >= h || area[cell(c, r)] || !(ground[cell(c, r)] & 1) || (ground[cell(c, r)] & 2) || whose[cell(c, r)] == -2) return;
            if (whose[cell(c, r)] >= 0 && whose[cell(c, r)] != static_cast<int>(id)) {
                alone = false;
                return;
            }
            area[cell(c, r)] = 1, cells.push_back({c, r});
        };
        for (int k : d.spots) for (int q = 0; q < 9; ++q) take((spots[static_cast<std::size_t>(k)].x >> 4) - c0 - q % 3, (spots[static_cast<std::size_t>(k)].y >> 4) - r0 - q / 3);
        for (std::size_t q = 0; q < cells.size() && alone; ++q) {
            const auto [c, r] = cells[q];
            take(c + 1, r), take(c - 1, r), take(c, r + 1), take(c, r - 1);
        }
        // (Not one that opens on another over a railing, nor a hall.)
        if (!alone || cells.size() > 8 * 1024 || cells.size() < 64 || !rng.chance(75)) continue;
        // The pockets beside it are as dark.
        for (std::size_t q = 0; q < cells.size(); ++q) {
            for (int n = 0; n < 49; ++n) {
                const int c = cells[q].first + n % 7 - 3, r = cells[q].second + n / 7 - 3;
                if (c < 0 || r < 0 || c >= w || r >= h || area[cell(c, r)] || pocket[cell(c, r)] < 0) continue;
                for (const auto& [pc, pr] : pockets[static_cast<std::size_t>(pocket[cell(c, r)])]) if (!area[cell(pc, pr)]) area[cell(pc, pr)] = 1, cells.push_back({pc, pr});
            }
        }
        // What a tile may lie on: the floor, the posts and partitions in it, and
        // the walls round it that are no other place's (their lit tops would
        // draw the room's outline in the dark).
        std::vector<std::pair<int, int>> tops;
        std::vector<int> barred(static_cast<std::size_t>(w + 1) * static_cast<std::size_t>(h + 1));  // summed
        const auto sum = [&](int c, int r) -> int& { return barred[static_cast<std::size_t>(r * (w + 1) + c)]; };
        for (int r = 0; r < h; ++r) {
            for (int c = 0; c < w; ++c) {
                const auto side = [&](int dc, int dr) {
                    for (int q = 1; q <= 3; ++q) {
                        const int cc = c + dc * q, rr = r + dr * q;
                        if (cc >= 0 && rr >= 0 && cc < w && rr < h && area[cell(cc, rr)]) return true;
                    }
                    return false;
                };
                bool may = area[cell(c, r)] || !ground[cell(c, r)];
                // (Over the void, it hides what lies 12 cells behind.)
                if (!ground[cell(c, r)] && c >= 12 && r >= 12 && (ground[cell(c - 12, r - 12)] & 3) == 1 && !area[cell(c - 12, r - 12)]) may = false;
                if (!may && (ground[cell(c, r)] & 2)) {
                    // (Two rooms often have a wall each, side by side: the
                    // nearer place is the one it belongs to.)
                    int by = 4, other = 4;
                    for (int q = 0; q < 49; ++q) {
                        const int cc = c + q % 7 - 3, rr = r + q / 7 - 3, far = std::max(std::abs(q % 7 - 3), std::abs(q / 7 - 3));
                        if (cc < 0 || rr < 0 || cc >= w || rr >= h) continue;
                        if (area[cell(cc, rr)]) by = std::min(by, far);
                        else if (whose[cell(cc, rr)] == -2 || (ground[cell(cc, rr)] & 3) == 1) other = std::min(other, far);
                    }
                    may = other > 1 && ((side(1, 0) && side(-1, 0)) || (side(0, 1) && side(0, -1)));
                    if (!may && by < other) may = true, tops.push_back({c, r});
                }
                sum(c + 1, r + 1) = sum(c, r + 1) + sum(c + 1, r) - sum(c, r) + !may;
            }
        }
        const auto fits = [&](int c, int r, int size) {
            return c >= 0 && r >= 0 && c + size <= w && r + size <= h && sum(c + size, r + size) - sum(c, r + size) - sum(c + size, r) + sum(c, r) == 0;
        };
        std::vector<LevelItem> tiles;
        std::vector<std::uint8_t> dark(ground.size());
        std::sort(cells.begin(), cells.end(), [](const auto& a, const auto& b) { return std::tie(a.second, a.first) < std::tie(b.second, b.first); });
        std::size_t bare = 0;
        const std::size_t floors = cells.size();
        // Floor that ends on the void, without a wall before it, is hidden by
        // tiles as far past its edge.
        for (std::size_t n = 0; n < floors; ++n) {
            const auto [c, r] = cells[n];
            bool behind = c + 12 >= w || r + 12 >= h || ground[cell(c + 12, r + 12)];
            for (int q = 1; q < 12 && !behind; ++q) behind = (ground[cell(c + q, r + q)] & 2) != 0;
            if (!behind) tops.push_back({c + 12, r + 12});
        }
        cells.insert(cells.end(), tops.begin(), tops.end());
        std::vector<std::uint8_t> want(ground.size());
        for (const auto& [c, r] : cells) want[cell(c, r)] = 1;
        for (std::size_t n = 0; n < cells.size(); ++n) {
            const auto [c, r] = cells[n];
            if (dark[cell(c, r)]) continue;
            int tc = -1, tr = -1, size = 0;
            // The one that hides the most (they go one a frame: the fewer the
            // better), the large before the small.
            int most = 0;
            for (int side : {16, 8}) {
                for (int q = 0; q < side * side && most < side * side; ++q) {
                    const int fc = c - q % side, fr = r - q / side;
                    if (!fits(fc, fr, side)) continue;
                    int fresh = 0;
                    for (int a = 0; a < side * side; ++a) fresh += want[cell(fc + a % side, fr + a / side)] && !dark[cell(fc + a % side, fr + a / side)];
                    if (fresh > most) most = fresh, tc = fc, tr = fr, size = side;
                }
                if (size) break;
            }
            if (!size) {
                bare += n < floors;
                continue;
            }
            for (int q = 0; q < size * size; ++q) dark[cell(tc + q % size, tr + q / size)] = 1;
            tiles.push_back(item(size == 16 ? 0x21A : 0x003, 0, (c0 + tc + size) * 16 - 1, (r0 + tr + size) * 16 - 1, low / 8 * 8 + 96));
        }
        for (std::size_t n = 0, laid = tiles.size(); n < laid; ++n) {
            // (Higher, a tile hides a cell further: not the top of a lit wall.)
            const int side = tiles[n].shape == 0x21A ? 16 : 8;
            for (int part = 0; part < (side == 16 ? 4 : 1); ++part) {
                const int c = (tiles[n].x >> 4) - c0 - part % 2 * 8, r = (tiles[n].y >> 4) - r0 - part / 2 * 8;
                bool roof = false;
                for (int q = 0; q < 64 && !roof; ++q) roof = roofs.count({c - q % 8, r - q / 8}) != 0;
                if (roof && fits(c - 8, r - 8, 8)) tiles.push_back(item(0x003, 0, (c0 + c) * 16 + 15, (r0 + r) * 16 + 15, tiles[n].z + 8));
            }
        }
        if (bare * 50 > floors || tiles.size() > 64) continue;
        // (All within a TRIGGER's reach of each door.)
        if (std::any_of(d.doors.begin(), d.doors.end(), [&](int b) {
                const auto& door = s.nav->barriers()[static_cast<std::size_t>(b)];
                return std::any_of(tiles.begin(), tiles.end(), [&](const LevelItem& c) { return std::abs(c.x - door.x0) > 3000 || std::abs(c.y - door.y0) > 3000; });
            })) continue;
        std::vector<LevelItem> all = s.district.items;
        all.insert(all.end(), s.veil.begin(), s.veil.end());
        const int link = free_link(all, 254, 32);
        if (!link) break;
        for (LevelItem& c : tiles) {
            c.quality = static_cast<std::uint16_t>(link);
            s.veil.push_back(c);
        }
        for (int b : d.doors) {
            const auto& door = s.nav->barriers()[static_cast<std::size_t>(b)];
            // (The place of a player in the doorway; from as far as the door
            // opens on its own, else once he is at it.)
            LevelItem egg = item(kShapeTriggerEgg, 0, (door.x0 + door.x1) / 2 + 24, (door.y0 + door.y1) / 2 + 24, door.z);
            egg.quality = 1, egg.npc_number = door.automatic ? 0x44 : 0x22, egg.map_number = static_cast<std::uint8_t>(link);
            s.veil.push_back(egg);
            for (int shape : {0x21A, 0x003}) {
                if (std::none_of(tiles.begin(), tiles.end(), [&](const LevelItem& c) { return c.shape == shape; })) continue;
                LevelItem relay = item(0x4B1, 0, egg.x, egg.y, egg.z + (shape == 0x003 ? 8 : 4));
                relay.quality = static_cast<std::uint16_t>(0x100 | link), relay.npc_number = static_cast<std::uint8_t>(shape & 0xFF);
                relay.map_number = static_cast<std::uint8_t>((shape >> 8) << 5 | 7);
                s.veil.push_back(relay);
            }
        }
        ++s.veiled;
    }
}

// What belongs to the original mission rather than to the place goes: its
// teleports, its films and flags, the camera's moves; and what lies too far
// from the zone to be seen from it.
// The machines worth an objective that the player can walk up to, with nothing
// in between: what he touches, he can shoot.
void Builder::find_targets(Stage& s) {
    s.targets.clear();
    for (std::size_t k = 0; k < s.district.items.size(); ++k) {
        const LevelItem& i = s.district.items[k];
        if (!Objective::kind_of(i.shape) || i.frame >= Objective::whole_frames(i.shape)) continue;
        const ShapeInfo& b = data.shapes[i.shape];
        const bool m = i.flags & kFlagMirrored;
        const std::int32_t w = (m ? b.footpad_y : b.footpad_x) * 16, d = (m ? b.footpad_x : b.footpad_y) * 16;
        std::vector<NavSpot> from;
        for (const NavSpot& at : s.walk.spots) {
            // (48 units between his box and its own at most; for a shot, energy walls
            // that he can turn off are up again soon.)
            if (at.x < i.x - w - 48 || at.x - 48 > i.x + 48 || at.y < i.y - d - 48 || at.y - 48 > i.y + 48) continue;
            if (std::abs(at.z - i.z) > 24 || from.size() >= 12) continue;
            if (std::any_of(from.begin(), from.end(), [&](const NavSpot& o) { return dist2(o.x, o.y, at.x, at.y) < 40 * 40; }) || !s.nav->clear_way(at, k, &s.walk) || !s.nav->clear_way(at, k, nullptr, true)) continue;
            from.push_back(at);
        }
        if (from.size() >= 4) s.targets.push_back({i, std::move(from)});
    }
}

// What the mission asks for: machines of one kind when two zones have some, and
// not all of them; else whatever machines there are; or enemies; or the cards
// laid for that.
void Builder::set_objective(const std::vector<Stage>& stages, std::vector<Objective::Target> cards) {
    constexpr int kAny = Objective::kAny;
    Objective of[kAny + 1];
    std::set<int> zones[kAny + 1];
    for (std::size_t k = 0; k < stages.size(); ++k) {
        for (const auto& [i, from] : stages[k].targets) {
            Objective::Target t{i.shape, i.x + stages[k].dx, i.y + stages[k].dy, i.z, static_cast<int>(k)};
            for (const NavSpot& at : from) t.from.push_back({at.x + stages[k].dx, at.y + stages[k].dy, at.z});
            for (int kind : {Objective::kind_of(i.shape), kAny}) of[kind].targets.push_back(t), zones[kind].insert(static_cast<int>(k));
        }
    }
    std::string note = "  machines within reach:";
    std::vector<int> kinds;
    for (int k = 1; k <= kAny; ++k) {
        note += " " + std::to_string(of[k].targets.size()) + " in " + std::to_string(zones[k].size()) + " zones" + (k < kAny ? "," : "");
        if (k < kAny && of[k].targets.size() >= 3 && zones[k].size() >= 2) kinds.push_back(k);
    }
    if (kinds.empty() && !of[kAny].targets.empty()) kinds.push_back(kAny);
    // One mission in three, or without machines: enemies, three in five of
    // those that are there from the start.
    int enemies = 0;
    for (const Stage& s : stages) enemies += s.always;
    if (cards.size() >= 3) {
        const int laid = static_cast<int>(cards.size());
        r.objective.kind = Objective::kCards;
        r.objective.targets = std::move(cards);
        r.objective.count = std::clamp((laid * 3 + 2) / 4, 2, laid);
        note += "; objective: " + std::to_string(r.objective.count) + " of the " + std::to_string(laid) + " cards";
    } else if (enemies >= 10 && (kinds.empty() || rng.chance(33))) {
        r.objective.kind = Objective::kEnemies;
        r.objective.count = std::min(enemies * 3 / 5, 40);
        note += "; objective: " + std::to_string(r.objective.count) + " of the " + std::to_string(enemies) + " enemies";
    } else if (!kinds.empty()) {
        const int kind = kinds[static_cast<std::size_t>(rng.below(static_cast<int>(kinds.size())))];
        r.objective = std::move(of[kind]);
        r.objective.kind = kind;
        const int n = static_cast<int>(r.objective.targets.size());
        r.objective.count = std::clamp((n * 2 + 2) / 3, std::min(n, 2), 8);
        note += "; objective: " + std::to_string(r.objective.count) + " of kind " + std::to_string(kind);
    }
    r.notes.push_back(note);
}

void Builder::scrub(Stage& s) {
    s.x0 = s.y0 = kMapSize, s.x1 = s.y1 = 0;
    std::set<std::pair<int, int>> near;
    std::map<int, int> heights;
    for (const auto& [key, id] : s.walk.index) {
        const NavSpot& at = s.walk.spots[static_cast<std::size_t>(id)];
        s.x0 = std::min(s.x0, at.x - 47), s.y0 = std::min(s.y0, at.y - 47), s.x1 = std::max(s.x1, at.x + 1), s.y1 = std::max(s.y1, at.y + 1);
        near.insert({at.x / 256, at.y / 256});
        ++heights[(at.z + 24) / 48];
    }
    s.storeys = 0;
    for (const auto& [h, n] : heights) s.storeys += n * 20 >= static_cast<int>(s.walk.index.size());
    const auto seen = [&](const LevelItem& i, int blocks) {
        const int bx = i.x / 256, by = i.y / 256;
        for (int y = by - blocks; y <= by + blocks; ++y) {
            for (auto it = near.lower_bound({bx - blocks, 0}); it != near.end() && it->first <= bx + blocks; ++it) {
                if (it->second == y) return true;
            }
        }
        return false;
    };
    // What the player sees of the building: the floors that go on from where he
    // walks, pits and railed places too, up to the walls and the shut doors.
    // The rooms behind them, cut anywhere by the margin, would float in the void.
    constexpr int kPad16 = 80;
    const int c0 = s.x0 / 16 - kPad16, r0 = s.y0 / 16 - kPad16, w = (s.x1 - s.x0) / 16 + 2 * kPad16, h = (s.y1 - s.y0) / 16 + 2 * kPad16;
    std::vector<std::uint8_t> ground(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));  // 1 floor, 2 wall, 4 seen
    const auto cells = [&](const LevelItem& i, int grow, auto&& f) {
        const ShapeInfo& b = data.shapes[i.shape];
        const bool m = i.flags & kFlagMirrored;
        const int fx = std::max<int>(1, m ? b.footpad_y : b.footpad_x), fy = std::max<int>(1, m ? b.footpad_x : b.footpad_y);
        for (int r = std::max(0, i.y / 16 - r0 - fy + 1 - grow); r <= std::min(h - 1, i.y / 16 - r0 + grow); ++r) {
            for (int c = std::max(0, i.x / 16 - c0 - fx + 1 - grow); c <= std::min(w - 1, i.x / 16 - c0 + grow); ++c) f(ground[static_cast<std::size_t>(r * w + c)]);
        }
    };
    for (const LevelItem& i : s.district.items) {
        if (i.shape >= data.shapes.size()) continue;
        const ShapeInfo& b = data.shapes[i.shape];
        if (!b.is(ShapeInfo::kSolid) || is_cover(i.shape) || data.black_floors.count({i.shape, i.frame})) continue;
        if (b.footpad_z == 0 && b.footpad_x >= 4 && b.footpad_y >= 4) cells(i, 0, [](std::uint8_t& c) { c |= 1; });
        const std::string& n = cls(i.shape);
        if (b.footpad_z >= 8 && (b.is(ShapeInfo::kFixed) || n.find("DOOR") != std::string::npos) && (b.footpad_x <= 2 || b.footpad_y <= 2)) cells(i, 0, [](std::uint8_t& c) { c |= 2; });
    }
    std::vector<std::pair<int, int>> queue;
    for (const auto& [key, id] : s.walk.index) {
        const NavSpot& at = s.walk.spots[static_cast<std::size_t>(id)];
        for (int c = 0; c < 9; ++c) {
            const int cc = at.x / 16 - c0 - c % 3, rr = at.y / 16 - r0 - c / 3;
            std::uint8_t& g = ground[static_cast<std::size_t>(rr * w + cc)];
            if (!(g & 4)) g |= 4, queue.push_back({cc, rr});
        }
    }
    for (std::size_t q = 0; q < queue.size(); ++q) {
        for (const auto& d : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) {
            const int c = queue[q].first + d.first, r = queue[q].second + d.second;
            if (c < 0 || r < 0 || c >= w || r >= h) continue;
            std::uint8_t& g = ground[static_cast<std::size_t>(r * w + c)];
            if ((g & 7) == 1) g |= 4, queue.push_back({c, r});
        }
    }
    const auto in_sight = [&](const LevelItem& i, int grow) {
        bool yes = false;
        cells(i, grow, [&](std::uint8_t& c) { yes = yes || (c & 4); });
        return yes;
    };
    // The way's cells and heights: nothing may come across it later.
    std::map<std::pair<int, int>, std::pair<int, int>> way;
    for (const NavSpot& at : s.route) {
        for (int c = 0; c < 9; ++c) {
            const auto [it, first] = way.insert({{at.x / 16 - c % 3, at.y / 16 - c / 3}, {at.z, at.z}});
            it->second = {std::min(it->second.first, at.z), std::max(it->second.second, at.z)};
        }
    }
    const auto on_way = [&](const ShapeInfo& b, const LevelItem& i, int z0, int z1) {
        for (int y = 0; y < std::max<int>(1, b.footpad_y); ++y) {
            for (int x = 0; x < std::max<int>(1, b.footpad_x); ++x) {
                const auto it = way.find({i.x / 16 - x, i.y / 16 - y});
                if (it != way.end() && z1 > it->second.first && z0 < it->second.second + 80) return true;
            }
        }
        return false;
    };
    // (A sliding door, open, lies its own length aside.)
    const auto slides_on_way = [&](const ShapeInfo& b, const LevelItem& i) {
        // (Its open shape can be a mere edge: a door's 6 cells are looked at.)
        for (const bool along_x : {false, true}) {
            if (along_x ? b.footpad_y >= 4 : b.footpad_x >= 4) continue;
            ShapeInfo door = b;
            door.footpad_x = along_x ? 6 : 1, door.footpad_y = along_x ? 1 : 6;
            LevelItem to = i;
            for (int d : {-96, 96}) {
                to.x = i.x + (along_x ? d : 0), to.y = i.y + (along_x ? 0 : d);
                if (on_way(door, to, i.z, i.z + 80)) return true;
            }
        }
        return false;
    };
    // What a black tile hides on the screen is not what lies under it, but what
    // is behind: as far, on both axes, as twice its height over it. The cells of
    // that height through which each place he walks on is seen (-1: beside it).
    std::map<std::int32_t, std::map<std::pair<int, int>, int>> shades;
    const auto shade = [&](std::int32_t z) -> const std::map<std::pair<int, int>, int>& {
        const auto [it, first] = shades.insert({z, {}});
        for (std::size_t k = 0; first && k < s.walk.spots.size(); ++k) {
            const NavSpot& at = s.walk.spots[k];
            const int c = (at.x + 2 * (z - at.z)) / 16, r = (at.y + 2 * (z - at.z)) / 16;
            for (int q = 0; q < 25 && z > at.z; ++q) {
                const auto cell = it->second.insert({{c + 1 - q % 5, r + 1 - q / 5}, -1}).first;
                if (q == 12) cell->second = static_cast<int>(k);
            }
        }
        return it->second;
    };
    const auto hides_him = [&](const LevelItem& i) {
        const ShapeInfo& b = data.shapes[i.shape];
        const auto& over = shade(i.z);
        int n = 0;
        for (int q = 0; q < b.footpad_x * b.footpad_y; ++q) {
            const auto it = over.find({i.x / 16 - q % b.footpad_x, i.y / 16 - q / b.footpad_x});
            // (Not what a wall hides as well.)
            n += it != over.end() && it->second >= 0 && s.nav->in_view(s.walk.spots[static_cast<std::size_t>(it->second)]);
        }
        return n * 4 >= b.footpad_x * b.footpad_y;
    };
    // The dark of a room goes as a whole, as its event would take it away.
    std::set<int> lit;
    for (const LevelItem& i : s.covers) if (is_cover(i.shape) && i.quality_low() && i.z >= 80 && (in_sight(i, 0) || (seen(i, kBackdrop / 256) && hides_him(i)))) lit.insert(i.quality_low());
    // The rest of the building, as the designers show it: it does nothing, and
    // has nothing to take nor anybody.
    const auto scenery = [&](const LevelItem& i) {
        if (i.shape >= data.shapes.size() || !seen(i, kBackdrop / 256)) return false;
        const ShapeInfo& b = data.shapes[i.shape];
        const std::string& n = cls(i.shape);
        if (b.is(ShapeInfo::kEditor) || i.shape == kShapeMonster || i.shape == kPad || i.shape == 0x4B1) return false;
        if (b.family > 1) return false;  // eggs, containers, weapons, ammunition, items
        if (n.find("GUN") != std::string::npos || starts(n, "SURCAM") || n.find("LIFT") != std::string::npos || starts(n, "ELEV")) return false;
        // (Nothing in his way: a lift that stands at its other end.)
        if (b.is(ShapeInfo::kSolid) && b.footpad_z > 0 && on_way(b, i, i.z, i.z + b.footpad_z * 8)) return false;
        if (!is_cover(i.shape) || i.z < 80) return true;
        // The dark over what the player sees goes, but not over the rooms
        // round it; black that no link takes away hides what the designers did
        // not want seen, a floor that runs on: it stays where he does not walk.
        if (i.quality_low()) return !lit.count(i.quality_low());
        return !hides_him(i);
    };
    const auto black_wall = [&](const LevelItem& i) { return data.black_wall_frames.count({i.shape, i.frame}) != 0; };
    std::map<std::uint32_t, LevelItem> rest;
    for (const LevelItem& i : s.district.items) if (scenery(i)) rest.insert({i.uid, i});
    // (With the walls of the next island that stand by what is seen, and the
    // black ones, that hide what lies behind; those of no island stand alone,
    // further off too, to fill a gap in a wall or round the whole.)
    for (const LevelItem& i : s.covers) if (scenery(i) && (is_cover(i.shape) || black_wall(i) || s.lone.count(i.uid) || in_sight(i, 16))) rest.insert({i.uid, i});
    // A large black tile (0x00F, 16 cells) that hides a part of where he walks
    // goes as a whole: what it hid beside, a room behind the wall, gets small
    // ones (0x003, 8 cells), within the designers' own dark.
    std::map<std::int32_t, std::set<std::pair<int, int>>> dark, gone;  // by height, the cells
    for (const LevelItem& i : s.covers) {
        if (i.shape != 0x00F || i.z < 80 || i.quality_low() || !seen(i, kBackdrop / 256)) continue;
        for (int q = 0; q < 256; ++q) {
            const std::pair cell{i.x / 16 - q % 16, i.y / 16 - q / 16};
            dark[i.z].insert(cell);
            if (!rest.count(i.uid)) gone[i.z].insert(cell);
        }
    }
    for (auto& [z, open] : gone) {
        const auto& over = shade(z);
        const auto may_hide = [&](int x, int y) { return !over.count({x, y}); };
        for (const LevelItem& i : s.covers) {
            if (i.shape != 0x00F || i.z != z || !rest.count(i.uid)) continue;
            for (int q = 0; q < 256; ++q) open.erase({i.x / 16 - q % 16, i.y / 16 - q / 16});
        }
        while (!open.empty()) {
            const auto [x, y] = *open.begin();
            open.erase(open.begin());
            if (!may_hide(x, y)) continue;
            for (int q = 0; q < 64; ++q) {
                const int x1 = x + 7 - q % 8, y1 = y + 7 - q / 8;  // its last cells
                bool fits = true;
                for (int p = 0; p < 64 && fits; ++p) fits = dark[z].count({x1 - p % 8, y1 - p / 8}) && may_hide(x1 - p % 8, y1 - p / 8);
                if (!fits) continue;
                for (int p = 0; p < 64; ++p) open.erase({x1 - p % 8, y1 - p / 8});
                LevelItem tile = item(0x003, 0, x1 * 16 + 15, y1 * 16 + 15, z);
                rest.insert({tile.uid, tile});
                ++s.patches;
                break;
            }
        }
    }
    std::set<std::uint32_t> needed;
    for (const LevelItem& i : s.used) needed.insert(i.uid);
    for (const LevelItem& i : s.district.items) if (i.shape == kPad) needed.insert(i.uid);
    std::vector<LevelItem> kept;
    for (LevelItem& i : s.district.items) {
        // (An enemy's kind lies anywhere near his place: thin_out drops the
        // kinds nobody uses.)
        const bool kind = i.shape == kShapeMonster && i.frame == 1;
        if (i.shape >= data.shapes.size() || (!kind && !seen(i, kMargin / 256))) continue;
        const std::string& n = cls(i.shape);
        // What the player sees acts; the rest of the building is scenery.
        if (!kind && !needed.count(i.uid) && !in_sight(i, data.shapes[i.shape].is(ShapeInfo::kEditor) ? 24 : 2)) continue;
        if (i.shape == kEgg || n == "EVENT" || n == "CRUZTRIG" || n == "FADE" || n == "VMAIL" || n == "DATALINK") continue;
        if (data.shapes[i.shape].family == kFamMonsterEgg) continue;
        if (i.shape == kShapeTriggerEgg) {
            const int type = i.quality_low();
            if (type != 0 && type != 1 && type != kEggDoor && type != 0x06 && type != 0x09 && type != 0x0B && type != 0x0C && type != 0x1D) continue;
        }
        // Barriers that a script puts up later (the alarm's energy walls...):
        // the way is only sure without them.
        if (i.shape == kShapeMarker) {
            const std::string& b = cls(read_marker(i).shape);
            if (b.find("DOOR") != std::string::npos || starts(b, "EWALL") || starts(b, "ETWALL")) continue;
            const std::uint16_t shape = read_marker(i).shape;
            if (shape < data.shapes.size() && data.shapes[shape].is(ShapeInfo::kSolid) &&
                on_way(data.shapes[shape], i, i.z, i.z + data.shapes[shape].footpad_z * 8)) continue;
        }
        // A gate open on the way stays so: nothing moves it any more.
        const ShapeInfo& gate = data.shapes[i.shape];
        const bool classless = cls(i.shape).empty() && i.quality_low() != 0 && gate.is(ShapeInfo::kSolid) && gate.footpad_z >= 8;
        if ((classless || std::find(std::begin(kGates), std::end(kGates), i.shape) != std::end(kGates)) &&
            (on_way(gate, i, i.z - 96, i.z + 96) || slides_on_way(gate, i))) i.quality = 0;
        if (i.shape == kPad) i.quality = 0xFF;  // it leads nowhere
        // Guards that nothing brings to the player.
        if (i.shape == kShapeMonster && !kind && !seen(i, 1)) continue;
        kept.push_back(std::move(i));
    }
    for (const LevelItem& i : kept) rest.erase(i.uid);
    s.backdrop.clear();
    for (auto& [uid, i] : rest) {
        i.quality = 0, i.map_number = 0, i.npc_number = 0;
        s.backdrop.push_back(i);
    }
    s.district.items = std::move(kept);
    s.district.items.insert(s.district.items.end(), s.veil.begin(), s.veil.end());
}

// Who is in the zone. On the original maps nine posts in ten only call their
// NPC when something fires them: a trigger egg, a relay, the alarm, a script
// of the mission; half of those stay behind with their building. So `cap`
// fighters are there from the start, most of them by the way, each with a pair
// of his own (a kind makes one NPC, where it lies, and loses its link); some
// of the called ones stay as they are, for what still calls them; the others
// leave, and so do those too near the arrival. `rank` is the zone's place in
// the mission: the first two have guards and soldiers only, then the hard ones
// come in, up to a sum that grows (the late maps have nothing else).
void Builder::thin_out(Stage& s, int cap, int rank, bool last) {
    std::vector<LevelItem>& items = s.district.items;
    const bool weak = rank < 2;
    const int budget = cap * (rank < 2 ? 15 : 20 + 4 * rank) / 10;
    struct Post {
        LevelItem place, kind;
        int threat = 0;
        std::uint32_t draw = 0;
        bool walked = false;  // the player can come where he stands
    };
    std::vector<Post> posts;
    for (const LevelItem& i : items) {
        if (i.shape != kShapeMonster || i.frame != 0 || i.quality_low() == 0) continue;
        const LevelItem* kind = nullptr;
        for (const LevelItem& q : items) {
            if (q.shape != kShapeMonster || q.frame != 1 || q.quality_low() != i.quality_low()) continue;
            if (std::abs(q.x - i.x) > kMonsterRange || std::abs(q.y - i.y) > kMonsterRange) continue;
            if (!kind || dist2(q.x, q.y, i.x, i.y) < dist2(kind->x, kind->y, i.x, i.y)) kind = &q;
        }
        if (!kind || in_story(kind->npc_number) || dist2(i.x, i.y, s.in.x, s.in.y) < 320 * 320 ||
            dist2(i.x, i.y, s.out.x - 23, s.out.y - 23) < 160 * 160 || behind_black(s, i.x, i.y, i.z + 30)) continue;
        Post p{i, *kind, threat(kind->npc_number), rng.next()};
        // A hard one where the player has only his first rifle: a guard.
        if (weak && p.threat > 3) p.kind.npc_number = 4, p.threat = threat(4);
        NavSpot at;
        p.walked = s.nav->stand(i.x, i.y, i.z, 32, at) && s.walk.find(at) >= 0;
        // By the way first, two times in three.
        const bool by = std::any_of(s.route.begin(), s.route.end(), [&](const NavSpot& w) { return dist2(w.x, w.y, i.x, i.y) < 480 * 480 && std::abs(w.z - i.z) < 48; });
        if (by && p.draw % 3) p.draw /= 8;
        posts.push_back(p);
    }
    // The end of the mission is held: a squad round the last pad, its chief a
    // storm trooper, then an elite; the first ones taken.
    if (last) {
        std::vector<NavSpot> round;
        for (int id : places(s, 32)) {
            const NavSpot& at = s.walk.spots[static_cast<std::size_t>(id)];
            const std::int64_t far = dist2(at.x, at.y, s.out.x, s.out.y);
            if (far >= 176 * 176 && far <= 576 * 576 && std::abs(at.z - s.out.z) <= 24 && s.nav->in_view(at) && !behind_black(s, at.x - 7, at.y - 7, at.z + 30) &&
                dist2(at.x, at.y, s.in.x, s.in.y) >= 448 * 448) round.push_back(at);
        }
        const int squad = options.mission < 3 ? 3 : options.mission < 6 ? 4 : 5;
        std::vector<NavSpot> stood;
        for (int tries = 0; tries < 60 && !round.empty() && static_cast<int>(stood.size()) < squad; ++tries) {
            const NavSpot at = round[static_cast<std::size_t>(rng.below(static_cast<int>(round.size())))];
            if (std::any_of(stood.begin(), stood.end(), [&](const NavSpot& o) { return dist2(o.x, o.y, at.x, at.y) < 232 * 232; })) continue;
            const int type = stood.empty() ? (options.mission < 3 ? 8 : 15) : stood.size() % 2 ? 9 : 4;
            const auto pair = make_monster_pair(at.x - 7, at.y - 7, at.z, type, 1);
            Post p{pair.first, pair.second, threat(type), static_cast<std::uint32_t>(stood.size())};
            p.walked = true;
            posts.push_back(p);
            stood.push_back(at);
        }
        s.squad = static_cast<int>(stood.size());
    }
    // Too few of them: others are posted.
    int there = 0;
    std::vector<std::pair<std::int32_t, std::int32_t>> stand_at;
    for (const Post& p : posts) if (p.walked && p.threat) ++there, stand_at.push_back({p.place.x, p.place.y});
    if (there < cap) {
        const std::vector<LevelItem> more = new_posts(s, stand_at, cap - there);
        for (std::size_t k = 0; k + 1 < more.size(); k += 2) {
            Post p{more[k], more[k + 1], threat(more[k + 1].npc_number), 0x80000000u + static_cast<std::uint32_t>(k)};
            if (weak && p.threat > 3) p.kind.npc_number = 4, p.threat = threat(4);
            p.walked = true;
            posts.push_back(p);
            ++s.posted;
        }
    }
    std::erase_if(items, [](const LevelItem& i) { return i.shape == kShapeMonster; });
    std::sort(posts.begin(), posts.end(), [](const Post& a, const Post& b) { return a.draw != b.draw ? a.draw < b.draw : a.place.uid < b.place.uid; });
    std::vector<bool> taken(posts.size());
    std::vector<std::pair<std::int32_t, std::int32_t>> stood;
    s.npcs = s.threats = s.always = 0;
    int workers = 0, deadly = 0;
    // (A squad called to one place: one there, then the others if need be.)
    for (const std::int32_t apart : {224, 80}) {
        for (std::size_t k = 0; k < posts.size(); ++k) {
            Post& p = posts[k];
            if (taken[k] || !p.walked || (p.threat ? s.npcs >= cap : workers >= 1 + cap / 3)) continue;
            if (std::any_of(stood.begin(), stood.end(), [&](const auto& o) { return dist2(o.first, o.second, p.place.x, p.place.y) < static_cast<std::int64_t>(apart) * apart; })) continue;
            const int link = free_link(items, 250, 33);
            if (link == 0) continue;
            // The kinds that kill at a stroke (the enforcer's UV-9 takes 250,
            // through any shield; the robots' rockets 200): one or two.
            if (p.threat >= 6 && deadly++ >= (rank < 3 ? 1 : rank < 6 ? 2 : 3)) p.kind.npc_number = p.draw % 2 ? 8 : 9, p.threat = threat(p.kind.npc_number);
            if (p.threat > 1 && s.threats + p.threat > budget - (cap - s.npcs - 1)) {
                const bool soldier = p.draw % 2 && s.threats + threat(9) <= budget - (cap - s.npcs - 1);
                p.kind.npc_number = soldier ? 9 : 4;
                p.threat = threat(p.kind.npc_number);
            }
            taken[k] = true;
            stood.push_back({p.place.x, p.place.y});
            LevelItem place = p.place, kind = p.kind;
            place.uid = new_uid(), kind.uid = new_uid();
            place.quality = static_cast<std::uint16_t>((place.quality & 0xFF00) | link);
            kind.quality = static_cast<std::uint16_t>((kind.quality & 0xFF00) | link);
            kind.x = place.x, kind.y = place.y, kind.z = place.z;
            MonsterPair m = read_monster_pair(place, kind);
            if (p.threat && !m.on_enter) {
                // Called, he came running: here he guards, then fights in his
                // own way (a squad's, 9 and 11, waits for the squad).
                // (The robots never fire from a guard's post: they keep theirs.)
                const bool robot = m.npc_type == 10 || m.npc_type == 13 || m.npc_type == 19;
                const auto combat = [](int a) { return a == 5 || a == 10; };
                if (!robot) {
                    m.activity[0] = 8;
                    if (!combat(m.activity[1])) m.activity[1] = 5;
                    if (!combat(m.activity[2])) m.activity[2] = m.activity[1];
                }
                // He faces the way, where the player first comes by.
                for (const NavSpot& w : s.route) {
                    const std::int32_t dx = w.x - 23 - place.x, dy = w.y - 23 - place.y;
                    if (std::abs(dx) > 640 || std::abs(dy) > 640 || std::abs(w.z - place.z) > 48) continue;
                    const int sx = dx > std::abs(dy) / 2 ? 1 : dx < -std::abs(dy) / 2 ? -1 : 0, sy = dy > std::abs(dx) / 2 ? 1 : dy < -std::abs(dx) / 2 ? -1 : 0;
                    constexpr int kDir[3][3] = {{7, 6, 5}, {0, 0, 4}, {1, 2, 3}};  // [sx + 1][sy + 1]
                    m.direction = kDir[sx + 1][sy + 1];
                    break;
                }
            }
            m.on_enter = true;
            if (p.threat >= 6) m.min_difficulty = std::max(m.min_difficulty, 3);
            write_monster_pair(place, kind, m);
            items.push_back(place), items.push_back(kind);
            if (p.threat) ++s.npcs, s.threats += p.threat, s.always += m.min_difficulty <= 1;
            else ++workers;
        }
    }
    // Reinforcements, called as the designers had it.
    int called = 0;
    for (std::size_t k = 0; k < posts.size() && called < cap / 3; ++k) {
        const Post& p = posts[k];
        if (taken[k] || !p.threat || p.threat >= 6 || (p.place.map_number & 8)) continue;
        const bool heard = std::any_of(items.begin(), items.end(), [&](const LevelItem& i) {
            return i.shape != kShapeMonster && i.quality_low() == p.place.quality_low() && trigger_target(i) == kShapeMonster && (i.map_number & 7) >= 6 &&
                   std::abs(i.x - p.place.x) <= 3200 && std::abs(i.y - p.place.y) <= 3200;
        });
        if (!heard) continue;
        items.push_back(p.place), items.push_back(p.kind);
        items.back().uid = new_uid();
        ++called;
    }
    s.workers = workers, s.called = called;
    // The hatches that spider bombs run out of, each time something of their
    // link acts (150 a bomb, 50 through the first shield): none in the first
    // two zones nor by the arrival, then one, then two, the first he comes by;
    // the others stay shut.
    std::vector<LevelItem*> hatches;
    for (LevelItem& i : items) if (cls(i.shape) == "SPIDPAD" && i.quality_low()) hatches.push_back(&i);
    std::sort(hatches.begin(), hatches.end(), [&](const LevelItem* a, const LevelItem* b) {
        const auto da = dist2(a->x, a->y, s.in.x, s.in.y), db = dist2(b->x, b->y, s.in.x, s.in.y);
        return da != db ? da < db : a->uid < b->uid;
    });
    const int allowed = rank < 2 ? 0 : rank < 5 ? 1 : 2;
    for (LevelItem* i : hatches) {
        if (s.spiders < allowed && dist2(i->x, i->y, s.in.x, s.in.y) >= 480 * 480) ++s.spiders;
        else i->quality = 0;
    }
}

bool Builder::pick(std::vector<Stage>& stages, int wanted) {
    std::set<std::pair<int, int>> tried;
    std::set<int> maps;
    double total = 0;
    // The seed's hand: the places of a map that has given one come last, and
    // each has a second chance, on another of its maps or cut elsewhere.
    std::vector<std::pair<int, const Place*>> hand;
    if (review_maps.empty()) {
        std::vector<const Place*> pack;
        for (const Place& p : kPlaces) pack.push_back(&p);
        Rng deal(options.seed / kHands + 0x4D15510Bu);
        for (std::size_t k = pack.size(); k > 1; --k) std::swap(pack[k - 1], pack[static_cast<std::size_t>(deal.below(static_cast<int>(k)))]);
        std::vector<std::pair<int, const Place*>> late;
        std::set<int> had;
        for (int k = 0; k < kHand; ++k) {
            const Place* p = pack[static_cast<std::size_t>(options.seed % kHands * kHand) + static_cast<std::size_t>(k)];
            const int shown = p->maps[2] ? 3 : p->maps[1] ? 2 : 1, first = rng.below(shown);
            (had.insert(p->maps[first]).second ? hand : late).push_back({p->maps[first], p});
            late.push_back({p->maps[(first + 1) % shown], p});
        }
        hand.insert(hand.end(), late.begin(), late.end());
    }
    const int dealt = static_cast<int>(hand.size());
    for (int attempt = 0; attempt < dealt + 60 && static_cast<int>(stages.size()) < wanted; ++attempt) {
        const Place* place = attempt < dealt ? hand[static_cast<std::size_t>(attempt)].second : nullptr;
        const int map = place                 ? hand[static_cast<std::size_t>(attempt)].first
                        : review_maps.empty() ? kMaps[rng.below(static_cast<int>(std::size(kMaps)))]
                                              : review_maps[static_cast<std::size_t>(rng.below(static_cast<int>(review_maps.size())))];
        // Another look each time while there are other maps, two zones a map at most.
        if (!place && maps.count(map) && attempt < dealt + 40 && review_maps.empty()) continue;
        if (!data.zones) data.zones = std::make_shared<ZoneCache>();
        const auto known = data.zones->maps.find(map);
        std::vector<ZoneCache::Island>& all = known != data.zones->maps.end() ? known->second : data.zones->maps[map];
        if (known == data.zones->maps.end()) {
            for (District& d : extract_districts(data, map, 4, &data.zones->strays[map])) all.push_back({std::move(d), false, {}});
        }
        if (all.empty()) continue;
        int index = place ? -1 : rng.below(static_cast<int>(all.size()));
        for (std::size_t k = 0; place && k < all.size(); ++k) {
            const District& d = all[k].district;
            if (std::abs(d.x0 - place->x0) <= 512 && std::abs(d.x1 - place->x1) <= 512 && std::abs(d.y0 - place->y0) <= 512 && std::abs(d.y1 - place->y1) <= 512) index = static_cast<int>(k);
        }
        if (index < 0 || (!tried.insert({map, index}).second && !place)) continue;
        ZoneCache::Island& island = all[static_cast<std::size_t>(index)];
        const auto refuse = [&](const std::string& why) { refused += (refused.empty() ? "" : "; ") + island.district.name().substr(0, island.district.name().find(" (")) + " " + why; };
        if (island.walked && island.zones.empty()) {
            refuse("bare:" + island.bare);
            continue;
        }
        Stage s;
        s.district = island.district;
        for (LevelItem& i : s.district.items) i.uid = new_uid();
        // The black covers that hide a room until an event of its map takes
        // them away: the player would walk under them, unseen, or on them.
        std::erase_if(s.district.items, [&](const LevelItem& i) {
            if (i.shape == kShapeMarker && is_cover(read_marker(i).shape)) return true;
            // (A hole that the mission opens in a floor.)
            if ((i.shape == 0x003 || i.shape == 0x00F) && i.z < 80 && i.quality_low()) return true;
            // (A plate of the mission, that does not come along, is no floor.)
            if (cls(i.shape) == "CRUZTRIG") return true;
            // (The lift that a mission begins on moves by itself.)
            if (cls(i.shape) == "LIFT" && i.frame == 0) return true;
            if (!is_cover(i.shape) || i.z < 80) return false;
            s.covers.push_back(i);
            return true;
        });
        // What stands by it on the other islands, or on none: walls, and the
        // black that lies over the edges of this one, or over a room that is
        // still dark there.
        const auto beside = [&](const std::vector<LevelItem>& list, bool stray) {
            for (const LevelItem& i : list) {
                if (i.x < s.district.x0 - 64 || i.x > s.district.x1 + 1024 || i.y < s.district.y0 - 64 || i.y > s.district.y1 + 1024 || i.shape >= data.shapes.size()) continue;
                const ShapeInfo& b = data.shapes[i.shape];
                const bool black = is_cover(i.shape) && i.z >= 80 && (i.shape != 0x21A || i.quality_low());
                const bool wall = b.is(ShapeInfo::kFixed) && b.footpad_z >= 8 && std::min(b.footpad_x, b.footpad_y) <= 2 && cls(i.shape).empty() && (stray || (i.x <= s.district.x1 + 320 && i.y <= s.district.y1 + 320));
                // (A piece of this one that no floor of it is near enough to claim.)
                const bool piece = stray && b.family <= 1 && !b.is(ShapeInfo::kEditor) && !is_cover(i.shape) && cls(i.shape).empty() && i.x <= s.district.x1 + 64 && i.y <= s.district.y1 + 64;
                if (!black && !wall && !piece) continue;
                s.covers.push_back(i);
                s.covers.back().uid = new_uid();
                if (stray) s.lone.insert(s.covers.back().uid);
            }
        };
        for (const ZoneCache::Island& o : all) if (&o != &island) beside(o.district.items, false);
        beside(data.zones->strays[map], true);
        // A door in its other frame (map 5's) no panel opens.
        for (LevelItem& i : s.district.items) if (cls(i.shape).find("DOOR_") != std::string::npos) i.frame = 0;
        s.nav = std::make_unique<DistrictNav>(data, s.district.items);
        if (!island.walked) {
            island.zones = s.nav->zones(5);
            island.walked = true;
            // Zones with enemies in them, or furnished: not the tops of walls.
            std::erase_if(island.zones, [&](const DistrictNav::Reach& z) {
                const double f = furniture(s, z);
                if (fighters(s, z, 3) >= 3 || f >= kFurnished) return false;
                island.bare += " " + std::to_string(static_cast<int>(z.squares())) + " squares (" + std::to_string(static_cast<int>(f)) + ")";
                return true;
            });
        }
        if (island.zones.empty()) continue;
        // The same place in another of its map's states.
        if (std::any_of(stages.begin(), stages.end(), [&](const Stage& o) {
                return std::abs(o.district.x0 - s.district.x0) <= 512 && std::abs(o.district.y0 - s.district.y0) <= 512 && std::abs(o.district.x1 - s.district.x1) <= 512 &&
                       std::abs(o.district.y1 - s.district.y1) <= 512;
            })) continue;
        DistrictNav::Reach zone = island.zones[static_cast<std::size_t>(rng.below(static_cast<int>(island.zones.size())))];
        carve(s, zone);
        if (fighters(s, zone, 3) < 3 && furniture(s, zone) < kFurnished) {
            refuse("part bare");
            continue;
        }
        s.furniture = furniture(s, zone);
        const NavSpot probe = zone.spots.front();
        const bool chosen = choose(s, zone);
        bool open = chosen && open_ways(s) && (!s.uses.empty() || add_lock(s));
        // The larger the zone, the more it asks for: each lock sends him to a
        // side room for its card or its switch.
        const double size = open ? s.walk.squares() : 0;
        const int locks = 1 + (size >= 6 && rng.chance(80)) + (size >= 11 && rng.chance(65)) + (size >= 18 && rng.chance(50));
        const auto asked = [&] {
            int n = 0;
            for (const auto& [at, k] : s.uses) n += s.district.items[k].shape != kCard;
            return n;
        };
        for (int tries = 0; tries < 4 && open && asked() < locks; ++tries) {
            const std::size_t had = s.uses.size();
            open = add_lock(s);
            if (s.uses.size() == had) break;  // (it has no place for one more)
        }
        if (!open) {
            refuse(!chosen ? "no ways in and out" : "no way through");
            continue;
        }
        s.squares = s.walk.squares();
        std::vector<LevelItem> used;  // (the items move when others leave)
        for (const auto& [at, k] : s.uses) used.push_back(s.district.items[k]);
        s.used = std::move(used);
        if (s.squares < 5 || s.squares > 48 || total + s.squares > 110) {
            refuse(std::to_string(static_cast<int>(s.squares)) + " squares");
            continue;
        }
        add_alarm_box(s);
        hide_rooms(s);
        find_targets(s);
        scrub(s);
        std::erase_if(s.targets, [&](const auto& t) {
            return behind_black(s, t.first.x - 16, t.first.y - 16, t.first.z + 30) ||
                   std::none_of(s.district.items.begin(), s.district.items.end(), [&](const LevelItem& i) { return i.uid == t.first.uid; });
        });
        std::size_t items = s.district.items.size();
        for (const Stage& o : stages) items += o.district.items.size();
        if (items > kMostItems) {
            refuse(std::to_string(s.district.items.size()) + " items");
            continue;
        }
        total += s.squares;
        fields += s.fields;
        maps.insert(map);
        stages.push_back(std::move(s));
    }
    return static_cast<int>(stages.size()) == wanted;
}

Result Builder::build() {
    std::vector<Stage> stages;
    const int wanted = 4 + rng.below(2);
    if (!pick(stages, wanted) && stages.size() < 3) {
        r.notes.push_back("no " + std::to_string(wanted) + " zones that go together (" + refused + ")");
        return std::move(r);
    }
    // The order: the least defended first, the most defended last.
    const auto danger = [&](const Stage& s) {
        int t = 0;
        for (const LevelItem& i : s.district.items) if (i.shape == kShapeMonster && i.frame == 1) t += threat(i.npc_number);
        return t;
    };
    std::vector<std::pair<int, std::size_t>> by_danger;
    // (A zone without enemies of its own takes any place: it gets those of its place.)
    for (std::size_t k = 0; k < stages.size(); ++k) by_danger.push_back({danger(stages[k]) >= 6 ? danger(stages[k]) : 3 + rng.below(70), k});
    std::stable_sort(by_danger.begin(), by_danger.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    {
        std::vector<Stage> sorted;
        for (const auto& [d, k] : by_danger) sorted.push_back(std::move(stages[k]));
        stages = std::move(sorted);
    }
    const int n = static_cast<int>(stages.size());
    for (int k = 0; k < n; ++k) {
        Stage& s = stages[static_cast<std::size_t>(k)];
        // Each mission after the first begins as if one zone further, up to five
        // of them, with a tenth more people each time.
        const int further = std::clamp(options.mission - 1, 0, 5);
        const int first = 7 + further, others = std::clamp(static_cast<int>(s.squares * (0.6 + 0.15 * k)), 8, 16 + 4 * k);
        thin_out(s, k == 0 ? first : others + others * further / 10, k + further, k + 1 == n);
    }

    // Laid on the map in rows, out of each other's reach.
    std::int32_t x = 512, y = 512, row = 0;
    for (Stage& s : stages) {
        std::int32_t x0 = kMapSize, y0 = kMapSize, x1 = 0, y1 = 0;
        const auto take = [&](const std::vector<LevelItem>& items, std::int32_t round) {
            for (const LevelItem& i : items) {
                x0 = std::min(x0, i.x - 256 - round), y0 = std::min(y0, i.y - 256 - round), x1 = std::max(x1, i.x + round), y1 = std::max(y1, i.y + round);
            }
        };
        take(s.district.items, kApart / 2), take(s.backdrop, 256);
        x0 &= ~511, y0 &= ~511;
        if (x + x1 - x0 > kMapSize - 1024) x = 512, y += row, row = 0;
        y = (y + 511) & ~511, x = (x + 511) & ~511;
        if (x + x1 - x0 > kMapSize - 512 || y + y1 - y0 > kMapSize - 512) {
            r.notes.push_back("the zones do not fit on a map");
            return std::move(r);
        }
        s.dx = x - x0, s.dy = y - y0;
        x += x1 - x0;
        row = std::max(row, y1 - y0);
    }

    Level& level = r.level;
    const auto moved = [](const Stage& s, const NavSpot& a) { return Spot{a.x + s.dx, a.y + s.dy, a.z}; };
    // One mission in four asks for cards: in each zone one or two, as far as
    // can be from the way. A number past 31 is no door's.
    const bool search = rng.chance(26);
    std::vector<Objective::Target> found;
    std::set<int> cards;
    std::vector<std::uint16_t> carried{kClip};  // the ammunition of the weapons he has by then
    for (int k = 0; k < n; ++k) {
        Stage& s = stages[static_cast<std::size_t>(k)];
        // A card is the player's for the whole mission: a number already
        // used changes, with all its link.
        std::set<int> mine;
        for (const LevelItem& i : s.district.items) if (starts(cls(i.shape), "CARD_")) mine.insert(i.quality_low());
        for (int c : mine) {
            if (c == 0 || c > 31 || cards.insert(c).second) continue;
            int to = 0;
            std::set<int> here;
            for (const LevelItem& i : s.district.items) here.insert(i.quality_low()), here.insert(i.shape == kShapeTriggerEgg ? i.quality_high() : 0), here.insert(i.shape == kShapeTriggerEgg ? i.map_number : 0);
            for (int t = 31; t >= 1 && !to; --t) if (!cards.count(t) && !here.count(t)) to = t;
            if (!to) continue;
            cards.insert(to);
            for (LevelItem& i : s.district.items) {
                if (i.shape >= data.shapes.size()) continue;
                if (is_door_egg(i)) {
                    if (i.map_number == c) i.map_number = static_cast<std::uint8_t>(to);
                } else if (i.shape == kShapeTriggerEgg) {
                    if (i.quality_high() == c) i.quality = static_cast<std::uint16_t>(to << 8 | i.quality_low());
                } else if (i.quality_low() == c && (!cls(i.shape).empty() || i.shape == kCard || i.shape == kShapeMarker || i.shape == 0x4B1)) {
                    i.quality = static_cast<std::uint16_t>((i.quality & 0xFF00) | to);
                }
            }
        }
        // Lift cabs lead to the next zone or, spare ones, back to themselves.
        for (LevelItem& i : s.district.items) if (i.shape == kCab) i.quality = 0;

        // Where the pads lead.
        std::vector<LevelItem> put;
        const auto pad_at = [&](const NavSpot& at, std::uint8_t to_egg) {
            if (LevelItem* pad = pad_under(s.district.items, at)) pad->quality = to_egg;
        };
        const NavSpot &in = s.in, &out = s.out;
        if (k > 0) pad_at(in, static_cast<std::uint8_t>(10 + k));  // back to the zone before
        pad_at(out, k + 1 < n ? static_cast<std::uint8_t>(k + 1) : 0);
        const Spot from = moved(s, in), to = moved(s, out);
        if (k == 0) {
            LevelItem arrival = item(kEgg, 1, in.x, in.y, in.z);
            arrival.quality = kStartEgg;
            put.push_back(arrival);
            r.start = from;
        } else {
            LevelItem arrival = item(kEgg, 1, in.x, in.y, in.z);
            arrival.quality = static_cast<std::uint16_t>(k);  // 1 to 4: the pad of the zone before names it
            put.push_back(arrival);
        }
        if (k + 1 < n) {
            LevelItem back = item(kEgg, 1, out.x, out.y, out.z);
            back.quality = static_cast<std::uint16_t>(11 + k);
            put.push_back(back);
        }
        if (k + 1 == n) {
            r.exit = {to.x - 23, to.y - 23, to.z};
            if (options.next_map > 0) {
                LevelItem departure = item(kEgg, 0, out.x - 23, out.y - 23, out.z);
                departure.quality = static_cast<std::uint16_t>(options.next_egg | 0x100);
                departure.npc_number = 0x22;
                departure.map_number = static_cast<std::uint8_t>(options.next_map);
                put.push_back(departure);
            }
        }

        // Supplies, off the way: in the corners the way does not cross.
        std::set<std::pair<int, int>> way;
        r.stages.resize(static_cast<std::size_t>(k + 1));
        for (const NavSpot& at : s.route) {
            way.insert({at.x / 64, at.y / 64});
            r.stages.back().way.push_back(moved(s, at));
        }
        for (std::size_t u = 0; u < s.uses.size(); ++u) {
            const LevelItem& i = s.used[u];
            r.stages.back().uses.push_back({s.uses[u].first, {i.x + s.dx, i.y + s.dy, i.z}, i.shape});
        }
        std::vector<std::pair<std::int64_t, int>> corners;
        for (int id : places(s, 32)) {
            const NavSpot& at = s.walk.spots[static_cast<std::size_t>(id)];
            std::int64_t far = 1 << 30;
            for (const auto& [wx, wy] : way) far = std::min(far, dist2(at.x, at.y, wx * 64 + 32, wy * 64 + 32));
            corners.push_back({far, id});
        }
        std::sort(corners.rbegin(), corners.rend());
        std::vector<std::uint16_t> stock = {kClip, kMedikit};
        if (s.npcs > 9) stock.insert(stock.end(), {kClip, kMedikit, kBattery});
        if (s.npcs > 18) stock.insert(stock.end(), {kClip, kMedikit, kClip});
        std::vector<NavSpot> laid{in, out};
        // What the player would have bought between two missions: by the pad
        // that leads on, a weapon after the first zone, the plasma shield
        // before the hard ones, then a heavier weapon and the graviton shield.
        std::vector<std::uint16_t> reward;
        const auto arm = [&](const auto& weapons) {
            const std::uint16_t w = weapons[static_cast<std::size_t>(rng.below(static_cast<int>(std::size(weapons))))];
            reward.push_back(w);
            if (const std::uint16_t ammo = dtable::ammo_shape(w)) reward.push_back(ammo), carried.push_back(ammo);
            else reward.push_back(kBattery);
        };
        constexpr std::uint16_t kLight[] = {0x32F, 0x332, 0x333};                             // BA-41, SG-A1, RP-22
        constexpr std::uint16_t kHeavy[] = {0x334, 0x386, 0x388, 0x38B, 0x38C, 0x38D, 0x38E};  // RP-32, UV-9, GL-303, AC-88, EM-4, PL-1, AR-7
        if (k == 0) arm(kLight);
        if (k == 1) reward.insert(reward.end(), {0x52F, 0x3A4});
        if (k == 2 && k + 1 < n) arm(kHeavy), reward.push_back(0x530);
        if (!reward.empty()) {
            std::vector<std::pair<std::int64_t, int>> by;
            for (int id : places(s, 32)) {
                const NavSpot& at = s.walk.spots[static_cast<std::size_t>(id)];
                const std::int64_t d = dist2(at.x, at.y, out.x, out.y);
                // (Off the way: a shield is something to bump into.)
                const bool crossed = std::any_of(s.route.begin(), s.route.end(), [&](const NavSpot& w) { return std::abs(w.x - at.x) < 64 && std::abs(w.y - at.y) < 64; });
                if (std::abs(at.z - out.z) <= 16 && d > 112 * 112 && !crossed) by.push_back({d, id});
            }
            std::sort(by.begin(), by.end());
            std::vector<NavSpot> here;
            for (std::uint16_t shape : reward) {
                for (const auto& [d, id] : by) {
                    const NavSpot& at = s.walk.spots[static_cast<std::size_t>(id)];
                    if (std::any_of(here.begin(), here.end(), [&](const NavSpot& o) { return dist2(at.x, at.y, o.x, o.y) < 60 * 60; })) continue;
                    LevelItem i = item(shape, 0, at.x - 16, at.y - 16, at.z);
                    if (std::find(carried.begin(), carried.end(), shape) != carried.end()) i.quality = 2;
                    put.push_back(i);
                    r.supplies.push_back(moved(s, {at.x - 16, at.y - 16, at.z}));
                    here.push_back(at);
                    break;
                }
            }
            if (here.size() < reward.size()) r.notes.push_back("  (no room by the pad of zone " + std::to_string(k) + " for all of its reward)");
        }
        if (search) {
            const int most = s.squares < 9 ? 1 : 2;
            int here = 0;
            for (const auto& [far, id] : corners) {
                if (here >= most || far < 160 * 160) break;
                const NavSpot& at = s.walk.spots[static_cast<std::size_t>(id)];
                if (std::any_of(laid.begin(), laid.end(), [&](const NavSpot& o) { return dist2(at.x, at.y, o.x, o.y) < 512 * 512; }) || behind_black(s, at.x - 16, at.y - 16, at.z)) continue;
                // (Not by the card of a door: two cards, one of them taken for the other.)
                if (std::any_of(s.district.items.begin(), s.district.items.end(), [&](const LevelItem& i) { return i.shape == kCard && dist2(i.x, i.y, at.x - 16, at.y - 16) < 320 * 320; })) continue;
                LevelItem card = item(kCard, 3, at.x - 16, at.y - 16, at.z);
                card.quality = 0x40;
                put.push_back(card);
                laid.push_back(at);
                found.push_back({kCard, card.x + s.dx, card.y + s.dy, card.z, k, {moved(s, at)}});
                ++here;
            }
        }
        // Clips for what he carries by then.
        for (std::uint16_t& shape : stock) if (shape == kClip && !carried.empty() && k > 0) shape = carried[static_cast<std::size_t>(rng.below(static_cast<int>(carried.size())))];
        for (std::uint16_t shape : stock) {
            for (const auto& [far, id] : corners) {
                const NavSpot& at = s.walk.spots[static_cast<std::size_t>(id)];
                if (std::any_of(laid.begin(), laid.end(), [&](const NavSpot& o) { return dist2(at.x, at.y, o.x, o.y) < 320 * 320; })) continue;
                LevelItem i = item(shape, 0, at.x - 16, at.y - 16, at.z);
                if (shape == kClip || std::find(carried.begin(), carried.end(), shape) != carried.end()) i.quality = 2;
                put.push_back(i);
                r.supplies.push_back(moved(s, {at.x - 16, at.y - 16, at.z}));
                laid.push_back(at);
                break;
            }
        }

        for (auto* list : {&s.district.items, &put}) {
            for (LevelItem i : *list) {
                i.x += s.dx, i.y += s.dy;
                level.items.push_back(std::move(i));
            }
        }
        for (LevelItem i : s.backdrop) {
            i.x += s.dx, i.y += s.dy;
            r.backdrop.push_back(std::move(i));
        }
        Room room;
        room.x0 = s.x0 + s.dx, room.y0 = s.y0 + s.dy, room.x1 = s.x1 + s.dx, room.y1 = s.y1 + s.dy;
        room.z = in.z, room.depth = k, room.entrance = from;
        room.source = {s.x0, s.y0, in.z};
        room.source_map = s.district.map;
        r.rooms.push_back(room);
        if (k) r.links.push_back({k - 1, k});
        Result::Stage& st = r.stages[static_cast<std::size_t>(k)];
        st.in = from, st.out = to;
        r.storeys = std::max(r.storeys, s.storeys);
        const int locks = static_cast<int>(s.uses.size());
        r.notes.push_back("  " + std::to_string(k) + " " + s.district.name() + ": " + std::to_string(static_cast<int>(s.squares + 0.5)) + " squares, " +
                          std::to_string(s.storeys) + " storeys, " + std::to_string(s.npcs) + " fighters (threat " + std::to_string(s.threats) + "), " +
                          std::to_string(s.called) + " more on call, " + std::to_string(s.workers) + " workers, " + (s.squad ? std::to_string(s.squad) + " round the last pad, " : std::string()) + std::to_string(s.spiders) + " spider hatches, " + std::to_string(static_cast<int>(s.furniture)) + " things a square, way of " +
                          std::to_string(st.way.size() / 32) + " squares' width, " + std::to_string(locks) + " things to use on the way, " +
                          std::to_string(s.sealed.size()) + " doors kept shut, " + std::to_string(s.locked) + " readers added, " + std::to_string(s.switches) + " switches added, " + std::to_string(s.boxes) + " alarm boxes added, " + std::to_string(s.fields) + " energy fields, " + std::to_string(s.cards) + " cards laid, " + std::to_string(s.converted) + " doors made automatic, " + std::to_string(s.veiled) + " rooms dark till their door, " +
                          std::to_string(s.removed) + " energy walls gone, at (" + std::to_string(room.x0) + ".." + std::to_string(room.x1) + ", " +
                          std::to_string(room.y0) + ".." + std::to_string(room.y1) + "), " + std::to_string(s.district.items.size()) + " items, " + std::to_string(s.backdrop.size()) + " of scenery round it, " + std::to_string(s.patches) + " black patches");
    }
    r.exit_room = n - 1;
    r.biome = -1;
    set_objective(stages, std::move(found));
    double squares = 0;
    int npcs = 0;
    for (const Stage& s : stages) squares += s.squares, npcs += s.npcs;
    r.notes.insert(r.notes.begin(), "expedition of " + std::to_string(n) + " zones, " + std::to_string(static_cast<int>(squares)) + " squares, " +
                                        std::to_string(npcs) + " fighters, " + std::to_string(level.items.size()) + " items");
    return std::move(r);
}

}  // namespace

namespace {
// By the DAMAGE.FLX records of these shapes: a broken one takes a frame past
// the whole ones.
struct Machine {
    std::uint16_t shape;
    int kind, whole;
};
constexpr Machine kMachines[] = {
    // Tall cabinets.
    {0x3BF, Objective::kComputers, 4}, {0x3C0, Objective::kComputers, 4}, {0x3C2, Objective::kComputers, 2}, {0x3C3, Objective::kComputers, 2},
    // Control desks, the tall ones: shots pass over the others (0x1B0 to
    // 0x1B3, 0x25D, 0x25E: 16 units high).
    {0x257, Objective::kConsoles, 3}, {0x258, Objective::kConsoles, 3},
    // Generators, and what turns by them.
    {0x3C1, Objective::kGenerators, 2}, {0x0C8, Objective::kGenerators, 1}, {0x0FF, Objective::kGenerators, 1}, {0x2A5, Objective::kGenerators, 1},
    {0x073, Objective::kGenerators, 1},
};
const Machine* machine(std::uint16_t shape) {
    for (const Machine& m : kMachines) if (m.shape == shape) return &m;
    return nullptr;
}
}  // namespace

int Objective::kind_of(std::uint16_t shape) {
    const Machine* m = machine(shape);
    return m ? m->kind : kNone;
}

int Objective::whole_frames(std::uint16_t shape) {
    if (shape == kCard) return 255;  // (whole until it is taken)
    const Machine* m = machine(shape);
    return m ? m->whole : 0;
}

void review_expedition_maps(std::vector<int> maps) { review_maps = std::move(maps); }

Level pack_backdrop(Project& project, const Result& result) {
    Level level = result.level;
    std::map<std::pair<std::int32_t, std::int32_t>, Glob> squares;
    for (const LevelItem& i : result.backdrop) {
        const std::int32_t x = i.x & 0x1FF, y = i.y & 0x1FF;
        if (i.flags != 0 || !(x & 1) || !(y & 1) || i.z < 0 || i.z > 255 || i.x < 0 || i.y < 0) {
            level.items.push_back(i);
            continue;
        }
        GlobPiece p;
        p.x = static_cast<std::uint8_t>(x / 2), p.y = static_cast<std::uint8_t>(y / 2), p.z = static_cast<std::uint8_t>(i.z);
        p.shape = i.shape, p.frame = i.frame;
        squares[{i.x >> 9, i.y >> 9}].pieces.push_back(p);
    }
    for (const auto& [at, glob] : squares) {
        LevelItem egg = item(0x010, 0, at.first * 512 + 511, at.second * 512 + 511, 0);
        egg.quality = static_cast<std::uint16_t>(project.add_glob(glob));
        level.items.push_back(egg);
    }
    return level;
}

Result generate_expedition(const GameData& data, const ExpeditionOptions& options) {
    // Zones that do not go together: drawn again, from the seed still.
    Result r;
    for (std::uint32_t attempt = 0; attempt < 6; ++attempt) {
        ExpeditionOptions o = options;
        o.seed = options.seed + attempt * 0x9E3779B9u;
        r = Builder(data, o).build();
        if (!r.rooms.empty()) break;
    }
    return r;
}

}  // namespace crusader::editor::gen
