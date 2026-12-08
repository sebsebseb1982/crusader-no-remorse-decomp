#include "game/voxel_silencer.hpp"

#include "core/bytes.hpp"
#include "core/flex.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string>

namespace crusader {
namespace {
using Vector = std::array<float, 3>;
constexpr std::array<Vector, 6> kNormal{{
    {1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0,0,1}, {0,0,-1}
}};
constexpr std::array<int, 4> kU{-1, 1, 1, -1};
constexpr std::array<int, 4> kV{-1, -1, 1, 1};

// @orig none: voxel rendering
float dot(const Vector& a, const Vector& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
}  // namespace

// @orig none: voxel rendering
void VoxelSilencer::load(const std::filesystem::path& file) {
    const auto bytes = read_file(file);
    const auto header = bytes.size() >= 24 ? std::string(bytes.begin(), bytes.begin() + 4) : "";
    if (header != "SVX2" && header != "SVX3" && header != "SVX4" && header != "SVX5") {
        throw std::runtime_error("invalid Silencer voxel model: " + file.string());
    }
    const auto count = read_u16(bytes, 4);
    const bool mirrored_poses = header == "SVX5";
    const bool library = mirrored_poses || header == "SVX4";
    const bool refined = header != "SVX2";
    const auto height_bias = refined && !library ? std::bit_cast<std::int16_t>(read_u16(bytes, 6)) : std::int16_t{0};
    const float pitch = std::bit_cast<float>(read_u32(bytes, 8));
    const float shift_x = std::bit_cast<float>(read_u32(bytes, 12));
    const float shift_y = std::bit_cast<float>(read_u32(bytes, 16));
    const float step = std::bit_cast<float>(read_u32(bytes, 20));
    if (count == 0 || count > 1024 || std::abs(height_bias) > 128 ||
        !(pitch > 0 && pitch < 1.5f) || !(step > 0 && step <= 2) ||
        !(std::abs(shift_x) < 40 && std::abs(shift_y) < 40)) {
        throw std::runtime_error("unsupported Silencer voxel projection");
    }
    std::vector<Pose> poses;
    std::size_t pos = 24;
    for (unsigned i = 0; i < count; ++i) {
        const auto faces = read_u32(bytes, pos);
        pos += 4;
        Pose pose;
        pose.origin[2] = height_bias;
        if (library) {
            check_range(bytes, pos, 7);
            const auto format = bytes[pos++];
            const bool has_mirrors = mirrored_poses && (format & 0x80) != 0;
            pose.directions = has_mirrors ? format & 0x7f : format;
            if (pose.directions != 8 && pose.directions != 16)
                throw std::runtime_error("invalid voxel pose direction count");
            for (auto& coordinate : pose.origin) {
                coordinate = std::bit_cast<std::int16_t>(read_u16(bytes, pos));
                pos += 2;
            }
            if (has_mirrors) {
                pose.mirrored_views = read_u16(bytes, pos);
                pos += 2;
                if (pose.mirrored_views == 0 || (pose.mirrored_views >> pose.directions) != 0)
                    throw std::runtime_error("invalid mirrored voxel views");
            }
        }
        const auto shifts = std::size_t{2} * pose.directions;
        if (faces == 0 || faces > 250000 || bytes.size() - pos < shifts ||
            faces > (bytes.size() - pos - shifts) / 5) {
            throw std::runtime_error("invalid face count in Silencer voxel model");
        }
        for (std::size_t shift = 0; shift < shifts; ++shift)
            pose.shifts[shift] = std::bit_cast<std::int8_t>(bytes[pos++]);
        pose.faces.reserve(faces);
        for (unsigned face = 0; face < faces; ++face, pos += 5) {
            if (bytes[pos + 3] >= kNormal.size()) throw std::runtime_error("invalid voxel face");
            pose.faces.push_back({std::bit_cast<std::int8_t>(bytes[pos]),
                std::bit_cast<std::int8_t>(bytes[pos + 1]), std::bit_cast<std::int8_t>(bytes[pos + 2]),
                bytes[pos + 3], bytes[pos + 4]});
        }
        poses.push_back(std::move(pose));
    }
    decltype(clips_) clips;
    if (library) {
        const auto actions = read_u16(bytes, pos);
        pos += 2;
        if (actions > clips.size()) throw std::runtime_error("invalid voxel action count");
        for (std::size_t i = 0; i < actions; ++i) {
            const auto action = read_u16(bytes, pos);
            const auto frames = read_u16(bytes, pos + 2);
            pos += 4;
            if (action >= clips.size() || frames == 0 || frames > 256 || !clips[action].empty())
                throw std::runtime_error("invalid voxel action");
            auto& clip = clips[action];
            clip.reserve(frames);
            for (std::size_t f = 0; f < frames; ++f) {
                const auto pose = read_u16(bytes, pos);
                pos += 2;
                if (pose != kMissingPose && pose >= count)
                    throw std::runtime_error("invalid voxel pose reference");
                clip.push_back(pose);
            }
        }
    } else {
        clips[0].push_back(0);
        for (std::uint16_t pose = 1; pose < count; ++pose) clips[1].push_back(pose);
    }
    if (pos != bytes.size()) throw std::runtime_error("unexpected data after Silencer voxel model");
    pitch_ = pitch;
    shift_x_ = shift_x;
    shift_y_ = shift_y;
    step_ = step;
    poses_ = std::move(poses);
    clips_ = std::move(clips);
    rendered_pose_.reset();
    registration_step_ = refined ? .25f : 1.0f;
    frame_.width = kWidth;
    frame_.height = kHeight;
    frame_.xoff = kWidth / 2;
    frame_.yoff = 116;
    frame_.live_pixels = pixels_;
}

// @orig none: voxel rendering
std::span<const std::uint16_t> VoxelSilencer::clip(std::uint16_t action) const {
    if (action >= clips_.size()) return {};
    return clips_[action];
}

// @orig none: voxel rendering
const ShapeFrame& VoxelSilencer::render(std::size_t pose_index, float yaw, bool source_mirrored) {
    const auto& pose = poses_.at(pose_index);
    const bool mirrored = source_mirrored && pose.mirrored_views != 0;
    if (rendered_pose_ == pose_index && rendered_yaw_ == yaw && rendered_mirrored_ == mirrored) return frame_;
    pixels_.fill(-1);
    depth_.fill(-std::numeric_limits<float>::infinity());
    const float angle = yaw * std::numbers::pi_v<float> / 8.0f;
    const float q = std::sqrt(0.5f);
    const float right_x = (std::cos(angle) - std::sin(angle)) * q;
    const float right_y = -(std::sin(angle) + std::cos(angle)) * q;
    const float sp = std::sin(pitch_), cp = std::cos(pitch_);
    // The original action table mirrors the entire pose on some headings.
    // Reflect the 3D volume about its own sagittal plane before projection.
    const float x_step = mirrored ? -step_ : step_;
    const Vector screen_x{right_x * x_step, right_y * step_, 0};
    const Vector screen_y{-right_y * sp * x_step, right_x * sp * step_, -cp * step_};
    const Vector depth{-right_y * cp * x_step, right_x * cp * step_, sp * step_};
    const float directions = pose.directions;
    const float facing = std::fmod((yaw / 16.0f + 2.0f) * directions, directions);
    const int first = static_cast<int>(facing);
    const int second = (first + 1) % pose.directions;
    const float fraction = facing - first;
    const float x_anchor = shift_x_ + registration_step_ *
        std::lerp(float(pose.shifts[first * 2]), float(pose.shifts[second * 2]), fraction);
    const float y_anchor = shift_y_ + registration_step_ *
        std::lerp(float(pose.shifts[first * 2 + 1]), float(pose.shifts[second * 2 + 1]), fraction);
    for (const auto& face : pose.faces) {
        const Vector& normal = kNormal[face.side];
        if (dot(depth, normal) <= 0) continue;
        const int axis = face.side / 2;
        const int u = (axis + 1) % 3, v = (axis + 2) % 3;
        Vector center{float(face.x + pose.origin[0]), float(face.y + pose.origin[1]),
                      float(face.z + pose.origin[2])};
        center[axis] += normal[axis] * .5f;
        const Point projected{dot(screen_x, center) + frame_.xoff + x_anchor,
            dot(screen_y, center) + frame_.yoff + y_anchor, dot(depth, center)};
        std::array<Point, 4> quad{};
        for (int i = 0; i < 4; ++i) {
            const float du = kU[i] * .5f, dv = kV[i] * .5f;
            quad[i] = {projected.x + screen_x[u] * du + screen_x[v] * dv,
                       projected.y + screen_y[u] * du + screen_y[v] * dv,
                       projected.depth + depth[u] * du + depth[v] * dv};
        }
        triangle(quad[0], quad[1], quad[2], face.color);
        triangle(quad[0], quad[2], quad[3], face.color);
    }
    rendered_pose_ = pose_index;
    rendered_yaw_ = yaw;
    rendered_mirrored_ = mirrored;
    ++frame_.live_revision;
    return frame_;
}

// @orig none: voxel rendering
void VoxelSilencer::triangle(Point a, Point b, Point c, std::uint8_t color) {
    auto edge = [](Point first, Point second, float x, float y) {
        return (second.x - first.x) * (y - first.y) - (second.y - first.y) * (x - first.x);
    };
    const float area = edge(a, b, c.x, c.y);
    if (std::abs(area) < 0.00001f) return;
    const float inv = 1.0f / area;
    const int left = std::max(0, int(std::ceil(std::min({a.x, b.x, c.x}))));
    const int right = std::min(kWidth - 1, int(std::floor(std::max({a.x, b.x, c.x}))));
    const int top = std::max(0, int(std::ceil(std::min({a.y, b.y, c.y}))));
    const int bottom = std::min(kHeight - 1, int(std::floor(std::max({a.y, b.y, c.y}))));
    for (int y = top; y <= bottom; ++y) {
        for (int x = left; x <= right; ++x) {
            const float wa = edge(b, c, float(x), float(y)) * inv;
            const float wb = edge(c, a, float(x), float(y)) * inv;
            const float wc = 1.0f - wa - wb;
            constexpr float epsilon = -0.00002f;
            if (wa < epsilon || wb < epsilon || wc < epsilon) continue;
            const float z = wa * a.depth + wb * b.depth + wc * c.depth;
            const int at = y * kWidth + x;
            if (z <= depth_[at]) continue;
            depth_[at] = z;
            pixels_[at] = color;
        }
    }
}

}  // namespace crusader
