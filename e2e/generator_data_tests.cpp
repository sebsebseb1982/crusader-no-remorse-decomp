// Procedural level generator on the original data (docs/GENERATEUR.md): the
// biomes it learns from the globs, and generated levels played in the game,
// without a window:
//  - physical check: from the start, a search over the 16-unit grid moves
//    the player's box with the engine's walking move (try_move: support,
//    steps, collisions; doors taken out, as open) and must reach every room
//    and the exit pad;
//  - a door opens when the player comes near it (its DOOREGG);
//  - each lift carries the player up, and its call boxes send it up and down;
//  - the guards appear in their rooms, from their difficulty, and shoot;
//  - the exit teleporter leads to the next level's start.
// Usage: generator_data_tests <data_dir> [first_seed] [seeds] [--shots DIR] [--mission MAP|seed]
//        generator_data_tests <data_dir> first_seed seeds --review DIR [--views N]   (visual review, no checks)

#include "core/dtable.hpp"
#include "core/language.hpp"
#include "core/png_writer.hpp"
#include "core/surface.hpp"
#include "core/flex.hpp"
#include "editor/generator/campaign.hpp"
#include "editor/generator/district.hpp"
#include "editor/generator/expedition.hpp"
#include "editor/generator/mission.hpp"
#include "editor/generator/pieces.hpp"
#include "editor/level_tools.hpp"
#include "editor/project.hpp"
#include "engine/usecode/usecode_file.hpp"
#include "engine/ui/computer_gump.hpp"
#include "engine/ui/keypad_gump.hpp"
#include "engine/world/actor_anim.hpp"
#include "engine/world/aim_mode.hpp"
#include "engine/world/attack.hpp"
#include "engine/world/collision.hpp"
#include "engine/world/combat_control.hpp"
#include "engine/world/gravity.hpp"
#include "engine/world/inventory.hpp"
#include "engine/world/item_selection.hpp"
#include "engine/world/projectile.hpp"
#include "engine/world/render.hpp"
#include "engine/world/reach.hpp"
#include "engine/world/teleport.hpp"
#include "game/game.hpp"
#include "test_saves.hpp"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <queue>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <tuple>

using namespace crusader;
using namespace crusader::editor;

namespace {

int failures = 0;
// --shots DIR: a picture of each lock and its key, in the game (port review).
std::filesystem::path shots_dir;
// --number N: ExpeditionOptions::mission.
int mission_number = 1;
// --mission MAP: the levels are missions built from the rooms of that map.
int mission_source = 0;
// --mission seed (-1): the source map that the game draws from each seed.
int source_of(std::uint32_t seed) { return mission_source < 0 ? gen::no_limit_source(seed) : mission_source; }
// --review DIR [--views N]: random views of the missions and of the original
// maps, for a visual review (no checks).
std::filesystem::path review_dir, compare_dir;
int review_views = 6;
// --bot: a bot plays each mission to its end instead of the checks (milestone 7).
bool bot_mode = false;
bool duel_mode = false;

#define CHECK(cond)                                                                  \
    do {                                                                             \
        if (!(cond)) {                                                               \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
            ++failures;                                                              \
        }                                                                            \
    } while (0)

constexpr std::uint32_t kFrameUs = 1'000'000 / 60;
constexpr std::uint16_t kDoorShapes[] = {0x0A9, 0x046};

bool is_door(std::uint16_t shape) { return shape == kDoorShapes[0] || shape == kDoorShapes[1]; }
// The same doors open (MDOOR_N 0x0A9 opens as 0x0D0, MDOOR_E 0x046 as 0x107).
bool is_open_door(std::uint16_t shape) { return shape == 0x0D0 || shape == 0x107; }

std::filesystem::path data_dir;
const dtable::NpcTypes& npc_types() {
    static const dtable::NpcTypes types = dtable::NpcTypes::load(data_dir / "STATIC/DTABLE.FLX");
    return types;
}

void check_biomes(const gen::GameData& game) {
    std::printf("%zu biomes\n", game.biomes.size());
    CHECK(game.biomes.size() >= 4);
    for (const gen::Biome& b : game.biomes) {
        std::printf("  %s, %d globs\n", b.name().c_str(), b.globs);
        CHECK(b.floor.valid() && !b.floor_variants.empty());
        CHECK(game.shapes[b.floor.shape].footpad_x == 16 && !game.scripted[b.floor.shape]);
        for (int side = 0; side < 2; ++side) {
            for (int axis = 0; axis < 2; ++axis) {
                for (int units : {1, 5, 7, 23, 30, 46}) CHECK(b.can_build(side, axis, units));
            }
        }
    }
}

// Positions reached from the player's by walking moves of 16 units. A lift
// joins its two ends: standing on its platform at the bottom leads to the
// upper floor in front of it, and that spot back to the bottom (the ride
// itself is checked on its own, check_lift).
std::set<std::tuple<std::int32_t, std::int32_t, std::int32_t>> walk_area(World& w,
                                                                          const std::vector<gen::Lift>& lifts = {}) {
    const Item* p = w.get(1);
    w.set_fast_area(FastArea::around(p->x, p->y, 200, 200));
    std::set<std::tuple<std::int32_t, std::int32_t, std::int32_t>> seen{{p->x, p->y, p->z}};
    std::deque<World::Point> queue{{p->x, p->y, p->z}};
    auto visit = [&](const World::Point& at) {
        if (seen.insert({at.x, at.y, at.z}).second) queue.push_back(at);
    };
    std::vector<bool> up(lifts.size()), down(lifts.size());
    const int dirs[4][2] = {{16, 0}, {-16, 0}, {0, 16}, {0, -16}};
    while (!queue.empty() && seen.size() < 400000) {
        const World::Point at = queue.front();
        queue.pop_front();
        for (std::size_t k = 0; k < lifts.size(); ++k) {
            const gen::Lift& l = lifts[k];
            const bool on_platform = at.x - 47 >= l.x0 && at.x < l.x1 && at.y - 47 >= l.y0 && at.y < l.y1 &&
                                     at.z == l.platform.z + 8;
            if (on_platform && !up[k]) up[k] = true, visit({l.top.x, l.top.y, l.top.z});
            const bool at_top = std::abs(at.x - l.top.x) <= 16 && std::abs(at.y - l.top.y) <= 16 && at.z == l.top.z;
            if (at_top && !down[k]) down[k] = true, visit({l.bottom.x, l.bottom.y, l.bottom.z});
        }
        for (const auto& d : dirs) {
            const World::Point to{at.x + d[0], at.y + d[1], at.z};
            const SweepResult r = try_move(w, 1, at, to, kSweepSupportOnly | kSweepStepUp);
            if (!r.ok || r.end.x != to.x || r.end.y != to.y) continue;
            visit(r.end);
        }
    }
    return seen;
}

bool reached_in(const std::set<std::tuple<std::int32_t, std::int32_t, std::int32_t>>& seen, std::int32_t x0,
                std::int32_t y0, std::int32_t x1, std::int32_t y1) {
    for (const auto& [x, y, z] : seen) {
        // The player's box (48 units) entirely inside.
        if (x - 47 >= x0 && x < x1 && y - 47 >= y0 && y < y1) return true;
    }
    return false;
}

void run_frames(Game& game, int frames) {
    for (int f = 0; f < frames; ++f) game.update(kFrameUs);
}

// Walks the player (the arrow key held) towards (dx, dy) until `done` or
// `frames` frames. Directions: 0 north (-y), 4 east (+x), 8 south, 12 west.
template <typename Done>
bool walk_until(Game& game, std::int32_t dx, std::int32_t dy, int frames, Done done) {
    World& w = game.world();
    const int dir = std::abs(dx) > std::abs(dy) ? (dx > 0 ? 4 : 12) : (dy > 0 ? 8 : 0);
    if (auto r = w.npc_record(1); !r.empty()) r[npc::kDirection] = static_cast<std::uint8_t>(dir);
    game.key(0x48, true, true, 0);
    bool ok = false;
    for (int f = 0; f < frames && !(ok = done()); ++f) game.update(kFrameUs);
    game.key(0x48, true, false, 0);
    return ok;
}

// A lift ridden as the player does: from the bottom, onto the platform (its
// pad sends it up), off it onto the upper floor; each call box sends it
// down and then up (a box acts in both its states).
void check_lift(Game& game, const gen::Lift& lift, std::uint32_t seed) {
    World& w = game.world();
    ObjId platform = 0, pad = 0, below = 0, above = 0;
    w.for_each([&](const Item& i) {
        if (i.parent != 0 || (i.quality & 0xFF) != lift.number) return;
        if (i.shape == 0x12F) platform = i.id;
        if (i.shape == 0x4CD) pad = i.id;
        if (i.shape == lift.box_shape && i.z == lift.bottom_box.z) below = i.id;
        if (i.shape == lift.box_shape && i.z == lift.top_box.z) above = i.id;
    });
    CHECK(platform && pad && below && above);
    if (!platform || !pad || !below || !above) return;
    auto wait_platform = [&](int z) {
        for (int f = 0; f < 900 && w.get(platform)->z != z; ++f) game.update(kFrameUs);
        run_frames(game, 10);
        return w.get(platform)->z == z;
    };
    w.teleport(1, lift.bottom.x, lift.bottom.y, lift.bottom.z, w.current_map());
    run_frames(game, 30);
    const std::int32_t dx = lift.top.x - lift.bottom.x, dy = lift.top.y - lift.bottom.y;
    // Onto the platform, until the player stands completely on it.
    const bool on = walk_until(game, dx, dy, 240, [&] {
        const Item& p = *w.get(1);
        return p.x - 47 >= lift.x0 + 8 && p.x < lift.x1 - 8 && p.y - 47 >= lift.y0 + 8 && p.y < lift.y1 - 8;
    });
    const bool rose = wait_platform(88);
    std::printf("  lift %u: on the platform %d, platform z %d, player z %d\n", lift.number, on,
                w.get(platform)->z, w.get(1)->z);
    CHECK(on && rose && w.get(1)->z == 96 && !w.is_dead(1));
    // Off the platform, onto the upper floor in front of it.
    const bool off = walk_until(game, dx, dy, 240, [&] {
        const Item& q = *w.get(1);
        return std::abs(q.x - lift.top.x) <= 8 && std::abs(q.y - lift.top.y) <= 8;
    });
    run_frames(game, 30);
    std::printf("  lift %u: off at the top %d, player (%d, %d, %d), dead %d\n", lift.number, off, w.get(1)->x,
                w.get(1)->y, w.get(1)->z, w.is_dead(1));
    CHECK(off && w.get(1)->z == 96 && !w.is_dead(1));
    // The call boxes.
    use_item(w, above);
    const bool down = wait_platform(1);
    use_item(w, above);
    const bool up_again = wait_platform(88);
    use_item(w, below);
    const bool down_again = wait_platform(1);
    use_item(w, below);
    const bool up_last = wait_platform(88);
    std::printf("  lift %u: call box above: down %d, up %d; below: down %d, up %d\n", lift.number, down, up_again,
                down_again, up_last);
    CHECK(down && up_again && down_again && up_last);
    if (!(on && rose && off && down && up_again && down_again && up_last)) {
        std::fprintf(stderr, "seed %u: lift %u fails\n", seed, lift.number);
    }
}

// --bot: a bot that plays the mission to its end (milestone 7), as a
// player without a fight would: on the level without its guards and wall
// guns (the `calm` folder), it walks (the arrow key held, the player
// turned towards where it goes) from the start to each key in the order the
// solver opens the locks, picks up the card, uses the panel, switch,
// monitor (reading the code on its screen) and keypad, turns each valve of
// steam it can reach, switches off a ringing alarm at its box, and walks
// onto the exit pad, which must take it to the next level. It plans on the
// generator's own walking grid (`gen::walk_grid`: the player's box, 4 x 4
// cells, on walkable cells or doors), keeping off mines and jets of steam
// not shut yet, and a locked barrier until opened; it uses only what lies
// within its reach. Each run of cells in one direction is walked in one
// go; where the engine stops it, it plans again from where it stands.
bool play_bot(const std::filesystem::path& data, const gen::GameData& game_data, const std::filesystem::path& calm,
              const gen::GeneratedLevel& generated, const gen::GeneratedLevel& next, std::uint32_t seed) {
    const gen::Result& level = generated.result;
    Game game(data, test_saves(data), calm);
    game.set_start(generated.map, 0x1E);
    game.new_game(1);
    run_frames(game, 120);
    World& w = game.world();
    auto gave_up = [&](int line) {
        std::fprintf(stderr, "seed %u, bot: gave up (generator_data_tests.cpp:%d)\n", seed, line);
        return false;
    };
    if (w.current_map() != generated.map || !w.get(1)) {
        std::fprintf(stderr, "seed %u, bot: the game does not start on the level\n", seed);
        return false;
    }
    gen::WalkGrid grid = gen::walk_grid(level.level.items, game_data, 0);
    const int W = grid.W, H = grid.H;
    // Conveyors are no way (check_walkable's).
    for (const LevelItem& i : level.level.items) {
        if (i.shape >= game_data.class_names.size() || game_data.class_names[i.shape].rfind("ROLL", 0) != 0) continue;
        const ShapeInfo& s = game_data.shapes[i.shape];
        const bool turned = i.flags & 0x20;
        const int fx = std::max(1, int{turned ? s.footpad_y : s.footpad_x}), fy = std::max(1, int{turned ? s.footpad_x : s.footpad_y});
        for (int r = std::max(0, i.y / 16 - fy + 1); r <= i.y / 16 && r < H; ++r) {
            for (int c = std::max(0, i.x / 16 - fx + 1); c <= i.x / 16 && c < W; ++c) grid.walk[static_cast<std::size_t>(r * W + c)] = 0;
        }
    }
    // A lock's barrier (a door, an energy wall, solid) is a way through
    // once open (check_walkable's).
    for (const gen::Lock& lock : level.locks) {
        if (lock.barrier_shape >= game_data.shapes.size()) continue;
        const ShapeInfo& s = game_data.shapes[lock.barrier_shape];
        const int c1 = lock.barrier.x / 16, r1 = lock.barrier.y / 16;
        for (int r = std::max(0, r1 - std::max(1, int{s.footpad_y}) + 1); r <= r1 && r < H; ++r) {
            for (int c = std::max(0, c1 - std::max(1, int{s.footpad_x}) + 1); c <= c1 && c < W; ++c) {
                grid.door[static_cast<std::size_t>(r * W + c)] = 1;
            }
        }
    }
    std::vector<std::uint8_t> blocked(grid.walk.size());
    auto mark = [&](std::int32_t x0, std::int32_t y0, std::int32_t x1, std::int32_t y1, std::uint8_t v) {
        for (int r = std::max(0, y0 / 16); r <= std::min(H - 1, y1 / 16); ++r) {
            for (int c = std::max(0, x0 / 16); c <= std::min(W - 1, x1 / 16); ++c) blocked[static_cast<std::size_t>(r * W + c)] = v;
        }
    };
    // Mines (2 x 2 cells) with a cell round them; jets of steam, 3 cells
    // round, until their valve is turned; each lock's barrier until open.
    std::vector<bool> turned(level.steams.size()), opened(level.locks.size());
    // Doors that stayed shut in front of it (a room's own door, kept from
    // its map, that its scripts lock): left out of the way.
    std::set<std::size_t> shut_doors;
    // Fixed things that stopped the player (their footprints, x0 y0 x1 y1),
    // out of the plan (the grid may count them walkable).
    std::vector<std::array<int, 4>> obstacles;
    std::set<ObjId> obstacle_ids;
    std::map<std::size_t, int> door_stops;
    // The cells of the joints' automatic doors (never left out).
    std::set<std::size_t> joint_doors;
    {
        std::set<int> links;
        for (const gen::Link& l : level.links) {
            if (l.door_a) links.insert(l.door_a);
            if (l.door_b) links.insert(l.door_b);
        }
        for (const LevelItem& i : level.level.items) {
            if (!is_door(i.shape) || !links.count(i.quality & 0xFF) || i.shape >= game_data.shapes.size()) continue;
            const ShapeInfo& sh = game_data.shapes[i.shape];
            for (int r = i.y / 16 - std::max(1, int{sh.footpad_y}) - 1; r <= i.y / 16 + 1; ++r) {
                for (int c = i.x / 16 - std::max(1, int{sh.footpad_x}) - 1; c <= i.x / 16 + 1; ++c) {
                    if (r >= 0 && c >= 0 && r < H && c < W) joint_doors.insert(static_cast<std::size_t>(r * W + c));
                }
            }
        }
    }
    auto rebuild = [&] {
        std::fill(blocked.begin(), blocked.end(), std::uint8_t{0});
        for (const std::size_t c : shut_doors) blocked[c] = 4;
        for (const auto& o : obstacles) mark(o[0], o[1], o[2], o[3], 5);
        for (const gen::Spot& m : level.mines) mark(m.x - 48, m.y - 48, m.x + 16, m.y + 16, 1);
        for (std::size_t k = 0; k < level.locks.size(); ++k) {
            const gen::Lock& lock = level.locks[k];
            if (opened[k] || lock.barrier_shape >= game_data.shapes.size()) continue;
            const ShapeInfo& s = game_data.shapes[lock.barrier_shape];
            mark(lock.barrier.x - std::max(1, int{s.footpad_x}) * 16 + 1,
                 lock.barrier.y - std::max(1, int{s.footpad_y}) * 16 + 1, lock.barrier.x, lock.barrier.y, 2);
        }
        for (std::size_t k = 0; k < level.steams.size(); ++k) {
            const gen::Steam& st = level.steams[k];
            if (!turned[k]) mark(st.jet.x - 80, st.jet.y - 80, st.jet.x + 48, st.jet.y + 48, 3);
        }
    };
    rebuild();
    // The cells where the player's box stands (check_walkable's margin).
    auto open = [&](int row, int col) {
        if (row < 1 || col < 1 || row >= H - 2 || col >= W - 2) return false;
        for (int dr = -1; dr <= 2; ++dr) {
            for (int dc = -1; dc <= 2; ++dc) {
                const std::size_t k = static_cast<std::size_t>((row + dr) * W + col + dc);
                if ((!grid.walk[k] && !grid.door[k]) || blocked[k]) return false;
            }
        }
        return true;
    };
    // A cell's player position (far corner), and back.
    auto at_cell = [](int row, int col) { return std::pair{col * 16 + 8 + 24, row * 16 + 8 + 24}; };
    auto here = [&]() -> std::pair<int, int> {
        const Item* p = w.get(1);
        const int row = (p->y - 24) / 16, col = (p->x - 24) / 16;
        for (int d = 0; d <= 8; ++d) {
            for (int dr = -d; dr <= d; ++dr) {
                for (int dc = -d; dc <= d; ++dc) {
                    if (open(row + dr, col + dc)) return {row + dr, col + dc};
                }
            }
        }
        return {row, col};
    };
    // The shortest walk (8 ways, a diagonal step with both its sides open)
    // to a cell whose player position is within `range` of `to`, kept off
    // the walls where it can (a step on a cell with less room round it, 5 x
    // 5 cells, costs 4: the engine's walls stop a box that the grid lets
    // by, at a door's frame).
    // Force floors (`FFFLOOR*`, striking in turn: the shock throws the
    // player back), kept off where the way can (seed 10 in version 34: a
    // checker of them before the key room's door, which a player threads).
    std::vector<std::uint8_t> force(grid.walk.size());
    for (const LevelItem& i : level.level.items) {
        if (i.shape >= game_data.class_names.size() || game_data.class_names[i.shape].rfind("FFFLOOR", 0) != 0) continue;
        const ShapeInfo& s = game_data.shapes[i.shape];
        const bool turned = i.flags & 0x20;
        const int fx = std::max(1, int{turned ? s.footpad_y : s.footpad_x}), fy = std::max(1, int{turned ? s.footpad_x : s.footpad_y});
        for (int r = std::max(0, i.y / 16 - fy + 1); r <= i.y / 16 && r < H; ++r) {
            for (int c = std::max(0, i.x / 16 - fx + 1); c <= i.x / 16 && c < W; ++c) force[static_cast<std::size_t>(r * W + c)] = 1;
        }
    }
    auto forced = [&](int row, int col) {
        for (int dr = -1; dr <= 2; ++dr) {
            for (int dc = -1; dc <= 2; ++dc) {
                const int r = row + dr, c = col + dc;
                if (r >= 0 && c >= 0 && r < H && c < W && force[static_cast<std::size_t>(r * W + c)]) return true;
            }
        }
        return false;
    };
    auto roomy = [&](int row, int col) {
        if (row < 2 || col < 2 || row >= H - 3 || col >= W - 3) return false;
        for (int dr = -2; dr <= 3; ++dr) {
            for (int dc = -2; dc <= 3; ++dc) {
                const std::size_t k = static_cast<std::size_t>((row + dr) * W + col + dc);
                if ((!grid.walk[k] && !grid.door[k]) || blocked[k]) return false;
            }
        }
        return true;
    };
    auto plan = [&](const gen::Spot& to, std::int32_t range, bool keep_off_force = true) {
        std::vector<int> from(grid.walk.size(), -2), cost(grid.walk.size(), 1 << 30);
        const auto [sr, sc] = here();
        std::vector<int> path;
        if (sr < 0 || sc < 0 || sr >= H || sc >= W) return path;
        using Entry = std::pair<int, int>;  // cost, cell
        std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> queue;
        queue.push({0, sr * W + sc});
        from[static_cast<std::size_t>(sr * W + sc)] = -1;
        cost[static_cast<std::size_t>(sr * W + sc)] = 0;
        int goal = -1;
        while (!queue.empty()) {
            const auto [c0, at] = queue.top();
            queue.pop();
            if (c0 > cost[static_cast<std::size_t>(at)]) continue;
            const auto [px, py] = at_cell(at / W, at % W);
            if (std::abs(px - to.x) <= range && std::abs(py - to.y) <= range) {
                goal = at;
                break;
            }
            for (int dr = -1; dr <= 1; ++dr) {
                for (int dc = -1; dc <= 1; ++dc) {
                    if (!dr && !dc) continue;
                    const int r = at / W + dr, c = at % W + dc;
                    if (!open(r, c)) continue;
                    if (dr && dc && (!open(at / W + dr, at % W) || !open(at / W, at % W + dc))) continue;
                    const int step = (dr && dc ? 14 : 10) * (roomy(r, c) ? 1 : 4) * (keep_off_force && forced(r, c) ? 20 : 1);
                    const std::size_t k = static_cast<std::size_t>(r * W + c);
                    if (c0 + step >= cost[k]) continue;
                    cost[k] = c0 + step;
                    from[k] = at;
                    queue.push({c0 + step, r * W + c});
                }
            }
        }
        for (int at = goal; at >= 0; at = from[static_cast<std::size_t>(at)]) path.push_back(at);
        std::reverse(path.begin(), path.end());
        if (goal < 0) path.clear();
        return path;
    };
    int frames = 0;
    auto step_frames = [&](int n) {
        run_frames(game, n);
        frames += n;
    };
    // Walks there, steering as it goes: towards the farthest cell of the
    // planned way within 112 units that it sees in a straight line (the
    // player turned among 8 directions); planned again every second, or
    // where the engine stops it. A step of the walk is 50 to 90 units: a
    // run of one cell overshoots, so it never aims closer than it must.
    // False when no way is found or the engine keeps it from getting there;
    // `teleported` once the player is moved (the exit).
    bool teleported = false;
    auto in_range = [&](const gen::Spot& to, std::int32_t range) {
        const Item* p = w.get(1);
        return std::abs(p->x - to.x) <= range && std::abs(p->y - to.y) <= range;
    };
    auto sees = [&](std::int32_t x0, std::int32_t y0, std::int32_t x1, std::int32_t y1) {
        // (From 16 units on: the player can stand where the grid's margin
        // says no.)
        const int n = static_cast<int>(std::max(std::abs(x1 - x0), std::abs(y1 - y0)) / 8) + 1;
        for (int i = 0; i <= n; ++i) {
            const std::int32_t x = x0 + (x1 - x0) * i / n, y = y0 + (y1 - y0) * i / n;
            if (std::max(std::abs(x - x0), std::abs(y - y0)) < 16) continue;
            if (!open((y - 24) / 16, (x - 24) / 16)) return false;
        }
        return true;
    };
    std::function<bool()> alarm;            // switches a ringing alarm off (below)
    std::function<void()> shoot_cameras;    // the cameras near the player, shot (below)
    std::map<std::size_t, std::string> codes;  // the keypad doors' codes, as read
    std::function<void(ObjId, const std::string&)> type_code;
    bool in_alarm = false;
    auto find = [&](std::uint16_t shape, const gen::Spot& at) {
        ObjId id = 0;
        w.for_each([&](const Item& i) {
            if (!id && i.parent == 0 && i.shape == shape && i.x == at.x && i.y == at.y) id = i.id;
        });
        return id;
    };
    auto go = [&](const gen::Spot& to, std::int32_t range, const char* what) {
        const int map = w.current_map();
        int escapes = 0;  // the turns tried where the engine stopped it
        int backs = 0;    // the steps back from a shut door
        int door_backs = 0;  // the steps back from before a door, stopped there
        int shorts = 0;      // the straight steps where an aslant walk would not start
        int reopens = 0;     // the doors opened again on the way
        // Given up after 20 tries that bring it no nearer.
        std::int64_t nearest_yet = -1;
        int no_nearer = 0;
        for (int tries = 0; tries < 400; ++tries) {
            if (in_range(to, range)) return true;
            {
                // (Counted before the test: the last walk may have brought
                // it nearer, seed 29 through a card door opened again.)
                const Item* p = w.get(1);
                const std::int64_t d = std::int64_t{p->x - to.x} * (p->x - to.x) + std::int64_t{p->y - to.y} * (p->y - to.y);
                if (nearest_yet < 0 || d + 16 * 16 < nearest_yet) nearest_yet = d, no_nearer = 0;
                else ++no_nearer;
                if (no_nearer >= 20) break;
            }
            // Across the force floor when no way keeps off it.
            std::vector<int> path = plan(to, range);
            if (path.empty()) path = plan(to, range, false);
            if (path.empty()) {
                std::fprintf(stderr, "seed %u, bot: no way to %s (%d, %d) from (%d, %d)\n", seed, what, to.x, to.y,
                             w.get(1)->x, w.get(1)->y);
                if (std::getenv("BOT_TRACE")) {
                    // The grid from the player to the goal: '#' not
                    // walkable, 'd' a door, 'x' out of the plan, 'o' where
                    // the player's box fits, '.' walkable, '@' here, '*'
                    // the goal.
                    const auto [hr, hc] = here();
                    const int tr = to.y / 16, tc = to.x / 16;
                    for (int r = std::min(hr, tr) - 12; r <= std::max(hr, tr) + 12; ++r) {
                        std::string line;
                        for (int c = std::min(hc, tc) - 12; c <= std::max(hc, tc) + 12; ++c) {
                            if (r < 0 || c < 0 || r >= H || c >= W) { line += ' '; continue; }
                            const std::size_t k = static_cast<std::size_t>(r * W + c);
                            line += r == hr && c == hc ? '@' : r == tr && c == tc ? '*' : blocked[k] ? 'x' : open(r, c) ? 'o' : grid.door[k] ? 'd' : grid.walk[k] ? '.' : '#';
                        }
                        std::fprintf(stderr, "    %s\n", line.c_str());
                    }
                }
                return false;
            }
            const Item* p = w.get(1);
            const std::int32_t sx = p->x, sy = p->y;
            std::int32_t lx = p->x, ly = p->y;
            int still = 0, dir = -1;
            bool walking = false, there = false;
            std::size_t nearest = 0;
            // A force floor's shock holds the player some 25 frames, then he
            // walks on, the key still held: not a stop (seed 3 of version
            // 36, a checker of it before a door).
            int last_hp = w.npc_hp(1);
            for (int f = 0; f < 60; ++f) {
                // The cell of the way nearest the player, looked for a little
                // past the last one (the way can come back by the other side
                // of a wall), then the farthest one past it within 112 units
                // in sight.
                std::int64_t best = -1;
                const std::size_t from_index = nearest;
                for (std::size_t i = from_index; i < std::min(path.size(), from_index + 12); ++i) {
                    const auto [cx, cy] = at_cell(path[i] / W, path[i] % W);
                    const std::int64_t d = std::int64_t{cx - p->x} * (cx - p->x) + std::int64_t{cy - p->y} * (cy - p->y);
                    if (best < 0 || d < best) best = d, nearest = i;
                }
                std::size_t aim = nearest;
                for (std::size_t i = nearest + 1; i < path.size(); ++i) {
                    const auto [cx, cy] = at_cell(path[i] / W, path[i] % W);
                    if (std::max(std::abs(cx - p->x), std::abs(cy - p->y)) > 112) break;
                    if (sees(p->x, p->y, cx, cy)) aim = i;
                }
                aim = std::max(aim, std::min(nearest + 2, path.size() - 1));
                const auto [ax, ay] = at_cell(path[aim] / W, path[aim] % W);
                if (aim + 1 == path.size() && std::abs(ax - p->x) < 24 && std::abs(ay - p->y) < 24) {
                    there = true;  // at the end of the way: as near as a step lets it
                    break;
                }
                // 0 north (-y), 4 east (+x): the angle from north, clockwise.
                const double angle = std::atan2(double(ax - p->x), double(p->y - ay));
                const int want = (static_cast<int>(std::lround(angle / (2 * 3.14159265358979) * 8)) % 8 + 8) % 8 * 2;
                if (want != dir) {
                    if (std::getenv("BOT_TRACE")) std::printf("      aim (%d, %d) from (%d, %d): direction %d\n", ax, ay, p->x, p->y, want);
                    if (auto r = w.npc_record(1); !r.empty()) r[npc::kDirection] = static_cast<std::uint8_t>(want);
                    dir = want;
                }
                if (!walking) game.key(0x48, true, true, 0), walking = true;
                step_frames(1);
                if (w.current_map() != map || std::abs(p->x - lx) > 128 || std::abs(p->y - ly) > 128) {
                    teleported = true;
                    game.key(0x48, true, false, 0);
                    return true;
                }
                if (in_range(to, range)) break;
                still = p->x == lx && p->y == ly ? still + 1 : 0;
                if (w.npc_hp(1) < last_hp) still = -20, f = std::min(f, 30);
                last_hp = w.npc_hp(1);
                lx = p->x, ly = p->y;
                if (still > 20 && std::getenv("BOT_TRACE")) {
                    std::printf("      stopped at (%d, %d); near the aim (%d, %d):", p->x, p->y, ax, ay);
                    w.for_each([&](const Item& i) {
                        if (i.parent == 0 && std::abs(i.x - ax) < 64 && std::abs(i.y - ay) < 64 && i.z < 80) {
                            std::printf(" 0x%03X f%u (%d, %d, %d)", i.shape, i.frame, i.x, i.y, i.z);
                        }
                    });
                    const World::Point from_at{p->x, p->y, p->z};
                    const World::Point to_at{p->x + (ax - p->x) / 2, p->y + (ay - p->y) / 2, p->z};
                    const SweepResult sweep = try_move(w, 1, from_at, to_at, kSweepSupportOnly | kSweepStepUp);
                    const Item* blocker = w.get(sweep.blocker);
                    w.for_each([&](const Item& i) {
                        if (i.parent == 0 && i.id != 1 && std::abs(i.x - p->x) < 64 && std::abs(i.y - p->y) < 64 && i.z < 40) {
                            std::printf(" [under 0x%03X f%u (%d, %d, %d)]", i.shape, i.frame, i.x, i.y, i.z);
                        }                    });
                    {
                        const auto rec = w.npc_record(1);
                        std::printf(" stasis %d hp %u anim %u dir %u screen %d", int(w.state.avatar_in_stasis), w.npc_hp(1), rec.empty() ? 0u : unsigned(rec[npc::kLastAnim]),
                                    rec.empty() ? 0u : unsigned(rec[npc::kDirection]), game.screen() ? 1 : 0);
                    }
                    std::printf("; alert %d; blocker %u shape 0x%03X at (%d, %d, %d) npc %d\n", int(w.state.alert_active), sweep.blocker, blocker ? blocker->shape : 0,
                                blocker ? blocker->x : 0, blocker ? blocker->y : 0, blocker ? blocker->z : 0,
                                blocker ? int(is_npc_id(sweep.blocker)) : -1);
                }
                if (still > 20 && w.state.alert_active && alarm && !in_alarm) {
                    // An alarm rang on the way (a camera saw the player):
                    // the card doors keep shut until it is switched off.
                    game.key(0x48, true, false, 0);
                    walking = false;
                    in_alarm = true;
                    shoot_cameras();
                    const bool off = alarm();
                    in_alarm = false;
                    if (!off) return false;
                    lx = p->x, ly = p->y;  // (not a teleporter)
                    break;
                }
                if (still > 20) {
                    // A door opened before has shut again: the card through
                    // its reader, the code on its keypad, again.
                    // First, before the steps back from a door (seed 29: the
                    // alarm switched off, the card door shut again), and the
                    // walk then counted as new.
                    bool again = false;
                    for (std::size_t k = 0; k < level.locks.size() && reopens < 3; ++k) {
                        const gen::Lock& lock = level.locks[k];
                        if (!opened[k] || (lock.kind != gen::LockKind::kCardDoor && lock.kind != gen::LockKind::kKeypadDoor)) continue;
                        if (std::abs(lock.barrier.x - p->x) > 160 || std::abs(lock.barrier.y - p->y) > 160) continue;
                        const ObjId reader = find(lock.reader_shape, lock.reader);
                        if (!reader) continue;
                        game.key(0x48, true, false, 0);
                        walking = false;
                        if (lock.kind == gen::LockKind::kCardDoor) use_item(w, reader);
                        else if (type_code) type_code(reader, codes[k]);
                        step_frames(60);
                        std::printf("  bot: %s %u opened again\n", gen::lock_name(lock.kind), lock.number);
                        again = true;
                    }
                    if (again) {
                        ++reopens;
                        nearest_yet = -1;
                        lx = p->x, ly = p->y;
                        break;
                    }
                }
                if (still > 20) {
                    // Stopped by a fixed thing on the floor: its footprint
                    // out of the plan (seed 25, a conveyor's corner taken
                    // aslant; a lintel overhead does not count).
                    const World::Point from_at{p->x, p->y, p->z};
                    const World::Point to_at{p->x + (ax - p->x) / 2, p->y + (ay - p->y) / 2, p->z};
                    const SweepResult sweep = try_move(w, 1, from_at, to_at, kSweepSupportOnly | kSweepStepUp);
                    const Item* b = w.get(sweep.blocker);
                    if (b && b->id != 1 && b->z <= p->z + 40 && !is_npc_id(sweep.blocker) && !is_door(b->shape) && b->shape < game_data.shapes.size() &&
                        !obstacle_ids.count(sweep.blocker)) {
                        const ShapeInfo& bs = game_data.shapes[b->shape];
                        int axis = 0, length = 0;
                        if (!gen::wall_kind(bs, axis, length) && bs.footpad_x && bs.footpad_y) {
                            const bool flip = (b->flags & 0x20) != 0;
                            const int fx = (flip ? bs.footpad_y : bs.footpad_x) * 16, fy = (flip ? bs.footpad_x : bs.footpad_y) * 16;
                            obstacle_ids.insert(sweep.blocker);
                            obstacles.push_back({b->x - fx + 1, b->y - fy + 1, b->x, b->y});
                            std::printf("  bot: stopped by 0x%03X at (%d, %d), round it\n", b->shape, b->x, b->y);
                            rebuild();
                            game.key(0x48, true, false, 0);
                            walking = false;
                            break;
                        }
                    }
                }
                if (still > 20) {
                    // Stopped by a shut door: the door's egg opens it as the
                    // player comes into its area, not while he stays in it
                    // (the door shut again): a few steps back, then on.
                    const World::Point from_at{p->x, p->y, p->z};
                    const World::Point to_at{p->x + (ax - p->x) / 2, p->y + (ay - p->y) / 2, p->z};
                    const SweepResult sweep = try_move(w, 1, from_at, to_at, kSweepSupportOnly | kSweepStepUp);
                    const Item* blocker = w.get(sweep.blocker);
                    // Not started at all (the walk's first step, 50 to 90
                    // units, would meet what stands ahead: a conveyor's
                    // rollers, seeds 5 and 39): a few steps back too.
                    const bool unstarted = p->x == sx && p->y == sy;
                    // The way clear but the walk's first step, aslant, too
                    // long for it (seed 25, between a conveyor and a barrel):
                    // one of its two straight parts first, as a player does.
                    if (unstarted && !blocker && dir % 4 == 2 && shorts < 8) {
                        const int side = (shorts % 2 ? dir + 2 : dir + 14) % 16;
                        ++shorts;
                        game.key(0x48, true, false, 0);
                        walking = false;
                        if (auto r = w.npc_record(1); !r.empty()) r[npc::kDirection] = static_cast<std::uint8_t>(side);
                        step_frames(4);
                        game.key(0x48, true, true, 0);
                        step_frames(20);
                        game.key(0x48, true, false, 0);
                        step_frames(10);
                        if (std::getenv("BOT_TRACE")) std::printf("      straight part %d: (%d, %d) to (%d, %d)\n", side, sx, sy, p->x, p->y);
                        lx = p->x, ly = p->y;
                        break;
                    }
                    if (((blocker && is_door(blocker->shape)) || unstarted) && backs < 6) {
                        ++backs;
                        if (auto r = w.npc_record(1); !r.empty()) r[npc::kDirection] = static_cast<std::uint8_t>((dir + 8) % 16);
                        step_frames(45);
                        game.key(0x48, true, false, 0);
                        walking = false;
                        step_frames(10);
                        lx = p->x, ly = p->y;
                        break;
                    }
                }
                if (still > 20) {
                    // A door that does not open in front of it (twice):
                    // its cells out of the plan. (Not a lock's barrier.)
                    bool door_left = false;
                    for (int r = (ay - 24) / 16 - 3; r <= (ay - 24) / 16 + 4; ++r) {
                        for (int c = (ax - 24) / 16 - 3; c <= (ax - 24) / 16 + 4; ++c) {
                            if (r < 0 || c < 0 || r >= H || c >= W) continue;
                            const std::size_t cell = static_cast<std::size_t>(r * W + c);
                            if (!grid.door[cell] || blocked[cell] == 2 || joint_doors.count(cell)) continue;
                            bool barrier = false;
                            for (const gen::Lock& lock : level.locks) {
                                barrier = barrier || (std::abs(lock.barrier.x - (c * 16 + 8)) < 128 && std::abs(lock.barrier.y - (r * 16 + 8)) < 128);
                            }
                            if (barrier) continue;
                            if (++door_stops[cell] >= 2) shut_doors.insert(cell), door_left = true;
                        }
                    }
                    // Elsewhere, stopped 3 times at the same place (the grid
                    // lets by where the engine's walls do not): that place
                    // out of the plan too.
                    if (!door_left) {
                        const std::size_t here_cell = static_cast<std::size_t>(((ay - 24) / 16) * W + (ax - 24) / 16);
                        // Not before a door (a joint's is the only way on):
                        // a few steps back, its egg opens it again as the
                        // player comes in (seed 16, on a force floor).
                        bool before_door = false;
                        for (int r = (ay - 24) / 16 - 3; r <= (ay - 24) / 16 + 3 && !before_door; ++r) {
                            for (int c = (ax - 24) / 16 - 3; c <= (ax - 24) / 16 + 3 && !before_door; ++c) {
                                before_door = r >= 0 && c >= 0 && r < H && c < W && grid.door[static_cast<std::size_t>(r * W + c)];
                            }
                        }
                        if (before_door && door_backs < 6) {
                            ++door_backs;
                            if (auto r = w.npc_record(1); !r.empty()) r[npc::kDirection] = static_cast<std::uint8_t>((dir + 8) % 16);
                            step_frames(45);
                            game.key(0x48, true, false, 0);
                            walking = false;
                            step_frames(10);
                            lx = p->x, ly = p->y;
                            break;
                        }
                        if (++door_stops[here_cell] >= 3) {
                            // (That cell only: the way moves over by a cell,
                            // within a doorway.)
                            shut_doors.insert(here_cell);
                            std::printf("  bot: stopped 3 times by (%d, %d), another way\n", ax, ay);
                            rebuild();
                            game.key(0x48, true, false, 0);
                            walking = false;
                            break;
                        }
                    }
                    if (door_left) {
                        std::printf("  bot: a door at (%d, %d) stays shut, another way\n", ax, ay);
                        rebuild();
                        game.key(0x48, true, false, 0);
                        walking = false;
                        break;
                    }
                }
                if (still > 20) {
                    // Stopped (the frame of a door taken aslant, a corner):
                    // a few steps turned 45 degrees one way or the other,
                    // then 90, then back on its way.
                    constexpr int kTurns[4] = {-2, 2, -4, 4};
                    const int turn = kTurns[escapes++ % 4];
                    if (auto r = w.npc_record(1); !r.empty()) r[npc::kDirection] = static_cast<std::uint8_t>((dir + turn + 16) % 16);
                    step_frames(25);
                    dir = -1;
                    still = 0;
                    lx = p->x, ly = p->y;
                    break;
                }
            }
            game.key(0x48, true, false, 0);
            step_frames(15);
            if (w.current_map() != map || std::abs(p->x - lx) > 128 || std::abs(p->y - ly) > 128) {
                teleported = true;
                return true;
            }
            if (there) return true;
            if (std::getenv("BOT_TRACE")) {
                std::printf("    walked from (%d, %d) to (%d, %d), towards %s (%d, %d)\n", sx, sy, p->x, p->y, what, to.x, to.y);
            }
            if (w.is_dead(1)) {
                std::fprintf(stderr, "seed %u, bot: dead on the way to %s\n", seed, what);
                return false;
            }
        }
        if (in_range(to, range)) return true;
        std::fprintf(stderr, "seed %u, bot: stuck on the way to %s (%d, %d), at (%d, %d)\n", seed, what, to.x, to.y,
                     w.get(1)->x, w.get(1)->y);
        return false;
    };
    auto within = [&](ObjId id, std::int32_t range) {
        const Item* i = w.get(id);
        const Item* p = w.get(1);
        return i && std::abs(i->x - p->x) <= range && std::abs(i->y - p->y) <= range;
    };
    auto close_screens = [&] {
        for (int i = 0; i < 30 && game.screen(); ++i) {
            game.key(0x01, false, true, 0, 0x1B);
            game.key(0x01, false, false, 0, 0x1B);
            step_frames(2);
        }
    };
    // A ringing alarm keeps the card doors shut: switched off at its box.
    auto alarm_off = [&] {
        if (!w.state.alert_active) return true;
        // The nearest box it can walk to.
        ObjId box = 0;
        std::size_t shortest = 0;
        w.for_each([&](const Item& i) {
            if (i.parent != 0 || i.shape != 0x477) return;
            const std::vector<int> way = plan({i.x, i.y, 0}, 112);
            if (!way.empty() && (!box || way.size() < shortest)) box = i.id, shortest = way.size();
        });
        const Item* b = w.get(box);
        if (!b || !go({b->x, b->y, 0}, 112, "the alarm box")) return gave_up(__LINE__);
        use_item(w, box);
        step_frames(60);
        std::printf("  bot: alarm switched off\n");
        shoot_cameras();
        return !w.state.alert_active;
    };
    // The cameras within 1000 units (about a screen), shot to pieces, as a player does (one
    // rings the alarm again at each pass, and the alarm keeps the doors
    // shut: seed 3, the camera of the contact room).
    shoot_cameras = [&] {
        std::vector<ObjId> cameras;
        w.for_each([&](const Item& i) {
            if (i.parent != 0 || i.shape >= game_data.class_names.size()) return;
            const std::string& cls = game_data.class_names[i.shape];
            if (cls.rfind("CAMERA", 0) != 0 || cls == "CAMERA" || i.frame == 9) return;  // (9: in pieces)
            if (std::getenv("BOT_TRACE")) {
                std::printf("      camera %s 0x%03X f%u at (%d, %d, %d), player (%d, %d)\n", cls.c_str(), i.shape, i.frame, i.x, i.y,
                            i.z, w.get(1)->x, w.get(1)->y);
            }
            if (std::abs(i.x - w.get(1)->x) <= 1000 && std::abs(i.y - w.get(1)->y) <= 1000) cameras.push_back(i.id);
        });
        for (const ObjId cam : cameras) {
            for (int hit = 0; hit < 12 && w.get(cam); ++hit) {
                apply_damage(game.kernel(), w, game.animations(), cam, 1, 0, 30, 2);
                step_frames(5);
            }
        }
        if (!cameras.empty()) std::printf("  bot: %zu camera(s) shot\n", cameras.size());
    };
    alarm = alarm_off;
    type_code = [&](ObjId keypad, const std::string& code) {
        use_item(w, keypad);
        step_frames(3);
        for (const char c : code) {
            const auto scancode = static_cast<std::uint8_t>(c == '0' ? 0x0B : 0x02 + (c - '1'));
            game.key(scancode, false, true, 0, static_cast<std::uint8_t>(c));
            game.key(scancode, false, false, 0, static_cast<std::uint8_t>(c));
            step_frames(1);
        }
        game.key(0x1C, false, true, 0, 0x0D);
        game.key(0x1C, false, false, 0, 0x0D);
        step_frames(30);
        for (int i = 0; i < 30 && game.screen(); ++i) {  // (the keypad's window closed)
            game.key(0x01, false, true, 0, 0x1B);
            game.key(0x01, false, false, 0, 0x1B);
            step_frames(2);
        }
    };
    // The valves within reach, turned.
    auto valves = [&] {
        for (std::size_t k = 0; k < level.steams.size(); ++k) {
            const gen::Steam& st = level.steams[k];
            if (turned[k] || plan(st.front, 48).empty()) continue;
            if (!go(st.front, 48, "a valve")) return gave_up(__LINE__);
            const ObjId valve = find(0x030, st.valve);
            if (!valve || !within(valve, 128)) return gave_up(__LINE__);
            use_item(w, valve);
            step_frames(60);
            turned[k] = true;
            rebuild();
            std::printf("  bot: valve of room %d turned\n", st.valve_room);
        }
        return true;
    };
    std::vector<int> order;
    if (!gen::check_solvable(level, &order).empty()) return gave_up(__LINE__);
    for (const int k : order) {
        const gen::Lock& lock = level.locks[static_cast<std::size_t>(k)];
        if (!valves()) return gave_up(__LINE__);
        const char* name = gen::lock_name(lock.kind);
        const ObjId key = find(lock.key_shape, lock.key);
        if (!key) return gave_up(__LINE__);
        if (lock.kind == gen::LockKind::kCardDoor) {
            if (!go(lock.key, 40, "a card")) return gave_up(__LINE__);
            if (!within(key, 80) || !add_item_cru(w, key, false)) return gave_up(__LINE__);
            step_frames(30);
            if (!((w.state.keycards >> lock.number) & 1)) return gave_up(__LINE__);
            if (!alarm_off()) return gave_up(__LINE__);
            if (!go(lock.reader, 96, "a card reader")) return gave_up(__LINE__);
            const ObjId reader = find(lock.reader_shape, lock.reader);
            if (!reader || !within(reader, 128)) return gave_up(__LINE__);
            use_item(w, reader);
        } else if (lock.kind == gen::LockKind::kKeypadDoor) {
            if (!go(lock.front, 48, "a monitor")) return gave_up(__LINE__);
            if (!within(key, 128)) return gave_up(__LINE__);
            use_item(w, key);
            step_frames(3);
            // The code read on the screen: its first number of 3 digits.
            const auto* computer = dynamic_cast<const ComputerGump*>(game.screen());
            std::string code;
            if (computer) {
                const std::string& text = computer->text();
                for (std::size_t i = 0; i + 3 <= text.size() && code.empty(); ++i) {
                    if (std::isdigit(static_cast<unsigned char>(text[i])) && std::isdigit(static_cast<unsigned char>(text[i + 1])) &&
                        std::isdigit(static_cast<unsigned char>(text[i + 2])) &&
                        (i + 3 == text.size() || !std::isdigit(static_cast<unsigned char>(text[i + 3]))) &&
                        (i == 0 || !std::isdigit(static_cast<unsigned char>(text[i - 1])))) {
                        code = text.substr(i, 3);
                    }
                }
            }
            close_screens();
            if (code.empty()) {
                std::fprintf(stderr, "seed %u, bot: no code on the monitor\n", seed);
                return gave_up(__LINE__);
            }
            if (!alarm_off()) return gave_up(__LINE__);
            if (!go(lock.reader, 96, "a keypad")) return gave_up(__LINE__);
            const ObjId keypad = find(lock.reader_shape, lock.reader);
            if (!keypad || !within(keypad, 128)) return gave_up(__LINE__);
            codes[static_cast<std::size_t>(k)] = code;
            type_code(keypad, code);
            std::printf("  bot: code %s typed\n", code.c_str());
        } else {
            if (!go(lock.front, 48, name)) return gave_up(__LINE__);
            if (!within(key, 128)) return gave_up(__LINE__);
            if (!alarm_off()) return gave_up(__LINE__);
            use_item(w, key);
        }
        step_frames(120);
        close_screens();
        opened[static_cast<std::size_t>(k)] = true;
        rebuild();
        if (std::getenv("BOT_TRACE")) {
            const ObjId b = find(lock.barrier_shape, lock.barrier);
            std::printf("      barrier %u at (%d, %d): %s\n", b, lock.barrier.x, lock.barrier.y, b ? "still there" : "gone");
            w.for_each([&](const Item& i) {
                if (i.parent == 0 && std::abs(i.x - lock.barrier.x) < 32 && std::abs(i.y - lock.barrier.y) < 32 && i.z < 40) {
                    std::printf("        0x%03X f%u (%d, %d, %d) q 0x%X\n", i.shape, i.frame, i.x, i.y, i.z, i.quality);
                }
            });
        }
        std::printf("  bot: %s %u opened, %d frames\n", name, lock.number, frames);
    }
    if (!valves()) return gave_up(__LINE__);
    // Storeys: the way out upstairs, by its lift (as check_lift rides it):
    // to its foot, onto the platform, which rises under the player (its
    // call box below brings it down first if it waits above), off at the
    // top; then the plan on the upper storey's grid.
    for (const gen::Lift& lift : level.lifts) {
        if (level.exit.z < gen::kStorey - 8 || w.get(1)->z >= gen::kStorey - 8) continue;
        if (!go(lift.bottom, 16, "the lift")) return gave_up(__LINE__);
        ObjId platform = 0, below = 0;
        w.for_each([&](const Item& i) {
            if (i.parent != 0 || (i.quality & 0xFF) != lift.number) return;
            if (i.shape == 0x12F) platform = i.id;
            if (i.shape == lift.box_shape && i.z == lift.bottom_box.z) below = i.id;
        });
        if (!platform || !below) return gave_up(__LINE__);
        auto wait_platform = [&](int z) {
            for (int f = 0; f < 900 && w.get(platform)->z != z; ++f) step_frames(1);
            step_frames(10);
            return w.get(platform)->z == z;
        };
        if (w.get(platform)->z != 1) {
            use_item(w, below);
            if (!wait_platform(1)) return gave_up(__LINE__);
        }
        const std::int32_t dx = lift.top.x - lift.bottom.x, dy = lift.top.y - lift.bottom.y;
        const int before = frames;
        walk_until(game, dx, dy, 240, [&] {
            const Item& q = *w.get(1);
            ++frames;
            return q.x - 47 >= lift.x0 + 8 && q.x < lift.x1 - 8 && q.y - 47 >= lift.y0 + 8 && q.y < lift.y1 - 8;
        });
        const bool risen = wait_platform(88);
        if (std::getenv("BOT_TRACE")) {
            const Item& q = *w.get(1);
            std::printf("    lift: bottom (%d, %d), platform %d..%d x %d..%d, player (%d, %d, %d), risen %d\n", lift.bottom.x,
                        lift.bottom.y, lift.x0, lift.x1, lift.y0, lift.y1, q.x, q.y, q.z, risen);
        }
        if (!risen) return gave_up(__LINE__);
        walk_until(game, dx, dy, 240, [&] {
            // (Along the way only: it comes onto the platform a little
            // off its middle; seed 9 walked on to the exit.)
            const Item& q = *w.get(1);
            ++frames;
            return std::abs(dx) > std::abs(dy) ? (dx > 0 ? q.x >= lift.top.x - 8 : q.x <= lift.top.x + 8)
                                               : (dy > 0 ? q.y >= lift.top.y - 8 : q.y <= lift.top.y + 8);
        });
        step_frames(20);
        if (std::getenv("BOT_TRACE")) {
            const Item& q = *w.get(1);
            std::printf("    lift: off towards (%d, %d), player (%d, %d, %d), exit (%d, %d, %d), start (%d, %d), platform z %d\n", lift.top.x, lift.top.y, q.x, q.y, q.z, level.exit.x, level.exit.y, level.exit.z, level.start.x, level.start.y,
                        w.get(platform)->z);
        }
        if (w.get(1)->z < gen::kStorey - 8) return gave_up(__LINE__);
        grid = gen::walk_grid(level.level.items, game_data, gen::kStorey);
        rebuild();
        std::printf("  bot: up the lift %u, %d frames\n", lift.number, frames - before);
    }
    if (!go(level.exit, 32, "the exit")) return gave_up(__LINE__);
    bool arrived = false;
    (void)teleported;
    for (int f = 0; f < 600 && !arrived; ++f) {
        step_frames(1);
        const Item* p = w.get(1);
        arrived = w.current_map() == next.map && p && p->x == next.result.start.x && p->y == next.result.start.y;
    }
    std::printf("  bot: %s in %d frames (%d s of play), hit points %u\n",
                arrived ? "out by the exit" : "NOT OUT BY THE EXIT", frames, frames / 60, w.npc_hp(1));
    return arrived && game.machine().faults().empty();
}

std::function<std::string(std::uint16_t)> game_data_names;
// What the mission asks for can be done: shots of the first weapon (BA-40, fire
// type 1), fired by the game from where the player comes up to each machine,
// standing or kneeling, break as many as asked.
// (Enemies: those met along the way of each zone at the first difficulty, shot
// until the game's board has counted as many as asked.)
bool shoot_objective(const std::filesystem::path& data, const std::filesystem::path& mod, const std::filesystem::path& peopled, const gen::GeneratedLevel& generated, std::uint32_t seed) {
    const gen::Objective& objective = generated.result.objective;
    if (!objective.count) return true;
    static const AnimDat anims = AnimDat::load(data / "STATIC/ANIM.DAT");
    if (objective.kind == gen::Objective::kEnemies) {
        std::filesystem::create_directories(peopled / "SAVEGAME");
        Game game(data, peopled / "SAVEGAME", peopled);
        game.set_start(generated.map, 0x1E);
        game.new_game(1);
        run_frames(game, 60);
        World& w = game.world();
        const auto board = [&] {
            int n = 0;
            for (std::size_t at = 0x0B; at <= 0x1B; at += 2) n += game.machine().globals()[at] | game.machine().globals()[at + 1] << 8;
            return n;
        };
        for (const auto& st : generated.result.stages) {
            for (std::size_t s = 0; s + 12 < st.way.size(); s += 12) {
                const gen::Spot& at = st.way[s];
                w.set_npc_word(1, 0x00, 200);
                w.teleport(1, at.x, at.y, at.z, generated.map);
                run_frames(game, 6);
                for (int shot = 0; shot < 4; ++shot) {
                    for (int id = 2; id < 256; ++id) {
                        const Item* n = w.get(static_cast<ObjId>(id));
                        if (n && !w.is_dead(static_cast<ObjId>(id)) && std::abs(n->x - at.x) < 700 && std::abs(n->y - at.y) < 700) apply_damage(game.kernel(), w, anims, static_cast<ObjId>(id), 1, 0, 250, 1);
                    }
                    run_frames(game, 3);
                }
                if (game.screen()) {
                    game.key(0x01, false, true, 0);
                    run_frames(game, 2);
                    game.key(0x01, false, false, 0);
                }
            }
        }
        run_frames(game, 120);
        std::printf("  objective: %d enemies killed along the way, %d asked\n", board(), objective.count);
        if (board() < objective.count) std::fprintf(stderr, "seed %u: the objective cannot be met: %d killed, %d asked\n", seed, board(), objective.count);
        return board() >= objective.count;
    }
    std::filesystem::create_directories(mod / "SAVEGAME");
    Game game(data, mod / "SAVEGAME", mod);
    game.set_start(generated.map, 0x1E);
    game.new_game(1);
    run_frames(game, 60);
    World& w = game.world();
    if (objective.kind != gen::Objective::kCards) {
        const Item p = *w.get(1);
        const ObjId gun = w.create(0x32E, 0);  // (without a weapon a shot does nothing)
        add_item_cru(w, w.pop_to_coords(p.x, p.y, p.z), false);
        CHECK(gun && w.active_weapon(1) == gun);
    }
    const auto whole = [&](const gen::Objective::Target& t) {
        ObjId id = 0;
        w.for_each([&](const Item& i) { if (i.shape == t.shape && i.x == t.x && i.y == t.y && i.z == t.z && i.frame < gen::Objective::whole_frames(i.shape)) id = i.id; });
        return id;
    };
    int done = 0;
    if (objective.kind == gen::Objective::kCards) {
        // Each taken by the game from where the player stands on it, as he
        // picks things up; it opens no door.
        const auto had = w.state.keycards;
        for (const auto& t : objective.targets) {
            const gen::Spot& at = t.from.front();
            w.teleport(1, at.x, at.y, at.z, generated.map);
            run_frames(game, 10);
            const ObjId card = whole(t);
            if (card && within_reach(w, 1, card)) start_selection(w, true);  // the G key
            run_frames(game, 60);
            if (whole(t)) std::fprintf(stderr, "seed %u: card at (%d, %d, %d) not taken\n", seed, t.x, t.y, t.z);
            else ++done;
        }
        std::printf("  objective: %d of %zu cards taken, %d asked\n", done, objective.targets.size(), objective.count);
        return done == static_cast<int>(objective.targets.size()) && w.state.keycards == had;
    }
    for (const auto& t : objective.targets) {
        for (std::size_t k = 0; k < t.from.size() * 2 && whole(t); ++k) {
            const gen::Spot& at = t.from[k / 2];
            w.set_npc_word(1, 0x00, 150);
            w.teleport(1, at.x, at.y, at.z, generated.map);
            run_frames(game, 4);
            const ShapeInfo* b = w.shape_info(t.shape);
            const double dx = t.x - b->footpad_x * 8 - (at.x - 24), dy = t.y - b->footpad_y * 8 - (at.y - 24);
            const int dir = static_cast<int>(std::lround(std::atan2(dx, -dy) / 3.14159265358979 * 8)) & 15;
            const AnimAction* action = anims.action(1, k % 2 ? 0x2B : 0xD);
            const AnimFrame* muzzle = nullptr;
            for (std::size_t f = 0; action && f < action->frame_count() && !muzzle; ++f)
                if (const AnimFrame* one = action->frame(dir, f); one && one->fires_weapon()) muzzle = one;
            if (!muzzle) continue;
            for (int shot = 0; shot < 30 && whole(t); ++shot) {
                // The crosshair on the machine, as a player puts it there (the
                // game's own aim may choose something behind).
                if (auto r = w.npc_record(1); !r.empty()) r[npc::kDirection] = static_cast<std::uint8_t>(dir);
                leave_aim_mode(game.kernel(), w);
                enter_aim_mode(game.kernel(), w, anims);
                w.state.screen_sprites.move(w.state.aim.crosshair, t.x - b->footpad_x * 8, t.y - b->footpad_y * 8, static_cast<std::uint8_t>(t.z));
                fire_weapon(game.kernel(), w, anims, 1, muzzle->muzzle_a * 16, muzzle->muzzle_b * 16, muzzle->muzzle_z * 8, dir, 1, false);
                run_frames(game, 6);
            }
        }
        done += !whole(t);
        if (const ObjId id = whole(t); id && std::getenv("SHOT_TRACE")) {
            const Item& i = *w.get(id);
            std::printf("    q%X n%u m%u f%X hp %d frame %u\n", i.quality, i.npc_number, i.map_number, i.flags, i.hit_points, i.frame);
            for (const auto& at : t.from) std::printf("      from (%d, %d, %d)\n", at.x, at.y, at.z);
            w.for_each([&](const Item& o) {
                const ShapeInfo* b = w.shape_info(o.shape);
                if (o.parent || std::abs(o.x - t.x) > 160 || std::abs(o.y - t.y) > 160 || !b || !b->footpad_z) return;
                std::printf("      0x%03X:%u %s (%d,%d,%d) %ux%ux%u fl%X solid %d\n", o.shape, o.frame, game_data_names(o.shape).c_str(), o.x, o.y, o.z, b->footpad_x, b->footpad_y, b->footpad_z, o.flags, b->is(ShapeInfo::kSolid));
            });
        }
        if (whole(t)) std::printf("  0x%03X at (%d, %d, %d), zone %d: not broken from %zu places\n", t.shape, t.x, t.y, t.z, t.zone, t.from.size());
    }
    std::printf("  objective: %d of %zu machines broken, %d asked\n", done, objective.targets.size(), objective.count);
    if (done < objective.count) std::fprintf(stderr, "seed %u: the objective cannot be met: %d broken, %d asked\n", seed, done, objective.count);
    return done == static_cast<int>(objective.targets.size());
}

// An expedition played through its scripts: the player is taken step by step
// (16 units) along each zone's way with the engine's own walking move, the
// game running all the while, so that what he touches and enters acts: doors
// open before him, plates and pads fire, lifts carry him, the card picked up
// opens its reader's door, and each teleporter leads to the next zone.
//
// --duel: the same way with the enemies, as an ordinary player goes: what the
// mode gives him to start with, his own hit points, difficulty 2. He stops
// for each enemy that he sees and can shoot at, the fire key held, takes the
// supplies round the way and what the bodies hold, uses a medikit when low. Dead, he stands
// up again: how often, zone by zone, tells how hard the mission is.
struct Duel {
    struct Zone {
        int deaths = 0, lost = 0, kills = 0, healed = 0, frames = 0;
    };
    std::vector<Zone> zones;
    int shots_dry = 0;  // left without a round
    int mission = 1;    // from the second on, with what the one before left him
};

class Duellist {
public:
    Duellist(Game& game, Duel& duel) : game_(game), w_(game.world()), duel_(duel) {
        std::vector<std::pair<std::uint16_t, int>> kit{{0x32E, 0}, {0x33D, 25}, {0x3A2, 0}, {0x52E, 0}};
        if (duel.mission > 1) kit = {{0x32E, 0}, {0x33D, 10}, {0x334, 0}, {dtable::weapon(0x334).ammo_type(), 6}, {0x3A3, 0}, {0x530, 0}, {0x351, 3}};
        for (const auto& [shape, count] : kit) {
            const Item p = *w_.get(1);
            const ObjId id = w_.create(shape, 0);
            if (count) set_quality_and_combine(w_, id, static_cast<std::uint16_t>(count));
            add_item_cru(w_, w_.pop_to_coords(p.x, p.y, p.z), false);
        }
        w_.set_npc_word(1, 0x57, 0x960);
        hp_ = w_.npc_hp(1);
        duel_.zones.resize(1);
        choose_weapon();
    }
    void zone(std::size_t k) { duel_.zones.resize(k + 1); }
    // The frames go by: what he lost meanwhile, and his deaths.
    void run(int n) {
        for (int f = 0; f < n; f += 2) {
            run_frames(game_, 2);
            Duel::Zone& z = duel_.zones.back();
            z.frames += 2;
            const int hp = w_.npc_hp(1);
            if (hp < hp_) z.lost += hp_ - hp;
            z.healed += hp > hp_ + 40;
            if (hp < hp_ && std::getenv("DUEL_TRACE")) std::printf("    hit: -%d, zone %zu, foe 0x%03X, %s\n", hp_ - hp, duel_.zones.size(), w_.get(foe_) ? w_.get(foe_)->shape : 0, w_.npc_word(1, 0x57) ? "energy" : "no energy");
            if (w_.is_dead(1) || hp == 0) {
                ++z.deaths;
                dead_ = true;
                return;
            }
            hp_ = hp;
        }
    }
    bool dead() const { return dead_; }
    // Whom he sees and can hit, the nearest.
    ObjId enemy() const {
        const Item* p = w_.get(1);
        ObjId best = 0;
        int nearest = 1 << 30;
        for (int id = 2; id < 256; ++id) {
            const auto npc = static_cast<ObjId>(id);
            const Item* n = w_.get(npc);
            if (!n || w_.is_dead(npc) || w_.npc_hp(npc) == 0) continue;
            if (const auto s = spared_.find(npc); s != spared_.end() && (s->second.first > 3 || s->second.second == steps_)) continue;
            static constexpr std::uint16_t kRobots[] = {0x4C8, 0x338, 0x2CB, 0x4E6, 0x383, 0x385};
            if (!w_.active_weapon(npc) && std::find(std::begin(kRobots), std::end(kRobots), n->shape) == std::end(kRobots)) continue;
            const int dx = n->x - p->x, dy = n->y - p->y, dz = n->z - p->z;
            if (std::abs(dx - dy) / 2 > 310 || std::abs((dx + dy) / 4 - dz) > 230) continue;  // (out of the screen)
            const int far = std::max(std::abs(dx), std::abs(dy));
            if (far >= nearest || !fire_distance(w_, game_.animations(), 1, npc, direction_16(p->x, p->y, n->x, n->y))) continue;
            best = npc, nearest = far;
        }
        return best;
    }
    void fight() {
        ++steps_;
        pick_up();
        for (ObjId foe = enemy(); foe && !dead_; foe = enemy()) {
            const int hp = w_.npc_hp(foe);
            foe_ = foe;
            if (std::getenv("DUEL_TRACE")) {
                const Item *p = w_.get(1), *n = w_.get(foe);
                const Item *gun = w_.get(w_.active_weapon(1)), *his = w_.get(w_.active_weapon(foe));
                std::printf("    foe %u (0x%03X, weapon 0x%03X) at (%d, %d, %d), %d hp, from (%d, %d, %d), %d hp, weapon 0x%03X, %d rounds, %d clips\n", foe, n->shape, his ? his->shape : 0,
                            n->x - p->x, n->y - p->y, n->z - p->z, hp, p->x, p->y, p->z, w_.npc_hp(1), gun ? gun->shape : 0, gun ? gun->quality : -1, carried(0x33D));
            }
            // (Six bursts that miss, his shots going in 16 directions only: he
            // tries again from elsewhere, four times at most.)
            int lowest = hp, missed = 0;
            for (int turn = 0; turn < 48 && missed < 6 && !dead_ && w_.get(foe) && !w_.is_dead(foe); ++turn) {
                if (const int left = w_.npc_hp(foe); left < lowest) lowest = left, missed = 0;
                else ++missed;
                const Item *p = w_.get(1), *n = w_.get(foe);
                heal();
                leave_aim_mode(game_.kernel(), w_);
                for (int k = 0; k < 5 && !loaded(); ++k) {
                    game_.key(0x11, false, true, 0, 'w');
                    game_.key(0x11, false, false, 0, 0);
                    run(20);
                    if (k == 4) ++duel_.shots_dry;
                }
                if (auto r = w_.npc_record(1); !r.empty() && !actor_busy(game_.kernel(), 1)) r[npc::kDirection] = direction_16(p->x, p->y, n->x, n->y);
                game_.key(0x39, false, true, 0, ' ');
                run(14);
                game_.key(0x39, false, false, 0, 0);
                run(1);
            }
            if (dead_) break;
            if (w_.is_dead(foe)) ++duel_.zones.back().kills;
            else if (std::getenv("DUEL_TRACE")) std::printf("    spared %u (0x%03X), %d -> %d hp\n", foe, w_.get(foe) ? w_.get(foe)->shape : 0, hp, w_.npc_hp(foe));
            ++spared_[foe].first, spared_[foe].second = steps_;
        }
    }

private:
    int carried(std::uint16_t shape) const {
        int n = 0;
        w_.for_each([&](const Item& i) { if (i.parent == 1 && i.shape == shape) n += std::max<int>(1, i.quality); });
        return n;
    }
    // A round in the weapon, or a clip for it.
    bool loaded() const {
        const Item* gun = w_.get(w_.active_weapon(1));
        return gun && (CombatControl::rounds(w_, 1) > 0 || carried(dtable::weapon(gun->shape).ammo_type()));
    }
    void heal() {
        if (w_.npc_hp(1) > 60 || !carried(0x351)) return;
        game_.key(0x32, false, true, 0, 'm');
        game_.key(0x32, false, false, 0, 0);
        run(30);
    }
    void pick_up() {
        const Item p = *w_.get(1);
        std::vector<ObjId> there;
        w_.for_each([&](const Item& i) {
            const ShapeInfo* b = w_.shape_info(i.shape);
            const bool good = (b && b->family >= 10 && b->family <= 12) || i.shape == 0x351 || i.shape == 0x52F || i.shape == 0x530 || (i.shape >= 0x3A2 && i.shape <= 0x3A4);
            if (i.parent == 0 && good && std::abs(i.x - p.x) < 900 && std::abs(i.y - p.y) < 900 && std::abs(i.z - p.z) < 48) there.push_back(i.id);
        });
        // What the bodies and the crates hold, near enough to go and search them.
        w_.for_each([&](const Item& i) {
            const Item* body = i.parent > 1 ? w_.get(i.parent) : nullptr;
            const ShapeInfo* b = w_.shape_info(i.shape);
            if (body && b && b->family >= 10 && b->family <= 12 && (body->id >= 256 || w_.is_dead(body->id)) && std::abs(body->x - p.x) < 500 && std::abs(body->y - p.y) < 500 && std::abs(body->z - p.z) < 48) there.push_back(i.id);
        });
        bool gun = false;
        for (const ObjId id : there) {
            if (!tried_.insert(id).second) continue;  // (one he has already lies there still)
            const std::uint16_t shape = w_.get(id)->shape;
            gun = gun || (shape != 0x32E && w_.shape_info(shape)->family == 10);
            if (std::getenv("DUEL_TRACE") && w_.get(id)->shape != 0x32E) std::printf("    takes 0x%03X x%d\n", w_.get(id)->shape, w_.get(id)->quality);
            add_item_cru(w_, id, false);
        }
        if (gun) choose_weapon();
    }
    // The hardest hitting of those he has rounds for.
    void choose_weapon() {
        const auto strength = [&](const Item* gun) {
            static constexpr std::uint16_t kOrder[] = {0x32E, 0x32F, 0x332, 0x333, 0x38B, 0x334, 0x38C, 0x38D, 0x386};
            const auto at = gun ? std::find(std::begin(kOrder), std::end(kOrder), gun->shape) : std::end(kOrder);
            return at == std::end(kOrder) ? -1 : static_cast<int>(at - std::begin(kOrder));
        };
        int best = -1;
        for (int turn = 0; turn < 16; ++turn) {
            const Item* gun = w_.get(w_.active_weapon(1));
            const int s = loaded() ? strength(gun) : -1;
            best = std::max(best, s);
            if (turn >= 8 && s == best) break;
            game_.key(0x11, false, true, 0, 'w');
            game_.key(0x11, false, false, 0, 0);
            run(2);
        }
        if (std::getenv("DUEL_TRACE") && w_.get(w_.active_weapon(1))) std::printf("    armed with 0x%03X\n", w_.get(w_.active_weapon(1))->shape);
    }

    Game& game_;
    World& w_;
    Duel& duel_;
    std::set<ObjId> tried_;
    std::map<ObjId, std::pair<int, int>> spared_;  // how often, and when last
    int steps_ = 0;
    int hp_ = 0;
    ObjId foe_ = 0;
    bool dead_ = false;
};

bool walk_expedition(const std::filesystem::path& data, const gen::GameData& game_data, const std::filesystem::path& mod, const gen::GeneratedLevel& generated,
                     std::uint32_t seed, Duel* duel = nullptr) {
    const gen::Result& level = generated.result;
    // Its own saves folder: the autosaves of several seeds played side by
    // side would meet in the tests' one.
    std::filesystem::create_directories(mod / "SAVEGAME");
    Game game(data, mod / "SAVEGAME", mod);
    game.set_start(generated.map, 0x1E);
    game.new_game(duel ? 2 : 1);
    run_frames(game, 120);
    World& w = game.world();
    int frames = 0;
    struct Hurt { std::size_t zone; int x, y, z, lost, times; };
    std::vector<Hurt> hurts;
    std::size_t zone = 0;
    std::optional<Duellist> player;
    if (duel) player.emplace(game, *duel), player->zone(0);
    const auto run = [&](int n) {
        if (player) {
            frames += n;
            player->run(n);
            return;
        }
        // What the scenery alone does to him: mines, blasts, steam, floors.
        if (const int hp = w.npc_hp(1); hp < 150 && hp > 0 && frames > 0) {
            const Item me = *w.get(1);
            if (hurts.empty() || hurts.back().zone != zone || std::abs(hurts.back().x - me.x) + std::abs(hurts.back().y - me.y) > 96) hurts.push_back({zone, me.x, me.y, me.z, 0, 0});
            hurts.back().lost += 150 - hp, ++hurts.back().times;
        }
        w.set_npc_word(1, 0x00, 150);
        for (int k = 0; k < 4 && game.screen(); ++k) {
            game.key(0x01, false, true, 0);
            run_frames(game, 2);
            game.key(0x01, false, false, 0);
            run_frames(game, 4);
        }
        run_frames(game, n);
        frames += n;
    };
    const auto by = [&](int x, int y, int z) {
        std::string out;
        w.for_each([&](const Item& i) {
            const ShapeInfo* si = w.shape_info(i.shape);
            if (!si || i.parent || i.id == 1 || !si->is(ShapeInfo::kSolid) || i.x < x - 60 || i.y < y - 60 || i.x - si->footpad_x * 16 > x + 20 ||
                i.y - si->footpad_y * 16 > y + 20 || i.z + si->footpad_z * 8 <= z || i.z >= z + 80) return;
            char line[96];
            std::snprintf(line, sizeof line, " 0x%03X:%u q%u (%d,%d,%d)", i.shape, i.frame, i.quality, i.x, i.y, i.z);
            out += line;
        });
        return out;
    };
    int bad = 0, alarms = 0, lasers = 0, thrown = 0;
    for (std::size_t k = 0; k < level.stages.size(); ++k) {
        const auto& st = level.stages[k];
        const Item* p = w.get(1);
        zone = k;
        if (player) player->zone(k);
        if (w.current_map() != generated.map || !p || std::abs(p->x - st.in.x) > 32 || std::abs(p->y - st.in.y) > 32) {
            std::fprintf(stderr, "seed %u: zone %zu: the player is at (%d, %d, %d) of map %d, not at its start (%d, %d, %d)\n", seed, k,
                         p ? p->x : 0, p ? p->y : 0, p ? p->z : 0, w.current_map(), st.in.x, st.in.y, st.in.z);
            ++bad;
        }
        w.teleport(1, st.in.x, st.in.y, st.in.z, generated.map);
        run(30);
        const gen::Spot next = k + 1 < level.stages.size() ? level.stages[k + 1].in : level.start;
        const auto taken = [&] {
            p = w.get(1);
            return p && std::abs(p->x - next.x) <= 32 && std::abs(p->y - next.y) <= 32;
        };
        // An alarm shuts the card readers: it is switched off at a box, here or
        // in a zone he came through (the pads lead back).
        const auto calm_down = [&] {
            if (!w.state.alert_active) return;
            ObjId box = 0;
            std::int64_t best = 0;
            w.for_each([&](const Item& i) {
                if (i.parent != 0 || i.shape != 0x477) return;
                const std::int64_t dx = i.x - p->x, dy = i.y - p->y;
                if (!box || dx * dx + dy * dy < best) box = i.id, best = dx * dx + dy * dy;
            });
            for (int tries = 0; tries < 3 && w.state.alert_active; ++tries) {
                if (box) use_item(w, box);
                run(60);
            }
            alarms += box != 0;
            if (w.state.alert_active) {
                std::fprintf(stderr, "seed %u: zone %zu: the alarm stays on (%s)\n", seed, k, box ? "a box" : "no box");
                ++bad;
                w.state.alert_active = false;
            }
        };
        std::size_t use = 0;
        int trouble = 0;
        int in_dark = 0;
        for (std::size_t s = 0; s < st.way.size() && trouble < 3; ++s) {
            // (The pad takes him as soon as he touches it.)
            if (s + 12 > st.way.size() && taken()) break;
            const gen::Spot& to = st.way[s];
            if (player && s % 3 == 0) player->fight();
            if (player && player->dead()) return true;
            p = w.get(1);
            const auto there = [&] { p = w.get(1); return p->x == to.x && p->y == to.y; };
            p = w.get(1);
            // A lift that he sent off as he came by the first time: called back
            // before he stands where it comes down.
            if (std::abs(p->z - to.z) <= 9) {
                const auto plate = [&]() -> const Item* {
                    const Item* found = nullptr;
                    w.for_each([&](const Item& i) { if (i.shape == 0x12F && to.x > i.x - 160 && to.x - 47 <= i.x && to.y > i.y - 160 && to.y - 47 <= i.y) found = &i; });
                    return found;
                };
                if (const Item* lift = plate(); lift && to.z == 8 && lift->z > 16 && !(p->x > lift->x - 160 && p->x - 47 <= lift->x && p->y > lift->y - 160 && p->y - 47 <= lift->y)) {
                    ObjId call = 0;
                    const int link = lift->quality & 0xFF;
                    w.for_each([&](const Item& i) {
                        const LevelItem as{0, i.x, i.y, i.z, i.shape, static_cast<std::uint8_t>(i.frame), i.flags, i.quality, i.npc_number, i.map_number};
                        if ((i.quality & 0xFF) == link && i.shape != 0x4CD && i.shape != 0x4B1 && trigger_target(as) == 0x12F && std::abs(i.z - p->z) < 90 && std::abs(i.x - p->x) < 512 &&
                            std::abs(i.y - p->y) < 512) call = i.id;
                    });
                    if (call) use_item(w, call);
                    for (int f = 0; call && f < 60 && plate() && plate()->z > 1; ++f) run(10);
                    p = w.get(1);
                }
            }
            if (s > 0 && std::abs(p->x - to.x) + std::abs(p->y - to.y) > 64 && std::getenv("WALK_TRACE")) {
                const gen::Spot& before = st.way[s - 1];
                std::fprintf(stderr, "  taken away at step %zu: from (%d, %d, %d) to (%d, %d, %d)\n", s, before.x, before.y, before.z, p->x, p->y, p->z);
            }
            bool ok = there() && std::abs(p->z - to.z) <= 9;
            for (int wait = 0; !ok && wait < 60; ++wait) {
                p = w.get(1);
                if (there()) {
                    // A lift: it carries him.
                    ok = std::abs(p->z - to.z) <= 9;
                    if (!ok && wait == 40 && s > 0) {
                        // It stays: he uses what else moves it.
                        int link = 0;
                        w.for_each([&](const Item& i) { if (i.shape == 0x12F && std::abs(i.x - to.x) < 160 && std::abs(i.y - to.y) < 160) link = i.quality & 0xFF; });
                        ObjId call = 0;
                        w.for_each([&](const Item& i) {
                            const LevelItem as{0, i.x, i.y, i.z, i.shape, static_cast<std::uint8_t>(i.frame), i.flags, i.quality, i.npc_number, i.map_number};
                            if (link && (i.quality & 0xFF) == link && i.shape != 0x4CD && i.shape != 0x4B1 && trigger_target(as) == 0x12F && std::abs(i.x - p->x) < 512 && std::abs(i.y - p->y) < 512) call = i.id;
                        });
                        if (call) use_item(w, call);
                    }
                    if (!ok) run(10);
                    continue;
                }
                const SweepResult r = try_move(w, 1, {p->x, p->y, p->z}, {to.x, to.y, p->z}, kSweepSupportOnly | kSweepStepUp);
                if (r.ok && r.end.x == to.x && r.end.y == to.y) {
                    leave_surface(game.kernel(), w, 1);  // (as the walk does: a pad left ends its teleport)
                    finish_move(w, 1, r);
                    ok = true;
                } else if (const SweepResult edge = try_move(w, 1, {p->x, p->y, p->z}, {to.x, to.y, p->z}, kSweepNoGround);
                           r.blocker == 0 && edge.ok && to.z < p->z && p->z - to.z <= 16) {
                    // Over a low edge: he stumbles down it, as the game has it
                    // for a step refused for lack of ground alone.
                    leave_surface(game.kernel(), w, 1);
                    finish_move(w, 1, edge);
                    w.teleport(1, to.x, to.y, to.z, generated.map);
                    ok = true;
                } else {
                    if (wait < 60 && std::getenv("WALK_TRACE") && wait % 6 == 0) std::fprintf(stderr, "   wait %d at (%d, %d, %d)\n", wait, p->x, p->y, p->z);
                    if (wait == 59) {
                        const Item* by = w.get(r.blocker);
                        std::fprintf(stderr, "    blocked: end (%d, %d, %d), supported %d, axes %d, blocker 0x%03X at (%d, %d, %d)\n", r.end.x, r.end.y, r.end.z,
                                     r.supported, r.axes, by ? by->shape : 0, by ? by->x : 0, by ? by->y : 0, by ? by->z : 0);
                    }
                    // A laser beam that sweeps the place: it burns him, once.
                    const Item* beam = w.get(r.blocker);
                    // What an explosion threw there (a barrel's wreck, 0x261): he steps
                    // round it, or blows it up.
                    if (beam && wait == 30 && s > 0 && (beam->shape == 0x261 || game_data.class_names[beam->shape].rfind("D_", 0) == 0)) {
                        w.destroy(beam->id);
                        continue;
                    }
                    if (beam && (beam->shape == 0x2C3 || beam->shape == 0x2C4)) finish_move(w, 1, r), ++lasers;
                    run(10);
                    if (s + 12 > st.way.size() && taken()) {
                        ok = true;
                        break;
                    }
                    // Thrown back by a hit (a blast, a shock): he comes back.
                    p = w.get(1);
                    if (s > 0 && thrown < 6 && std::abs(p->x - st.way[s - 1].x) + std::abs(p->y - st.way[s - 1].y) > 48) {
                        const gen::Spot& before = st.way[s - 1];
                        w.teleport(1, before.x, before.y, before.z, generated.map);
                        ++thrown;
                    }
                    // Pushed a little off his line: back on it, as he would.
                    if (s > 0 && wait == 20 && (p->x != st.way[s - 1].x || p->y != st.way[s - 1].y) && std::abs(p->z - st.way[s - 1].z) <= 9) {
                        w.teleport(1, st.way[s - 1].x, st.way[s - 1].y, st.way[s - 1].z, generated.map);
                    }
                    // A lift that is at its other end: its call box.
                    if (wait == 5) {
                        const Item* plate = nullptr;
                        w.for_each([&](const Item& i) {
                            if (i.shape == 0x12F && to.x > i.x - 160 && to.x - 47 <= i.x && to.y > i.y - 160 && to.y - 47 <= i.y && std::abs(i.z + 8 - to.z) > 16) plate = &i;
                        });
                        ObjId call = 0;
                        const int link = plate ? plate->quality & 0xFF : 0;
                        if (plate) w.for_each([&](const Item& i) {
                            const LevelItem as{0, i.x, i.y, i.z, i.shape, static_cast<std::uint8_t>(i.frame), i.flags, i.quality, i.npc_number, i.map_number};
                            if ((i.quality & 0xFF) == link && i.shape != 0x4CD && i.shape != 0x4B1 && trigger_target(as) == 0x12F && std::abs(i.z - p->z) < 90 && std::abs(i.x - p->x) < 512 &&
                                std::abs(i.y - p->y) < 512) call = i.id;
                        });
                        if (call) use_item(w, call);
                        if (std::getenv("WALK_TRACE")) {
                            std::printf("  lift %d: plate z %d, link %d, call box %d\n", wait, plate ? plate->z : -1, link, call);
                            const ObjId id = plate ? plate->id : 0;
                            for (int t = 0; id && t < 20; ++t) run(t < 6 ? 5 : 30), std::printf(" %d/%X/%d/%X", w.get(id)->z, w.get(id)->quality, w.get(id)->npc_number, w.get(id)->flags);
                            if (const Item* c = w.get(call)) std::printf(" call 0x%03X:%u (%d, %d, %d)", c->shape, c->frame, c->x, c->y, c->z);
                            for (const LevelItem& l : level.level.items) if (id && l.shape == 0x12F && l.quality_low() == link && l.x != w.get(id)->x) std::printf(" another at (%d, %d, %d)", l.x, l.y, l.z);
                            std::printf("\n");
                        }
                    }
                    // A door that shut again: what opened it, used again.
                    if (wait == 30 && use > 0) {
                        const auto& u = st.uses[use - 1];
                        ObjId id = 0;
                        w.for_each([&](const Item& i) { if (i.shape == u.shape && i.x == u.item.x && i.y == u.item.y && i.z == u.item.z) id = i.id; });
                        calm_down();
                        if (id && u.shape != 0x111) use_item(w, id);
                    }
                }
            }
            // Past a door the dark over its room must be gone (tiles 0x21A):
            // from the second step under it on, with the time of the egg.
            const auto dark = [&] {
                const Item* me = w.get(1);
                int over = 0;
                w.for_each([&](const Item& i) {
                    const int side = i.shape == 0x21A ? 256 : i.shape == 0x003 ? 128 : 0;
                    over += side && i.z > me->z + 40 && me->x - 24 <= i.x && me->x - 24 > i.x - side && me->y - 24 <= i.y && me->y - 24 > i.y - side;
                });
                return over;
            };
            if (ok && dark()) {
                run(30);
                if (dark() && ++in_dark > 3) {
                    p = w.get(1);
                    std::fprintf(stderr, "seed %u: zone %zu: in the dark at step %zu, (%d, %d, %d)\n", seed, k, s, p->x, p->y, p->z);
                    w.for_each([&](const Item& i) {
                        if (std::abs(i.x - p->x) > 420 || std::abs(i.y - p->y) > 420 || (i.shape != 0x21A && i.shape != 0x003 && i.shape != 0x00F && i.shape != 0x4B1 && !(i.shape == 0x011 && (i.quality & 0xFF) == 1))) return;
                        std::fprintf(stderr, "      0x%03X q%X n%u m%X fl%X (%d,%d,%d)\n", i.shape, i.quality, i.npc_number, i.map_number, i.flags, i.x, i.y, i.z);
                    });
                    CHECK(!"the dark over a room goes when he comes in");
                    ++trouble;
                }
            }
            if (!ok) {
                p = w.get(1);
                std::fprintf(stderr, "seed %u: zone %zu: stopped at step %zu of %zu, (%d, %d, %d) to (%d, %d, %d):%s\n", seed, k, s, st.way.size(),
                             p->x, p->y, p->z, to.x, to.y, to.z, by(to.x, to.y, to.z).c_str());
                // What the barriers there answer to.
                std::set<int> links;
                w.for_each([&](const Item& i) {
                    const std::string& n = i.shape < game_data.class_names.size() ? game_data.class_names[i.shape] : std::string();
                    if ((n.find("DOOR") != std::string::npos || n.rfind("EWALL", 0) == 0 || i.shape == 0x12F) && std::abs(i.x - to.x) < 200 && std::abs(i.y - to.y) < 200) links.insert(i.quality & 0xFF);
                });
                for (const LevelItem& i : level.level.items) {
                    const bool egg = i.shape == kShapeTriggerEgg && (links.count(i.map_number) && i.quality_low() == 0x0A);
                    if (!egg && (!links.count(i.quality_low()) || i.shape == 0x4D0 || i.shape == 0x4B1 || i.quality_low() == 0)) continue;
                    if (std::abs(i.x - to.x) > 3200 || std::abs(i.y - to.y) > 3200 || i.shape >= game_data.class_names.size() || (game_data.class_names[i.shape].empty() && !egg)) continue;
                    std::fprintf(stderr, "      %s 0x%03X:%u q%u/%u n%u m0x%02X -> 0x%03X (%d,%d,%d)%s a%d k%08X\n", game_data.class_names[i.shape].c_str(), i.shape, i.frame, i.quality_low(), i.quality_high(), i.npc_number, i.map_number, trigger_target(i), i.x, i.y, i.z, std::any_of(st.uses.begin(), st.uses.end(), [&](const auto& u) { return u.item.x == i.x && u.item.y == i.y; }) ? " USED" : "", w.state.alert_active, w.state.keycards);
                }
                // What bore him there, or barred it, at the start and now.
                const auto near = [&](const auto& i, const char* when) {
                    const ShapeInfo* si = w.shape_info(i.shape);
                    if (!si || !si->is(ShapeInfo::kSolid) || i.x < to.x - 47 || i.y < to.y - 47 || i.x - si->footpad_x * 16 >= to.x || i.y - si->footpad_y * 16 >= to.y ||
                        i.z + si->footpad_z * 8 < to.z - 9 || i.z >= to.z + 80) return;
                    std::fprintf(stderr, "      %s %s 0x%03X:%u q%u n%u m%u (%d,%d,%d)\n", when, i.shape < game_data.class_names.size() ? game_data.class_names[i.shape].c_str() : "", i.shape, i.frame, i.quality, i.npc_number, i.map_number, i.x, i.y, i.z);
                };
                for (const LevelItem& i : level.level.items) near(i, "level");
                w.for_each([&](const Item& i) {
                    if (i.parent || i.id == 1) return;
                    near(i, "now  ");
                    // What stood where the level has none of its shape.
                    const ShapeInfo* si = w.shape_info(i.shape);
                    if (!si || !si->is(ShapeInfo::kSolid) || std::abs(i.x - to.x) > 160 || std::abs(i.y - to.y) > 160) return;
                    bool same = false;
                    for (const LevelItem& l : level.level.items) same = same || (l.shape == i.shape && l.x == i.x && l.y == i.y);
                    if (same) return;
                    std::fprintf(stderr, "      new 0x%03X:%u q%u n%u m%u (%d,%d,%d), the level there:", i.shape, i.frame, i.quality, i.npc_number, i.map_number, i.x, i.y, i.z);
                    for (const LevelItem& l : level.level.items) {
                        if (std::abs(l.x - i.x) < 8 && std::abs(l.y - i.y) < 8) std::fprintf(stderr, " 0x%03X:%u q%u n%u m%u z%d", l.shape, l.frame, l.quality, l.npc_number, l.map_number, l.z);
                    }
                    std::fprintf(stderr, "\n");
                });
                ++trouble, ++bad;
                w.teleport(1, to.x, to.y, to.z, generated.map);
                run(10);
            }
            if (s % 2 == 0) run(1);
            for (; use < st.uses.size() && st.uses[use].at == s; ++use) {
                const auto& u = st.uses[use];
                ObjId id = 0;
                w.for_each([&](const Item& i) { if (i.shape == u.shape && i.x == u.item.x && i.y == u.item.y && i.z == u.item.z) id = i.id; });
                if (!id) {
                    std::fprintf(stderr, "seed %u: zone %zu: nothing to use, 0x%03X at (%d, %d, %d)\n", seed, k, u.shape, u.item.x, u.item.y, u.item.z);
                    ++bad;
                } else if (u.shape == 0x111) {
                    add_item_cru(w, id, false);
                } else if (const std::string& n = game_data.class_names[u.shape]; n.rfind("TRIGPAD", 0) == 0 || n.find("PLATE") != std::string::npos) {
                    // (He stands on it.)
                } else {
                    // As the game's realistic reach has it, the option on.
                    if (!within_reach(w, 1, id) && !usable_through_walls(w, 1, id)) {
                        std::fprintf(stderr, "seed %u: zone %zu: used through a wall, 0x%03X at (%d, %d, %d) from (%d, %d, %d)\n", seed, k, u.shape, u.item.x, u.item.y,
                                     u.item.z, w.get(1)->x, w.get(1)->y, w.get(1)->z);
                        ++bad;
                    }
                    calm_down();
                    use_item(w, id);
                }
                run(60);
                if (std::getenv("WALK_TRACE")) {
                    std::printf("  zone %zu step %zu: used 0x%03X at (%d, %d, %d), id %u, cards %08X, alert %d\n", k, s, u.shape, u.item.x, u.item.y, u.item.z, id, w.state.keycards, w.state.alert_active);
                    // What bears its link now.
                    const Item* it = id ? w.get(id) : nullptr;
                    const int link = it ? it->quality & 0xFF : 0;
                    if (link) w.for_each([&](const Item& i) { if ((i.quality & 0xFF) == link && !i.parent && std::abs(i.x - p->x) < 3300 && std::abs(i.y - p->y) < 3300) std::printf("     now 0x%03X:%u q%X m%X fl%X (%d,%d,%d)\n", i.shape, i.frame, i.quality, i.map_number, i.flags, i.x, i.y, i.z); });
                    for (const LevelItem& i : level.level.items) if (i.x == u.item.x && i.y == u.item.y) std::printf("     level 0x%03X:%u q%X n%u m%X f%X\n", i.shape, i.frame, i.quality, i.npc_number, i.map_number, i.flags);
                }
            }
        }
        // The pad takes him to the next zone (the last one back to the start).
        bool gone = taken();
        for (int f = 0; !gone && f < 90; ++f) {
            run(10);
            p = w.get(1);
            gone = taken();
        }
        if (!gone) {
            p = w.get(1);
            std::fprintf(stderr, "seed %u: zone %zu: its pad does not lead on, the player stays at (%d, %d, %d) map %d\n", seed, k, p ? p->x : 0,
                         p ? p->y : 0, p ? p->z : 0, w.current_map());
            ++bad;
            w.teleport(1, next.x, next.y, next.z, generated.map);
        }
        run(30);
    }
    for (const auto& f : game.machine().faults()) { (void)f; ++bad; }
    for (const Hurt& h : hurts) {
        std::string what;
        w.for_each([&](const Item& i) {
            const std::string& n = i.shape < game_data.class_names.size() ? game_data.class_names[i.shape] : std::string();
            if (!i.parent && (n.rfind("FLORMINE", 0) == 0 || n.rfind("STEAM", 0) == 0 || n.rfind("DEATHFL", 0) == 0 || n.rfind("FFFLOOR", 0) == 0 || i.shape == 0x4B1) && std::abs(i.x - h.x) < 200 && std::abs(i.y - h.y) < 200 && std::abs(i.z - h.z) < 60 && what.find(n) == std::string::npos) what += " " + n;
        });
        std::printf("  hurt: zone %zu, %d points in %d time(s) at (%d, %d, %d):%s\n", h.zone, h.lost, h.times, h.x, h.y, h.z, what.c_str());
    }
    std::printf("  walked through: %zu zones, %d frames, %d alarm(s) switched off, %d laser(s), thrown back %d time(s), %d trouble(s)\n", level.stages.size(), frames, alarms, lasers, thrown, bad);
    return bad == 0;
}

// The expedition with its enemies: they are there along the way, in every
// zone, and they hurt who comes by.
bool fight_expedition(const std::filesystem::path& data, const std::filesystem::path& mod, const gen::GeneratedLevel& generated, std::uint32_t seed) {
    std::filesystem::create_directories(mod / "SAVEGAME");
    Game game(data, mod / "SAVEGAME", mod);
    game.set_start(generated.map, 0x1E);
    game.new_game(3);
    run_frames(game, 60);
    World& w = game.world();
    constexpr int kFull = 200;
    int hurt_in = 0, empty = 0, holding = -1;  // holding: those round the last pad as he comes to it
    std::string line;
    for (const auto& st : generated.result.stages) {
        std::set<ObjId> met;
        int hurt = 0, stopped = 0;
        // (The shield he has by then: the mode's ionic one, then those laid by
        // the pads.)
        const auto k = &st - generated.result.stages.data();
        w.set_npc_word(1, 0x66, static_cast<std::uint16_t>(k < 2 ? 1 : k == 2 ? 2 : 3));
        w.set_npc_word(1, 0x57, 0x960);
        for (std::size_t s = 0; s < st.way.size(); s += 6) {
            const gen::Spot& at = st.way[s];
            if (s + 12 > st.way.size()) break;  // (not onto the pad)
            w.teleport(1, at.x, at.y, at.z, generated.map);
            if (holding < 0 && &st == &generated.result.stages.back() && std::abs(at.x - st.out.x) < 768 && std::abs(at.y - st.out.y) < 768) {
                holding = 0;
                for (int id = 2; id < 256; ++id) {
                    const Item* n = w.get(static_cast<ObjId>(id));
                    holding += n && !w.is_dead(static_cast<ObjId>(id)) && std::abs(n->x - st.out.x) < 640 && std::abs(n->y - st.out.y) < 640;
                }
            }
            for (int f = 0; f < 30; f += 3) {
                w.set_npc_word(1, 0x00, kFull);  // (kept alive)
                const int energy = w.npc_word(1, 0x57);
                run_frames(game, 3);
                hurt += std::max(0, kFull - static_cast<int>(static_cast<std::int16_t>(w.npc_word(1, 0x00))));
                stopped += std::max(0, energy - static_cast<int>(w.npc_word(1, 0x57)));
            }
            if (game.screen()) {
                game.key(0x01, false, true, 0);
                run_frames(game, 2);
                game.key(0x01, false, false, 0);
            }
            for (int id = 2; id < 256; ++id) {
                const Item* n = w.get(static_cast<ObjId>(id));
                if (n && !w.is_dead(static_cast<ObjId>(id)) && std::abs(n->x - at.x) < 1024 && std::abs(n->y - at.y) < 1024) met.insert(static_cast<ObjId>(id));
            }
        }
        hurt_in += hurt + stopped > 0;
        empty += met.empty();
        line += " " + std::to_string(met.size()) + " met, " + std::to_string(hurt) + " lost, " + std::to_string(stopped) + " stopped;";
        if (w.is_dead(1)) {
            line += " dead";
            hurt_in = 9;
            break;
        }
    }
    std::printf("  with the enemies:%s %d hold the last pad\n", line.c_str(), holding);
    if (empty) std::fprintf(stderr, "seed %u: %d zones without anybody on the way\n", seed, empty);
    if (hurt_in < 2) std::fprintf(stderr, "seed %u: the player is hurt in %d zones only\n", seed, hurt_in);
    return empty == 0 && hurt_in >= 2;
}

void check_seed(const std::filesystem::path& data, const gen::GameData& game_data, std::uint32_t seed) {
    const auto mod = std::filesystem::temp_directory_path() / ("crusader_generator_tests_" + std::to_string(seed));
    std::filesystem::remove_all(mod);
    std::vector<gen::GeneratedLevel> levels;
    {
        Project project(data, mod);
        std::string error;
        levels = mission_source ? gen::generate_mission_levels(project, game_data, seed, source_of(seed), error, mission_number)
                                : gen::generate_levels(project, game_data, seed, 2, -1, error);
        const std::size_t wanted = mission_source ? 1 : 2;
        CHECK(levels.size() == wanted);
        if (levels.size() != wanted) {
            std::fprintf(stderr, "seed %u: %s\n", seed, error.c_str());
            return;
        }
        project.save();
    }
    // The same levels without their guards (MONSTER pairs) nor their wall
    // guns, for the checks of the mechanisms: the guards and the guns are
    // checked on their own; the guns without the guards (`armed`).
    auto is_gun = [&](const LevelItem& i) {
        return i.shape < game_data.class_names.size() && gen::is_wall_gun(game_data.class_names[i.shape]);
    };
    const auto calm = std::filesystem::temp_directory_path() / ("crusader_generator_tests_calm_" + std::to_string(seed));
    const auto armed = std::filesystem::temp_directory_path() / ("crusader_generator_tests_armed_" + std::to_string(seed));
    for (const bool guns : {false, true}) {
        std::filesystem::remove_all(guns ? armed : calm);
        Project project(data, guns ? armed : calm);
        for (const gen::GeneratedLevel& g : levels) {
            Level without = g.result.level;
            std::erase_if(without.items, [&](const LevelItem& i) { return i.shape == 0x4D0 || (!guns && is_gun(i)); });
            project.store_map(static_cast<std::size_t>(g.map), without);
        }
        project.save();
    }
    const gen::Result& level = levels[0].result;
    // Where the exit leads: the next level (the first one after the last).
    const gen::GeneratedLevel& next = levels[1 % levels.size()];
    std::printf("map %d, %s\n", levels[0].map, level.notes.front().c_str());
    if (mission_source) {
        for (std::size_t k = 1; k < level.notes.size(); ++k) std::printf("%s\n", level.notes[k].c_str());
    }
    if (bot_mode) {
        const bool out = play_bot(data, game_data, calm, levels[0], next, seed);
        if (!out) std::fprintf(stderr, "seed %u: the bot did not finish the mission\n", seed);
        CHECK(out);
        std::filesystem::remove_all(mod);
        std::filesystem::remove_all(calm);
        std::filesystem::remove_all(armed);
        return;
    }

    // The editor's level check finds nothing wrong.
    {
        static const UsecodeFile usecode = UsecodeFile::from_flex(FlexArchive::open(data / "USECODE/EUSECODE.FLX"));
        CheckContext context;
        context.info.family = [&](std::uint16_t s) {
            return s < game_data.shapes.size() ? game_data.shapes[s].family : std::uint8_t{0};
        };
        context.info.has_class = [&](std::uint16_t cid) { return usecode.has_class(cid); };
        context.map = levels[0].map;
        context.glob_pieces = [&](std::uint16_t g) {
            return g < game_data.globs.size() ? game_data.globs[g].pieces.size() : std::size_t{0};
        };
        context.map_exists = [&](int m) { return m == levels[0].map || m == next.map; };
        context.arrivals_on = [&](int m) {
            return arrival_ids(m == next.map ? next.result.level : level.level, context.info);
        };
        for (const Problem& p : check_level(level.level, context)) {
            std::fprintf(stderr, "seed %u: level check: %s\n", seed, p.text.c_str());
            CHECK(p.severity == Severity::Note);
        }
    }

    // Nothing black where the player sees a room (issue #52): no loose
    // object drawn as a black hole in the floor (map 6's grenades in frame
    // 0), no wall drawn black with a room right in front of it (south or
    // east), where it read as a black block between two rooms.
    if (mission_source) {
        int black_items = 0, black_walls = 0;
        for (const LevelItem& i : level.level.items) {
            if (game_data.is_black_loose(i.shape, i.frame)) {
                std::fprintf(stderr, "seed %u: black object 0x%03X frame %u at (%d, %d)\n", seed, i.shape, i.frame, i.x, i.y);
                ++black_items;
            }
            if (i.z > 24 || !game_data.black_wall_frames.count({i.shape, i.frame}) || i.shape >= game_data.shapes.size()) continue;
            const ShapeInfo& s = game_data.shapes[i.shape];
            const std::int32_t x0 = i.x - s.footpad_x * 16 + 1, y0 = i.y - s.footpad_y * 16 + 1;
            // A room's floor (a room's box takes in the empty corner of an L):
            // a floor tile, not hidden by a black tile nor under a wall, twice
            // (a strip of floor narrower than a black tile, 128 units, can stay
            // in the corner of an L, past the room's walls).
            auto floored = [&](std::int32_t px, std::int32_t py) {
                bool floor = false;
                for (const LevelItem& f : level.level.items) {
                    if (f.shape >= game_data.shapes.size() || f.z > 24) continue;
                    const ShapeInfo& fs = game_data.shapes[f.shape];
                    if (px <= f.x - fs.footpad_x * 16 || px > f.x || py <= f.y - fs.footpad_y * 16 || py > f.y) continue;
                    // Under another wall (a room's wall line, its floor
                    // running under it): not in front.
                    if (fs.footpad_z >= 8 && (fs.footpad_x == 1 || fs.footpad_y == 1)) return false;
                    if (f.z > 2 || fs.footpad_z != 0 || fs.footpad_x < 4 || fs.footpad_y < 4) continue;
                    if (f.shape == 0x003) return false;  // BLACK8
                    floor = true;
                }
                return floor;
            };
            // In front of it along the screen's column through its middle
            // (south-east, x and y growing together), 24 and 120 units on each
            // axis.
            const bool along_x = s.footpad_x >= s.footpad_y;
            const std::int32_t mx = along_x ? (x0 + i.x) / 2 : i.x, my = along_x ? i.y : (y0 + i.y) / 2;
            const bool ahead = floored(mx + 24, my + 24) && floored(mx + 120, my + 120);
            // (An expedition keeps the designers' own black walls.)
            if (ahead && mission_source != gen::kExpeditionSource) {
                std::fprintf(stderr, "seed %u: black wall 0x%03X frame %u at (%d, %d) with a room in front\n", seed,
                             i.shape, i.frame, i.x, i.y);
                ++black_walls;
            }
        }
        std::printf("  black objects: %d, black walls with a room in front: %d\n", black_items, black_walls);
        CHECK(black_items == 0 && black_walls == 0);
    }

    if (mission_source == gen::kExpeditionSource) {
        // The same seed gives the same level.
        {
            const auto fresh = std::filesystem::temp_directory_path() / ("crusader_generator_tests_again_" + std::to_string(seed));
            std::filesystem::remove_all(fresh);
            Project again(data, fresh);
            std::string error;
            const auto t0 = std::chrono::steady_clock::now();
            const auto twice = gen::generate_mission_levels(again, game_data, seed, source_of(seed), error, mission_number);
            std::printf("  drawn in %lld ms\n", static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count()));
            const auto alike = [](const std::vector<LevelItem>& one, const std::vector<LevelItem>& other) {
                return std::equal(one.begin(), one.end(), other.begin(), other.end(), [](const LevelItem& a, const LevelItem& b) {
                    return a.shape == b.shape && a.frame == b.frame && a.x == b.x && a.y == b.y && a.z == b.z && a.quality == b.quality &&
                           a.npc_number == b.npc_number && a.map_number == b.map_number && a.flags == b.flags;
                });
            };
            CHECK(twice.size() == 1 && alike(twice[0].result.level.items, level.level.items));
            // And so does its manifest, given to someone else, scenery included.
            gen::Manifest shared;
            shared.set(levels[0].entry);
            std::filesystem::remove_all(fresh);
            Project theirs(data, fresh);
            const auto thrice = gen::regenerate_levels(theirs, game_data, shared, error);
            const auto at = static_cast<std::size_t>(levels[0].map);
            CHECK(thrice.size() == 1 && twice.size() == 1 && alike(theirs.load_map(at).items, again.load_map(at).items));
        }
        // Nobody waits, and nothing to destroy stands, behind the black tiles
        // of the scenery: the tile's point on the same spot of the screen is
        // further along x and y by twice the height between them.
        {
            const auto hidden = [&](std::int32_t x, std::int32_t y, std::int32_t z) {
                return std::any_of(levels[0].result.backdrop.begin(), levels[0].result.backdrop.end(), [&](const LevelItem& t) {
                    if ((t.shape != 0x003 && t.shape != 0x00F && t.shape != 0x21A) || t.z < z + 40) return false;
                    const ShapeInfo& tile = game_data.shapes[t.shape];
                    const std::int32_t tx = x + 2 * (t.z - z), ty = y + 2 * (t.z - z);
                    return tx <= t.x && tx > t.x - tile.footpad_x * 16 && ty <= t.y && ty > t.y - tile.footpad_y * 16;
                });
            };
            int people = 0, machines = 0;
            for (const LevelItem& i : level.level.items) {
                if (i.shape == kShapeMonster && i.frame == 0 && hidden(i.x, i.y, i.z + 30)) ++people, std::printf("  behind the black: a post at (%d, %d, %d)\n", i.x, i.y, i.z);
            }
            for (const auto& t : levels[0].result.objective.targets) if (hidden(t.x - 16, t.y - 16, t.z + 30)) ++machines, std::printf("  behind the black: 0x%03X at (%d, %d, %d)\n", t.shape, t.x, t.y, t.z);
            CHECK(people == 0 && machines == 0);
        }
        if (duel_mode) {
            game_data_names = [&](std::uint16_t s) { return s < game_data.class_names.size() ? game_data.class_names[s] : std::string(); };
            Duel duel;
            duel.mission = mission_number;
            walk_expedition(data, game_data, mod, levels[0], seed, &duel);
            std::printf("  duel:");
            for (const Duel::Zone& z : duel.zones) std::printf(" %d killed %d lost %d healed %d s%s;", z.kills, z.lost, z.healed, z.frames / 60, z.deaths ? " DEAD" : "");
            std::printf(" of %zu zones\n", levels[0].result.stages.size());
            std::filesystem::remove_all(mod);
            std::filesystem::remove_all(calm);
            std::filesystem::remove_all(armed);
            return;
        }
        CHECK(walk_expedition(data, game_data, calm, levels[0], seed));
        game_data_names = [&](std::uint16_t s) { return s < game_data.class_names.size() ? game_data.class_names[s] : std::string(); };
        CHECK(shoot_objective(data, calm, mod, levels[0], seed));
        CHECK(fight_expedition(data, mod, levels[0], seed));
        std::filesystem::remove_all(mod);
        std::filesystem::remove_all(calm);
        std::filesystem::remove_all(armed);
        return;
    }

    // Each check on a new game: the walking search widens the fast area, and
    // an opened door changes shape.
    auto play = [&](const char* what, bool guards = false, int difficulty = 3) {
        auto game = std::make_unique<Game>(data, test_saves(data), guards ? mod : calm);
        game->set_start(levels[0].map, 0x1E);
        game->new_game(difficulty);
        run_frames(*game, 120);
        const World& w = game->world();
        const Item* player = w.get(1);
        const bool ok = w.current_map() == levels[0].map && player && player->x == level.start.x &&
                        player->y == level.start.y;
        if (!ok) std::fprintf(stderr, "seed %u, %s: the game does not start on the level's start\n", seed, what);
        CHECK(ok);
        return game;
    };

    // The automatic doors' links: those doors are taken out (open) for the
    // walking search; locked doors and energy walls stay.
    std::set<int> auto_links;
    for (const gen::Link& l : level.links) {
        if (l.door_a) auto_links.insert(l.door_a);
        if (l.door_b) auto_links.insert(l.door_b);
    }
    auto is_auto_door = [&](const Item& i) {
        return i.parent == 0 && is_door(i.shape) && auto_links.count(i.quality & 0xFF);
    };
    // Taken out for the walking search, open or shut: a worker may have
    // opened one by then, and it shuts again behind him (seed 28 of
    // version 36: map 9's arrival room, its door to the next room left in
    // place open, then shut, and nothing past it reached).
    auto is_auto_door_or_open = [&](const Item& i) {
        return i.parent == 0 && (is_door(i.shape) || is_open_door(i.shape)) && auto_links.count(i.quality & 0xFF);
    };

    // Walking, and the locks opened one by one with their keys, in the order
    // the solver opens them: each lock bars its room until its key is used.
    {
        // One automatic door a link, counted as the level starts: a worker
        // that walks about opens one within the first seconds, and an open
        // door has another shape (seed 22, map 9's arrival room).
        {
            auto game = std::make_unique<Game>(data, test_saves(data), calm);
            game->set_start(levels[0].map, 0x1E);
            game->new_game(3);
            run_frames(*game, 1);
            std::size_t doors = 0;
            game->world().for_each([&](const Item& i) { doors += is_auto_door(i); });
            if (doors != auto_links.size()) {
                std::fprintf(stderr, "seed %u: %zu automatic doors for %zu links\n", seed, doors, auto_links.size());
            }
            CHECK(doors == auto_links.size());
        }
        auto game = play("walking");
        World& w = game->world();
        std::vector<ObjId> doors;  // (still shut)
        w.for_each([&](const Item& i) {
            if (is_auto_door_or_open(i)) doors.push_back(i.id);
        });
        for (ObjId d : doors) w.destroy(d);
        std::map<ObjId, std::array<int, 5>> snap;
        w.for_each([&](const Item& i) { if (i.parent == 0) snap[i.id] = {i.shape, i.frame, i.x, i.y, i.z}; });
        auto find = [&](std::uint16_t shape, const gen::Spot& at) {
            ObjId id = 0;
            w.for_each([&](const Item& i) {
                if (!id && i.parent == 0 && i.shape == shape && i.x == at.x && i.y == at.y) id = i.id;
            });
            return id;
        };
        // A spot of the walk within `range` of a point (x and y).
        auto near = [](const auto& seen, const gen::Spot& at, std::int32_t range) {
            for (const auto& [x, y, z] : seen) {
                if (std::abs(x - at.x) <= range && std::abs(y - at.y) <= range) return true;
            }
            return false;
        };
        // A room reached: the player's box inside it; for a mission, whose
        // rooms touch (an L-shaped room's box takes in some of its
        // neighbour), at its entrance.
        auto room_reached = [&](const auto& seen, int room_index) {
            const gen::Room& rm = level.rooms[static_cast<std::size_t>(room_index)];
            if (mission_source && room_index > 0) return near(seen, gen::entry(level, room_index), 32);
            return reached_in(seen, rm.x0, rm.y0, rm.x1, rm.y1);
        };
        std::vector<int> order;
        CHECK(gen::check_solvable(level, &order).empty());
        CHECK(order.size() == level.locks.size());
        for (int k : order) {
            const gen::Lock& lock = level.locks[static_cast<std::size_t>(k)];
            w.teleport(1, level.start.x, level.start.y, level.start.z, w.current_map());
            auto seen = walk_area(w, level.lifts);
            const bool barred = !room_reached(seen, lock.room);
            // A monitor stands on a desk: used from in front of it.
            const std::int32_t key_range = lock.kind == gen::LockKind::kKeypadDoor ? 128 : 64;
            const bool key_reached =
                near(seen, lock.key, key_range) && (!lock.reader_shape || near(seen, lock.reader, 64));
            std::printf("  %s %u: %s, key %s\n", gen::lock_name(lock.kind), lock.number,
                        barred ? "bars its room" : "DOES NOT BAR ITS ROOM", key_reached ? "reached" : "NOT REACHED");
            CHECK(barred && key_reached);
            if (!key_reached) {
                std::fprintf(stderr, "seed %u: key at (%d, %d) %s, reader at (%d, %d) %s; rooms reached:", seed,
                             lock.key.x, lock.key.y, near(seen, lock.key, 64) ? "reached" : "not reached",
                             lock.reader.x, lock.reader.y, near(seen, lock.reader, 64) ? "reached" : "not reached");
                for (std::size_t r = 0; r < level.rooms.size(); ++r) {
                    const gen::Room& room = level.rooms[r];
                    if (reached_in(seen, room.x0, room.y0, room.x1, room.y1)) std::fprintf(stderr, " %zu", r);
                }
                std::fprintf(stderr, "\n");
            }
            // An alarm rung on the way (a camera's): the doors keep shut until
            // it is switched off at an alarm box, as the player would.
            if (w.state.alert_active) {
                ObjId box = 0;
                w.for_each([&](const Item& i) {
                    if (!box && i.parent == 0 && i.shape == 0x477) box = i.id;
                });
                CHECK(box != 0);
                if (const Item* bi = w.get(box)) {
                    w.teleport(1, bi->x + 48, bi->y + 48, 0, w.current_map());
                    run_frames(*game, 30);
                    use_item(w, box);
                    run_frames(*game, 60);
                }
                CHECK(!w.state.alert_active);
            }
            // Using the key.
            const ObjId key = find(lock.key_shape, lock.key);
            CHECK(key != 0);
            if (!key) break;
            if (lock.kind == gen::LockKind::kCardDoor) {
                // The card can be seen (issue #52: a card behind a room's
                // near wall, drawn over it, was never found): most of its
                // pixels on top in the game's view centred on it (the player
                // passing in front of it aside).
                {
                    const int sw = Game::kScreenWidth, sh = Game::kScreenHeight;
                    const Camera on_card{world_from_usecode(lock.key.x), world_from_usecode(lock.key.y), lock.key.z};
                    const auto list = build_display_list(w, game->shapes(), on_card, sw, sh);
                    int own = 0, on_top = 0;
                    std::set<std::uint16_t> over;  // the shapes drawn over it
                    for (const DrawItem& d : list) {
                        if (d.item->id != key) continue;
                        for (int y = std::max(d.top, 0); y <= std::min(d.bottom, sh - 1); ++y) {
                            for (int x = std::max(d.left, 0); x <= std::min(d.right, sw - 1); ++x) {
                                const auto hits = pick(list, x, y);
                                bool mine = false;
                                for (std::size_t h : hits) mine = mine || list[h].item->id == key;
                                if (!mine) continue;
                                ++own;
                                const Item& top = *list[hits.back()].item;
                                if (top.id == key || top.id == 1) ++on_top;
                                else over.insert(top.shape);
                            }
                        }
                    }
                    const bool visible = own > 0 && on_top * 2 >= own;
                    std::printf("  card %u at (%d, %d): %d of its %d pixels seen\n", lock.number, lock.key.x,
                                lock.key.y, on_top, own);
                    if (!visible) {
                        std::fprintf(stderr, "seed %u: card %u drawn over by shapes", seed, lock.number);
                        for (std::uint16_t s : over) std::fprintf(stderr, " 0x%03X", s);
                        std::fprintf(stderr, "\n");
                    }
                    CHECK(visible);
                }
                w.teleport(1, lock.key.x, lock.key.y, lock.key.z, w.current_map());
                run_frames(*game, 2);
                // Picked up as the selection mode does (S, then Enter).
                // (families 10 to 13 are taken, start_selection).
                const ShapeInfo* info = w.shape_info(lock.key_shape);
                CHECK(info && info->family >= 10 && info->family <= 13);
                CHECK(add_item_cru(w, key, false));
                run_frames(*game, 30);
                CHECK((w.state.keycards >> lock.number) & 1);
                const ObjId reader = find(lock.reader_shape, lock.reader);
                CHECK(reader != 0);
                if (!reader) break;
                use_item(w, reader);
            } else if (lock.kind == gen::LockKind::kKeypadDoor) {
                // The monitor shows the code its VALUEBOX drew when the map loaded.
                const Item* box = w.get(find(0x251, lock.code_box));
                if (!box) {
                    std::fprintf(stderr, "seed %u: no VALUEBOX at (%d, %d) for keypad %u; VALUEBOXes:", seed, lock.code_box.x,
                                 lock.code_box.y, lock.number);
                    w.for_each([&](const Item& i) {
                        if (i.shape == 0x251) std::fprintf(stderr, " (%d, %d, %d) q 0x%X", i.x, i.y, i.z, i.quality);
                    });
                    std::fprintf(stderr, "\n");
                }
                CHECK(box != nullptr);
                if (!box) break;
                const int code = box->npc_number + ((box->map_number & 3) << 8);
                CHECK(code >= 100 && code <= 999);
                use_item(w, key);
                run_frames(*game, 3);
                const auto* computer = dynamic_cast<const ComputerGump*>(game->screen());
                CHECK(computer && computer->text().find(std::to_string(code)) != std::string::npos);
                if (computer) std::printf("    monitor: \"%s\"\n", computer->text().c_str());
                for (int i = 0; i < 30 && game->screen(); ++i) {
                    game->key(0x01, false, true, 0, 0x1B);
                    game->key(0x01, false, false, 0, 0x1B);
                    run_frames(*game, 2);
                }
                CHECK(!game->screen());
                // The code typed on the keypad.
                const ObjId keypad = find(lock.reader_shape, lock.reader);
                CHECK(keypad != 0);
                if (!keypad) break;
                use_item(w, keypad);
                run_frames(*game, 3);
                const auto* pad = dynamic_cast<const KeypadGump*>(game->screen());
                CHECK(pad && pad->code() == code);
                for (const char c : std::to_string(code)) {
                    const auto scancode = static_cast<std::uint8_t>(c == '0' ? 0x0B : 0x02 + (c - '1'));
                    game->key(scancode, false, true, 0, static_cast<std::uint8_t>(c));
                    game->key(scancode, false, false, 0, static_cast<std::uint8_t>(c));
                    game->update(kFrameUs);
                }
                game->key(0x1C, false, true, 0, 0x0D);
                game->key(0x1C, false, false, 0, 0x0D);
                game->update(kFrameUs);
            } else {
                use_item(w, key);
            }
            run_frames(*game, 180);
            w.teleport(1, level.start.x, level.start.y, level.start.z, w.current_map());
            seen = walk_area(w, level.lifts);
            const bool open = room_reached(seen, lock.room);
            if (!open) {
                const ObjId barrier = find(lock.barrier_shape, lock.barrier);
                const Item* bi = w.get(barrier);
                std::fprintf(stderr, "seed %u: %s %u still shut: barrier %u shape 0x%X frame %u quality 0x%X, player at (%d, %d, %d), %s, %d hit points\n", seed,
                             gen::lock_name(lock.kind), lock.number, barrier, bi ? bi->shape : 0,
                             bi ? bi->frame : 0, bi ? bi->quality : 0, w.get(1)->x, w.get(1)->y, w.get(1)->z, w.is_dead(1) ? "dead" : "alive", w.npc_hp(1));
                std::fprintf(stderr, "  alarm %s, %zu spots walked\n", w.state.alert_active ? "on" : "off", seen.size());
                w.for_each([&](const Item& i) {
                    if (i.parent != 0) return;
                    auto it = snap.find(i.id);
                    const std::array<int, 5> now{i.shape, i.frame, i.x, i.y, i.z};
                    if (it == snap.end() || it->second != now)
                        std::fprintf(stderr, "  changed %u: 0x%X/%d at (%d, %d, %d) family %d npc %zu quality 0x%X mapnum 0x%X npcnum 0x%X was 0x%X/%d\n", i.id, i.shape, i.frame, i.x, i.y, i.z, w.shape_info(i.shape) ? w.shape_info(i.shape)->family : -1, w.npc_record(i.id).size(), i.quality, i.map_number, i.npc_number, it == snap.end() ? -1 : it->second[0], it == snap.end() ? -1 : it->second[1]);
                });
            }
            CHECK(open);
        }
        w.teleport(1, level.start.x, level.start.y, level.start.z, w.current_map());
        const auto seen = walk_area(w, level.lifts);
        for (std::size_t r = 0; r < level.rooms.size(); ++r) {
            const bool ok = room_reached(seen, static_cast<int>(r));
            if (!ok) std::fprintf(stderr, "seed %u: room %zu not reached on foot\n", seed, r);
            CHECK(ok);
        }
        CHECK(reached_in(seen, level.exit.x - 64, level.exit.y - 64, level.exit.x + 64, level.exit.y + 64));
        // The supplies (medikits, clips, a battery), within the player's reach.
        int supplies_reached = 0;
        for (const gen::Spot& at : level.supplies) {
            const bool ok = near(seen, {at.x + 24, at.y + 24, 0}, 64);
            if (!ok) std::fprintf(stderr, "seed %u: supply at (%d, %d) not reached\n", seed, at.x, at.y);
            supplies_reached += ok;
        }
        if (!level.supplies.empty()) std::printf("  supplies: %d of %zu reached\n", supplies_reached, level.supplies.size());
        CHECK(supplies_reached == static_cast<int>(level.supplies.size()));
        CHECK(game->machine().faults().empty());
    }

    // The minefield: a mine of the field, walked onto from a side reached on
    // foot, 64 to 192 units away (the player's centre on the mine's line,
    // no other mine on the way), blows up and hurts (not to death: one
    // blast does not set off the next).
    if (!level.mines.empty()) {
        auto game = play("mine");
        World& w = game->world();
        // Every door open (taken out), locked ones too.
        std::vector<ObjId> doors;
        w.for_each([&](const Item& i) {
            const bool barrier = std::any_of(level.locks.begin(), level.locks.end(), [&](const gen::Lock& l) {
                return i.shape == l.barrier_shape && i.x == l.barrier.x && i.y == l.barrier.y;
            });
            if (i.parent == 0 && (is_auto_door_or_open(i) || barrier)) doors.push_back(i.id);
        });
        for (ObjId d : doors) w.destroy(d);
        const auto seen = walk_area(w, level.lifts);
        std::vector<std::pair<std::int32_t, std::int32_t>> sides;
        for (std::int32_t d = 64; d <= 192; d += 16) {
            for (const auto& [sx, sy] : {std::pair{1, 0}, std::pair{-1, 0}, std::pair{0, 1}, std::pair{0, -1}}) sides.push_back({sx * d, sy * d});
        }
        bool tried = false;
        for (const gen::Spot& m : level.mines) {
            ObjId mine = 0;
            w.for_each([&](const Item& i) {
                if (i.shape == 0x29F && i.x == m.x && i.y == m.y) mine = i.id;
            });
            CHECK(mine != 0);
            for (const auto& [dx, dy] : sides) {
                if (!mine || tried) break;
                // A position reached on foot (on the walk's grid of 16 units).
                const std::int32_t tx = m.x + 8 + dx, ty = m.y + 8 + dy;
                const auto it_seen = std::find_if(seen.begin(), seen.end(), [&](const auto& at) {
                    return std::abs(std::get<0>(at) - tx) <= 8 && std::abs(std::get<1>(at) - ty) <= 8 && std::get<2>(at) == 0;
                });
                if (it_seen == seen.end()) continue;
                // No other mine of the field on the way (the walk's search
                // steps over them).
                const std::int32_t cx = std::get<0>(*it_seen) - 24, cy = std::get<1>(*it_seen) - 24;
                const std::int32_t mx = m.x - 16, my = m.y - 16;
                const bool crossed = std::any_of(level.mines.begin(), level.mines.end(), [&](const gen::Spot& o) {
                    const std::int32_t ox = o.x - 16, oy = o.y - 16;
                    if (o.x == m.x && o.y == m.y) return false;
                    return dx ? std::abs(oy - cy) < 48 && ox >= std::min(cx, mx) - 40 && ox <= std::max(cx, mx) + 40
                              : std::abs(ox - cx) < 48 && oy >= std::min(cy, my) - 40 && oy <= std::max(cy, my) + 40;
                });
                if (crossed) continue;
                tried = true;
                w.teleport(1, std::get<0>(*it_seen), std::get<1>(*it_seen), 0, w.current_map());
                run_frames(*game, 2);
                const int hp = w.npc_hp(1);
                const Item* it = w.get(mine);
                walk_until(*game, -dx, -dy, 90, [&] { return it->frame >= 2; });
                run_frames(*game, 60);
                std::printf("  mine at (%d, %d) walked onto: frame %u status %04X, hit points %d -> %u\n", m.x, m.y,
                            it->frame, it->flags, hp, w.npc_hp(1));
                CHECK(it->frame >= 2 && (it->flags & 0x40) && !w.is_dead(1) && w.npc_hp(1) < hp);
            }
        }
        if (!tried) std::fprintf(stderr, "seed %u: no mine of the field walked onto from a side reached on foot\n", seed);
        CHECK(tried);
        CHECK(game->machine().faults().empty());
    }

    // An explosive barrel, shot, blows up.
    if (!level.barrels.empty()) {
        auto game = play("barrel");
        World& w = game->world();
        const gen::Spot b = level.barrels.front();
        ObjId barrel = 0;
        w.for_each([&](const Item& i) {
            if (i.shape == 0xAA && i.x == b.x && i.y == b.y) barrel = i.id;
        });
        CHECK(barrel != 0);
        if (barrel) {
            w.teleport(1, b.x + 160, b.y, 0, w.current_map());
            run_frames(*game, 2);
            for (int k = 0; k < 12 && w.get(barrel) && w.get(barrel)->shape == 0xAA; ++k) {
                apply_damage(game->kernel(), w, game->animations(), barrel, 1, 0, 30, 2);
                run_frames(*game, 10);
            }
            run_frames(*game, 60);
            const Item* left = w.get(barrel);
            std::printf("  barrel at (%d, %d) shot: %s\n", b.x, b.y, left && left->shape == 0xAA ? "still there" : "blown up");
            CHECK(!left || left->shape != 0xAA);
        }
        CHECK(game->machine().faults().empty());
    }

    // The lifts, ridden.
    for (const gen::Lift& lift : level.lifts) {
        auto game = play("lift");
        check_lift(*game, lift, seed);
        CHECK(game->machine().faults().empty());
    }

    // A door opens when the player comes near.
    {
        auto game = play("door");
        World& w = game->world();
        ObjId door = 0;
        w.for_each([&](const Item& i) {
            if (!door && is_auto_door(i)) door = i.id;
        });
        CHECK(door != 0);
        if (door) {
            const Item before = *w.get(door);
            const bool along_x = before.shape == kDoorShapes[0];
            // 80 units in front of the door's centre, inside its egg's area.
            const std::int32_t x = along_x ? before.x - 24 : before.x + 80;
            const std::int32_t y = along_x ? before.y + 80 : before.y - 24;
            w.teleport(1, x, y, before.z, w.current_map());
            run_frames(*game, 90);
            const Item* after = w.get(door);
            CHECK(!after || after->shape != before.shape || after->frame != before.frame || after->z != before.z);
            // Open: the player walks through, wholly past the door's line
            // (64 units behind it: the player is 48 units wide). Further,
            // the room's own furniture may stand there (seeds 24, 36 and 53
            // from map 13: a cabinet 112 units behind the door; the player
            // walks round it).
            run_frames(*game, 60);
            const World::Point from{x, y, w.get(1)->z};
            const World::Point to{along_x ? x : before.x - 64, along_x ? before.y - 64 : y, from.z};
            const SweepResult r = try_move(w, 1, from, to, kSweepSupportOnly | kSweepStepUp);
            const Item* blocker = w.get(r.blocker);
            if (!r.ok) {
                std::fprintf(stderr, "seed %u: through the open door: stopped at (%d, %d, %d) by shape 0x%X z %d\n",
                             seed, r.end.x, r.end.y, r.end.z, blocker ? blocker->shape : 0, blocker ? blocker->z : 0);
                // What the player stood on.
                w.for_each([&](const Item& i) {
                    if (i.id == 1 || i.parent != 0 || std::abs(i.x - from.x) > 300 || std::abs(i.y - from.y) > 300 || i.z > 16) return;
                    std::fprintf(stderr, "  near: shape 0x%X frame %d at (%d, %d, %d)\n", i.shape, i.frame, i.x, i.y, i.z);
                });
                std::fprintf(stderr, "  from (%d, %d, %d)\n", from.x, from.y, from.z);
            }
            CHECK(r.ok);
        }
        CHECK(game->machine().faults().empty());
    }

    // Every automatic door opens in front of the player who walks up to it
    // (from 160 units, on the side that the camera sees: south or east;
    // the bot found joint doors that never opened).
    if (mission_source) {
        std::vector<Item> doors;
        {
            auto game = play("doors");
            game->world().for_each([&](const Item& i) {
                if (is_auto_door(i)) doors.push_back(i);
            });
        }
        int opened = 0;
        for (const Item& before : doors) {
            auto game = play("doors");
            World& w = game->world();
            const bool along_x = before.shape == kDoorShapes[0];
            // From 160 units, else nearer (furniture there), down to 80; on
            // the side the camera sees, else on the other.
            bool placed_there = false;
            int side = 1;
            for (const int s : {1, -1}) {
                for (std::int32_t d = 160; d >= 80 && !placed_there; d -= 16) {
                    const std::int32_t x = along_x ? before.x - 24 : before.x + s * d;
                    const std::int32_t y = along_x ? before.y + s * d : before.y - 24;
                    w.teleport(1, x, y, before.z, w.current_map());  // (a door upstairs: z 96)
                    run_frames(*game, 30);
                    placed_there = std::abs(w.get(1)->x - x) <= 8 && std::abs(w.get(1)->y - y) <= 8;
                    if (placed_there) side = s;
                }
            }
            if (!placed_there) std::fprintf(stderr, "seed %u: no place in front of door 0x%03X at (%d, %d)\n", seed, before.shape, before.x, before.y);
            walk_until(*game, along_x ? 0 : -side, along_x ? -side : 0, 150, [&] {
                const Item* d = w.get(before.id);
                return !d || d->shape != before.shape || d->frame != before.frame || d->z != before.z;
            });
            const Item* after = w.get(before.id);
            const bool open = !after || after->shape != before.shape || after->frame != before.frame || after->z != before.z;
            if (!open) {
                const Item* pl = w.get(1);
                std::fprintf(stderr, "seed %u: door 0x%03X at (%d, %d, %d) link 0x%02X shut, the player at (%d, %d, %d)\n", seed,
                             before.shape, before.x, before.y, before.z, before.quality & 0xFF, pl->x, pl->y, pl->z);
            }
            opened += open;
            CHECK(open);
        }
        std::printf("  doors: %d of %zu open when walked up to\n", opened, doors.size());
    }

    // Pictures of a mission's rooms (--shots): from where the player comes
    // in, with the guards, on a large view.
    if (!shots_dir.empty() && mission_source) {
        auto game = play("room shots", true, 1);
        World& w = game->world();
        Surface8 view(1280, 960);
        Surface8 screen(Game::kScreenWidth, Game::kScreenHeight);
        for (std::size_t k = 0; k < level.rooms.size(); ++k) {
            const gen::Spot in = k == 0 ? level.start : gen::entry(level, static_cast<int>(k));
            w.teleport(1, in.x, in.y, in.z, w.current_map());
            run_frames(*game, 45);
            game->render(view);
            const std::string name = "mission" + std::to_string(seed) + "-room" + std::to_string(k);
            write_png(shots_dir / (name + ".png"), view, game->palette());
            // As the player sees it, at the game's own resolution.
            game->render(screen);
            write_png(shots_dir / (name + "-screen.png"), screen, game->palette());
        }
    }

    // Pictures of the locks and keys (--shots): the player beside each.
    if (!shots_dir.empty()) {
        auto game = play("shots");
        World& w = game->world();
        Surface8 screen(Game::kScreenWidth, Game::kScreenHeight);
        auto shoot = [&](const gen::Spot& at, std::int32_t dx, std::int32_t dy, const std::string& name) {
            w.teleport(1, at.x + dx, at.y + dy, at.z >= 96 ? 96 : 0, w.current_map());
            run_frames(*game, 40);
            game->render(screen);
            write_png(shots_dir / ("seed" + std::to_string(seed) + "-" + name + ".png"), screen, game->palette());
        };
        for (std::size_t k = 0; k < level.locks.size(); ++k) {
            const gen::Lock& lock = level.locks[k];
            const std::string n = std::to_string(k) + "-" + std::to_string(static_cast<int>(lock.kind));
            shoot(lock.key, 40, 80, n + "-key");
            shoot(lock.kind == gen::LockKind::kCardDoor ? lock.reader : lock.barrier, 60, 60, n + "-lock");
        }
        for (std::size_t k = 0; k < level.lifts.size(); ++k) {
            const gen::Lift& lift = level.lifts[k];
            shoot(lift.bottom, 0, 0, "lift" + std::to_string(k) + "-bottom");
            shoot(lift.top, 0, 0, "lift" + std::to_string(k) + "-top");
        }
    }

    // The guards: each one appears when the player comes into its room, of
    // its type, from its lowest difficulty only, and attacks the player. In
    // a mission, the designers' posts are kept as they stand: one now and
    // then never fires (open question, docs/GENERATEUR.md); 4 rooms in 5 must
    // fire, and the silent ones are listed.
    int guarded_rooms = 0, silent_rooms = 0;
    for (const int difficulty : {1, 3}) {
        std::set<int> rooms;
        for (const gen::Guard& g : level.guards) {
            if (g.room != level.exit_room) rooms.insert(g.room);
        }
        for (const int room_index : rooms) {
            auto game = std::make_unique<Game>(data, test_saves(data), mod);
            game->set_start(levels[0].map, 0x1E);
            game->new_game(difficulty);
            World& w = game->world();
            // Each NPC where it is first seen: where it appeared.
            std::map<ObjId, std::tuple<std::uint16_t, std::int32_t, std::int32_t, std::int32_t>> born;
            auto step = [&](int frames) {
                for (int f = 0; f < frames; ++f) {
                    game->update(kFrameUs);
                    for (ObjId id = 2; id <= 0xFF; ++id) {
                        const Item* a = w.get(id);
                        if (a && !born.count(id)) born[id] = {a->shape, a->x, a->y, a->z};
                    }
                }
            };
            step(120);
            const gen::Room& room = level.rooms[static_cast<std::size_t>(room_index)];
            const gen::Spot in = gen::entry(level, room_index);
            w.teleport(1, in.x, in.y, in.z, w.current_map());
            const int hp = w.npc_hp(1);
            step(240);
            // A post far in a large room is out of the fast area from the
            // doorway: the player walks towards it (to 192 units, on the
            // doorway's side), as in play, then comes back.
            {
                bool moved = false;
                for (const gen::Guard& g : level.guards) {
                    if (g.room != room_index || g.min_difficulty > difficulty) continue;
                    const double dx = in.x - g.place.x, dy = in.y - g.place.y, d = std::max(1.0, std::hypot(dx, dy));
                    if (d <= 400) continue;
                    w.teleport(1, g.place.x + static_cast<std::int32_t>(dx * 192 / d),
                               g.place.y + static_cast<std::int32_t>(dy * 192 / d), in.z, w.current_map());
                    step(60);
                    moved = true;
                }
                if (moved) {
                    w.teleport(1, in.x, in.y, in.z, w.current_map());
                    step(30);
                }
            }
            int expected = 0, appeared = 0;
            std::vector<ObjId> actors;
            for (const gen::Guard& g : level.guards) {
                if (g.room != room_index) continue;
                bool seen = false;
                for (const auto& [id, at] : born) {
                    const auto& [s, x, y, z] = at;
                    // At its post, whatever its shape: its type's, or that
                    // of another of its stances (a guard kneeling to shoot).
                    (void)s;
                    if (std::abs(x - g.place.x) <= 24 && std::abs(y - g.place.y) <= 24 &&
                        std::abs(z - g.place.z) <= 24) {
                        seen = true;
                        actors.push_back(id);
                    }
                }
                const bool wanted = g.min_difficulty <= difficulty;
                expected += wanted;
                appeared += seen;
                if (seen != wanted) {
                    std::fprintf(stderr, "seed %u: guard %u (type %d, from difficulty %d) %s at difficulty %d\n",
                                 seed, g.link, g.npc_type, g.min_difficulty, seen ? "appears" : "does not appear",
                                 difficulty);
                    std::fprintf(stderr, "  post (%d, %d, %d)\n", g.place.x, g.place.y, g.place.z);
                    // What stands on the post (the NPC is put aside).
                    w.for_each([&](const Item& i) {
                        const ShapeInfo* si = w.shape_info(i.shape);
                        if (!si || i.parent != 0 || i.id < 256 || !si->is(ShapeInfo::kSolid)) return;
                        if (i.x - si->footpad_x * 16 < g.place.x + 72 && g.place.x - 120 < i.x &&
                            i.y - si->footpad_y * 16 < g.place.y + 72 && g.place.y - 120 < i.y && i.z < g.place.z + 64 &&
                            g.place.z <= i.z + si->footpad_z * 8) {
                            std::fprintf(stderr, "  on it: shape 0x%X frame %u at (%d, %d, %d)\n", i.shape, i.frame, i.x, i.y, i.z);
                        }
                    });
                    for (const auto& [id, at] : born) {
                        const auto& [s, x, y, z] = at;
                        if (std::abs(x - g.place.x) <= 200 && std::abs(y - g.place.y) <= 200) {
                            std::fprintf(stderr, "  born near: %u shape 0x%X at (%d, %d, %d)\n", id, s, x, y, z);
                        }
                    }
                }
                CHECK(seen == wanted);
            }
            // Shot at from the doorway, or else on walking up to a guard (to
            // 160 units of it, on the doorway's side).
            bool hurt = false, closer = false;
            auto wait_hurt = [&](int frames) {
                for (int f = 0; f < frames && !hurt; ++f) {
                    game->update(kFrameUs);
                    hurt = w.is_dead(1) || w.npc_hp(1) < hp;
                }
            };
            if (expected > 0) wait_hurt(600);
            // Walking up to a guard: from the doorway's side, then round it
            // (furniture may hide the player from one side).
            if (expected > 0 && !hurt && !actors.empty() && w.get(actors.front())) {
                const Item a = *w.get(actors.front());
                const double dx = in.x - a.x, dy = in.y - a.y, d = std::max(1.0, std::hypot(dx, dy));
                const std::int32_t sides[5][2] = {{static_cast<std::int32_t>(dx * 160 / d), static_cast<std::int32_t>(dy * 160 / d)},
                                                  {160, 0}, {-160, 0}, {0, 160}, {0, -160}};
                closer = true;
                for (const auto& s : sides) {
                    if (hurt) break;
                    w.teleport(1, a.x + s[0], a.y + s[1], in.z, w.current_map());
                    wait_hurt(400);
                }
            }
            std::printf("  difficulty %d, room %d: %d guard(s) of %d appear%s%s\n", difficulty, room_index, appeared,
                        expected, expected ? (hurt ? ", the player is shot at" : ", THE PLAYER IS NOT SHOT AT") : "",
                        closer ? " (walking up)" : "");
            if (expected > 0 && !hurt) {
                const Item& p = *w.get(1);
                std::fprintf(stderr, "seed %u, room %d (%d..%d, %d..%d, z %d): player (%d, %d, %d)", seed, room_index,
                             room.x0, room.x1, room.y0, room.y1, room.z, p.x, p.y, p.z);
                for (ObjId id : actors) {
                    const Item* a = w.get(id);
                    if (a) {
                        std::fprintf(stderr, "; NPC %u shape 0x%X at (%d, %d, %d) dead %d", id, a->shape, a->x, a->y,
                                     a->z, w.is_dead(id));
                    }
                }
                std::fprintf(stderr, "\n");
            }
            if (expected > 0) {
                ++guarded_rooms;
                if (!hurt) ++silent_rooms;
                if (!mission_source) CHECK(hurt);
            }
            CHECK(game->machine().faults().empty());
        }
    }
    if (mission_source) {
        if (silent_rooms) std::printf("  %d guarded room(s) of %d silent\n", silent_rooms, guarded_rooms);
        CHECK(silent_rooms * 5 <= guarded_rooms);
    }

    // Cameras: the guards a room's camera calls are not there when the
    // player comes in, and come when the camera sees him (in front of it,
    // into the room).
    {
        std::set<int> rooms;
        for (const gen::Guard& g : level.reinforcements) rooms.insert(g.room);
        for (const int room_index : rooms) {
            auto game = std::make_unique<Game>(data, test_saves(data), mod);
            game->set_start(levels[0].map, 0x1E);
            game->new_game(3);
            World& w = game->world();
            run_frames(*game, 120);
            auto called_near = [&](const gen::Guard& g, const std::set<ObjId>* besides) {
                for (ObjId id = 2; id <= 0xFF; ++id) {
                    const Item* a = w.get(id);
                    if (!a || (besides && besides->count(id))) continue;
                    if (std::abs(a->x - g.place.x) <= 160 && std::abs(a->y - g.place.y) <= 160) return true;
                }
                return false;
            };
            std::vector<const gen::Guard*> calls;
            for (const gen::Guard& g : level.reinforcements) {
                if (g.room == room_index) calls.push_back(&g);
            }
            // Not there from the start (no NPC on its post).
            for (const gen::Guard* g : calls) {
                bool on_post = false;
                for (ObjId id = 2; id <= 0xFF; ++id) {
                    const Item* a = w.get(id);
                    on_post = on_post || (a && std::abs(a->x - g->place.x) <= 24 && std::abs(a->y - g->place.y) <= 24);
                }
                CHECK(!on_post);
            }
            // The player kept alive: the room's own guards shoot at him while
            // he waits for the camera to see him (three of them killed him
            // first at difficulty 3, seed 6).
            const std::uint16_t full = w.npc_hp(1);
            auto run_alive = [&](int frames) {
                for (int f = 0; f < frames; ++f) {
                    game->update(kFrameUs);
                    if (!w.is_dead(1)) w.set_npc_word(1, 0x00, full);
                }
            };
            const gen::Spot in = gen::entry(level, room_index);
            w.teleport(1, in.x, in.y, in.z, w.current_map());
            // A guard the camera calls stands on its post for a few frames,
            // then runs at the player. The camera may see him from the doorway
            // already (seed 75: both came at frame 110 of 120): those are
            // spotted on coming in, and kept from being sent away below. (Its
            // MONSTER place gone: not an own guard running across the post.)
            std::vector<bool> seen(calls.size());
            std::set<ObjId> called;
            auto post_used = [&](const gen::Guard& g) {
                bool left = false;
                w.for_each([&](const Item& i) {
                    left = left || (i.shape == 0x4D0 && i.frame == 0 && (i.quality & 0xFF) == g.link &&
                                    std::abs(i.x - g.place.x) <= 24 && std::abs(i.y - g.place.y) <= 24);
                });
                return !left;
            };
            for (int f = 0; f < 120; ++f) {
                run_alive(1);
                for (std::size_t k = 0; k < calls.size(); ++k) {
                    if (!post_used(*calls[k])) continue;
                    for (ObjId id = 2; id <= 0xFF; ++id) {
                        const Item* a = w.get(id);
                        if (a && std::abs(a->x - calls[k]->place.x) <= 24 && std::abs(a->y - calls[k]->place.y) <= 24) {
                            seen[k] = true;
                            called.insert(id);
                        }
                    }
                }
            }
            // The room's own guards, there on coming in.
            std::set<ObjId> there;
            for (ObjId id = 2; id <= 0xFF; ++id) {
                const Item* a = w.get(id);
                if (!a) continue;
                bool own = false;
                for (const gen::Guard& g : level.guards) {
                    own = own || (std::abs(a->x - g.place.x) <= 24 && std::abs(a->y - g.place.y) <= 24);
                }
                if (own && !called.count(id)) there.insert(id);
            }
            // The room's own guards are sent far away (they are checked on
            // their own): they shot at the player round the camera and
            // destroyed it (frame 9) before it saw him (seed 6, three guards
            // at difficulty 3). (Not the called ones: their posts are 96 units
            // from an own guard's in x and y on seed 75.)
            for (ObjId id = 2; id <= 0xFF; ++id) {
                const Item* a = w.get(id);
                if (!a || a->map_number != w.current_map() || called.count(id)) continue;
                bool own = false;
                for (const gen::Guard& g : level.guards) {
                    own = own || (g.room == room_index && std::abs(a->x - g.place.x) <= 96 &&
                                  std::abs(a->y - g.place.y) <= 96);
                }
                if (own) w.teleport(id, 2048, 2048, 0, w.current_map());
            }
            std::vector<World::Point> cameras;
            w.for_each([&](const Item& i) {
                if (i.parent != 0 || (i.quality & 0xFF) != calls.front()->link) return;
                const std::string& cls = i.shape < game_data.class_names.size() ? game_data.class_names[i.shape] : "";
                if (cls.rfind("CAMERA", 0) == 0) cameras.push_back({i.x, i.y, i.z});
            });
            CHECK(!cameras.empty());
            // Each called guard, seen at its post at some time (looked for every
            // 10 frames: a guard that comes runs at the player at once, 400
            // units from its post within a second on seed 32).
            auto look = [&] {
                for (std::size_t k = 0; k < calls.size(); ++k) seen[k] = seen[k] || called_near(*calls[k], &there);
                return std::all_of(seen.begin(), seen.end(), [](bool b) { return b; });
            };
            for (const World::Point& c : cameras) {
                // Round it, nearer then farther, on the room's floor.
                bool done = false;
                for (const int r : {160, 288}) {
                    for (const auto& d : {std::pair{0, 1}, std::pair{1, 0}, std::pair{1, 1}, std::pair{-1, 1},
                                          std::pair{1, -1}, std::pair{0, -1}, std::pair{-1, 0}, std::pair{-1, -1}}) {
                        if (done) break;
                        w.teleport(1, c.x + d.first * r, c.y + d.second * r, in.z, w.current_map());
                        for (int q = 0; q < 6 && !done; ++q) {
                            run_alive(10);
                            done = look();
                        }
                    }
                }
            }
            const int came = static_cast<int>(std::count(seen.begin(), seen.end(), true));
            // A room's alarm box, on the cameras' link: the camera rang it.
            ObjId box = 0;
            w.for_each([&](const Item& i) {
                if (i.parent == 0 && i.shape == 0x477 && (i.quality & 0xFF) == calls.front()->link) box = i.id;
            });
            if (box) {
                std::printf("  room %d: the alarm is %s\n", room_index, w.state.alert_active ? "on" : "OFF");
                CHECK(w.state.alert_active);
                // The player switches it off at the box.
                const Item* bi = w.get(box);
                if (bi) w.teleport(1, bi->x + 48, bi->y + 48, in.z, w.current_map());
                run_alive(30);
                use_item(w, box);
                run_alive(60);
                std::printf("  room %d: used, the alarm is %s\n", room_index, w.state.alert_active ? "STILL ON" : "off");
                CHECK(!w.state.alert_active);
            }
            std::printf("  room %d: camera(s) %zu, %d guard(s) of %zu called\n", room_index, cameras.size(), came,
                        calls.size());
            CHECK(came == static_cast<int>(calls.size()));
            CHECK(game->machine().faults().empty());
        }
    }

    // Turrets: a room's armed gun shoots at the player who comes in; its
    // panel switches it off: the player, at the panel then back where he was
    // shot at, is hurt no more. Without the guards (`armed`): the gun alone.
    {
        std::set<int> rooms;
        for (const gen::Turret& t : level.turrets) rooms.insert(t.room);
        for (const int room_index : rooms) {
            const gen::Turret& t = *std::find_if(level.turrets.begin(), level.turrets.end(),
                                                 [&](const gen::Turret& u) { return u.room == room_index; });
            auto game = std::make_unique<Game>(data, test_saves(data), armed);
            game->set_start(levels[0].map, 0x1E);
            game->new_game(1);
            World& w = game->world();
            run_frames(*game, 120);
            ObjId gun = 0, panel = 0;
            w.for_each([&](const Item& i) {
                if (i.parent != 0 || (i.quality & 0xFF) != t.link) return;
                if (i.shape == t.gun_shape) gun = i.id;
                if (i.shape == 0xA1 || i.shape == 0xA2) panel = i.id;
            });
            CHECK(gun && panel);
            if (!gun || !panel) continue;
            // The other rooms' guns go: one of them, through an opening, may
            // reach where the player stands (seeds 51 and 57, map 9).
            {
                std::set<std::uint16_t> gun_shapes;
                for (const gen::Turret& u : level.turrets) gun_shapes.insert(u.gun_shape);
                std::vector<ObjId> others;
                w.for_each([&](const Item& i) {
                    if (i.parent == 0 && gun_shapes.count(i.shape) && (i.quality & 0xFF) != t.link) others.push_back(i.id);
                });
                // And the explosive barrels: the gun blows one up by the
                // player, whose fire still hurts him once the gun is off
                // (seed 11 of version 36, map 16's climax).
                for (const gen::Spot& b : level.barrels) {
                    w.for_each([&](const Item& i) {
                        if (i.parent == 0 && i.shape == 0x0AA && i.x == b.x && i.y == b.y) others.push_back(i.id);
                    });
                }
                for (ObjId o : others) w.destroy(o);
            }
            // Shot at: from the doorway, else nearer the gun (in front of it).
            const gen::Spot in = gen::entry(level, room_index);
            std::set<int> frames;
            auto hurt_within = [&](const gen::Spot& at, int limit) {
                w.teleport(1, at.x, at.y, 0, w.current_map());
                w.set_npc_word(1, 0x00, 200);
                for (int f = 0; f < limit; ++f) {
                    game->update(kFrameUs);
                    if (const Item* g = w.get(gun)) frames.insert(g->frame);
                    if (w.is_dead(1) || w.npc_hp(1) < 200) return true;
                }
                return false;
            };
            gen::Spot where = in;
            bool hurt = hurt_within(in, 600);
            for (const auto& d : {std::pair{1, 1}, std::pair{1, 0}, std::pair{0, 1}, std::pair{-1, 1}, std::pair{1, -1}}) {
                if (hurt) break;
                where = {t.gun.x + d.first * 192, t.gun.y + d.second * 192, 0};
                hurt = hurt_within(where, 400);
            }
            std::printf("  room %d: gun 0x%X (mode %d) %s, %zu frame(s) shown\n", room_index, t.gun_shape,
                        w.get(gun) ? int{w.get(gun)->npc_number} : -1, hurt ? "shoots the player" : "DOES NOT SHOOT", frames.size());
            CHECK(hurt);
            if (!shots_dir.empty()) {
                Surface8 screen(Game::kScreenWidth, Game::kScreenHeight);
                game->render(screen);
                write_png(shots_dir / ("seed" + std::to_string(seed) + "-gun" + std::to_string(room_index) + ".png"),
                          screen, game->palette());
                { const gen::Room& rm = level.rooms[static_cast<std::size_t>(room_index)]; w.teleport(1, (rm.x0 + rm.x1) / 2, (rm.y0 + rm.y1) / 2, 0, w.current_map()); }
                run_frames(*game, 20);
                game->render(screen);
                write_png(shots_dir / ("seed" + std::to_string(seed) + "-panel" + std::to_string(room_index) + ".png"),
                          screen, game->palette());
            }
            // The panel, from in front of it.
            w.teleport(1, t.front.x, t.front.y, 0, w.current_map());
            w.set_npc_word(1, 0x00, 200);
            run_frames(*game, 10);
            use_item(w, panel);
            run_frames(*game, 90);
            const bool off = !hurt_within(where, 600);
            std::printf("  room %d: panel used, the gun %s\n", room_index, off ? "is off" : "STILL SHOOTS");
            CHECK(off);
            CHECK(game->machine().faults().empty());
        }
    }

    // Steam: the jet at a door hurts the player who walks into it (a
    // damaging shape hits what moves into it); turned, its valve shuts it:
    // the jet is gone and the same walk hurts no more. Without the guards
    // nor the guns (`calm`).
    for (const gen::Steam& st : level.steams) {
        auto game = std::make_unique<Game>(data, test_saves(data), calm);
        game->set_start(levels[0].map, 0x1E);
        game->new_game(1);
        World& w = game->world();
        run_frames(*game, 120);
        ObjId jet = 0, valve = 0;
        w.for_each([&](const Item& i) {
            if (i.parent != 0 || (i.quality & 0xFF) != st.number) return;
            if (i.shape == 0x511) jet = i.id;
            if (i.shape == 0x030) valve = i.id;
        });
        CHECK(jet && valve);
        if (!jet || !valve) continue;
        if (std::getenv("NO_LIGHT")) game->config().lighting = false;  // TEMP
        if (std::getenv("MOVE_BOX")) {  // TEMP
            w.for_each([&](const Item& i) {
                if (i.shape == 0x500 && (i.quality & 0xFF) == st.number) std::printf("    box %d\n", i.id);
            });
            ObjId box = 0;
            w.for_each([&](const Item& i) { if (i.shape == 0x500 && (i.quality & 0xFF) == st.number) box = i.id; });
            if (box) w.move_item(box, st.jet.x - 100, st.jet.y, 0);
        }
        if (const char* shift = std::getenv("SHIFT_JET")) {  // TEMP
            const int d = std::atoi(shift);
            w.move_item(jet, st.jet.x + (st.along_x ? 0 : d), st.jet.y + (st.along_x ? d : 0), 0);
        }
        // From the room's side of the jet, a walk through it toward the door.
        constexpr std::uint8_t kUp = 0x48;
        auto walk_through = [&](int frames) {
            // From 64 units, else a little further or nearer (furniture
            // there: seed 8 with the way out upstairs, a teleport onto it
            // left the player at the start).
            for (const int far : {64, 80, 48, 96, 112}) {
                const gen::Spot from = st.along_x ? gen::Spot{st.jet.x - 16, st.jet.y + far, st.jet.z}
                                                  : gen::Spot{st.jet.x + far, st.jet.y - 16, st.jet.z};
                w.teleport(1, from.x, from.y, from.z, w.current_map());
                run_frames(*game, 2);
                if (std::abs(w.get(1)->x - from.x) <= 8 && std::abs(w.get(1)->y - from.y) <= 8) break;
            }
            w.set_npc_word(1, 0x00, 200);
            run_frames(*game, 10);
            if (!shots_dir.empty() && frames > 0) {
                for (int q = 0; q < 4; ++q) {
                    Surface8 screen(Game::kScreenWidth, Game::kScreenHeight);
                    RenderStats rs;
                    game->render(screen, &rs);
                    std::printf("    render: %zu candidates, %zu drawn, %zu cycle edges\n", rs.candidates, rs.drawn, rs.cycle_edges);
                    for (const auto& [x, y] : rs.cycle_samples) std::printf("      cut: 0x%X (%d,%d,%d) before 0x%X (%d,%d,%d)\n", x->shape, x->x, x->y, x->z, y->shape, y->x, y->y, y->z);
                    write_png(shots_dir / ("seed" + std::to_string(seed) + "-steam0" + std::to_string(q) + ".png"), screen,
                              game->palette());
                    if (const Item* jj = w.get(jet)) std::printf("    jet frame %d flags %04x at (%d, %d, %d) on screen %d, player (%d, %d, %d) along_x %d\n", jj->frame, jj->flags, jj->x, jj->y, jj->z, w.is_partly_on_screen(*jj), w.get(1)->x, w.get(1)->y, w.get(1)->z, st.along_x);
                    run_frames(*game, 7);
                }
            }
            if (auto rec = w.npc_record(1); !rec.empty()) rec[npc::kDirection] = st.along_x ? 0 : 12;
            game->key(kUp, true, true, 0);
            bool hurt = false;
            for (int f = 0; f < frames && !hurt; ++f) {
                game->update(kFrameUs);
                hurt = w.is_dead(1) || w.npc_hp(1) < 200;
            }
            game->key(kUp, true, false, 0);
            return hurt;
        };
        const bool hurt = walk_through(60);
        std::printf("  steam at the door of rooms %d and %d: %s\n", level.links[static_cast<std::size_t>(st.link)].a,
                    level.links[static_cast<std::size_t>(st.link)].b, hurt ? "hurts the player" : "DOES NOT HURT");
        CHECK(hurt);
        if (!shots_dir.empty()) {
            Surface8 screen(Game::kScreenWidth, Game::kScreenHeight);
            game->render(screen);
            write_png(shots_dir / ("seed" + std::to_string(seed) + "-steam.png"), screen, game->palette());
        }
        // The valve (seen from a step toward the camera), from beside its block.
        if (!shots_dir.empty()) {
            w.teleport(1, st.front.x + 112, st.front.y + 112, 0, w.current_map());
            run_frames(*game, 10);
            Surface8 screen(Game::kScreenWidth, Game::kScreenHeight);
            game->render(screen);
            write_png(shots_dir / ("seed" + std::to_string(seed) + "-valve.png"), screen, game->palette());
        }
        w.teleport(1, st.front.x, st.front.y, 0, w.current_map());
        w.set_npc_word(1, 0x00, 200);
        run_frames(*game, 10);
        use_item(w, valve);
        run_frames(*game, 150);
        const Item* j = w.get(jet);
        const bool gone = !j || j->shape != 0x511;
        const bool off = gone && !walk_through(60);
        std::printf("  valve turned (frame %d): the steam %s\n", w.get(valve) ? int{w.get(valve)->frame} : -1,
                    off ? "is off" : gone ? "IS GONE BUT STILL HURTS" : "STILL BLOWS");
        if (gone && !off) {
            // What else hurts there: damaging shapes and scripted things by the jet.
            w.for_each([&](const Item& i) {
                const ShapeInfo* si = w.shape_info(i.shape);
                if (!si || i.parent != 0 || std::abs(i.x - st.jet.x) > 192 || std::abs(i.y - st.jet.y) > 192) return;
                if (si->is(ShapeInfo::kDamaging) || i.id < 256) {
                    std::fprintf(stderr, "seed %u: by the jet: shape 0x%X frame %u at (%d, %d, %d) id %u\n", seed, i.shape,
                                 i.frame, i.x, i.y, i.z, i.id);
                }
            });
        }
        CHECK(off);
        CHECK(game->machine().faults().empty());
    }

    // The exit teleporter: to the next level's start.
    {
        auto game = play("exit");
        World& w = game->world();
        w.teleport(1, level.exit.x, level.exit.y, level.exit.z, w.current_map());
        // A level that leads back to itself: the player is put back on its
        // start (the map is loaded again).
        bool arrived = false;
        for (int f = 0; !arrived && f < 600; ++f) {
            game->update(kFrameUs);
            const Item* p = w.get(1);
            arrived = w.current_map() == next.map && p && p->x == next.result.start.x && p->y == next.result.start.y;
        }
        run_frames(*game, 30);
        CHECK(w.current_map() == next.map);
        const Item* player = w.get(1);
        CHECK(arrived && player && player->x == next.result.start.x && player->y == next.result.start.y);
        CHECK(game->machine().faults().empty());
    }
    std::filesystem::remove_all(mod);
    std::filesystem::remove_all(calm);
    std::filesystem::remove_all(armed);
}

// --review DIR (docs/GENERATEUR.md, visual review): views drawn at random on
// the floor tiles of each generated mission, and as many on the original
// maps, the same way (the game's renderer, a large view, after a second of
// play), to compare them side by side.
std::vector<std::pair<std::int32_t, std::int32_t>> floor_spots(const gen::GameData& game_data, const Level& level,
                                                               std::vector<std::int32_t>* zs) {
    std::vector<std::pair<std::int32_t, std::int32_t>> spots;
    for (const LevelItem& f : level.items) {
        if (f.shape >= game_data.shapes.size()) continue;
        const ShapeInfo& fs = game_data.shapes[f.shape];
        if (fs.footpad_z != 0 || fs.footpad_x < 4 || fs.footpad_y < 4 || f.shape == 0x003 || f.shape == 0x00F) continue;
        if (fs.is(ShapeInfo::kEditor) || (f.z != 0 && f.z != 96)) continue;
        spots.emplace_back(f.x - fs.footpad_x * 8, f.y - fs.footpad_y * 8);
        zs->push_back(f.z);
    }
    return spots;
}

void review(const std::filesystem::path& data, const gen::GameData& game_data, std::uint32_t first, std::uint32_t count,
            const std::filesystem::path& dir, int views) {
    std::filesystem::create_directories(dir);
    std::mt19937 rng(first);
    auto shoot = [&](Game& game, int map, std::int32_t x, std::int32_t y, std::int32_t z, const std::string& name) {
        World& w = game.world();
        w.teleport(1, x, y, z, map);
        run_frames(game, 60);
        // The transmissions of a map's start: skipped.
        for (int k = 0; k < 20 && (game.movie() || game.screen()); ++k) {
            game.key(0x01, false, true, 0);
            run_frames(game, 2);
            game.key(0x01, false, false, 0);
            run_frames(game, 30);
        }
        Surface8 view(1280, 960);
        game.render(view);
        run_frames(game, 10);
        game.render(view);
        // A fade (a transmission skipped) can leave the screen palette black.
        write_png(dir / (name + ".png"), view, w.state.game_palette);
        // Where the player stands in the view (a teleport onto a floor
        // tile held by something solid leaves the player where he was).
        const Item* p = w.get(1);
        std::printf("  %s: map %d (%d, %d, %d), the player at (%d, %d, %d)\n", name.c_str(), map, x, y, z, p ? p->x : 0,
                    p ? p->y : 0, p ? p->z : 0);
    };
    for (std::uint32_t seed = first; seed < first + count; ++seed) {
        const auto mod = std::filesystem::temp_directory_path() / ("crusader_generator_review_" + std::to_string(seed));
        std::filesystem::remove_all(mod);
        std::vector<gen::GeneratedLevel> levels;
        {
            Project project(data, mod);
            std::string error;
            levels = gen::generate_mission_levels(project, game_data, seed, source_of(seed), error, mission_number);
            if (levels.empty()) {
                std::printf("seed %u: %s\n", seed, error.c_str());
                continue;
            }
            project.save();
        }
        std::vector<std::int32_t> zs;
        const auto spots = floor_spots(game_data, levels[0].result.level, &zs);
        for (const std::string& note : levels[0].result.notes) {
            if (mission_source == gen::kExpeditionSource || note.find("floor past") != std::string::npos) {
                std::printf("mission %u: %s\n", seed, note.c_str());
            }
        }
        // (Its own saves: several reviews at once would write the same autosave.)
        std::filesystem::create_directories(mod / "SAVEGAME");
        Game game(data, mod / "SAVEGAME", mod);
        game.set_start(levels[0].map, 0x1E);
        game.new_game(1);
        run_frames(game, 120);
        std::printf("mission %u: %zu floor tiles\n", seed, spots.size());
        // An expedition: along the way of each zone, from its start to its pad.
        for (std::size_t z = 0; z < levels[0].result.stages.size() && views > 0; ++z) {
            const auto& way = levels[0].result.stages[z].way;
            World& w = game.world();
            const gen::Room& zone = levels[0].result.rooms[z];
            // A dark room, before its door and once in it.
            const auto dark_at = [&](const gen::Spot& at) {
                return std::any_of(levels[0].result.level.items.begin(), levels[0].result.level.items.end(), [&](const LevelItem& i) {
                    return i.shape == 0x21A && i.quality_low() && i.z > at.z + 40 && at.x - 24 <= i.x && at.x - 24 > i.x - 256 && at.y - 24 <= i.y && at.y - 24 > i.y - 256;
                });
            };
            for (std::size_t k = 16; k + 8 < way.size(); ++k) {
                if (!dark_at(way[k])) continue;
                shoot(game, levels[0].map, way[k - 16].x, way[k - 16].y, way[k - 16].z, "dark" + std::to_string(seed) + "-" + std::to_string(z) + "-0");
                for (std::size_t q = k - 16; q < k + 8; ++q) w.teleport(1, way[q].x, way[q].y, way[q].z, levels[0].map), run_frames(game, 6);
                shoot(game, levels[0].map, way[k + 8].x, way[k + 8].y, way[k + 8].z, "dark" + std::to_string(seed) + "-" + std::to_string(z) + "-1");
                break;
            }
            // (The other views: every room lit.)
            std::vector<ObjId> tiles;
            w.for_each([&](const Item& i) { if ((i.shape == 0x21A || i.shape == 0x003) && (i.quality & 0xFF) && i.x > zone.x0 - 1024 && i.x < zone.x1 + 1024 && i.y > zone.y0 - 1024 && i.y < zone.y1 + 1024) tiles.push_back(i.id); });
            for (ObjId id : tiles) w.destroy(id);
            for (int v = 0; v <= views; ++v) {
                const gen::Spot& at = way[(way.size() - 1) * static_cast<std::size_t>(v) / static_cast<std::size_t>(views)];
                shoot(game, levels[0].map, at.x, at.y, at.z, "zone" + std::to_string(seed) + "-" + std::to_string(z) + "-" + std::to_string(v));
            }
            // What the objective asks for.
            int goals = 0;
            for (const auto& t : levels[0].result.objective.targets) {
                if (t.zone != static_cast<int>(z) || t.from.empty() || goals >= 2) continue;
                // (A card: from beside it, he would hide it.)
                const std::int32_t aside = levels[0].result.objective.kind == gen::Objective::kCards ? 64 : 0;
                shoot(game, levels[0].map, t.from.front().x + aside, t.from.front().y - aside, t.from.front().z, "goal" + std::to_string(seed) + "-" + std::to_string(z) + "-" + std::to_string(goals++));
            }
            // The energy walls, as he comes to them, and what he uses.
            const std::string of = std::to_string(seed) + "-" + std::to_string(z) + "-";
            int walls = 0, used = 0;
            for (const LevelItem& i : levels[0].result.level.items) {
                if ((i.shape != 0x329 && i.shape != 0x32A) || i.quality_low() == 0 || walls >= 2) continue;
                for (std::size_t k = 0; k < way.size(); ++k) {
                    if (std::abs(way[k].x - i.x) > 80 || std::abs(way[k].y - i.y) > 80 || std::abs(way[k].z - i.z) > 16) continue;
                    const gen::Spot& at = way[k > 8 ? k - 8 : 0];
                    shoot(game, levels[0].map, at.x, at.y, at.z, "wall" + of + std::to_string(walls++));
                    break;
                }
            }
            for (const auto& u : levels[0].result.stages[z].uses) {
                if (used < 3) shoot(game, levels[0].map, way[u.at].x, way[u.at].y, way[u.at].z, "use" + of + std::to_string(used++));
            }
        }
        if (!levels[0].result.stages.empty()) continue;
        for (int v = 0; v < views && !spots.empty(); ++v) {
            const std::size_t k = rng() % spots.size();
            shoot(game, levels[0].map, spots[k].first, spots[k].second, zs[k],
                  "mission" + std::to_string(seed) + "-" + std::to_string(v));
        }
        // Storeys: the lifts, from below and above, and the room upstairs.
        for (std::size_t q = 0; q < levels[0].result.lifts.size(); ++q) {
            const gen::Lift& l = levels[0].result.lifts[q];
            const std::string base = "mission" + std::to_string(seed) + "-lift" + std::to_string(q);
            shoot(game, levels[0].map, l.bottom.x, l.bottom.y, l.bottom.z, base + "-below");
            shoot(game, levels[0].map, l.top.x, l.top.y, l.top.z, base + "-above");
            const gen::Spot in = gen::entry(levels[0].result, l.upper_room);
            shoot(game, levels[0].map, in.x, in.y, in.z, base + "-room");
        }
        std::printf("mission %u kept in %s\n", seed, mod.string().c_str());
    }
    // The original maps: as many views, on maps drawn among those with rooms.
    std::vector<int> maps;
    for (std::size_t m = 1; m < 64 && m < game_data.maps.size(); ++m) {
        if (game_data.maps[m].items.size() > 2000) maps.push_back(static_cast<int>(m));
    }
    Game game(data, test_saves(data));
    game.set_start(1, 0x1E);
    game.new_game(1);
    run_frames(game, 120);
    for (std::uint32_t v = 0; v < count * static_cast<std::uint32_t>(views); ++v) {
        const int map = maps[rng() % maps.size()];
        std::vector<std::int32_t> zs;
        // Flattened: most floor tiles of an original map lie in its globs.
        Level flat;
        flat.items = gen::flatten(game_data.maps[static_cast<std::size_t>(map)], game_data);
        const auto spots = floor_spots(game_data, flat, &zs);
        if (spots.empty()) continue;
        const std::size_t k = rng() % spots.size();
        shoot(game, map, spots[k].first, spots[k].second, zs[k], "original-" + std::to_string(v));
    }
}

// --compare DIR [--views N]: each zone of an expedition and the same place on
// its original map, from the same spots along the way, the scenery alone (no
// NPC, no script), to find what the generator should not have taken away nor
// left in sight: SEED-ZONE-VIEW-new.png and -old.png.
void compare(const std::filesystem::path& data, const gen::GameData& game_data, std::uint32_t first, std::uint32_t count,
             const std::filesystem::path& dir, int views) {
    std::filesystem::create_directories(dir);
    const auto scenery = [&](const std::vector<LevelItem>& items, const gen::Room& room, std::int32_t dx, std::int32_t dy) {
        Level level;
        for (LevelItem i : items) {
            if (i.shape >= game_data.shapes.size() || game_data.shapes[i.shape].is(ShapeInfo::kEditor) || i.shape == 0x4D0) continue;
            // (Rooms dark till their door: lit.)
            if (i.shape == 0x21A || (i.shape == 0x133 && i.frame == 0) || ((i.shape == 0x003 || i.shape == 0x00F) && i.quality_low())) continue;
            i.x += dx, i.y += dy;
            if (i.x < room.x0 - 1024 || i.x > room.x1 + 1024 || i.y < room.y0 - 1024 || i.y > room.y1 + 1024) continue;
            level.items.push_back(i);
        }
        return level;
    };
    const auto with = [](std::vector<LevelItem> a, const std::vector<LevelItem>& b) {
        a.insert(a.end(), b.begin(), b.end());
        return a;
    };
    for (std::uint32_t seed = first; seed < first + count; ++seed) {
        const auto mod = std::filesystem::temp_directory_path() / ("crusader_generator_compare_" + std::to_string(seed));
        std::filesystem::remove_all(mod);
        Project project(data, mod);
        std::string error;
        const auto levels = gen::generate_mission_levels(project, game_data, seed, gen::kExpeditionSource, error);
        if (levels.empty()) {
            std::printf("seed %u: %s\n", seed, error.c_str());
            continue;
        }
        const gen::Result& r = levels[0].result;
        // The zones as made on maps 100, 101..., as they were on 120, 121...
        for (std::size_t z = 0; z < r.rooms.size(); ++z) {
            const gen::Room& room = r.rooms[z];
            // (With an arrival egg: without one the game goes back to the map
            // it comes from, whose fights then went on in the next one, and
            // took floors and walls away.)
            Level made = scenery(with(r.level.items, r.backdrop), room, 0, 0);
            Level was = scenery(gen::flatten(game_data.maps[static_cast<std::size_t>(room.source_map)], game_data), room, room.x0 - room.source.x, room.y0 - room.source.y);
            for (Level* level : {&made, &was}) {
                LevelItem egg;
                egg.shape = 0x194, egg.frame = 1, egg.quality = 0x1E;
                egg.x = r.stages[z].in.x, egg.y = r.stages[z].in.y, egg.z = r.stages[z].in.z;
                level->items.push_back(egg);
            }
            project.store_map(100 + z, made);
            project.store_map(120 + z, was);
        }
        project.save();
        std::filesystem::create_directories(mod / "SAVEGAME");
        Game game(data, mod / "SAVEGAME", mod);
        game.set_start(levels[0].map, 0x1E);
        game.new_game(1);
        run_frames(game, 120);
        World& w = game.world();
        for (std::size_t z = 0; z < r.stages.size(); ++z) {
            const auto& way = r.stages[z].way;
            for (int v = 0; v <= views; ++v) {
                // (Off the pads, 8 units high, that the original has elsewhere.)
                const std::size_t off = std::min<std::size_t>(12, (way.size() - 1) / 2);
                const gen::Spot& at = way[off + (way.size() - 1 - 2 * off) * static_cast<std::size_t>(v) / static_cast<std::size_t>(views)];
                for (int old = 0; old < 2; ++old) {
                    // (By the game's own change of map, which ends what goes on
                    // here: a bare teleport left processes that moved a floor
                    // tile of the next map.)
                    const int map = static_cast<int>((old ? 120 : 100) + z);
                    start_switch_map(game.kernel(), w, map);
                    for (int k = 0; k < 60 && w.current_map() != map; ++k) run_frames(game, 1);
                    w.teleport(1, at.x, at.y, at.z, map);
                    run_frames(game, 60);
                    for (int k = 0; k < 20 && (game.movie() || game.screen()); ++k) {
                        game.key(0x01, false, true, 0);
                        run_frames(game, 2);
                        game.key(0x01, false, false, 0);
                        run_frames(game, 30);
                    }
                    Surface8 view(1280, 960);
                    game.render(view);
                    run_frames(game, 10);
                    game.render(view);
                    write_png(dir / (std::to_string(seed) + "-" + std::to_string(z) + "-" + std::to_string(v) + (old ? "-old.png" : "-new.png")), view, w.state.game_palette);
                    // COMPARE_PIXEL "x,y": what is drawn there, on both.
                    if (const char* pixel = std::getenv("COMPARE_PIXEL")) {
                        int sx = 0, sy = 0;
                        std::sscanf(pixel, "%d,%d", &sx, &sy);
                        for (const DrawItem& d : build_display_list(w, game.shapes(), View{w.state.view_left, w.state.view_top}, view.width, view.height)) {
                            if (sx < d.left || sx >= d.right || sy < d.top || sy >= d.bottom) continue;
                            const auto same = [&](const LevelItem& i) { return i.shape == d.item->shape && i.x == d.item->x && i.y == d.item->y && i.z == d.item->z; };
                            const char* where = std::any_of(r.level.items.begin(), r.level.items.end(), same) ? "of the level" : std::any_of(r.backdrop.begin(), r.backdrop.end(), same) ? "of the scenery" : "not taken along";
                            std::printf("    %s draws 0x%X:%u (%d, %d, %d) flags %X quality %X, %s\n", old ? "old" : "new", d.item->shape, d.item->frame, d.item->x, d.item->y, d.item->z,
                                        d.item->flags, d.item->quality, where);
                        }
                    }
                }
                const Item* p = w.get(1);
                std::printf("  %u-%zu-%d: map %d, (%d, %d, %d), the player at (%d, %d, %d), moved by (%d, %d)\n", seed, z, v, r.rooms[z].source_map, at.x, at.y, at.z,
                            p ? p->x : 0, p ? p->y : 0, p ? p->z : 0, r.rooms[z].x0 - r.rooms[z].source.x, r.rooms[z].y0 - r.rooms[z].source.y);
            }
        }
    }
}

// Each district of a map, and how much of it the player can walk to from each
// of its arrival eggs and pads, as its doors open and with every door open.
void list_districts(const gen::GameData& data, int map) {
    for (const gen::District& d : gen::extract_districts(data, map)) {
        const gen::DistrictNav nav(data, d.items);
        std::printf("%s: %.0f squares, %zu items, %d NPCs, %d furniture, %d storeys, %zu barriers, %zu lifts\n",
                    d.name().c_str(), d.squares(), d.items.size(), d.npcs, d.furniture, d.storeys, nav.barriers().size(),
                    nav.lifts().size());
        for (const auto& z : nav.zones(4)) {
            // What the zone holds within reach, and how it plays: its spots
            // by height, its longest walk, its barriers.
            std::map<int, int> heights;
            for (const gen::NavSpot& q : z.spots) ++heights[(q.z + 24) / 48 * 48];
            std::set<int> doors;
            for (const gen::NavSpot& q : z.spots) for (int b : nav.across(q)) doors.insert(b);
            int npcs = 0, sealed = 0, controls = 0, autos = 0, pads = 0, arrivals = 0;
            for (int b : doors) {
                const auto& v = nav.barriers()[static_cast<std::size_t>(b)];
                autos += v.automatic, controls += !v.automatic && !v.controls.empty(), sealed += !v.automatic && v.controls.empty();
            }
            for (std::size_t k = 0; k < d.items.size(); ++k) {
                const LevelItem& i = d.items[k];
                const bool pad = i.shape == 0x1DB, egg = i.shape == 0x194 && i.frame == 1, npc = i.shape == 0x4D0 && i.frame == 0;
                if ((pad || egg || npc) && nav.touches(z, k)) pads += pad, arrivals += egg, npcs += npc;
            }
            std::printf("    zone %.1f squares, %d steps, %d NPCs, doors %d automatic %d controlled %d sealed, %d pads %d arrivals, heights",
                        z.squares(), *std::max_element(z.steps.begin(), z.steps.end()), npcs, autos, controls, sealed, pads, arrivals);
            for (const auto& [h, n] : heights) std::printf(" %d:%d%%", h, n * 100 / static_cast<int>(z.spots.size()));
            std::printf("\n");
            if (const char* dir = std::getenv("ZONE_DIR")) {
                std::ofstream csv(std::filesystem::path(dir) / (std::to_string(map) + "-" + std::to_string(d.index) + "-" + std::to_string(static_cast<int>(z.squares() * 10)) + ".csv"));
                for (const gen::NavSpot& q : z.spots) csv << q.x << ',' << q.y << ',' << q.z << ",1\n";
                for (int b : doors) {
                    const auto& v = nav.barriers()[static_cast<std::size_t>(b)];
                    csv << "B," << v.x0 << ',' << v.y0 << ',' << v.z << ',' << v.automatic << ',' << v.controls.size() << ',' << int{v.link} << ',' << d.items[v.item].shape << '\n';
                }
            }
        }
        if (!std::getenv("REACH_DIR")) continue;
        int automatic = 0, controlled = 0;
        std::set<int> all;
        for (std::size_t b = 0; b < nav.barriers().size(); ++b) {
            all.insert(static_cast<int>(b));
            automatic += nav.barriers()[b].automatic;
            controlled += !nav.barriers()[b].automatic && !nav.barriers()[b].controls.empty();
        }
        std::printf("    %d automatic doors, %d with a control\n", automatic, controlled);
        for (const LevelItem& i : d.items) {
            const std::string& cls = i.shape < data.class_names.size() ? data.class_names[i.shape] : std::string();
            const bool pad = cls == "TELEPAD", egg = i.shape == 0x194;
            if (!pad && !egg) continue;
            gen::NavSpot at;
            if (!nav.stand(pad ? i.x - 32 : i.x, pad ? i.y - 32 : i.y, i.z + (pad ? 8 : 0), 64, at)) {
                std::printf("    %s at (%d, %d, %d): no place to stand\n", pad ? "pad" : i.frame ? "arrival" : "departure", i.x, i.y, i.z);
                continue;
            }
            const auto r = nav.reach(at), full = nav.reach(at, all);
            if (const char* dir = std::getenv("REACH_DIR")) {
                std::ofstream csv(std::filesystem::path(dir) / (std::to_string(map) + "-" + std::to_string(d.index) + "-" +
                                                               (pad ? "pad" : i.frame ? "arr" : "dep") + std::to_string(i.quality_low()) + ".csv"));
                for (const gen::NavSpot& q : full.spots) csv << q.x << ',' << q.y << ',' << q.z << ',' << (r.find(q) >= 0) << '\n';
                for (const auto& v : nav.barriers()) {
                    csv << "B," << v.x0 << ',' << v.y0 << ',' << v.z << ',' << v.automatic << ',' << v.controls.size() << ',' << int{v.link}
                        << ',' << d.items[v.item].shape << '\n';
                }
            }
            const auto area = [&](const gen::DistrictNav::Reach& q) {
                std::set<std::pair<int, int>> c;
                for (const auto& [key, k] : q.index) c.insert({q.spots[k].x, q.spots[k].y});
                return c.size() / 1024.0;
            };
            std::printf("    %s %d at (%d, %d, %d): walks %.1f squares, all open %.1f, rounds %d\n",
                        pad ? "pad" : i.frame ? "arrival" : "departure", i.quality_low(), i.x, i.y, i.z, area(r), area(full),
                        r.turn.empty() ? 0 : *std::max_element(r.turn.begin(), r.turn.end()));
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    set_languages_dir(CRUSADER_LANGUAGES_DIR);
    const std::filesystem::path data = argc > 1 ? argv[1] : "data";
    data_dir = data;
    if (!std::filesystem::exists(data / "STATIC/FIXED.DAT")) {
        std::printf("no game data, skipped\n");
        return 0;
    }
    if (!have_test_saves(data)) return 1;
    const std::uint32_t first = argc > 2 ? static_cast<std::uint32_t>(std::stoul(argv[2])) : 1;
    const std::uint32_t count = argc > 3 ? static_cast<std::uint32_t>(std::stoul(argv[3])) : 6;
    for (int i = 4; i + 1 < argc; ++i) {
        if (std::string(argv[i]) == "--shots") {
            shots_dir = argv[i + 1];
            std::filesystem::create_directories(shots_dir);
        }
        if (std::string(argv[i]) == "--mission") mission_source = std::string(argv[i + 1]) == "seed" ? -1 : std::stoi(argv[i + 1]);
        if (std::string(argv[i]) == "--expedition" || std::string(argv[i + 1]) == "--expedition") mission_source = gen::kExpeditionSource;
        if (std::string(argv[i]) == "--number") mission_number = std::stoi(argv[i + 1]);
        if (std::string(argv[i]) == "--review") review_dir = argv[i + 1];
        if (std::string(argv[i]) == "--compare") compare_dir = argv[i + 1];
        if (std::string(argv[i]) == "--maps") {
            // The zones of these maps only (2,28,33).
            std::vector<int> maps;
            std::string list = argv[i + 1];
            for (std::size_t p = 0; p < list.size(); p = list.find(',', p) == std::string::npos ? list.size() : list.find(',', p) + 1) maps.push_back(std::stoi(list.substr(p)));
            gen::review_expedition_maps(maps);
        }
        if (std::string(argv[i]) == "--bot" || std::string(argv[i + 1]) == "--bot") bot_mode = true;
        if (std::string(argv[i]) == "--duel" || std::string(argv[i + 1]) == "--duel") duel_mode = true;
        if (std::string(argv[i]) == "--views") review_views = std::stoi(argv[i + 1]);
        if (std::string(argv[i]) == "--upstairs" || std::string(argv[i + 1]) == "--upstairs") gen::no_limit_upstairs_override = 1;
    }
    if (argc == 5 && std::string(argv[4]) == "--expedition") mission_source = gen::kExpeditionSource;
    const gen::GameData game_data = gen::GameData::load(data);
    // --districts MAP (0: all): the districts of the original maps, and where
    // the player can go in them.
    for (int i = 4; i + 1 < argc; ++i) {
        if (std::string(argv[i]) != "--districts") continue;
        const int only = std::stoi(argv[i + 1]);
        for (int m = only ? only : 1; m <= (only ? only : 63); ++m) list_districts(game_data, m);
        return 0;
    }
    // --rooms: each mission's steps and the original rooms they take, the
    // missions generated only (not played), to measure how often a room
    // comes back.
    for (int i = 4; i < argc; ++i) {
        if (std::string(argv[i]) != "--rooms") continue;
        if (!mission_source) mission_source = -1;
        const std::filesystem::path mod = std::filesystem::temp_directory_path() / ("crusader_generator_rooms_" + std::to_string(first));
        for (std::uint32_t s = first; s < first + count; ++s) {
            std::filesystem::remove_all(mod);
            Project project(data, mod);
            std::string error;
            const auto levels = gen::generate_mission_levels(project, game_data, s, source_of(s), error, mission_number);
            if (levels.empty()) {
                std::printf("mission %u: %s\n", s, error.c_str());
                continue;
            }
            for (const std::string& note : levels[0].result.notes) {
                if (note.size() > 3 && note[0] == ' ' && note[1] == ' ' && std::isdigit(static_cast<unsigned char>(note[2])) &&
                    (note.find(": map ") != std::string::npos || note.find(" map ") == 3)) {
                    std::printf("mission %u:%s\n", s, note.c_str());
                }
            }
        }
        return 0;
    }
    if (!compare_dir.empty()) {
        compare(data, game_data, first, count, compare_dir, review_views);
        return 0;
    }
    if (!review_dir.empty()) {
        if (!mission_source) mission_source = 1;
        review(data, game_data, first, count, review_dir, review_views);
        return 0;
    }
    check_biomes(game_data);
    for (std::uint32_t s = first; s < first + count; ++s) check_seed(data, game_data, s);
    std::printf(failures ? "%d failure(s)\n" : "all checks passed\n", failures);
    return failures ? 1 : 0;
}
