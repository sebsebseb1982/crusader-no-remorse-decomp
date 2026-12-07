#pragma once

#include "core/palette.hpp"
#include "core/shape.hpp"

#include <cstdint>
#include <deque>
#include <map>
#include <vector>

namespace crusader {

// Render-only, palette-preserving optical-flow midpoints. The backing storage
// outlives the renderer's lighting and silhouette caches.
class WalkInterpolation {
public:
    const ShapeFrame* midpoint(std::uint16_t first, bool first_mirrored, std::uint16_t second,
                               bool second_mirrored, const Shape& shape, const Palette& palette);

private:
    struct Frame {
        std::vector<std::uint8_t> bytes;
        ShapeFrame image;
    };

    std::map<std::uint32_t, const ShapeFrame*> cache_;
    std::deque<Frame> generated_;
    const Shape* shape_ = nullptr;
};

}  // namespace crusader
