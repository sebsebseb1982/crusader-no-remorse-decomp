#pragma once
// Crusader: No Limit, expeditions (docs/GENERATEUR.md, "Expeditions"): a
// mission of four or five zones, each a piece of an original map that the
// player can walk whole (district.hpp), taken with its storeys, catwalks,
// lifts, doors, switches, cameras, turrets and guards as the designers laid
// them. Zones are joined as the designers join theirs, by teleporter pads
// and lift cabs. What the generator decides: which zones, in what order (the
// weakest guard first), where the player comes in and must get out (the
// longest way, past the most locks), which doors open on their own when what
// opened them stayed behind, where the missing key cards lie, how many
// guards each zone keeps, and the supplies.

#include "editor/generator/generator.hpp"

#include <cstdint>
#include <vector>

namespace crusader::editor {
class Project;
}

namespace crusader::editor::gen {

struct GameData;

// In a manifest (ManifestLevel::source_map) and for generate_mission_levels:
// an expedition, whose zones come from all the maps.
constexpr int kExpeditionSource = 1000;

// The seeds of a run of this many, from a multiple of it on, share out the
// places of the original maps: played one after the other, none comes twice.
constexpr int kHandsOfPlaces = 8;

struct ExpeditionOptions {
    std::uint32_t seed = 1;
    int map = 0, next_map = 0;
    std::uint8_t next_egg = 0x1E;
    int mission = 1;  // the how manieth of the player's: who he meets grows harder, the places stay the seed's
};

// The Result's rooms are the zones, in order, its links the teleporters
// between them (Result::stages gives where each begins and ends). No rooms,
// and a note, when it cannot be made.
Result generate_expedition(const GameData& data, const ExpeditionOptions& options);

// The level as it is stored: the backdrop (Result::backdrop) in new globs of
// the project, one egg a square; what a glob cannot hold is laid as it is.
Level pack_backdrop(Project& project, const Result& result);

// For a review (generator_data_tests --maps): the zones of these maps only,
// several of one map if need be. Empty: all, as the seeds play.
void review_expedition_maps(std::vector<int> maps);

}  // namespace crusader::editor::gen
