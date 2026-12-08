#pragma once
// Port addition: builds the Silencer's voxel library (voxel_silencer.hpp,
// data/voxels/Silencer.svx) from the player's own game data, the first time
// the VOXEL SILENCER option is switched on. The game data is not ours to
// ship, so neither is a model made from it.
//
// Each pose of the Silencer's animations (ANIM.DAT, shape 1) is drawn by the
// original in 8 directions (16 for a few). The sprites are silhouettes of
// one body seen from 8 cameras round it (45 degrees apart, 26 degrees down):
// a grid of cubes (half a world unit) is carved down to the cubes that fall
// inside every silhouette (shape from silhouette). Before carving, each view
// is registered to a quarter pixel against the volume the other seven give,
// as the sprites are not drawn exactly about the same point; fast poses may
// get back a hand or a foot that one view cut off. The largest connected
// solid is kept, and each of its visible faces takes the colours of the
// sprite pixels it covers in the views that see it (weighted by how squarely
// they see it), then the nearest colour of the game's palette. A pose is fit
// with up to five settings and keeps the one whose projections spill out of
// and leave gaps in the sprites least.
// The jumps and falls are fit again from their original (not mirrored)
// views only, keeping the sprites' anchors; the last frames of the forward
// fall are trimmed at the floor. With No Regret's data (core/no_regret.hpp),
// its forward roll and its crouched steps are fit too.
//
// This is a port of the Python tool that came with the voxel Silencer
// (GitHub pull request #56), calculation for calculation (single-precision
// where it was), so that it gives the same library.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace crusader {

// The clips of No Regret's crouched steps (0x33, 0x34, 0x35, 0x1B), which
// the port plays under No Remorse's kneeling actions of those numbers
// (engine/world/no_regret_moves.hpp): in the library at this + action.
constexpr std::uint16_t kNoRegretStepClip = 0x100;

struct VoxelGeneratorInput {
    std::vector<std::uint8_t> anim_dat;  // STATIC/ANIM.DAT
    std::vector<std::uint8_t> silencer;  // entry 1 of STATIC/SHAPES.FLX
    std::vector<std::uint8_t> palette;   // STATIC/GAMEPAL.PAL
    // No Regret's (optional): its forward roll and crouched steps.
    std::vector<std::uint8_t> regret_anim_dat;
    std::vector<std::uint8_t> regret_silencer;
};

// Reads the input: the three files of the game's data (STATIC/ANIM.DAT,
// STATIC/SHAPES.FLX, STATIC/GAMEPAL.PAL), and with `no_regret` (CRUSADER.CFG's
// "noregret", may be empty) No Regret's, if find_no_regret finds them.
VoxelGeneratorInput read_voxel_generator_input(const std::filesystem::path& anim_dat,
                                               const std::filesystem::path& shapes_flx,
                                               const std::filesystem::path& palette,
                                               const std::optional<std::filesystem::path>& no_regret);

// Thrown by generate_voxel_library when `cancel` is set.
struct VoxelGenerationCancelled {};

// The library's bytes (the .svx file). `progress` gets the poses fit so far
// and their total, from any thread; `cancel` is checked between steps.
// `threads` 0: all the processor's cores but one.
std::vector<std::uint8_t> generate_voxel_library(const VoxelGeneratorInput& input, unsigned threads = 0,
                                                 const std::function<void(std::size_t, std::size_t)>& progress = {},
                                                 const std::atomic<bool>* cancel = nullptr);

// The generation in a thread of its own: `load` reads the data there (No
// Regret's may be searched for on disk), then the library is written to
// `output` (through a temporary file, so a library is whole or absent).
class VoxelGeneration {
public:
    VoxelGeneration(std::function<VoxelGeneratorInput()> load, std::filesystem::path output);
    // Cancels and waits for the thread.
    ~VoxelGeneration();
    VoxelGeneration(const VoxelGeneration&) = delete;
    VoxelGeneration& operator=(const VoxelGeneration&) = delete;

    // Asks the thread to stop, without waiting (finished() says when it has).
    void cancel();
    // 0..1.
    float progress() const;
    bool finished() const { return finished_.load(); }
    // Once finished: whether the library was written, else why not.
    bool succeeded() const;
    std::string error() const;

private:
    std::atomic<bool> cancel_{false};
    std::atomic<bool> finished_{false};
    std::atomic<std::size_t> done_{0};
    std::atomic<std::size_t> total_{0};
    mutable std::mutex mutex_;
    bool succeeded_ = false;
    std::string error_;
    std::thread thread_;
};

}  // namespace crusader
