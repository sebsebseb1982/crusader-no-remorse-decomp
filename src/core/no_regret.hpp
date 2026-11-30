#pragma once
// The Crusader: No Regret data (port addition, GitHub issue #25). No Regret
// adds moves to the Silencer: the front roll (Ctrl + Up) and the crouched
// steps (kneeling, Alt + arrows). The No Remorse data has neither their
// animations (STATIC/ANIM.DAT) nor their frames (SHAPES.FLX, shape 1), so
// the port borrows them from the player's own copy of No Regret, found by
// its content:
// - a No Regret install folder (STATIC/ANIM.DAT, STATIC/SHAPES.FLX and
//   STATIC/WPNOVLAY.DAT, the GOG release's), or a folder holding one;
// - a No Regret CD image (.iso, .bin / .cue, .img, the GOG or Steam
//   GAME.GOG / GAME.BIN), read in place, nothing extracted.
// It is looked for at the path of "noregret" in CRUSADER.CFG, then in the
// "noregret" folder next to the executable or in the current folder (the
// "isos" folders too). Only the three files are read, and only shape 1's
// entry of SHAPES.FLX; the moves themselves are in
// engine/world/no_regret_moves.hpp.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace crusader {

// What the moves need from No Regret.
struct NoRegretFiles {
    std::filesystem::path source;           // the folder or CD image read
    std::vector<std::uint8_t> anim_dat;     // STATIC/ANIM.DAT
    std::vector<std::uint8_t> weapon_overlay;  // STATIC/WPNOVLAY.DAT
    std::vector<std::uint8_t> silencer;     // entry 1 of STATIC/SHAPES.FLX
};

// True when `anim_dat` (a whole ANIM.DAT) is No Regret's: its shape 1 has
// the front roll, action 5, which No Remorse's lacks.
bool is_no_regret_anim_dat(std::span<const std::uint8_t> anim_dat);

// The files from `path`: a No Regret install folder, a folder holding one
// (one level down) or a CD image of the game. nullopt when it is none.
std::optional<NoRegretFiles> read_no_regret(const std::filesystem::path& path);

// The folders searched after the configured path: set once at start-up (the
// "noregret" and "isos" folders next to the executable and in the current
// folder), as set_languages_dir.
void set_no_regret_dirs(std::vector<std::filesystem::path> dirs);
const std::vector<std::filesystem::path>& no_regret_dirs();

// The first No Regret data found: `configured` (CRUSADER.CFG "noregret",
// may be empty), then each folder of no_regret_dirs(): the folder itself,
// its subfolders, its CD images.
std::optional<NoRegretFiles> find_no_regret(const std::filesystem::path& configured);

// Whether the No Regret moves are installed (set by the game once it has
// read the data): the enhancements window offers its "No Regret" page only
// then.
void set_no_regret_detected(bool detected);
bool no_regret_available();

}  // namespace crusader
