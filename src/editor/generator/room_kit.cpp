#include "editor/generator/room_kit.hpp"

#include "editor/item_semantics.hpp"

#include <algorithm>
#include <cstdlib>
#include <deque>
#include <functional>
#include <map>
#include <numeric>
#include <set>
#include <string>

namespace crusader::editor::gen {

namespace {

constexpr std::int32_t kStep = 9;        // a floor this far from the storey bears the player
constexpr std::int32_t kOuter = 1024;    // where generate_room builds
constexpr std::uint16_t kShapeDoorN = 0x0A9, kShapeDoorE = 0x046;  // MDOOR_N (6 x 1), MDOOR_E (1 x 6)
constexpr std::uint16_t kShapeRelay = 0x4B1;  // invisible: TRIGGER's second state
constexpr std::uint16_t kShapeBlack8 = 0x003;  // a black tile (128 x 128), the void's
constexpr std::uint8_t kDoorEggZone = 0x44;   // +-128 units, as on the original maps
constexpr int kFirstLink = 32;                // key cards number their doors 1 to 31

bool starts(const std::string& s, const char* prefix) { return s.rfind(prefix, 0) == 0; }

bool is_door_shape(std::uint16_t s) {
    switch (s) {
        case 0x005: case 0x046: case 0x07B: case 0x095: case 0x099: case 0x0A9: case 0x0C3: case 0x0C4:
        case 0x0C5: case 0x0C6: case 0x0C7: case 0x30A: case 0x30B: case 0x3F8: case 0x3FF:
            return true;
        default:
            return false;
    }
}

const ShapeInfo* info_of(const GameData& data, std::uint16_t shape) {
    return shape < data.shapes.size() ? &data.shapes[shape] : nullptr;
}
const std::string& class_of(const GameData& data, std::uint16_t shape) {
    static const std::string none;
    return shape < data.class_names.size() ? data.class_names[shape] : none;
}
bool scripted(const GameData& data, std::uint16_t shape) { return shape < data.scripted.size() && data.scripted[shape]; }

bool is_camera(const std::string& cls) {
    return starts(cls, "CAMERANS") || starts(cls, "CAMERAEW") || starts(cls, "CAMERACO");
}

// Scripted objects that make no sense away from their map (as missions
// leave them out, mission.cpp).
bool dropped_class(const std::string& name) {
    if (is_camera(name)) return false;
    for (const char* p : {"TELEPAD", "RTELEPAD", "MTELEPAD", "STELEPAD", "GTELEPAD", "SPIDPAD", "NPC_ONLY", "EVENT",
                          "TIMER", "TRIGPAD", "CRUZTRIG", "PPLATE", "UPPLATE", "LWPLATE", "SFXTRIG", "MUSIC",
                          "SECRTEGG", "ONCEEGG", "TRIGEGG", "ELEVPLAT", "ELEVATOR", "ELEVAT", "LIFT", "MISS",
                          "CAMERA", "ALRMTRIG"}) {
        if (starts(name, p)) return true;
    }
    return false;
}

// Fighters that guard and fire from a post on their own (mission.cpp).
bool is_fighter(int type) {
    for (int t : {4, 8, 9, 11, 15, 17, 18, 19}) {
        if (type == t) return true;
    }
    return false;
}

// The box of an item: x0, y0, z0 excluded side first (x0 < x <= x1).
struct Box3 {
    std::int32_t x0 = 0, y0 = 0, z0 = 0, x1 = 0, y1 = 0, z1 = 0;
    bool overlaps(const Box3& o) const {
        return x0 < o.x1 && o.x0 < x1 && y0 < o.y1 && o.y0 < y1 && z0 < o.z1 && o.z0 < z1;
    }
    bool touches(const Box3& o) const {
        return x0 <= o.x1 && o.x0 <= x1 && y0 <= o.y1 && o.y0 <= y1 && z0 <= o.z1 && o.z0 <= z1;
    }
};
Box3 box_of(const LevelItem& i, const ShapeInfo& s) {
    const bool mirrored = (i.flags & kFlagMirrored) != 0;
    const std::int32_t fx = std::max(1, int{mirrored ? s.footpad_y : s.footpad_x}) * kUnit;
    const std::int32_t fy = std::max(1, int{mirrored ? s.footpad_x : s.footpad_y}) * kUnit;
    return {i.x - fx, i.y - fy, i.z, i.x, i.y, i.z + s.footpad_z * 8};
}

LevelItem make_item(Piece p, std::int32_t x, std::int32_t y, std::int32_t z) {
    LevelItem i;
    i.uid = new_uid();
    i.shape = p.shape;
    i.frame = p.frame;
    i.x = x, i.y = y, i.z = z;
    return i;
}

void set_low(LevelItem& i, std::uint8_t v) { i.quality = static_cast<std::uint16_t>((i.quality & 0xFF00) | v); }

// Where the near walls of a look come from. A few of its pieces may have no
// black frame (the rusty walls 0x00C, 0x00D...) while the look that shares the
// others has one for each: that one, so that the room is seen.
const Biome& black_fronts(const GameData& data, const Biome& look) {
    auto lit = [&](const Biome& b) {
        int n = 0;
        for (const auto& axis : b.walls[kFront]) {
            for (const Piece& p : axis) n += !p.valid() || !data.black_wall_frames.count({p.shape, p.frame});
        }
        return n;
    };
    if (!lit(look)) return look;
    const Biome* best = &look;
    int most = 0;
    for (const Biome& b : data.biomes) {
        if (lit(b)) continue;
        int shared = 0;
        for (std::size_t axis = 0; axis < std::size(b.walls[kFront]); ++axis) {
            for (std::size_t k = 0; k < std::size(b.walls[kFront][axis]); ++k) {
                shared += b.walls[kFront][axis][k] == look.walls[kFront][axis][k];
            }
        }
        if (shared > most) most = shared, best = &b;
    }
    return *best;
}

// A straight wall of the biome, its far edge at `line`, over [from, to).
void add_wall(std::vector<LevelItem>& out, const GameData& data, const Biome& look, int side, int axis,
              std::int32_t line, std::int32_t from, std::int32_t to, std::int32_t z) {
    if (to <= from) return;
    const Biome& biome = side == kFront ? black_fronts(data, look) : look;
    if (!biome.can_build(side, axis, (to - from) / kUnit)) side = side == kBack ? kFront : kBack;
    std::int32_t pos = from;
    for (const Piece& p : biome.wall_run(side, axis, (to - from) / kUnit)) {
        std::int32_t length = 0;
        for (int i = 0; i < 5; ++i) {
            if (biome.walls[side][axis][i] == p) length = kWallLengths[i] * kUnit;
        }
        pos += length;
        out.push_back(axis == kAlongX ? make_item(p, pos - 1, line, z) : make_item(p, line, pos - 1, z));
    }
}

// The biome whose pieces the items use most.
int look_of(const GameData& data, const std::vector<LevelItem>& items) {
    std::map<std::uint16_t, int> uses;
    for (const LevelItem& i : items) ++uses[i.shape];
    int best = 0, best_score = -1;
    for (std::size_t b = 0; b < data.biomes.size(); ++b) {
        const Biome& biome = data.biomes[b];
        int score = 0;
        for (const Piece& f : biome.floor_variants) score += uses.count(f.shape) ? uses[f.shape] : 0;
        for (const auto& side : biome.walls) {
            for (const auto& axis : side) {
                for (const Piece& w : axis) score += w.valid() && uses.count(w.shape) ? uses[w.shape] : 0;
            }
        }
        if (score > best_score) best_score = score, best = static_cast<int>(b);
    }
    return best;
}

bool black_wall(const GameData& data, std::uint16_t shape, std::uint8_t frame) {
    return data.black_wall_frames.count({shape, frame}) != 0;
}

// What a level holds, its globs replaced by their pieces.
struct Flat {
    LevelItem item;  // (without its contents)
    std::uint32_t uid = 0;
    bool in_glob = false;
};
template <typename Fn>
void each_flat(const Level& level, const GameData& data, const GlobSource& globs, Fn&& fn) {
    for (const LevelItem& i : level.items) {
        const ShapeInfo* s = info_of(data, i.shape);
        if (!s || s->family != kFamGlobEgg) {
            fn(i, i.uid, false);
            continue;
        }
        if (i.quality == 0) continue;
        for (const GlobPiece& p : globs(i.quality).pieces) {
            const Point3 at = glob_piece_position(i, p);
            LevelItem piece;
            piece.shape = p.shape, piece.frame = p.frame;
            piece.x = at.x, piece.y = at.y, piece.z = at.z;
            fn(piece, i.uid, true);
        }
    }
}

// Glob eggs replaced by their pieces, as items of the level.
void explode(Level& level, const GlobSource& globs, const std::set<std::uint32_t>& eggs) {
    for (const std::uint32_t uid : eggs) {
        const LevelItem* egg = level.find(uid);
        if (!egg) continue;
        const LevelItem copy = *egg;
        level.remove(uid);
        for (const GlobPiece& p : globs(copy.quality).pieces) {
            const Point3 at = glob_piece_position(copy, p);
            level.items.push_back(make_item({p.shape, p.frame}, at.x, at.y, at.z));
        }
    }
}

std::optional<WallPiece> as_wall(const GameData& data, const LevelItem& i, std::uint32_t uid, bool in_glob) {
    const ShapeInfo* s = info_of(data, i.shape);
    int axis = 0, length = 0;
    if (!s || !wall_kind(*s, axis, length) || s->is(ShapeInfo::kEditor)) return std::nullopt;
    WallPiece w;
    w.uid = uid, w.in_glob = in_glob, w.shape = i.shape, w.frame = i.frame;
    w.x = i.x, w.y = i.y, w.z = i.z;
    w.units_x = std::max(1, int{s->footpad_x}), w.units_y = std::max(1, int{s->footpad_y});
    w.black = black_wall(data, i.shape, i.frame);
    return w;
}

// The parts of a wall outside [from, to), in the same look.
void remainders(std::vector<LevelItem>& out, const GameData& data, const WallPiece& w, bool along_x, std::int32_t from,
                std::int32_t to) {
    const int axis = along_x ? kAlongX : kAlongY;
    const Biome* biome = nullptr;
    int side = w.black ? kFront : kBack;
    for (const bool same_frame : {true, false}) {
        for (const Biome& b : data.biomes) {
            for (int sd = 0; sd < 2 && !biome; ++sd) {
                for (const Piece& p : b.walls[sd][axis]) {
                    if (p.shape != w.shape || (same_frame && p.frame != w.frame)) continue;
                    if (!b.can_build(sd, axis, 1)) continue;
                    if (!same_frame && sd != side) continue;
                    biome = &b, side = sd;
                    break;
                }
            }
            if (biome) break;
        }
        if (biome) break;
    }
    if (!biome && !data.biomes.empty()) biome = &data.biomes.front();
    if (!biome) return;
    const std::int32_t a = w.from(along_x), b = w.to(along_x), line = w.line(along_x);
    if (from > a) add_wall(out, data, *biome, side, axis, line, a, std::min(from, b), w.z);
    if (to < b) add_wall(out, data, *biome, side, axis, line, std::max(to, a), b, w.z);
}

// The part [from, to) of a wall.
WallPiece part_of(WallPiece w, bool along_x, std::int32_t from, std::int32_t to) {
    if (along_x) w.x = to - 1, w.units_x = static_cast<int>((to - from) / kUnit);
    else w.y = to - 1, w.units_y = static_cast<int>((to - from) / kUnit);
    return w;
}

// The walkable cells round a box, near enough for what is asked of them:
// the level's items there moved to a corner of the map, so that the grid
// stays small.
struct LocalGrid {
    WalkGrid grid;
    std::int32_t ox = 0, oy = 0;
    bool walkable(std::int32_t x, std::int32_t y) const { return grid.walkable(x - ox, y - oy); }
};
LocalGrid local_grid(const Level& level, const GameData& data, const GlobSource& globs, std::int32_t x0, std::int32_t y0,
                     std::int32_t x1, std::int32_t y1, std::int32_t z) {
    constexpr std::int32_t kAround = 384;  // the longest piece and more
    LocalGrid g;
    g.ox = std::max(0, (x0 - kAround) / kUnit * kUnit), g.oy = std::max(0, (y0 - kAround) / kUnit * kUnit);
    std::vector<LevelItem> near;
    each_flat(level, data, globs, [&](const LevelItem& i, std::uint32_t, bool) {
        if (i.x < g.ox || i.y < g.oy || i.x > x1 + kAround || i.y > y1 + kAround) return;
        LevelItem n = i;
        n.contents.clear();
        n.x -= g.ox, n.y -= g.oy;
        near.push_back(std::move(n));
    });
    g.grid = walk_grid(near, data, z);
    return g;
}

// Whether the player can stand before the door on a side: the six cells of
// its width walkable, four deep. `sign`: -1 for the low side, 1 for the high.
bool door_clear(const LocalGrid& g, const DoorSpot& d, int sign) {
    for (int k = 0; k < 4; ++k) {
        const std::int32_t across = sign < 0 ? d.line - kUnit - 7 - k * kUnit : d.line + 8 + k * kUnit;
        for (std::int32_t a = d.centre - kDoorSpan / 2 + 8; a < d.centre + kDoorSpan / 2; a += kUnit) {
            if (!(d.along_x ? g.walkable(a, across) : g.walkable(across, a))) return false;
        }
    }
    return true;
}

DoorSpot side_line(const KitRoom& r, int side) {
    DoorSpot d;
    d.along_x = side == kNorth || side == kSouth;
    d.line = side == kNorth ? r.y0 - 1 : side == kSouth ? r.y1 + kUnit - 1 : side == kWest ? r.x0 - 1 : r.x1 + kUnit - 1;
    d.z = r.z;
    return d;
}

bool same_storey(std::int32_t a, std::int32_t b) { return std::abs(a - b) <= 8; }

}  // namespace

void KitRoom::move(std::int32_t dx, std::int32_t dy, std::int32_t dz) {
    x0 += dx, x1 += dx, y0 += dy, y1 += dy, z += dz;
    for (LevelItem& i : items) i.x += dx, i.y += dy, i.z = std::clamp(i.z + dz, 0, 255);
}

bool complete_room(const RoomPiece& r) {
    return r.open_border * 5 <= r.border && r.low_border * 10 <= r.border && r.squared <= 25 && r.unfloored == 0;
}

KitRoom room_from_piece(const GameData& data, const RoomPiece& piece, bool guards) {
    KitRoom room;
    room.x0 = piece.x0, room.y0 = piece.y0, room.x1 = piece.x1, room.y1 = piece.y1;
    auto inside = [&](int r, int c) {
        return r >= 0 && c >= 0 && r < piece.rows && c < piece.cols &&
               piece.outline[static_cast<std::size_t>(r * piece.cols + c)] != 0;
    };
    // Doors that led out go: their openings are walled up.
    auto in_opening = [&](const LevelItem& i, const ShapeInfo& s) {
        const std::int32_t cx = i.x - s.footpad_x * 8, cy = i.y - s.footpad_y * 8;
        return std::any_of(piece.openings.begin(), piece.openings.end(), [&](const Opening& o) {
            if (o.cut) return false;
            const bool along_x = o.side == kNorth || o.side == kSouth;
            const std::int32_t a = along_x ? cx : cy, d = along_x ? cy : cx;
            return a >= o.from - 32 && a < o.to + 32 && std::abs(d - o.edge) <= 64;
        });
    };
    int next_link = kFirstLink;
    std::map<std::uint8_t, std::uint8_t> relink;
    auto linked_to = [&](std::uint8_t old) {
        auto [it, fresh] = relink.try_emplace(old, static_cast<std::uint8_t>(next_link));
        if (fresh && next_link < 255) ++next_link;
        return it->second;
    };
    std::set<std::uint8_t> local(piece.local_links.begin(), piece.local_links.end());
    // Doors within the room, with the egg that opens them.
    std::set<std::uint8_t> door_links;
    for (const LevelItem& i : piece.items) {
        const ShapeInfo* s = info_of(data, i.shape);
        if (!s || !is_door_shape(i.shape) || !i.quality_low() || in_opening(i, *s)) continue;
        if (std::any_of(piece.items.begin(), piece.items.end(), [&](const LevelItem& e) {
                return is_door_egg(e) && e.map_number == i.quality_low();
            })) {
            door_links.insert(i.quality_low());
        }
    }
    std::set<const LevelItem*> kinds_used;
    for (const LevelItem& src : piece.items) {
        const ShapeInfo* s = info_of(data, src.shape);
        if (!s) continue;
        LevelItem i = src;
        const std::string& cls = class_of(data, i.shape);
        std::vector<LevelItem> with;  // an NPC's kind, placed with it
        if (i.shape == kShapeMonster) {
            if (!guards || i.frame != 0) continue;
            const LevelItem* kind = nullptr;
            for (const LevelItem& k : piece.items) {
                if (k.shape != kShapeMonster || k.frame != 1 || k.quality_low() != i.quality_low() || kinds_used.count(&k)) continue;
                if (std::max(std::abs(k.x - i.x), std::abs(k.y - i.y)) <= kMonsterRange) kind = &k;
            }
            if (!kind || next_link >= 255) continue;
            kinds_used.insert(kind);
            const auto link = static_cast<std::uint8_t>(next_link++);
            set_low(i, link);
            i.map_number |= 8;  // appears as the player comes near
            LevelItem k = *kind;
            set_low(k, link);
            with.push_back(k);
            ++room.guards;
        } else if (is_door_shape(i.shape)) {
            if (in_opening(i, *s) || !door_links.count(i.quality_low())) continue;
            set_low(i, linked_to(i.quality_low()));
        } else if (is_door_egg(i)) {
            if (!door_links.count(i.map_number)) continue;
            i.map_number = linked_to(i.map_number);
        } else if (s->family == kFamTriggerEgg || s->family == kFamTeleportEgg || s->family == kFamMonsterEgg ||
                   s->family == kFamGlobEgg || dropped_class(cls)) {
            continue;
        } else if ((scripted(data, i.shape) || i.shape == kShapeRelay || i.shape == kShapeMarker) && i.quality_low() &&
                   (s->family < kFamWeapon || s->family > kFamInventory)) {
            if (local.count(i.quality_low())) {
                set_low(i, linked_to(i.quality_low()));
            } else if (i.shape == kShapeRelay || i.shape == kShapeMarker) {
                continue;
            } else {
                set_low(i, 0);  // what it answered stayed on its map: the editor links it again
            }
        }
        with.insert(with.begin(), i);
        for (LevelItem& w : with) {
            w.z -= piece.z;
            if (w.z < 0) {
                // A floor a few units under its storey; what stands lower stays behind.
                if (s->footpad_z != 0 || w.z < -kStep) continue;
                w.z = 0;
            }
            assign_uids(w);
            w.next = 0;
            room.items.push_back(w);
        }
    }
    room.furniture = piece.furniture;

    // Its walls, trimmed to it. A wall on its near side, with nothing of the
    // room past it, takes its black frame, so that the room is seen
    // (docs/GENERATEUR.md); one that has none goes, and the closing below puts
    // a black wall there. What runs on past the room (a neighbour's wall on
    // the same line) goes too, and so does the lit end of a far wall at the
    // corner of a near one: it would show down to its foot.
    auto cell_at = [&](std::int32_t x, std::int32_t y) {
        return std::pair{static_cast<int>((y - piece.y0 + 64 * kUnit) / kUnit) - 64,
                         static_cast<int>((x - piece.x0 + 64 * kUnit) / kUnit) - 64};
    };
    // A cell of the line its near walls stand on.
    auto is_near = [&](int r, int c) {
        return (inside(r - 1, c) || inside(r, c - 1) || inside(r - 1, c - 1)) &&
               !(inside(r + 1, c) || inside(r, c + 1) || inside(r + 1, c + 1) || inside(r, c));
    };
    // A lit wall may stand on the last cells within the outline (a niche's
    // back, a window's surround): it goes, the closing puts a black one behind
    // it. The end of a partition stays.
    std::set<std::pair<int, int>> wall_cells;
    for (const LevelItem& i : room.items) {
        const auto w = as_wall(data, i, i.uid, false);
        if (!w || i.z >= 48) continue;
        const bool along_x = w->units_y == 1;
        for (std::int32_t a = w->from(along_x); a < w->to(along_x); a += kUnit) {
            wall_cells.insert(along_x ? cell_at(a, w->line(true)) : cell_at(w->line(false), a));
        }
    }
    std::erase_if(room.items, [&](const LevelItem& i) {
        const auto w = as_wall(data, i, i.uid, false);
        if (!w || i.z >= 48 || w->black) return false;
        for (const bool along_x : {true, false}) {
            if ((along_x ? w->units_y : w->units_x) != 1) continue;
            int last = 0, n = 0;
            for (std::int32_t a = w->from(along_x); a < w->to(along_x); a += kUnit, ++n) {
                const auto [r, c] = along_x ? cell_at(a, w->line(true)) : cell_at(w->line(false), a);
                const bool partition = w->post() && wall_cells.count(along_x ? std::pair{r - 1, c} : std::pair{r, c - 1});
                last += inside(r, c) && !(along_x ? inside(r + 1, c) : inside(r, c + 1)) && !partition;
            }
            if (last * 2 > n) return true;
        }
        return false;
    });
    std::vector<LevelItem> trimmed;
    std::erase_if(room.items, [&](LevelItem& i) {
        auto w = as_wall(data, i, i.uid, false);
        if (!w || i.z >= 48) return false;
        const bool along_x = w->units_y == 1;
        const std::int32_t from = w->from(along_x), to = w->to(along_x);
        const int n = static_cast<int>((to - from) / kUnit);
        std::vector<bool> wanted(static_cast<std::size_t>(n));
        int near = 0;
        auto cell_of = [&](int k) {
            const std::int32_t along = from + k * kUnit, across = w->line(along_x);
            return along_x ? cell_at(along, across) : cell_at(across, along);
        };
        for (int k = 0; k < n; ++k) near += is_near(cell_of(k).first, cell_of(k).second);
        if (near * 2 > n && !w->black) {
            const auto black = data.black_frames.find(i.shape);
            if (black == data.black_frames.end()) return true;
            i.frame = w->frame = black->second;
            w->black = true;
        }
        for (int k = 0; k < n; ++k) {
            const auto [r, c] = cell_of(k);
            bool touches = false, beside = false;
            for (int a = -1; a <= 1; ++a) {
                for (int e = -1; e <= 1; ++e) {
                    if (!inside(r + a, c + e)) continue;
                    touches = true;
                    beside |= a == 0 || e == 0;
                }
            }
            const bool near_corner = touches && !beside && !inside(r + 1, c + 1);  // all but the far corner
            wanted[static_cast<std::size_t>(k)] = touches && (w->black || !near_corner);
        }
        if (std::find(wanted.begin(), wanted.end(), false) == wanted.end()) return false;
        for (int k = 0; k < n; ++k) {
            if (!wanted[static_cast<std::size_t>(k)]) continue;
            int e = k;
            while (e < n && wanted[static_cast<std::size_t>(e)]) ++e;
            const WallPiece part = part_of(*w, along_x, from + k * kUnit, from + e * kUnit);
            remainders(trimmed, data, part, along_x, part.to(along_x), part.to(along_x));
            k = e;
        }
        return true;
    });
    room.items.insert(room.items.end(), trimmed.begin(), trimmed.end());
    // What else stands on the line of the near walls or past it (a pillar, a
    // shop window of the next room, a pane of glass) would show down to its
    // foot before the room, in the void.
    std::erase_if(room.items, [&](const LevelItem& i) {
        const ShapeInfo& s = *info_of(data, i.shape);
        if (s.is(ShapeInfo::kEditor) || s.footpad_z < 2 || is_door_shape(i.shape) || i.shape == kShapeMonster) return false;
        if (as_wall(data, i, i.uid, false)) return false;
        const Box3 b = box_of(i, s);
        bool past = true;
        for (std::int32_t y = b.y0 + kUnit; y <= b.y1; y += kUnit) {
            for (std::int32_t x = b.x0 + kUnit; x <= b.x1; x += kUnit) {
                const auto [r, c] = cell_at(x, y);
                if (is_near(r, c)) return true;
                past = past && !(inside(r, c) || inside(r + 1, c) || inside(r, c + 1) || inside(r + 1, c + 1));
            }
        }
        return past;
    });

    // Closed: along its outline, a wall wherever none stands.
    const int C = piece.cols + 2, R = piece.rows + 2;
    std::vector<std::uint8_t> solid(static_cast<std::size_t>(R * C));
    auto held = [&](int r, int c) -> std::uint8_t& { return solid[static_cast<std::size_t>((r + 1) * C + c + 1)]; };
    for (LevelItem& i : room.items) {
        const ShapeInfo& s = *info_of(data, i.shape);
        if (!s.is(ShapeInfo::kSolid) || s.footpad_z * 8 < 64 || i.z >= 48) continue;
        const Box3 b = box_of(i, s);
        for (std::int32_t y = b.y0 + kUnit; y <= b.y1; y += kUnit) {
            for (std::int32_t x = b.x0 + kUnit; x <= b.x1; x += kUnit) {
                const std::int32_t r = (y - piece.y0 + kUnit) / kUnit - 1, c = (x - piece.x0 + kUnit) / kUnit - 1;
                if (y >= piece.y0 - kUnit && x >= piece.x0 - kUnit && r <= piece.rows && c <= piece.cols) held(r, c) = 1;
            }
        }
    }
    if (data.biomes.empty()) return room;
    const Biome& biome = data.biomes[static_cast<std::size_t>(look_of(data, room.items))];
    std::vector<LevelItem> walls;
    const int dr[4] = {-1, 0, 1, 0}, dc[4] = {0, 1, 0, -1};  // N E S W
    for (int d = 0; d < 4; ++d) {
        const bool along_x = d == kNorth || d == kSouth;
        const int lines = along_x ? piece.rows : piece.cols, along = along_x ? piece.cols : piece.rows;
        for (int l = 0; l < lines; ++l) {
            int from = -1;
            for (int a = 0; a <= along; ++a) {
                const int r = along_x ? l : a, c = along_x ? a : l;
                const bool open = a < along && inside(r, c) && !inside(r + dr[d], c + dc[d]) && !held(r + dr[d], c + dc[d]);
                if (open && from < 0) from = a;
                if (open || from < 0) continue;
                const std::int32_t base = along_x ? piece.x0 : piece.y0, across = along_x ? piece.y0 : piece.x0;
                const std::int32_t line = across + (d == kNorth || d == kWest ? l : l + 2) * kUnit - 1;
                add_wall(walls, data, biome, d == kNorth || d == kWest ? kBack : kFront, along_x ? kAlongX : kAlongY, line,
                         base + from * kUnit, base + a * kUnit, 0);
                for (int k = from; k < a; ++k) held((along_x ? l : k) + dr[d], (along_x ? k : l) + dc[d]) = 1;
                from = -1;
            }
        }
    }
    // The corners between them.
    for (int r = 0; r < piece.rows; ++r) {
        for (int c = 0; c < piece.cols; ++c) {
            if (!inside(r, c)) continue;
            for (const int v : {-1, 1}) {
                for (const int h : {-1, 1}) {
                    if (inside(r + v, c) || inside(r, c + h) || inside(r + v, c + h) || held(r + v, c + h)) continue;
                    held(r + v, c + h) = 1;
                    add_wall(walls, data, biome, v < 0 && h < 0 ? kBack : kFront, kAlongX, piece.y0 + (r + v + 1) * kUnit - 1,
                             piece.x0 + (c + h) * kUnit, piece.x0 + (c + h + 1) * kUnit, 0);
                }
            }
        }
    }
    room.items.insert(room.items.end(), walls.begin(), walls.end());

    // Its floor past its walls (tiles of 256 units under its border, that its
    // neighbour's floor went on from) lies over the void: black tiles a unit
    // above hide it, as in missions (mission.cpp). place_room lifts those that
    // would cover another room.
    constexpr int kPad = 20, kTile = 8;
    const int PC = piece.cols + 2 * kPad, PR = piece.rows + 2 * kPad;
    std::vector<std::uint8_t> past(static_cast<std::size_t>(PC * PR)), near_room(past.size());
    auto at = [&](std::vector<std::uint8_t>& g, int r, int c) -> std::uint8_t& { return g[static_cast<std::size_t>(r * PC + c)]; };
    for (int r = 0; r < PR; ++r) {
        for (int c = 0; c < PC; ++c) {
            for (int a = -1; a <= 1; ++a) {
                for (int e = -1; e <= 1; ++e) at(near_room, r, c) |= std::uint8_t{inside(r - kPad + a, c - kPad + e)};
            }
        }
    }
    for (const LevelItem& i : room.items) {
        const ShapeInfo& s = *info_of(data, i.shape);
        if (s.footpad_z || !s.is(ShapeInfo::kSolid) || i.z > kStep) continue;
        const Box3 b = box_of(i, s);
        for (std::int32_t y = b.y0 + kUnit; y <= b.y1; y += kUnit) {
            for (std::int32_t x = b.x0 + kUnit; x <= b.x1; x += kUnit) {
                const int r = (y - piece.y0 + kPad * kUnit) / kUnit, c = (x - piece.x0 + kPad * kUnit) / kUnit;
                // (And a cell more: a tile's last row of pixels.)
                for (const auto& [a, e] : {std::pair{0, 0}, {1, 0}, {0, 1}, {1, 1}}) {
                    if (r + a < 0 || c + e < 0 || r + a >= PR || c + e >= PC) continue;
                    if (!at(near_room, r + a, c + e)) at(past, r + a, c + e) = 1;
                }
            }
        }
    }
    for (int r = 0; r < PR; ++r) {
        for (int c = 0; c < PC; ++c) {
            if (!at(past, r, c)) continue;
            // Of the tiles that hold this cell and none of the room's, the
            // one that hides the most.
            int best = 0, best_r = 0, best_c = 0;
            for (int r0 = std::max(0, r - kTile + 1); r0 <= std::min(r, PR - kTile); ++r0) {
                for (int c0 = std::max(0, c - kTile + 1); c0 <= std::min(c, PC - kTile); ++c0) {
                    int hidden = 0;
                    for (int a = 0; a < kTile && hidden >= 0; ++a) {
                        for (int e = 0; e < kTile && hidden >= 0; ++e) {
                            if (at(near_room, r0 + a, c0 + e)) hidden = -1;
                            else hidden += at(past, r0 + a, c0 + e);
                        }
                    }
                    if (hidden > best) best = hidden, best_r = r0, best_c = c0;
                }
            }
            if (!best) continue;
            for (int a = 0; a < kTile; ++a) {
                for (int e = 0; e < kTile; ++e) at(past, best_r + a, best_c + e) = 0;
            }
            room.items.push_back(make_item({kShapeBlack8, 0}, piece.x0 + (best_c - kPad + kTile) * kUnit - 1,
                                           piece.y0 + (best_r - kPad + kTile) * kUnit - 1, 1));
        }
    }
    return room;
}

std::vector<int> donor_maps(const GameData& data, int biome) {
    std::vector<int> maps;
    if (biome < 0 || biome >= static_cast<int>(data.biomes.size())) return maps;
    for (const int m : data.biomes[static_cast<std::size_t>(biome)].maps) {
        if (m >= 1 && m < 64 && maps.size() < 6) maps.push_back(m);
    }
    return maps;
}

namespace {

// Things of a donor room that go together: what touches (a heap of crates,
// a desk with its screen), or one thing hung on a wall.
struct Group {
    std::vector<const LevelItem*> items;
    Box3 box;
    bool hung = false;
    int volume = 0;
};

std::vector<Group> furniture_of(const GameData& data, const RoomPiece& piece) {
    std::vector<const LevelItem*> things;
    std::vector<Box3> boxes;
    std::vector<bool> hung;
    for (const LevelItem& i : piece.items) {
        const ShapeInfo* s = info_of(data, i.shape);
        int axis = 0, length = 0;
        if (!s || s->is(ShapeInfo::kEditor) || s->is(ShapeInfo::kNpc) || wall_kind(*s, axis, length)) continue;
        if (is_door_shape(i.shape) || i.shape == kShapeMonster || i.shape == kShapeMarker || i.shape == kShapeRelay) continue;
        if (s->family == kFamGlobEgg || s->family == kFamTriggerEgg || s->family == kFamTeleportEgg ||
            s->family == kFamMonsterEgg || dropped_class(class_of(data, i.shape))) {
            continue;
        }
        const Box3 b = box_of(i, *s);
        // The floor and what is painted on it stay.
        if (b.z1 <= piece.z + kStep && s->footpad_z <= 2) continue;
        const bool thin = s->footpad_x <= 1 || s->footpad_y <= 1;
        const bool wall_thing = thin && i.z >= piece.z + 16 && s->footpad_z <= 8;
        if (wall_thing) {
            // On the north or the west wall, where the camera sees it.
            const bool north = b.y0 <= piece.y0 + 1 && b.y1 >= piece.y0 - 1 && s->footpad_y <= 1;
            const bool west = b.x0 <= piece.x0 + 1 && b.x1 >= piece.x0 - 1 && s->footpad_x <= 1;
            if (north || west) {
                things.push_back(&i), boxes.push_back(b), hung.push_back(true);
                continue;
            }
        }
        if (b.x0 < piece.x0 - 1 || b.y0 < piece.y0 - 1 || b.x1 > piece.x1 || b.y1 > piece.y1) continue;
        things.push_back(&i), boxes.push_back(b), hung.push_back(false);
    }
    std::vector<std::size_t> parent(things.size());
    std::iota(parent.begin(), parent.end(), std::size_t{0});
    std::function<std::size_t(std::size_t)> root = [&](std::size_t a) {
        return parent[a] == a ? a : parent[a] = root(parent[a]);
    };
    for (std::size_t a = 0; a < things.size(); ++a) {
        for (std::size_t e = a + 1; e < things.size(); ++e) {
            if (!hung[a] && !hung[e] && boxes[a].touches(boxes[e])) parent[root(a)] = root(e);
        }
    }
    std::map<std::size_t, Group> groups;
    for (std::size_t a = 0; a < things.size(); ++a) {
        auto [it, fresh] = groups.try_emplace(root(a));
        Group& g = it->second;
        if (fresh) {
            g.box = boxes[a];
        } else {
            g.box = {std::min(g.box.x0, boxes[a].x0), std::min(g.box.y0, boxes[a].y0), std::min(g.box.z0, boxes[a].z0),
                     std::max(g.box.x1, boxes[a].x1), std::max(g.box.y1, boxes[a].y1), std::max(g.box.z1, boxes[a].z1)};
        }
        g.hung = hung[a];
        g.items.push_back(things[a]);
    }
    std::vector<Group> out;
    for (auto& [r, g] : groups) {
        // What stands on nothing here hung from something left behind.
        if (!g.hung && g.box.z0 > piece.z + kStep + 8) continue;
        g.volume = (g.box.x1 - g.box.x0) / kUnit * ((g.box.y1 - g.box.y0) / kUnit);
        out.push_back(std::move(g));
    }
    return out;
}

// Where a span [a0, a1) of a donor's side [p0, p1) goes on a side [q0, q1):
// as far from the nearer wall, or, in the middle, at the same proportion.
std::int32_t moved(std::int32_t a0, std::int32_t a1, std::int32_t p0, std::int32_t p1, std::int32_t q0, std::int32_t q1) {
    const std::int32_t low = a0 - p0, high = p1 - a1;
    std::int32_t to = 0;
    if (low <= high && low <= 96) to = q0 + low;
    else if (high < low && high <= 96) to = q1 - high - (a1 - a0);
    else {
        const std::int64_t middle = std::int64_t{(a0 + a1) / 2 - p0} * (q1 - q0) / std::max(1, p1 - p0);
        to = q0 + static_cast<std::int32_t>(middle) - (a1 - a0) / 2;
    }
    // By whole cells: things keep their place within a cell.
    const std::int32_t d = to - a0;
    return (d >= 0 ? d + kUnit / 2 : d - kUnit / 2) / kUnit * kUnit;
}

}  // namespace

KitRoom generate_room(const GameData& data, const std::vector<RoomPiece>& donors, const RoomSpec& spec) {
    KitRoom room;
    if (spec.biome < 0 || spec.biome >= static_cast<int>(data.biomes.size())) return room;
    const Biome& biome = data.biomes[static_cast<std::size_t>(spec.biome)];
    Rng rng(spec.seed);
    const std::int32_t w = std::clamp(spec.tiles_x, kMinTiles, kMaxTiles) * kBlock;
    const std::int32_t h = std::clamp(spec.tiles_y, kMinTiles, kMaxTiles) * kBlock;
    const std::int32_t ox1 = kOuter + w, oy1 = kOuter + h;
    room.x0 = kOuter + kUnit, room.y0 = kOuter + kUnit, room.x1 = ox1 - kUnit, room.y1 = oy1 - kUnit;

    // Floor and walls, on the floor's edge.
    const int variants = std::min<int>(3, static_cast<int>(biome.floor_variants.size()));
    const Piece floor = variants ? biome.floor_variants[static_cast<std::size_t>(rng.below(variants))] : biome.floor;
    for (std::int32_t x = kOuter; x < ox1; x += kBlock) {
        for (std::int32_t y = kOuter; y < oy1; y += kBlock) {
            room.items.push_back(make_item(floor, x + kBlock - 1, y + kBlock - 1, 0));
        }
    }
    // The east corner is the near side's: the end of the lit wall would show
    // down to its foot past the black one.
    add_wall(room.items, data, biome, kBack, kAlongX, kOuter + kUnit - 1, kOuter, ox1 - kUnit, 0);
    add_wall(room.items, data, biome, kFront, kAlongX, oy1 - 1, kOuter, ox1, 0);
    add_wall(room.items, data, biome, kBack, kAlongY, kOuter + kUnit - 1, kOuter + kUnit, oy1 - kUnit, 0);
    add_wall(room.items, data, biome, kFront, kAlongY, ox1 - 1, kOuter, oy1 - kUnit, 0);

    // What stands on the floor, by cell; a clear way before each door asked.
    const int cols = (room.x1 - room.x0) / kUnit, rows = (room.y1 - room.y0) / kUnit;
    std::vector<std::uint8_t> full(static_cast<std::size_t>(cols * rows)), keep(full.size());
    auto cell = [&](std::vector<std::uint8_t>& g, int r, int c) -> std::uint8_t& {
        return g[static_cast<std::size_t>(r * cols + c)];
    };
    std::vector<std::pair<int, int>> fronts;  // (row, col) before each door
    for (int side = 0; side < 4; ++side) {
        // Wider for a door asked; on every side, room enough for the one that
        // joins it to the room put beside it.
        const bool asked = spec.doors[static_cast<std::size_t>(side)];
        const int half = asked ? 4 : 3, reach = asked ? 8 : 5;
        const bool along_x = side == kNorth || side == kSouth;
        const int middle = (along_x ? cols : rows) / 2, deep = along_x ? rows : cols;
        for (int a = middle - half; a < middle + half; ++a) {
            for (int k = 0; k < reach; ++k) {
                const int d = side == kNorth || side == kWest ? k : deep - 1 - k;
                cell(keep, along_x ? d : a, along_x ? a : d) = 1;
            }
        }
        const int d = side == kNorth || side == kWest ? 2 : deep - 3;
        fronts.push_back(along_x ? std::pair{d, middle} : std::pair{middle, d});
    }
    // The player (3 x 3 cells) goes from door to door, and nearly everywhere.
    auto passable = [&](const std::vector<std::uint8_t>& g) {
        std::vector<std::uint8_t> free(g.size()), seen(g.size());
        int total = 0;
        for (int r = 1; r + 1 < rows; ++r) {
            for (int c = 1; c + 1 < cols; ++c) {
                bool ok = true;
                for (int a = -1; a <= 1 && ok; ++a) {
                    for (int e = -1; e <= 1 && ok; ++e) ok = !g[static_cast<std::size_t>((r + a) * cols + c + e)];
                }
                free[static_cast<std::size_t>(r * cols + c)] = ok;
                total += ok;
            }
        }
        if (total * 4 < (rows - 2) * (cols - 2)) return false;  // packed
        int best = 0;
        for (int r0 = 1; r0 + 1 < rows; ++r0) {
            for (int c0 = 1; c0 + 1 < cols; ++c0) {
                if (!cell(free, r0, c0) || cell(seen, r0, c0)) continue;
                std::deque<std::pair<int, int>> q{{r0, c0}};
                cell(seen, r0, c0) = 1;
                int count = 0;
                std::size_t doors = 0;
                while (!q.empty()) {
                    const auto [r, c] = q.front();
                    q.pop_front();
                    ++count;
                    doors += static_cast<std::size_t>(std::count(fronts.begin(), fronts.end(), std::pair{r, c}));
                    for (const auto& [a, e] : {std::pair{-1, 0}, {1, 0}, {0, -1}, {0, 1}}) {
                        if (!cell(free, r + a, c + e) || cell(seen, r + a, c + e)) continue;
                        cell(seen, r + a, c + e) = 1;
                        q.push_back({r + a, c + e});
                    }
                }
                if (doors == fronts.size()) best = std::max(best, count);
            }
        }
        return best * 100 >= total * 85;
    };

    // The donor: a furnished room of about that size, the theme's first.
    std::vector<std::pair<int, const RoomPiece*>> scored;
    for (const RoomPiece& p : donors) {
        if (!complete_room(p) || p.furniture < 4) continue;
        const int box = std::max(1, (p.x1 - p.x0) / 128 * ((p.y1 - p.y0) / 128));
        const int density = std::min(20, p.furniture * 16 / box);
        const int misfit = std::abs((p.x1 - p.x0) - w) / 32 + std::abs((p.y1 - p.y0) - h) / 32;
        int score = 60 + 3 * density - 2 * misfit;
        if (spec.theme >= 0 && spec.theme < kTagCount) {
            score += 25 * std::min(p.tags[static_cast<std::size_t>(spec.theme)], 6);
            if (!p.tags[static_cast<std::size_t>(spec.theme)]) score -= 100;
        }
        scored.push_back({score + rng.below(60), &p});
    }
    std::stable_sort(scored.begin(), scored.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    if (spec.furniture > 0 && !scored.empty()) {
        const RoomPiece& donor = *scored.front().second;
        std::vector<Group> groups = furniture_of(data, donor);
        // The share kept, drawn in an order of its own; then the large
        // things first: they are the ones that must find their place.
        for (std::size_t a = groups.size(); a > 1; --a) std::swap(groups[a - 1], groups[static_cast<std::size_t>(rng.below(static_cast<int>(a)))]);
        const std::size_t share = (groups.size() * static_cast<std::size_t>(std::clamp(spec.furniture, 0, 100)) + 99) / 100;
        groups.resize(std::min(groups.size(), share));
        std::stable_sort(groups.begin(), groups.end(), [](const Group& a, const Group& b) { return a.volume > b.volume; });
        const std::set<std::uint8_t> local(donor.local_links.begin(), donor.local_links.end());
        std::map<std::uint8_t, std::uint8_t> relink;
        int next_link = kFirstLink;
        std::vector<Box3> stands;
        for (const Group& g : groups) {
            const std::int32_t dx = moved(g.box.x0, g.box.x1, donor.x0, donor.x1, room.x0, room.x1);
            const std::int32_t dy = moved(g.box.y0, g.box.y1, donor.y0, donor.y1, room.y0, room.y1);
            const Box3 b{g.box.x0 + dx, g.box.y0 + dy, g.box.z0 - donor.z, g.box.x1 + dx, g.box.y1 + dy, g.box.z1 - donor.z};
            const std::int32_t margin = g.hung ? kUnit : 1;
            if (b.x0 < room.x0 - margin || b.y0 < room.y0 - margin || b.x1 > room.x1 || b.y1 > room.y1) continue;
            std::vector<Box3> boxes;
            bool fits = true;
            for (const LevelItem* i : g.items) {
                Box3 o = box_of(*i, *info_of(data, i->shape));
                o.x0 += dx, o.x1 += dx, o.y0 += dy, o.y1 += dy, o.z0 -= donor.z, o.z1 -= donor.z;
                fits = fits && std::none_of(stands.begin(), stands.end(), [&](const Box3& s) { return s.overlaps(o); });
                boxes.push_back(o);
            }
            if (!fits) continue;
            std::vector<std::uint8_t> next = full;
            for (std::size_t k = 0; k < g.items.size() && fits; ++k) {
                const Box3& o = boxes[k];
                if (o.z0 >= 80) continue;  // over the player's head
                const bool blocks = !g.hung && info_of(data, g.items[k]->shape)->is(ShapeInfo::kSolid);
                for (std::int32_t y = std::max(o.y0 + 1, room.y0); y <= o.y1 && fits; y += kUnit) {
                    for (std::int32_t x = std::max(o.x0 + 1, room.x0); x <= o.x1 && fits; x += kUnit) {
                        const int r = (y - room.y0) / kUnit, c = (x - room.x0) / kUnit;
                        if (r >= rows || c >= cols) continue;
                        if (cell(keep, r, c)) fits = false;
                        if (blocks) cell(next, r, c) = 1;
                    }
                }
            }
            if (!fits || (next != full && !passable(next))) continue;
            full = std::move(next);
            stands.insert(stands.end(), boxes.begin(), boxes.end());
            for (const LevelItem* src : g.items) {
                LevelItem i = *src;
                assign_uids(i);
                i.x += dx, i.y += dy, i.z = std::clamp(i.z - donor.z, 0, 255);
                i.next = 0;
                const std::uint8_t family = info_of(data, i.shape)->family;
                if (scripted(data, i.shape) && i.quality_low() && (family < kFamWeapon || family > kFamInventory)) {
                    if (local.count(i.quality_low()) && next_link < 255) {
                        auto [it, fresh] = relink.try_emplace(i.quality_low(), static_cast<std::uint8_t>(next_link));
                        next_link += fresh;
                        set_low(i, it->second);
                    } else {
                        set_low(i, 0);
                    }
                }
                room.items.push_back(i);
                ++room.furniture;
            }
        }
    }

    // Guards: the look's most common fighter, apart from each other and from the doors.
    if (spec.guards > 0) {
        std::map<int, int> kinds;
        for (const int m : donor_maps(data, spec.biome)) {
            for (const LevelItem& i : data.maps[static_cast<std::size_t>(m)].items) {
                if (i.shape == kShapeMonster && i.frame == 1 && is_fighter(i.npc_number)) ++kinds[i.npc_number];
            }
        }
        int type = 4, most = 0;
        for (const auto& [t, n] : kinds) {
            if (n > most) most = n, type = t;
        }
        std::vector<std::pair<int, int>> spots;
        for (int r = 3; r + 3 < rows; r += 2) {
            for (int c = 3; c + 3 < cols; c += 2) {
                bool ok = true;
                for (int a = -2; a <= 2 && ok; ++a) {
                    for (int e = -2; e <= 2 && ok; ++e) ok = !cell(full, r + a, c + e) && !cell(keep, r + a, c + e);
                }
                if (ok) spots.push_back({r, c});
            }
        }
        for (int link = 254; room.guards < spec.guards && !spots.empty() && link > 200; --link) {
            const auto [r, c] = spots[static_cast<std::size_t>(rng.below(static_cast<int>(spots.size())))];
            auto [post, kind] = make_monster_pair(room.x0 + c * kUnit + 31, room.y0 + r * kUnit + 31, 0, type,
                                                  static_cast<std::uint8_t>(link));
            room.items.push_back(post);
            room.items.push_back(kind);
            ++room.guards;
            std::erase_if(spots, [r = r, c = c](const auto& s) { return std::abs(s.first - r) < 7 && std::abs(s.second - c) < 7; });
        }
    }
    return room;
}

std::vector<WallPiece> level_walls(const Level& level, const GameData& data, const GlobSource& globs) {
    std::vector<WallPiece> walls;
    each_flat(level, data, globs, [&](const LevelItem& i, std::uint32_t uid, bool in_glob) {
        if (auto w = as_wall(data, i, uid, in_glob)) walls.push_back(*w);
    });
    return walls;
}

std::pair<std::int32_t, std::int32_t> snap_room(const std::vector<WallPiece>& walls, const KitRoom& room,
                                                std::int32_t reach) {
    std::int32_t best[2] = {reach + 1, reach + 1};
    for (const WallPiece& w : walls) {
        if (w.post() || !same_storey(w.z, room.z)) continue;
        const bool along_x = w.units_y == 1;
        // Beside the room, or just past its corners.
        const std::int32_t from = along_x ? room.x0 : room.y0, to = along_x ? room.x1 : room.y1;
        if (w.to(along_x) < from - reach || w.from(along_x) > to + reach) continue;
        const std::int32_t lines[2] = {(along_x ? room.y0 : room.x0) - 1, (along_x ? room.y1 : room.x1) + kUnit - 1};
        for (const std::int32_t line : lines) {
            const std::int32_t d = w.line(along_x) - line;
            std::int32_t& b = best[along_x ? 1 : 0];
            if (std::abs(d) <= reach && std::abs(d) < std::abs(b)) b = d;
        }
    }
    return {std::abs(best[0]) > reach ? 0 : best[0], std::abs(best[1]) > reach ? 0 : best[1]};
}

bool beside_wall(const std::vector<WallPiece>& walls, const KitRoom& room) {
    return std::any_of(walls.begin(), walls.end(), [&](const WallPiece& w) {
        if (w.post() || !same_storey(w.z, room.z)) return false;
        const bool along_x = w.units_y == 1;
        if (w.to(along_x) <= (along_x ? room.x0 : room.y0) || w.from(along_x) >= (along_x ? room.x1 : room.y1)) return false;
        return w.line(along_x) == (along_x ? room.y0 : room.x0) - 1 ||
               w.line(along_x) == (along_x ? room.y1 : room.x1) + kUnit - 1;
    });
}

std::optional<DoorSpot> door_spot(const std::vector<WallPiece>& walls, const WallPiece& wall, std::int32_t at) {
    if (wall.post()) return std::nullopt;
    const bool along_x = wall.units_y == 1;
    DoorSpot d;
    d.along_x = along_x, d.line = wall.line(along_x), d.z = wall.z;
    // The unbroken wall on that line.
    std::int32_t from = wall.from(along_x), to = wall.to(along_x);
    for (bool grown = true; grown;) {
        grown = false;
        for (const WallPiece& w : walls) {
            if (!w.on_axis(along_x) || w.line(along_x) != d.line || !same_storey(w.z, d.z)) continue;
            if (w.from(along_x) > to || w.to(along_x) < from) continue;
            if (w.from(along_x) < from) from = w.from(along_x), grown = true;
            if (w.to(along_x) > to) to = w.to(along_x), grown = true;
        }
    }
    // Its ends are corners.
    from += kUnit, to -= kUnit;
    if (to - from < kDoorSpan) return std::nullopt;
    const std::int32_t start = std::clamp((at - kDoorSpan / 2 - from + kUnit / 2) / kUnit * kUnit, 0, to - from - kDoorSpan);
    d.centre = from + start / kUnit * kUnit + kDoorSpan / 2;
    return d;
}

DoorResult cut_door(Level& level, const GameData& data, const GlobSource& globs, const LevelInfo& info,
                    const DoorSpot& spot, DoorKind kind) {
    DoorResult result;
    const bool along_x = spot.along_x;
    const std::int32_t from = spot.centre - kDoorSpan / 2, to = spot.centre + kDoorSpan / 2;
    auto in_way = [&](const WallPiece& w) {
        return w.on_axis(along_x) && std::abs(w.line(along_x) - spot.line) <= kUnit && same_storey(w.z, spot.z) &&
               w.from(along_x) < to && w.to(along_x) > from;
    };
    // What hangs on that part of the wall, on either face.
    auto hangs = [&](const LevelItem& i) {
        const ShapeInfo* s = info_of(data, i.shape);
        int axis = 0, length = 0;
        if (!s || !s->footpad_z || s->is(ShapeInfo::kEditor) || wall_kind(*s, axis, length) || is_door_shape(i.shape)) return false;
        if ((along_x ? s->footpad_y : s->footpad_x) > 1 || i.z < spot.z + 8 || i.z >= spot.z + kStorey) return false;
        const Box3 b = box_of(i, *s);
        const std::int32_t a0 = along_x ? b.x0 : b.y0, a1 = along_x ? b.x1 : b.y1;
        const std::int32_t c0 = along_x ? b.y0 : b.x0, c1 = along_x ? b.y1 : b.x1;
        return a0 + 1 < to && a1 >= from && c0 <= spot.line + 1 && c1 >= spot.line - kUnit;
    };
    std::set<std::uint32_t> eggs;
    bool any = false;
    each_flat(level, data, globs, [&](const LevelItem& i, std::uint32_t uid, bool in_glob) {
        const auto w = as_wall(data, i, uid, in_glob);
        const bool wall = w && in_way(*w);
        any |= wall;
        if (in_glob && (wall || hangs(i))) eggs.insert(uid);
    });
    if (!any) return result;
    explode(level, globs, eggs);
    std::vector<LevelItem> kept, rest;
    kept.reserve(level.items.size());
    for (LevelItem& i : level.items) {
        const auto w = as_wall(data, i, i.uid, false);
        if (w && in_way(*w)) {
            remainders(rest, data, *w, along_x, from, to);
        } else if (hangs(i)) {
            ++result.removed;
        } else {
            kept.push_back(std::move(i));
        }
    }
    kept.insert(kept.end(), rest.begin(), rest.end());
    level.items = std::move(kept);
    result.cut = true;

    const LocalGrid grid = local_grid(level, data, globs, along_x ? from : spot.line, along_x ? spot.line : from,
                                      along_x ? to : spot.line, along_x ? spot.line : to, spot.z);
    result.clear_before = door_clear(grid, spot, -1);
    result.clear_behind = door_clear(grid, spot, 1);
    if (kind == DoorKind::kOpening) return result;

    // The door stands on the floor of the way through, which may be a few
    // units higher than the wall's foot.
    std::int32_t z = spot.z;
    each_flat(level, data, globs, [&](const LevelItem& i, std::uint32_t, bool) {
        const ShapeInfo* s = info_of(data, i.shape);
        if (!s || !s->is(ShapeInfo::kSolid) || s->footpad_z > 2) return;
        const std::int32_t top = i.z + s->footpad_z * 8;
        if (top <= z || top > spot.z + kStep) return;
        const Box3 b = box_of(i, *s);
        const std::int32_t a0 = along_x ? b.x0 : b.y0, a1 = along_x ? b.x1 : b.y1;
        const std::int32_t c0 = along_x ? b.y0 : b.x0, c1 = along_x ? b.y1 : b.x1;
        if (a0 < to && a1 >= from && c0 < spot.line + 3 * kUnit && c1 > spot.line - 4 * kUnit) z = top;
    });
    result.link = free_link_quality(level, info, kFirstLink);
    if (!result.link) result.link = free_link_quality(level, info);
    const std::int32_t far = to - 1;
    LevelItem door = make_item({along_x ? kShapeDoorN : kShapeDoorE, 0}, along_x ? far : spot.line, along_x ? spot.line : far, z);
    door.quality = result.link;
    result.door = door.uid;
    level.items.push_back(door);
    if (kind == DoorKind::kAutomatic) {
        LevelItem egg = make_item({kShapeTriggerEgg, 0}, door.x - (along_x ? kDoorSpan / 2 : kUnit / 2),
                                  door.y - (along_x ? kUnit / 2 : kDoorSpan / 2), z);
        egg.quality = kEggDoor;
        egg.npc_number = kDoorEggZone;
        egg.map_number = result.link;
        level.items.push_back(egg);
    }
    return result;
}

namespace {

// Walls of the room on a line where the level already has some are kept
// once: the lit face rather than the black frame of a near side, which only
// stands where nothing is past it. Returns how many pieces gave way.
int share_walls(Level& level, const GameData& data, const GlobSource& globs, KitRoom& room) {
    std::vector<WallPiece> around;
    for (const WallPiece& w : level_walls(level, data, globs)) {
        if (same_storey(w.z, room.z) && w.x >= room.x0 - 2 * kUnit && w.y >= room.y0 - 2 * kUnit &&
            w.x - w.units_x * kUnit <= room.x1 + 2 * kUnit && w.y - w.units_y * kUnit <= room.y1 + 2 * kUnit) {
            around.push_back(w);
        }
    }
    if (around.empty()) return 0;
    int shared = 0;
    // What to take out of the level's walls: by piece, spans along it.
    struct Cut {
        WallPiece wall;
        bool along_x;  // the axis of the span
        std::int32_t from, to;
    };
    std::vector<Cut> cuts;
    std::vector<LevelItem> items;
    for (LevelItem& i : room.items) {
        const auto w = as_wall(data, i, i.uid, false);
        if (!w) {
            items.push_back(std::move(i));
            continue;
        }
        const bool along_x = w->units_y == 1;
        // Its cells: held by the level's walls (1: ours goes, 2: theirs).
        const std::int32_t from = w->from(along_x), to = w->to(along_x);
        std::vector<std::uint8_t> cells(static_cast<std::size_t>((to - from) / kUnit));
        for (const WallPiece& o : around) {
            const bool same_axis = o.on_axis(along_x);
            const std::int32_t c1 = o.line(along_x), c0 = c1 - (along_x ? o.units_y : o.units_x) * kUnit;
            if (w->line(along_x) > c1 || w->line(along_x) <= c0 || (c1 - w->line(along_x)) % kUnit) continue;
            const std::int32_t a = std::max(from, o.from(along_x)), b = std::min(to, o.to(along_x));
            if (a >= b) continue;
            const bool theirs = o.black && !w->black;
            if (theirs && !same_axis) {
                // A wall across ours, at a corner: its cell there gives way.
                const std::int32_t cell = w->line(along_x) + 1;
                cuts.push_back({o, !along_x, cell - kUnit, cell});
            }
            for (std::int32_t p = a; p < b; p += kUnit) {
                auto& cell = cells[static_cast<std::size_t>((p - from) / kUnit)];
                if (theirs) cell = std::max<std::uint8_t>(cell, 2);
                else if (cell != 1) cell = 1;
            }
        }
        const bool ours_goes = std::count(cells.begin(), cells.end(), 1) > 0;
        for (const WallPiece& o : around) {
            if (!o.black || w->black || !o.on_axis(along_x) || o.line(along_x) != w->line(along_x)) continue;
            // Where ours stays lit, their black wall gives way.
            const std::int32_t a = std::max(from, o.from(along_x)), b = std::min(to, o.to(along_x));
            if (a >= b) continue;
            cuts.push_back({o, along_x, a, b});
            ++shared;
        }
        if (!ours_goes) {
            items.push_back(std::move(i));
            continue;
        }
        ++shared;
        // Its cells that stay, run by run.
        const std::size_t n = cells.size();
        for (std::size_t p = 0; p < n;) {
            if (cells[p] == 1) {
                ++p;
                continue;
            }
            std::size_t e = p;
            while (e < n && cells[e] != 1) ++e;
            std::vector<LevelItem> run;
            const std::int32_t a = from + static_cast<std::int32_t>(p) * kUnit, b = from + static_cast<std::int32_t>(e) * kUnit;
            remainders(run, data, part_of(*w, along_x, a, b), along_x, b, b);
            items.insert(items.end(), run.begin(), run.end());
            p = e;
        }
    }
    room.items = std::move(items);
    if (cuts.empty()) return shared;
    std::set<std::uint32_t> eggs;
    for (const Cut& c : cuts) {
        if (c.wall.in_glob) eggs.insert(c.wall.uid);
    }
    explode(level, globs, eggs);
    // (A piece may be cut in several places: its spans one after the other.)
    for (const Cut& c : cuts) {
        const bool along_x = c.along_x;
        std::vector<LevelItem> rest;
        std::erase_if(level.items, [&](const LevelItem& i) {
            const auto w = as_wall(data, i, i.uid, false);
            if (!w || !w->black || !same_storey(w->z, c.wall.z) || !w->on_axis(along_x)) return false;
            if (w->line(along_x) != c.wall.line(along_x) || w->from(along_x) >= c.to || w->to(along_x) <= c.from) return false;
            remainders(rest, data, *w, along_x, c.from, c.to);
            return true;
        });
        level.items.insert(level.items.end(), rest.begin(), rest.end());
    }
    return shared;
}

}  // namespace

RoomReport place_room(Level& level, const GameData& data, const GlobSource& globs, const LevelInfo& info, KitRoom room,
                      const std::array<bool, 4>& doors, bool connect) {
    RoomReport report;
    each_flat(level, data, globs, [&](const LevelItem& i, std::uint32_t, bool) {
        const ShapeInfo* s = info_of(data, i.shape);
        if (!s || s->is(ShapeInfo::kEditor) || !s->footpad_z || i.z < room.z || i.z >= room.z + kStorey) return;
        const Box3 b = box_of(i, *s);
        if (b.x1 > room.x0 && b.y1 > room.y0 && b.x0 < room.x1 - 1 && b.y0 < room.y1 - 1) ++report.covered;
    });
    for (LevelItem& i : room.items) assign_uids(i);  // the same room may be placed twice
    relink_pasted(room.items, level, info, -1, -2);
    // The black tiles that hide floor past a room (room_from_piece): none
    // over the floor of another, whichever came first.
    auto mask = [&](const LevelItem& i, std::int32_t z) { return i.shape == kShapeBlack8 && i.z == z + 1; };
    const Box3 whole{room.x0 - kUnit - 1, room.y0 - kUnit - 1, 0, room.x1 + kUnit - 1, room.y1 + kUnit - 1, 1};
    auto flat = [&](const LevelItem& i) {
        Box3 b = box_of(i, *info_of(data, i.shape));
        b.z0 = 0, b.z1 = 1;
        return b;
    };
    std::erase_if(level.items, [&](const LevelItem& i) { return mask(i, room.z) && flat(i).overlaps(whole); });
    std::vector<Box3> floors;
    each_flat(level, data, globs, [&](const LevelItem& i, std::uint32_t, bool) {
        const ShapeInfo* s = info_of(data, i.shape);
        if (!s || s->footpad_z || !s->is(ShapeInfo::kSolid) || std::abs(i.z - room.z) > kStep) return;
        if (!starts(class_of(data, i.shape), "BLACK")) floors.push_back(flat(i));
    });
    std::erase_if(room.items, [&](const LevelItem& i) {
        return mask(i, room.z) && std::any_of(floors.begin(), floors.end(), [&](const Box3& f) { return f.overlaps(flat(i)); });
    });
    // What the rooms beside it were before it came: its own floor may run on
    // past its walls, over the void.
    const LocalGrid others = local_grid(level, data, globs, room.x0, room.y0, room.x1, room.y1, room.z);
    report.shared_walls = share_walls(level, data, globs, room);
    std::set<std::uint32_t> before;
    for (const LevelItem& i : level.items) before.insert(i.uid);
    level.items.insert(level.items.end(), room.items.begin(), room.items.end());

    const LocalGrid grid = local_grid(level, data, globs, room.x0, room.y0, room.x1, room.y1, room.z);
    const std::vector<WallPiece> walls = level_walls(level, data, globs);
    std::vector<DoorSpot> spots;
    for (int side = 0; side < 4; ++side) {
        const bool asked = doors[static_cast<std::size_t>(side)];
        if (!asked && !connect) continue;
        DoorSpot d = side_line(room, side);
        const std::int32_t lo = d.along_x ? room.x0 : room.y0, hi = d.along_x ? room.x1 : room.y1;
        // One there already (the room beside it was joined).
        bool has_door = false;
        each_flat(level, data, globs, [&](const LevelItem& i, std::uint32_t, bool) {
            if (!is_door_shape(i.shape) || std::abs(i.z - room.z) > kStep) return;
            const std::int32_t across = d.along_x ? i.y : i.x, along = d.along_x ? i.x : i.y;
            has_door |= std::abs(across - d.line) <= kUnit && along > lo && along <= hi;
        });
        if (has_door) continue;
        auto walled = [&](std::int32_t from, std::int32_t to) {
            for (std::int32_t p = from; p < to; p += kUnit) {
                if (std::none_of(walls.begin(), walls.end(), [&](const WallPiece& w) {
                        return w.on_axis(d.along_x) && w.line(d.along_x) == d.line && same_storey(w.z, d.z) &&
                               w.from(d.along_x) <= p && w.to(d.along_x) > p;
                    })) {
                    return false;
                }
            }
            return true;
        };
        // The place nearest the middle of the wall that is clear on both
        // sides; for a door asked for, else one clear on the room's.
        std::optional<DoorSpot> joined, own;
        const std::int32_t middle = (lo + hi) / 2;
        const int inner = side == kNorth || side == kWest ? 1 : -1;
        for (std::int32_t c = lo + kDoorSpan / 2; c + kDoorSpan / 2 <= hi; c += kUnit) {
            d.centre = c;
            if (!door_clear(grid, d, inner) || !walled(c - kDoorSpan / 2, c + kDoorSpan / 2)) continue;
            auto nearer = [&](const std::optional<DoorSpot>& o) { return !o || std::abs(c - middle) < std::abs(o->centre - middle); };
            if (nearer(own)) own = d;
            if (nearer(joined) && door_clear(others, d, -inner)) joined = d;
        }
        if (!joined && connect) {
            for (std::int32_t c = lo + kDoorSpan / 2; c + kDoorSpan / 2 <= hi; c += kUnit) {
                d.centre = c;
                if (!door_clear(others, d, -inner)) continue;
                ++report.blocked;
                break;
            }
        }
        if (joined) spots.push_back(*joined);
        else if (asked && own) spots.push_back(*own);
        else if (asked) ++report.doors_failed;
    }
    for (const DoorSpot& d : spots) report.doors += cut_door(level, data, globs, info, d, DoorKind::kAutomatic).cut;
    for (const LevelItem& i : level.items) {
        if (!before.count(i.uid)) report.uids.push_back(i.uid);
    }
    return report;
}

std::optional<std::pair<std::int32_t, std::int32_t>> standing_place(const Level& level, const GameData& data,
                                                                     const GlobSource& globs, const KitRoom& room) {
    const LocalGrid grid = local_grid(level, data, globs, room.x0, room.y0, room.x1, room.y1, room.z);
    const std::int32_t mx = (room.x0 + room.x1) / 2, my = (room.y0 + room.y1) / 2;
    std::optional<std::pair<std::int32_t, std::int32_t>> best;
    std::int64_t best_d = 0;
    for (std::int32_t y = room.y0 + 80; y < room.y1 - 32; y += kUnit) {
        for (std::int32_t x = room.x0 + 80; x < room.x1 - 32; x += kUnit) {
            const std::int64_t d = std::int64_t{x - 24 - mx} * (x - 24 - mx) + std::int64_t{y - 24 - my} * (y - 24 - my);
            if (best && d >= best_d) continue;
            bool clear = true;
            for (std::int32_t a = 0; a < 5 && clear; ++a) {
                for (std::int32_t e = 0; e < 5 && clear; ++e) clear = grid.walkable(x + 8 - a * kUnit, y + 8 - e * kUnit);
            }
            if (clear) best = std::pair{x, y}, best_d = d;
        }
    }
    return best;
}

}  // namespace crusader::editor::gen
