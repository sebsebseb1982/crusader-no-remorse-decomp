#pragma once
// Crusader: No Limit, the seeds of a mod's generated levels: NOLIMIT.JSON in
// the mod folder, written at each generation, so that a level can be shared
// and generated again. A seed gives the same level only with the same
// generator version and the same game data:
//
//   {
//     "generator": "Crusader: No Limit",
//     "version": 5,
//     "levels": [
//       {"map": 12, "seed": 42, "biome": -1, "rooms": 0, "locks": -1, "storeys": -1, "guards": -1, "first_card": 1, "next_map": 18,
//        "biome_name": "floor 0x014, walls 0x008 / 0x009 (maps 14 28 149 223)", "room_count": 6}
//     ]
//   }
//
// "biome", "rooms", "locks", "storeys" and "guards" are the options (-1,
// 0, -1, -1 and -1: drawn from the seed; "guards" 0: none), "first_card" the first key card number;
// "biome_name" and "room_count" what the seed gave.

#include "editor/generator/generator.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace crusader::editor::gen {

constexpr const char* kGeneratorName = "Crusader: No Limit";
// Raised whenever a seed would give another level than before.
constexpr int kGeneratorVersion = 48;  // 2: locks; 3: storeys and lifts; 4: guards; 5: missions; 6: rooms cut by footprint, closed; 7: rooms cut by their inside, heaps whole; 8: doors cut in walls, floor quarters; 9: room outlines; 10: black frames, black tiles over the floor past the rooms; 11: every near wall shape; 12: mission plans; 13: square rooms; 14: cameras call reinforcements; 15: alarm boxes; 16: wall guns armed, their panels; 17: steam at a door, its valve; 18: key cards where they can be seen, the starting kit; 19: no black grenades, black walls only facing the void; 20: no floor slivers in the void, no catwalk supports left; 21: the source map drawn from the seed; 22: TRIGGER relays and markers relinked with their room; 23: no wall running on past its room into the void; 24: WALGUN and GOVGUN wall guns armed with a panel; 25: black tiles past a masked floor's edge kept, black corner posts, any black wall of its size on a near side, lone near-corner posts black; 26: black posts in the slots of black near walls (south-east corners, openings on the void), matching the wall beside; 27: low things through a black near wall gone; 28: keypad, panel and switch locks in missions; 29: wings and gauntlet plans, supplies rooms, one kind per guard post; 30: rooms at rest by seed, loose weapons bounded, supplies; 31: minefields, explosive barrels by guards, added guards by cover; 32: two looks in a mission, conveyors no way; 33: walls past an L's empty corner, black posts at lit wall ends; 34: the way out upstairs, by a lift, in one mission in two; 35: no lit wall ends nor faces over the void, no raised floor past its room, designers' black pieces behind lit walls gone; 36: armouries for arrivals and supplies only, smaller rooms for climax, locked and contact steps, no room over a lift left behind, minefields off the ways the player fits through; 37: expeditions, large zones of the original maps joined by teleporters; 38: no way over the tops of walls, no wall nor thing past the rooms of a zone, a locked door where nothing was to be used; 39: the rest of the building as scenery round each zone, rooms dark till their door, more maps and posts of our own, nothing used through a wall, an alarm box in every zone; 40: the places dealt as hands of cards, energy fields round the pad out; 41: what lies on no island of a map, black walls first, kept round the zones; 42: rooms he never enters as dark as on their map, nobody behind the black; 43: missions that ask for cards to find, cards and supplies in better sight; 44: no black tile over what he walks on, lone walls from further off; 45: no way over a mine, spider hatches dosed, no objective behind energy walls; 46: a zone asks for more things the larger it is; 47: dark rooms dark to their own walls, pockets and roofs; 48: a squad round the last pad
constexpr const char* kManifestFile = "NOLIMIT.JSON";

struct ManifestLevel {
    int map = 0;
    std::uint32_t seed = 0;
    int biome = -1;
    int rooms = 0;
    int locks = -1;
    int storeys = -1;
    int guards = -1;
    int source_map = 0;  // a mission built from the rooms of that original map (mission.hpp); 0: rooms drawn by rules
    int first_card = 1;
    int next_map = 0;
    std::string biome_name;
    int room_count = 0;
    int mission = 1;  // expeditions: how many the player had come through when it was made, and one
    Objective objective;  // expeditions
    // Expeditions: the ground of each zone on the level, to tell the player
    // which one he is in.
    struct Zone {
        std::int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    };
    std::vector<Zone> zones;
    // The zone nearest to that place, -1 without zones.
    int zone_at(std::int32_t x, std::int32_t y) const;

    Options options() const;
};

struct Manifest {
    int version = kGeneratorVersion;
    std::vector<ManifestLevel> levels;

    // Nullopt when the folder has no manifest, or not a readable one.
    static std::optional<Manifest> read(const std::filesystem::path& mod, std::string* error = nullptr);
    void write(const std::filesystem::path& mod) const;
    std::string to_json() const;
    // Adds the level, replacing the one of the same map.
    void set(const ManifestLevel& level);
    const ManifestLevel* find(int map) const;
};

// The manifest entry of a level generated with `options`.
ManifestLevel manifest_level(const Options& options, const Result& result, const std::vector<Biome>& biomes);

}  // namespace crusader::editor::gen
