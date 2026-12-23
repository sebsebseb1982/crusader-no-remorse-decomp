// Level editor model on the original data (data/, not in the repository):
// every map of FIXED.DAT and every glob of GLOB.FLX is read and written back
// byte for byte, so that saving a project changes only what was edited.
// Usage: editor_data_tests <data_dir> [--rooms MOD_DIR]   (skips with exit code 0 when data is absent)
// --rooms writes the room kit's original rooms side by side on a map, to look at.

#include "core/flex.hpp"
#include "core/typeflags.hpp"
#include "editor/generator/campaign.hpp"
#include "editor/generator/room_kit.hpp"
#include "editor/level.hpp"
#include "editor/level_tools.hpp"
#include "editor/project.hpp"
#include "engine/usecode/usecode_file.hpp"

#include <algorithm>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace crusader;
using namespace crusader::editor;

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}

void check_maps(const std::filesystem::path& data) {
    const auto fixed = FlexArchive::open(data / "STATIC/FIXED.DAT");
    std::size_t maps = 0, records = 0, contained = 0, monster_eggs = 0, bad = 0;
    for (std::size_t m = 0; m < fixed.count(); ++m) {
        const auto entry = fixed.entry(m);
        if (entry.empty()) continue;
        ++maps;
        const Level level = Level::parse(entry);
        records += level.record_count();
        for (const LevelItem& i : level.items) {
            contained += i.contents.size();
            if (i.shape == 0x24F && i.contents.size() == 1 && i.contents[0].shape == 2) ++monster_eggs;
        }
        const auto back = level.serialize();
        if (!std::equal(back.begin(), back.end(), entry.begin(), entry.end())) {
            std::fprintf(stderr, "map %zu differs after a round trip\n", m);
            ++bad;
        }
    }
    std::printf("maps: %zu, records: %zu, in containers: %zu\n", maps, records, contained);
    check(maps == 63, "63 maps");
    check(bad == 0, "every map written back byte for byte");
    check(monster_eggs == 199, "the 199 monster eggs hold their template");
}

void check_globs(const std::filesystem::path& data) {
    const auto globs = FlexArchive::open(data / "STATIC/GLOB.FLX");
    std::size_t count = 0, bad = 0;
    for (std::size_t g = 0; g < globs.count(); ++g) {
        const auto entry = globs.entry(g);
        if (entry.empty()) continue;
        ++count;
        const auto back = Glob::parse(entry).serialize();
        if (!std::equal(back.begin(), back.end(), entry.begin(), entry.end())) ++bad;
    }
    std::printf("globs: %zu, differing: %zu\n", count, bad);
    check(bad == 0, "every glob written back byte for byte");
}

void check_project(const std::filesystem::path& data) {
    // Saving a project writes only into the mod folder; an untouched map
    // reads back the same.
    const auto mod = std::filesystem::temp_directory_path() / "crusader_editor_data_tests_mod";
    std::filesystem::remove_all(mod);
    Project project(data, mod);
    const std::size_t free_map = project.free_map();
    check(free_map != 0, "a free map slot");
    Level level = project.load_map(1);
    const std::size_t before = level.record_count();
    LevelItem item;
    item.uid = new_uid();
    item.x = 1000;
    item.y = 2000;
    item.shape = 0x30;
    level.items.push_back(item);
    project.store_map(free_map, level);
    check(project.dirty(), "dirty after a change");
    project.save();
    check(std::filesystem::exists(mod / "STATIC/FIXED.DAT") && !std::filesystem::exists(mod / "STATIC/GLOB.FLX"),
          "only the changed archive written");
    const Project reopened(data, mod);
    check(reopened.load_map(free_map).record_count() == before + 1, "new map read back from the mod");
    check(reopened.load_map(1).serialize() == project.load_map(1).serialize(), "other maps unchanged");
    std::filesystem::remove_all(mod);
}

void check_level_check(const std::filesystem::path& data) {
    // The level check on the original maps: what it reports there is what
    // the original designers left (an unused teleport, a lone switch...), so
    // it must stay rare, and no original map may have a trigger egg without
    // its class or a monster egg without its template.
    const Project project(data, {});
    const auto typeflags = load_typeflags(data / "STATIC/TYPEFLAG.DAT");
    const auto usecode = UsecodeFile::from_flex(FlexArchive::open(data / "USECODE/EUSECODE.FLX"));
    CheckContext context;
    context.info.family = [&](std::uint16_t s) -> std::uint8_t { return s < typeflags.size() ? typeflags[s].family : 0; };
    context.info.has_class = [&](std::uint16_t cid) { return usecode.has_class(cid); };
    context.glob_pieces = [&](std::uint16_t g) { return project.glob(g).pieces.size(); };
    context.map_exists = [&](int m) { return m > 0 && project.map_used(static_cast<std::size_t>(m)); };
    context.arrivals_on = [&](int m) { return arrival_ids(project.load_map(static_cast<std::size_t>(m)), context.info); };
    context.busiest_records = busiest_map_records(FlexEntries::read((data / "STATIC/FIXED.DAT").string()).entries);
    std::map<std::string, int> kinds;
    int errors = 0, items = 0;
    for (std::size_t m : project.used_maps()) {
        if (m == 0 || m > 255) continue;
        context.map = static_cast<int>(m);
        const Level level = project.load_map(m);
        items += static_cast<int>(level.items.size());
        for (const Problem& p : check_level(level, context)) {
            const std::string kind = p.text.substr(0, p.text.find_first_of("(:0"));
            ++kinds[(p.severity == Severity::Error ? "E " : p.severity == Severity::Warning ? "W " : "N ") + kind];
            errors += p.severity == Severity::Error;
        }
    }
    for (const auto& [kind, n] : kinds) std::printf("  %4d %s\n", n, kind.c_str());
    std::printf("level check: %d error(s) over %d items\n", errors, items);
    check(errors * 500 < items, "few errors in the original maps");
}

void check_trigger_targets(const std::filesystem::path& data) {
    // The objects that act through TRIGGER on the shape their map and NPC
    // numbers name (switches, panels, plates, cameras...), told apart by the
    // original maps: switches and panels are, chests (their contents) are not.
    const auto typeflags = load_typeflags(data / "STATIC/TYPEFLAG.DAT");
    const auto usecode = UsecodeFile::from_flex(FlexArchive::open(data / "USECODE/EUSECODE.FLX"));
    std::uint16_t trigger = 0;
    for (std::uint16_t c = 0xA00; c < 0xB00 && !trigger; ++c) {
        if (usecode.has_class(c) && usecode.class_name(c) == "TRIGGER") trigger = c;
    }
    check(trigger != 0, "TRIGGER class");
    std::vector<bool> calls(0x800, false);
    for (std::uint16_t c = 0; c < 0x800; ++c) {
        calls[c] = usecode.has_class(c) && code_calls_class(usecode.code(c), trigger);
    }
    LevelInfo info;
    info.family = [&](std::uint16_t s) -> std::uint8_t { return s < typeflags.size() ? typeflags[s].family : 0; };
    info.has_class = [&](std::uint16_t cid) { return usecode.has_class(cid); };
    const FlexEntries fixed = FlexEntries::read((data / "STATIC/FIXED.DAT").string());
    std::vector<Level> maps;
    for (std::size_t m = 1; m < fixed.entries.size() && m < 256; ++m) {
        if (!fixed.entries[m].empty()) maps.push_back(Level::parse(fixed.entries[m]));
    }
    const std::vector<bool> users = find_trigger_users(maps, info, calls);
    std::string names;
    int count = 0;
    bool spanel = false, chest = false;
    for (std::uint16_t c = 0; c < users.size(); ++c) {
        if (!users[c]) continue;
        ++count;
        const std::string n = usecode.class_name(c);
        names += " " + n;
        spanel |= n == "SPANEL";
        chest |= n == "CHEST_NS" || n == "CHEST_EW";
    }
    std::printf("TRIGGER (0x%03X): %d classes act on the shape they name:%s\n", trigger, count, names.c_str());
    check(count >= 15 && spanel && !chest, "switches and panels name their target shape, chests do not");
}

// The room kit (generator/room_kit.hpp): original and generated rooms closed,
// furnished, walkable; two of them side by side share a wall and a door that
// the player's box walks through; doors cut in walls, globs included.
void check_room_kit(const std::filesystem::path& data, const std::filesystem::path& write_to) {
    const gen::GameData game = gen::GameData::load(data);
    LevelInfo info;
    info.family = [&](std::uint16_t s) { return s < game.shapes.size() ? game.shapes[s].family : std::uint8_t{0}; };
    info.has_class = [&](std::uint16_t c) { return c >= game.scripted.size() || game.scripted[c]; };
    const gen::GlobSource globs = [&](std::uint16_t g) -> const Glob& { return game.globs.at(g); };
    check(game.biomes.size() >= 4, "several looks");

    // From a cell of 16 units, the cells the player (3 x 3 cells) reaches,
    // doors open.
    auto reach = [&](const Level& level, std::int32_t x, std::int32_t y) {
        gen::WalkGrid g = gen::walk_grid(gen::flatten(level, game), game, 0);
        auto stands = [&](int r, int c) {
            for (int a = -1; a <= 1; ++a) {
                for (int e = -1; e <= 1; ++e) {
                    const std::size_t k = static_cast<std::size_t>((r + a) * g.W + c + e);
                    if (r + a < 0 || c + e < 0 || r + a >= g.H || c + e >= g.W) return false;
                    if (!g.walk[k] && !(g.door[k] && g.support[k])) return false;
                }
            }
            return true;
        };
        std::set<std::pair<int, int>> seen;
        std::vector<std::pair<int, int>> todo;
        if (stands(y / 16, x / 16)) todo.push_back({y / 16, x / 16}), seen.insert(todo.back());
        while (!todo.empty()) {
            const auto [r, c] = todo.back();
            todo.pop_back();
            for (const auto& [a, e] : {std::pair{-1, 0}, {1, 0}, {0, -1}, {0, 1}}) {
                if (stands(r + a, c + e) && seen.insert({r + a, c + e}).second) todo.push_back({r + a, c + e});
            }
        }
        return seen;
    };
    auto reaches_room = [](const std::set<std::pair<int, int>>& cells, const gen::KitRoom& r) {
        int inside = 0;
        for (const auto& [row, col] : cells) {
            inside += col * 16 >= r.x0 && col * 16 < r.x1 && row * 16 >= r.y0 && row * 16 < r.y1;
        }
        return inside;
    };
    auto leaks = [](const std::set<std::pair<int, int>>& cells, const std::vector<gen::KitRoom>& rooms) {
        return std::any_of(cells.begin(), cells.end(), [&](const auto& cell) {
            const std::int32_t x = cell.second * 16, y = cell.first * 16;
            return std::none_of(rooms.begin(), rooms.end(), [&](const gen::KitRoom& r) {
                return x >= r.x0 - 32 && y >= r.y0 - 32 && x < r.x1 + 32 && y < r.y1 + 32;
            });
        });
    };
    int originals = 0, open = 0, packed = 0, generated = 0, bare = 0, pairs = 0, joined = 0, crossed = 0, doubled = 0;
    int doors_asked = 0, doors_made = 0, same = 0;
    Level sheet;  // every room, for a look at them (--rooms DIR)
    std::int32_t sheet_x = 2048, sheet_y = 2048;
    const int looks = static_cast<int>(std::min<std::size_t>(game.biomes.size(), 6));
    for (int look = 0; look < looks; ++look) {
        std::vector<gen::RoomPiece> donors;
        for (const int m : gen::donor_maps(game, look)) {
            for (gen::RoomPiece& p : gen::extract_rooms(game, m)) donors.push_back(std::move(p));
        }
        int taken = 0;
        for (const gen::RoomPiece& p : donors) {
            if (!gen::complete_room(p) || p.furniture < 2 || taken == 5) continue;
            ++taken, ++originals;
            gen::KitRoom room = gen::room_from_piece(game, p, true);
            room.move(1024 - room.x0 / 16 * 16, 1024 - room.y0 / 16 * 16, 0);
            Level level;
            gen::place_room(level, game, globs, info, room, {}, true);
            const auto at = gen::standing_place(level, game, globs, room);
            if (!at) {
                ++packed;
                continue;
            }
            if (leaks(reach(level, at->first - 24, at->second - 24), {room})) {
                ++open;
                std::fprintf(stderr, "open: %s\n", p.describe().c_str());
            }
            if (sheet_x > 24000) sheet_x = 2048, sheet_y += 2048;
            room.move(sheet_x - room.x0, sheet_y - room.y0, 0);
            gen::place_room(sheet, game, globs, info, room, {}, false);
            sheet_x += 1792;
        }
        for (std::uint32_t seed = 1; seed <= 6; ++seed) {
            gen::RoomSpec spec;
            spec.seed = seed;
            spec.biome = look;
            spec.tiles_x = 2 + static_cast<int>(seed % 4);
            spec.tiles_y = 2 + static_cast<int>((seed + look) % 3);
            spec.theme = static_cast<int>(seed % 5) - 1;
            spec.guards = static_cast<int>(seed % 3);
            const gen::KitRoom one = gen::generate_room(game, donors, spec), again = gen::generate_room(game, donors, spec);
            ++generated;
            bare += one.furniture == 0;
            same += one.items.size() == again.items.size() &&
                    std::equal(one.items.begin(), one.items.end(), again.items.begin(), [](const LevelItem& a, const LevelItem& b) {
                        return a.shape == b.shape && a.x == b.x && a.y == b.y && a.z == b.z && a.quality == b.quality;
                    });
            // Another beside it, on each side in turn, a few units off: the
            // magnet brings it to the wall.
            gen::RoomSpec next = spec;
            next.seed += 100;
            gen::KitRoom other = gen::generate_room(game, donors, next);
            gen::KitRoom first = one;
            first.move(4096 - first.x0, 4096 - first.y0, 0);
            const std::int32_t w = other.x1 - other.x0, h = other.y1 - other.y0;
            std::int32_t x = first.x0, y = first.y0;
            switch (seed % 4) {
                case 0: x = first.x1 + 48; break;
                case 1: y = first.y1 + 48; break;
                case 2: x = first.x0 - w - 48; break;
                default: y = first.y0 - h - 48; break;
            }
            other.move(x - other.x0, y - other.y0, 0);
            Level level;
            gen::place_room(level, game, globs, info, first, {}, true);
            const auto [dx, dy] = gen::snap_room(gen::level_walls(level, game, globs), other);
            other.move(dx, dy, 0);
            const gen::RoomReport report = gen::place_room(level, game, globs, info, other, {}, true);
            ++pairs;
            joined += report.doors == 1;
            if (report.doors != 1) {
                std::fprintf(stderr, "look %d seed %u: %d doors, %d x %d and %d x %d\n", look, seed, report.doors,
                             spec.tiles_x, spec.tiles_y, next.tiles_x, next.tiles_y);
            }
            // No wall twice at a place.
            std::set<std::pair<int, int>> cells;
            for (const gen::WallPiece& p : gen::level_walls(level, game, globs)) {
                for (int a = 0; a < p.units_x; ++a) {
                    for (int b = 0; b < p.units_y; ++b) {
                        if (cells.insert({p.x - 16 * a, p.y - 16 * b}).second) continue;
                        ++doubled;
                        std::fprintf(stderr, "look %d seed %u: wall %03X/%d twice at cell %d, %d\n", look, seed, p.shape, p.frame,
                                     (p.x - 16 * a - first.x0) / 16, (p.y - 16 * b - first.y0) / 16);
                    }
                }
            }
            const auto at = gen::standing_place(level, game, globs, first);
            if (!at) continue;
            const auto cells_reached = reach(level, at->first - 24, at->second - 24);
            crossed += report.doors == 1 && reaches_room(cells_reached, other) > 40;
            check(!leaks(cells_reached, {first, other}), "two rooms joined stay closed");
            // Links: the doors and their eggs one to one, nobody else on them.
            std::set<std::uint8_t> links;
            for (const LevelItem& i : level.items) {
                if (is_door_egg(i)) check(links.insert(i.map_number).second && i.map_number != 0, "a link by automatic door");
            }
            // Doors on every side.
            spec.doors = {true, true, true, true};
            gen::KitRoom four = gen::generate_room(game, donors, spec);
            Level alone;
            const gen::RoomReport r4 = gen::place_room(alone, game, globs, info, four, spec.doors, false);
            doors_asked += 4, doors_made += r4.doors;
        }
    }
    std::printf("room kit: %d looks; %d original rooms, %d open, %d packed; %d generated, %d bare; %d pairs, %d joined, "
                "%d crossed, %d cells of wall doubled; %d of %d doors\n",
                looks, originals, open, packed, generated, bare, pairs, joined, crossed, doubled, doors_made, doors_asked);
    check(originals >= 15 && open == 0, "original rooms are closed");
    check(packed * 5 <= originals, "the player can stand in them");
    check(same == generated, "a seed gives the same room again");
    check(bare * 10 <= generated, "generated rooms are furnished");
    check(joined == pairs && crossed == pairs, "rooms side by side are joined by a door the player walks through");
    check(doubled == 0, "shared walls are kept once");
    check(doors_made == doors_asked, "a door on every side asked");

    // A door in a wall that comes from a glob, on an original map: the glob
    // gives way, the rest of the level stays.
    int cut = 0, tried = 0;
    for (const int m : {1, 5, 9}) {
        const Level original = game.maps.at(static_cast<std::size_t>(m));
        const auto walls = gen::level_walls(original, game, globs);
        const std::size_t flat = gen::flatten(original, game).size();
        for (std::size_t k = 0; k < walls.size() && tried < 30; k += walls.size() / 10 + 1) {
            std::size_t q = k;
            while (q < walls.size() && (!walls[q].in_glob || walls[q].post())) ++q;
            if (q == walls.size()) continue;
            const bool along_x = walls[q].units_y == 1;
            const auto spot = gen::door_spot(walls, walls[q], (walls[q].from(along_x) + walls[q].to(along_x)) / 2);
            if (!spot) continue;
            ++tried;
            Level level = original;
            const gen::DoorResult r = gen::cut_door(level, game, globs, info, *spot, gen::DoorKind::kAutomatic);
            // Nothing left in the way.
            bool clear = true;
            for (const gen::WallPiece& w : gen::level_walls(level, game, globs)) {
                clear = clear && !(w.on_axis(along_x) && w.line(along_x) == spot->line && std::abs(w.z - spot->z) <= 8 &&
                                   w.from(along_x) < spot->centre + 48 && w.to(along_x) > spot->centre - 48);
            }
            const std::size_t after = gen::flatten(level, game).size();
            cut += r.cut && r.door && r.link >= 32 && clear && after + 40 > flat && after < flat + 40;
        }
    }
    std::printf("doors cut in globs' walls: %d of %d\n", cut, tried);
    check(tried >= 10 && cut == tried, "doors cut in walls that come from globs");

    if (!write_to.empty()) {
        Project project(data, write_to);
        project.store_map(static_cast<std::size_t>(project.free_map()), sheet);
        project.save();
        std::printf("rooms written to %s\n", write_to.string().c_str());
    }
}

}  // namespace

int main(int argc, char** argv) {
    const std::filesystem::path data = argc > 1 ? argv[1] : "data";
    if (!std::filesystem::exists(data / "STATIC/FIXED.DAT")) {
        std::printf("no game data in %s, skipped\n", data.string().c_str());
        return 0;
    }
    try {
        check_maps(data);
        check_globs(data);
        check_project(data);
        check_level_check(data);
        check_trigger_targets(data);
        check_room_kit(data, argc > 3 && std::string(argv[2]) == "--rooms" ? argv[3] : "");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    std::printf(failures ? "%d failure(s)\n" : "all checks passed\n", failures);
    return failures ? 1 : 0;
}
