#pragma once

#include "core/shape.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <vector>

namespace crusader {

class VoxelSilencer {
public:
    static constexpr std::uint16_t kMissingPose = 0xffff;
    // The actions, then No Regret's crouched steps from 0x100 (kNoRegretStepClip).
    static constexpr std::size_t kActionCount = 0x140;
    void load(const std::filesystem::path& file);
    // @orig none: voxel library
    std::size_t pose_count() const { return poses_.size(); }
    std::span<const std::uint16_t> clip(std::uint16_t action) const;
    // Yaw is in game direction units, with 16 units per turn.
    const ShapeFrame& render(std::size_t pose, float yaw, bool source_mirrored = false);

private:
    struct Face {
        std::int8_t x, y, z;
        std::uint8_t side, color;
    };
    struct Point {
        float x, y, depth;
    };
    struct Pose {
        std::array<std::int8_t, 32> shifts{};
        std::array<std::int16_t, 3> origin{};
        std::uint8_t directions = 8;
        std::uint16_t mirrored_views = 0;
        std::vector<Face> faces;
    };
    void triangle(Point a, Point b, Point c, std::uint8_t color);

    static constexpr int kWidth = 128;
    static constexpr int kHeight = 140;
    float pitch_ = 0.0f, shift_x_ = 0.0f, shift_y_ = 0.0f, step_ = 1.0f;
    float registration_step_ = 1.0f;
    std::vector<Pose> poses_;
    std::array<std::vector<std::uint16_t>, kActionCount> clips_;
    std::optional<std::size_t> rendered_pose_;
    float rendered_yaw_ = 0.0f;
    bool rendered_mirrored_ = false;
    std::array<std::int16_t, kWidth * kHeight> pixels_{};
    std::array<float, kWidth * kHeight> depth_{};
    ShapeFrame frame_;
};

}  // namespace crusader
