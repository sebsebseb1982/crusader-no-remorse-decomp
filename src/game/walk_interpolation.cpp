#include "game/walk_interpolation.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace crusader {
namespace {

constexpr int kTransparent = 256;
constexpr int kGridStep = 3;
constexpr int kMotionRange = 8;
constexpr int kColourCount = 257;

struct Bounds {
    int left, top, right, bottom;

    int width() const { return right - left; }
    int height() const { return bottom - top; }
};

Bounds bounds(const ShapeFrame& frame, bool mirrored) {
    const int left = mirrored ? frame.xoff - (frame.width - 1) : -frame.xoff;
    const int top = -frame.yoff;
    return {left, top, left + frame.width, top + frame.height};
}

struct Image {
    int width, height;
    std::vector<int> pixels;

    int pixel(int x, int y) const {
        if (x < 0 || y < 0 || x >= width || y >= height) return kTransparent;
        return pixels[y * width + x];
    }
};

Image decode(const ShapeFrame& frame, bool mirrored, const Bounds& rect) {
    const Bounds original = bounds(frame, mirrored);
    Image result{rect.width(), rect.height(), std::vector<int>(rect.width() * rect.height(), kTransparent)};
    for (int y = 0; y < frame.height; ++y) {
        for (int x = 0; x < frame.width; ++x) {
            const int colour = frame.pixel(mirrored ? frame.width - 1 - x : x, y);
            if (colour >= 0) {
                const int u = original.left - rect.left + x;
                const int v = original.top - rect.top + y;
                result.pixels[v * result.width + u] = colour;
            }
        }
    }
    return result;
}

using Distances = std::vector<int>;

Distances colour_distances(const Palette& palette) {
    Distances table(kColourCount * kColourCount);
    for (int a = 0; a < 256; ++a) {
        const Rgb p = palette.colors[a];
        for (int b = 0; b < 256; ++b) {
            const Rgb q = palette.colors[b];
            const int rgb = std::abs(int(p.r) - int(q.r)) + std::abs(int(p.g) - int(q.g)) +
                            std::abs(int(p.b) - int(q.b));
            table[a * kColourCount + b] = std::min(rgb, 192);
        }
        table[a * kColourCount + kTransparent] = table[kTransparent * kColourCount + a] = 224;
    }
    return table;
}

struct Motion {
    float x = 0;
    float y = 0;
};

struct Flow {
    int width, height;
    std::vector<Motion> vectors;

    Motion sample(float x, float y) const {
        const float gx = std::clamp(x / kGridStep, 0.0f, float(width - 1));
        const float gy = std::clamp(y / kGridStep, 0.0f, float(height - 1));
        const int a = static_cast<int>(gx);
        const int b = static_cast<int>(gy);
        const int c = std::min(a + 1, width - 1);
        const int d = std::min(b + 1, height - 1);
        const float u = gx - float(a);
        const float v = gy - float(b);
        const Motion top_l = vectors[b * width + a], top_r = vectors[b * width + c];
        const Motion bottom_l = vectors[d * width + a], bottom_r = vectors[d * width + c];
        return {(top_l.x * (1 - u) + top_r.x * u) * (1 - v) + (bottom_l.x * (1 - u) + bottom_r.x * u) * v,
                (top_l.y * (1 - u) + top_r.y * u) * (1 - v) + (bottom_l.y * (1 - u) + bottom_r.y * u) * v};
    }
};

// Sparse local block matching in palette RGB, in both directions. The
// transparent pixels are part of the patch, so moving silhouettes influence
// the estimate even where there is little detail inside the sprite.
Flow estimate(const Image& from, const Image& to, const Distances& distances) {
    constexpr std::array<std::array<int, 2>, 13> offsets{{
        {-3, -2}, {0, -3}, {3, -2}, {-2, -1}, {0, -1}, {2, -1}, {-3, 0},
        {0, 0}, {3, 0}, {-2, 2}, {0, 2}, {2, 2}, {0, 3}
    }};
    const int w = (from.width + kGridStep - 1) / kGridStep + 1;
    const int h = (from.height + kGridStep - 1) / kGridStep + 1;
    Flow flow{w, h, std::vector<Motion>(w * h)};
    std::array<int, offsets.size()> patch{};
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const int sx = x * kGridStep, sy = y * kGridStep;
            for (std::size_t i = 0; i < offsets.size(); ++i) {
                patch[i] = from.pixel(sx + offsets[i][0], sy + offsets[i][1]);
            }
            if (std::all_of(patch.begin(), patch.end(), [](int c) { return c == kTransparent; })) continue;
            int best = std::numeric_limits<int>::max();
            int best_x = 0, best_y = 0;
            const auto consider = [&](int dx, int dy) {
                int cost = 4 * (std::abs(dx) + std::abs(dy));
                for (std::size_t i = 0; i < offsets.size() && cost < best; ++i) {
                    const int colour = to.pixel(sx + dx + offsets[i][0], sy + dy + offsets[i][1]);
                    const int weight = (i == 7) ? 2 : 1;
                    cost += weight * distances[patch[i] * kColourCount + colour];
                }
                if (cost < best) {
                    best = cost;
                    best_x = dx;
                    best_y = dy;
                }
            };
            for (int dy = -kMotionRange; dy <= kMotionRange; dy += 2) {
                for (int dx = -kMotionRange; dx <= kMotionRange; dx += 2) consider(dx, dy);
            }
            const int bx = best_x, by = best_y;
            for (int dy = by - 1; dy <= by + 1; ++dy) {
                for (int dx = bx - 1; dx <= bx + 1; ++dx) consider(dx, dy);
            }
            flow.vectors[y * w + x] = {float(best_x), float(best_y)};
        }
    }
    return flow;
}

struct WarpPixel {
    int colour = kTransparent;
    float coverage = 0;
};

WarpPixel warp(const Image& image, const Flow& motion, float x, float y) {
    const Motion guess = motion.sample(x, y);
    const Motion delta = motion.sample(x - guess.x * .5f, y - guess.y * .5f);
    const float px = x - delta.x * .5f, py = y - delta.y * .5f;
    const int ix = static_cast<int>(std::floor(px)), iy = static_cast<int>(std::floor(py));
    const float u = px - float(ix), v = py - float(iy);
    WarpPixel result;
    float largest = 0;
    for (int row = 0; row < 2; ++row) {
        for (int column = 0; column < 2; ++column) {
            const int colour = image.pixel(ix + column, iy + row);
            if (colour == kTransparent) continue;
            const float weight = (column ? u : 1 - u) * (row ? v : 1 - v);
            result.coverage += weight;
            if (weight > largest) {
                largest = weight;
                result.colour = colour;
            }
        }
    }
    return result;
}

void encode(const Image& image, const Bounds& rect, std::vector<std::uint8_t>& bytes, ShapeFrame& frame) {
    frame.width = image.width;
    frame.height = image.height;
    frame.xoff = -rect.left;
    frame.yoff = -rect.top;
    frame.lines.reserve(image.height);
    for (int y = 0; y < image.height; ++y) {
        frame.lines.push_back(static_cast<std::uint32_t>(bytes.size()));
        int x = 0;
        while (x < image.width) {
            const int start = x;
            while (x < image.width && image.pixel(x, y) == kTransparent) ++x;
            bytes.push_back(static_cast<std::uint8_t>(x - start));
            if (x == image.width) break;
            const int solid = x;
            while (x < image.width && image.pixel(x, y) != kTransparent) ++x;
            bytes.push_back(static_cast<std::uint8_t>(x - solid));
            for (int i = solid; i < x; ++i) bytes.push_back(static_cast<std::uint8_t>(image.pixel(i, y)));
        }
    }
    frame.rle = bytes;
}

}  // namespace

const ShapeFrame* WalkInterpolation::midpoint(std::uint16_t first, bool first_mirrored, std::uint16_t second,
                                               bool second_mirrored, const Shape& shape, const Palette& palette) {
    if (first == second && first_mirrored == second_mirrored) return nullptr;
    if (first >= shape.frames().size() || second >= shape.frames().size()) return nullptr;
    if (shape_ != &shape) {
        // Retain old frame storage, which may still be used by the lighting cache.
        shape_ = &shape;
        cache_.clear();
    }
    const auto key = (std::uint32_t(first) << 17) | (std::uint32_t(first_mirrored) << 16) |
                     (std::uint32_t(second) << 1) | std::uint32_t(second_mirrored);
    if (const auto found = cache_.find(key); found != cache_.end()) return found->second;

    const ShapeFrame& a = shape.frames()[first];
    const ShapeFrame& b = shape.frames()[second];
    if (a.width <= 0 || a.height <= 0 || b.width <= 0 || b.height <= 0) return nullptr;
    const Bounds ra = bounds(a, first_mirrored), rb = bounds(b, second_mirrored);
    const Bounds rect{std::min(ra.left, rb.left), std::min(ra.top, rb.top),
                      std::max(ra.right, rb.right), std::max(ra.bottom, rb.bottom)};
    // Skip unsupported bounds. The RLE run lengths are single bytes.
    if (rect.width() > 160 || rect.height() > 160) return nullptr;
    const Image input_a = decode(a, first_mirrored, rect);
    const Image input_b = decode(b, second_mirrored, rect);
    const auto distances = colour_distances(palette);
    const Flow forward = estimate(input_a, input_b, distances);
    const Flow backward = estimate(input_b, input_a, distances);

    struct PixelChoice {
        int index, colour;
        float coverage, rank;
    };
    std::vector<PixelChoice> choices;
    int solid = 0;
    Image result{rect.width(), rect.height(), std::vector<int>(rect.width() * rect.height(), kTransparent)};
    for (int y = 0; y < result.height; ++y) {
        for (int x = 0; x < result.width; ++x) {
            const auto p = warp(input_a, forward, float(x), float(y));
            const auto q = warp(input_b, backward, float(x), float(y));
            const float coverage = (p.coverage + q.coverage) * .5f;
            if (coverage < .20f) continue;
            const int colour = p.coverage >= q.coverage ? p.colour : q.colour;
            if (colour == kTransparent) continue;
            // Prefer edges supported by both motion fields. Softly favour
            // the existing outline when a disocclusion has multiple matches.
            const int evidence = (input_a.pixel(x, y) != kTransparent) + (input_b.pixel(x, y) != kTransparent);
            choices.push_back({y * result.width + x, colour, coverage, coverage + .015f * evidence});
            if (coverage >= .5f) ++solid;
        }
    }
    const auto opaque = [](const Image& image) {
        return std::count_if(image.pixels.begin(), image.pixels.end(), [](int colour) { return colour != kTransparent; });
    };
    const int expected = static_cast<int>((opaque(input_a) + opaque(input_b)) / 2);
    const int kept = std::clamp(solid, expected * 88 / 100, expected * 112 / 100);
    if (kept == solid) {
        for (const auto& pixel : choices) {
            if (pixel.coverage >= .5f) result.pixels[pixel.index] = pixel.colour;
        }
    } else {
        // Ambiguous, one-sided warps can otherwise create a second silhouette
        // when limbs cross. Keep the strongest coverage near the expected area.
        const auto end = choices.begin() + std::min<int>(kept, static_cast<int>(choices.size()));
        if (end != choices.end()) {
            std::nth_element(choices.begin(), end, choices.end(), [](const PixelChoice& a, const PixelChoice& b) {
                if (a.rank != b.rank) return a.rank > b.rank;
                return a.index < b.index;
            });
        }
        for (auto pixel = choices.begin(); pixel != end; ++pixel) result.pixels[pixel->index] = pixel->colour;
    }

    Frame& created = generated_.emplace_back();
    encode(result, rect, created.bytes, created.image);
    cache_.emplace(key, &created.image);
    return &created.image;
}

}  // namespace crusader
