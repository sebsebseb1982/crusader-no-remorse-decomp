// Synthetic voxel libraries and lighting fixtures. Original game data is optional.
#include "core/data_files.hpp"
#include "core/flex.hpp"
#include "core/no_regret.hpp"
#include "engine/world/actor_anim.hpp"
#include "engine/world/lighting.hpp"
#include "game/game.hpp"
#include "game/voxel_generator.hpp"
#include "game/voxel_silencer.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <mutex>
#include <string_view>
#include <thread>

using namespace crusader;
namespace fs = std::filesystem;

namespace {

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void write_library(const fs::path& path, std::string_view format, bool bad_pose = false) {
    std::ofstream file(path, std::ios::binary);
    const auto put = [&](std::uint32_t value, unsigned count) {
        for (unsigned i = 0; i < count; ++i) file.put(static_cast<char>(value >> (i * 8)));
    };
    file.write(format.data(), static_cast<std::streamsize>(format.size()));
    put(1, 2);  // one pose
    put(0, 2);  // legacy height bias
    for (const float v : {.46f, .25f, 0.0f, 2.0f}) put(std::bit_cast<std::uint32_t>(v), 4);
    put(6, 4);  // a unit cube
    if (format == "SVX4" || format == "SVX5") {
        put(format == "SVX5" ? 0x88 : 8, 1);
        put(0, 4);
        put(0, 2);
        if (format == "SVX5") put(1, 2);  // mirrored view mask
    }
    for (unsigned i = 0; i < 8; ++i) put(0, 2);
    for (unsigned side = 0; side < 6; ++side) {
        put(0, 3);
        put(side, 1);
        put(30 + side, 1);
    }
    if (format == "SVX4" || format == "SVX5") {
        put(1, 2);  // one action
        put(0, 2);  // stand
        put(2, 2);
        put(bad_pose ? 1 : 0, 2);
        put(VoxelSilencer::kMissingPose, 2);
    }
    check(bool(file), "could not write the voxel fixture");
}

void test_voxel_library(const fs::path& path) {
    VoxelSilencer voxels;
    for (const std::string_view format : {"SVX2", "SVX3", "SVX4", "SVX5"}) {
        write_library(path, format);
        voxels.load(path);
        const auto stand = voxels.clip(0);
        check(voxels.pose_count() == 1 && !stand.empty() && stand[0] == 0, "voxel stand clip");
        if (format == "SVX4" || format == "SVX5")
            check(stand.size() == 2 && stand[1] == VoxelSilencer::kMissingPose, "missing pose sentinel");
        const auto& frame = voxels.render(0, 0);
        check(std::ranges::any_of(frame.live_pixels, [](int color) { return color >= 0; }), "empty voxel raster");
        const auto revision = frame.live_revision;
        check(voxels.render(0, 0).live_revision == revision, "cached raster changed revision");
        check(voxels.render(0, 2).live_revision > revision, "new heading did not change revision");
    }

    for (bool bad_pose : {false, true}) {
        write_library(path, "SVX5", bad_pose);
        if (!bad_pose) fs::resize_file(path, fs::file_size(path) - 1);
        bool rejected = false;
        try {
            voxels.load(path);
        } catch (const std::exception&) {
            rejected = true;
        }
        check(rejected, "malformed voxel library was accepted");
        check(voxels.pose_count() == 1 && voxels.clip(0)[0] == 0, "invalid load discarded prior library");
    }
}

void test_live_lighting() {
    const FlexArchive archive;
    ShapeCache shapes(archive, ShapeLayout::World);
    const XformTable xform;
    WorldLighting lighting(shapes, xform);
    World world;
    const Item item{};
    std::array<std::int16_t, 2> pixels{35, -1};
    ShapeFrame frame{};
    frame.width = 2;
    frame.height = 1;
    frame.live_pixels = pixels;
    frame.live_revision = 1;
    DrawItem draw{};
    draw.item = &item;
    draw.frame = &frame;
    draw.right = 2;
    draw.bottom = 1;
    draw.z_top = 16;
    Surface8 screen(2, 1);
    const Palette palette{};
    const LightingOptions options{};
    const auto capture = [&] {
        screen.clear(0);
        frame.draw(screen, 0, 0);
        lighting.capture(world, {draw}, screen, 0, 0, palette, options, 0);
    };
    capture();
    check(lighting.surface_at(0, 0) && !lighting.surface_at(1, 0), "wrong initial live silhouette");
    capture();
    check(lighting.surface_at(0, 0) && !lighting.surface_at(1, 0), "wrong cached live silhouette");
    pixels = {-1, 40};
    ++frame.live_revision;
    capture();
    check(!lighting.surface_at(0, 0) && lighting.surface_at(1, 0), "lighting reused a stale live silhouette");
}

void test_stock_save(const fs::path& data, const fs::path& regret, const fs::path& saves) {
    set_no_regret_dirs({regret});
    Game game(data, saves);
    set_no_regret_dirs({});
    game.load_save_file(data / "SAVEGAME/SAVEGAME.1");
    write_library(saves / "fixture.svx", "SVX5");
    game.load_voxel_silencer(saves / "fixture.svx");
    game.config().front_roll = true;
    game.config().analogue_movement = false;
    game.set_move_stick(true, 13.0);
    game.update(16667);
    World& world = game.world();
    check(game.voxel_mode_enabled() && !world.player_steering() && !world.player_action_heading() &&
          !game.roll_combo_available(),
          "stock movement received analogue inputs");
    game.config().analogue_movement = true;
    game.config().voxel_silencer = false;
    game.update(16667);
    check(!game.voxel_mode_enabled() && world.player_steering() && game.roll_combo_available(),
          "analogue movement or optional roll unavailable without voxel mode");
    game.set_move_stick(false, 0);
    const auto* silencer = world.get(1);
    check(silencer && silencer->shape == 1, "Silencer missing");
    world.npc_record(1)[npc::kDirection] = 2;
    set_pose(world, game.animations(), 1, static_cast<std::uint16_t>(ActorAction::kStand));
    Surface8 screen(640, 480);
    game.render(screen);
    game.update_roll_input(true, 0.0);
    const auto action = NoRegretMoves::kFrontRoll;
    const auto* roll = game.animations().action(1, action);
    check(roll != nullptr, "imported roll missing");
    const auto before = silencer->frame;
    for (int i = 0; i < 8 && (world.npc_word(1, npc::kLastAnim) != action || silencer->frame == before); ++i)
        game.update(16667);
    check(world.npc_word(1, npc::kLastAnim) == action && (world.npc_record(1)[npc::kFlags13] & 0x04),
          "fixture did not enter borrowed roll pose");
    const int dir = world.npc_direction(1) & 15;
    const auto frame = silencer->frame;
    game.save_game(1);
    check(silencer->frame == frame && world.npc_word(1, npc::kLastAnim) == action, "saving changed the live pose");

    Game stock(data, saves);
    stock.load_save(1);
    const auto& loaded = stock.world();
    const auto kneel = loaded.npc_word(1, npc::kLastAnim);
    check(!stock.animations().action(1, action) && (kneel == 0x2E || kneel == 0x2F), "stock save did not restore a kneel");
    const auto* stance = stock.animations().action(1, kneel);
    const auto* expected = stance ? stance->frame(dir, 0) : nullptr;
    const auto* player = loaded.get(1);
    check(expected && player && (loaded.npc_record(1)[npc::kFlags13] & 0x04) && player->frame == expected->frame &&
          bool(player->flags & kItemFlipped) == expected->mirrored, "stock save loaded the wrong sprite frame");
}

// A generation that cannot read its data reports why and writes nothing.
void test_generation_failure(const fs::path& scratch) {
    bool threw = false;
    try {
        generate_voxel_library(VoxelGeneratorInput{});
    } catch (const std::runtime_error&) {
        threw = true;
    }
    check(threw, "the generator accepted empty data");
    const auto output = scratch / "voxels" / "Silencer.svx";
    fs::remove_all(scratch / "voxels");
    {
        VoxelGeneration generation([]() -> VoxelGeneratorInput { throw std::runtime_error("no data"); }, output);
        while (!generation.finished()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        check(!generation.succeeded() && generation.error() == "no data", "a failed generation was not reported");
    }
    check(!fs::exists(output), "a failed generation left a library");
}

// The library from the game's data (No Regret's roll aside): every step
// reported, it loads with the clips the game plays, and a cancelled one stops.
void test_generation(const fs::path& data, const fs::path& scratch) {
    const DataFiles files(data);
    const auto input = read_voxel_generator_input(files.find("STATIC/ANIM.DAT"), files.find("STATIC/SHAPES.FLX"),
                                                  files.find("STATIC/GAMEPAL.PAL"), std::nullopt);
    std::mutex mutex;
    std::size_t done = 0, total = 0;
    const auto bytes = generate_voxel_library(input, 0, [&](std::size_t d, std::size_t t) {
        std::lock_guard lock(mutex);
        done = std::max(done, d);
        total = t;
    });
    check(total > 200 && done == total, "the generation did not report every pose");
    const auto path = scratch / "generated.svx";
    {
        std::ofstream file(path, std::ios::binary);
        file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    VoxelSilencer voxels;
    voxels.load(path);
    fs::remove(path);
    check(voxels.pose_count() > 200 && !voxels.clip(0x00).empty() && !voxels.clip(0x01).empty() &&
              !voxels.clip(0x14).empty() && voxels.clip(NoRegretMoves::kFrontRoll).empty(),
          "the generated library lacks clips");
    const auto& frame = voxels.render(voxels.clip(0x00).front(), 0.0f);
    check(std::count_if(frame.live_pixels.begin(), frame.live_pixels.end(), [](std::int16_t p) { return p >= 0; }) > 500,
          "the generated standing pose draws nothing");
    std::atomic<bool> cancel{true};
    bool cancelled = false;
    try {
        generate_voxel_library(input, 0, {}, &cancel);
    } catch (const VoxelGenerationCancelled&) {
        cancelled = true;
    }
    check(cancelled, "a cancelled generation went on");
}

}  // namespace

int main(int argc, char** argv) {
    try {
        const auto scratch = fs::temp_directory_path() / (argc == 3 ? "crusader_voxel_save_test" : "crusader_voxel_tests");
        fs::create_directories(scratch);
        if (argc == 3 && std::string_view(argv[1]) == "--generate") {
            test_generation(argv[2], scratch);
        } else if (argc == 3) {
            test_stock_save(argv[1], argv[2], scratch);
        } else {
            test_voxel_library(scratch / "fixture.svx");
            test_live_lighting();
            test_generation_failure(scratch);
            fs::remove(scratch / "fixture.svx");
        }
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
