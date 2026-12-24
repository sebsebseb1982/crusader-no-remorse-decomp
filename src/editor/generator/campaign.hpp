#pragma once
// Crusader: No Limit, generated levels written into an editor project (a mod
// folder): each level
// takes a free map of FIXED.DAT, and its exit teleporter leads to the next
// level's start; the last one leads back to the first.

#include "core/palette.hpp"
#include "core/typeflags.hpp"
#include "editor/generator/biome.hpp"
#include "editor/generator/generator.hpp"
#include "editor/generator/manifest.hpp"
#include "editor/generator/mission.hpp"
#include "editor/project.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace crusader::editor::gen {

struct ZoneCache;  // expedition.cpp

// The original data the generator learns from (never the mod's files).
struct GameData {
    std::vector<ShapeInfo> shapes;
    std::vector<Glob> globs;
    std::vector<Level> maps;
    std::vector<bool> scripted;  // by shape: a usecode class of that number exists
    std::vector<std::string> class_names;  // by shape: its usecode class name (EUSECODE.FLX entry 1), or empty
    std::vector<Biome> biomes;
    // By wall shape (walls and posts, 96 high): its frame drawn as a black
    // frame, for a building's near side; absent when it has none.
    std::map<std::uint16_t, std::uint8_t> black_frames;
    // Every black frame of the walls (0x01C has two: 2 and 5, each two
    // frames after its faces).
    std::set<std::pair<std::uint16_t, std::uint8_t>> black_wall_frames;
    // The colour of each black frame's thin top edge (the stone walls'
    // brown, the marble post's light grey), to close a corner with a post
    // that matches the black wall beside it.
    std::map<std::pair<std::uint16_t, std::uint8_t>, Rgb> black_tops;
    // The same for every frame of the walls, lit ones too: a black post
    // laid in front of a lit wall takes the cap nearest its top.
    std::map<std::pair<std::uint16_t, std::uint8_t>, Rgb> wall_tops;
    // Loose objects (not fixed, no NPC) whose frame, as the mission maps
    // place them, is black (issue #52): the concussion, nerve gas and EMP
    // grenades of map 6 lie in frame 0, a diamond of colour 8 that the game
    // draws as a black hole in the floor until the player picks them up.
    std::set<std::pair<std::uint16_t, std::uint8_t>> black_loose;
    // Flat pieces drawn black (the void between two rooms): the engine lets
    // the player stand on them, a level must not lead him there.
    std::set<std::pair<std::uint16_t, std::uint8_t>> black_floors;
    // The zones of the original maps already looked at (they depend on these
    // data only): one thread at a time.
    mutable std::shared_ptr<ZoneCache> zones;
    bool is_black_loose(std::uint16_t shape, std::uint8_t frame) const { return black_loose.count({shape, frame}) != 0; }
    static GameData load(const std::filesystem::path& data);
};

struct GeneratedLevel {
    int map = 0;
    Result result;
    ManifestLevel entry;  // its seed and options, for NOLIMIT.JSON
};

// Generates `levels` levels from `seed` (level k uses seed + k) into free
// maps of the project, stores them (not saved). `biome` -1 draws each one.
// Empty when the project has too few free maps; `error` says why.
std::vector<GeneratedLevel> generate_levels(Project& project, const GameData& data, std::uint32_t seed, int levels,
                                            int biome, std::string& error);

// The levels of a manifest generated again on their maps (stored, not
// saved): what a shared NOLIMIT.JSON gives back. Empty on an error (another
// generator version, a seed that fails).
std::vector<GeneratedLevel> regenerate_levels(Project& project, const GameData& data, const Manifest& manifest,
                                              std::string& error);

// The demo mission (mission.hpp) from the rooms of `source_map`, on a free
// map of the project (stored, not saved); its exit leads back to its start.
// `mission`: an expedition's (ExpeditionOptions::mission).
std::vector<GeneratedLevel> generate_mission_levels(Project& project, const GameData& data, std::uint32_t seed,
                                                    int source_map, std::string& error, int mission = 1);

// Adds the levels to the mod's NOLIMIT.JSON (written).
void record_levels(const std::filesystem::path& mod, const std::vector<GeneratedLevel>& levels);

}  // namespace crusader::editor::gen
