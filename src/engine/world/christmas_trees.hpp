#pragma once
// Christmas trees (port addition, the Christmas mode: 24 to 31 December,
// christmas_hat.hpp, unless the CHRISTMAS MODE option is off and until Ctrl+M
// turns it off for the session: Game::christmas_on).
//
// The original has nothing like it. While the Christmas mode is on, little
// Christmas trees stand here and there on the desks and the furniture: one
// piece of furniture in two (kFurniture: the desks, the tables, the metal
// cabinets, unbroken), chosen by its place in the map, so that the same desks
// have theirs at every visit, every load. Each stands at a free spot of the
// top, chosen the same way, clear of what is already there (monitors,
// keyboards, lamps, papers, keycards); a top with no room left has none.
//
// A tree (kWidth x kHeight pixels, in the game palette) has three tiers of
// branches lit from the left, a star, a garland of tinsel, baubles and a
// string of lights that twinkle (kTwinkles pictures, kTwinkleTicks apart,
// each tree from its own moment), in a pot; kVariants dress them in other
// colours. With the 3D lighting, the lights and the star glow (glowing) and
// each tree lights what is round it, softly (lights).
//
// The trees are not items: they are drawn among the items (DisplayExtras,
// as the debris), and nothing changes in the game; a desk that breaks loses
// its tree. They use their own numbers, never the game's random generators.

#include "core/palette.hpp"
#include "core/shape.hpp"
#include "engine/world/lighting.hpp"
#include "engine/world/render.hpp"
#include "engine/world/world.hpp"

#include <array>
#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

namespace crusader {

class ChristmasTrees {
public:
    static constexpr int kVariants = 4;
    static constexpr int kTwinkles = 4;
    static constexpr int kTwinkleTicks = 24;  // 0.4 s
    static constexpr int kWidth = 15, kHeight = 27;  // a tree's picture
    static constexpr int kSide = 24;  // its box: kSide x kSide world units on the top...
    static constexpr int kTall = 26;  // ... kTall z units high
    static constexpr int kChance = 50;  // percent of the furniture

    // A tree: on `host`, its box's corner nearest to the viewer at the
    // bottom (world units: x and y twice the usecode's) at (x, y, z).
    struct Tree {
        ObjId host = 0;
        std::int32_t x = 0, y = 0, z = 0;
        int variant = 0;
        int phase = 0;  // its own moment to twinkle
    };

    // Furniture a tree may stand on: the shape, in an unbroken frame.
    static bool is_furniture(std::uint16_t shape, std::uint16_t frame);
    // The furniture `item` of map `map` has a tree (one in two, by place).
    static bool chosen(const Item& item, int map);
    // The twinkle picture of `tree` at game tick `ticks`.
    static int twinkle(const Tree& tree, std::uint32_t ticks);

    // The picture of a tree of `variant` at twinkle `twinkle` (any numbers:
    // modulo); the pictures are made from `palette` at the first call.
    const ShapeFrame& frame(int variant, int twinkle, const Palette& palette);
    // The pixels of that picture that glow (the lights on, the star).
    const std::vector<std::pair<int, int>>& glowing_pixels(int variant, int twinkle, const Palette& palette);

    // The trees on the furniture of `world` near the w x h screen whose
    // top-left corner is `view`, added to `out` as sprites (pictures at game
    // tick `ticks`). Their proxies stay valid until the next call.
    void extras(const World& world, const View& view, int w, int h, std::uint32_t ticks, DisplayExtras& out);
    const std::vector<Tree>& trees() const { return trees_; }
    // The tree `d` stands for, or nullptr.
    const Tree* tree_of(const DrawItem& d) const;
    // The pixels of the trees of `list` (drawn on a `width` x `height`
    // screen) that glow, for WorldLighting::glow (screen index, colour).
    std::vector<std::pair<std::uint32_t, std::uint8_t>> glowing(const std::vector<DrawItem>& list, int width,
                                                                int height) const;
    // A soft light by each tree, for the 3D lighting.
    std::vector<PointLight> lights(std::uint32_t ticks) const;
    // Forgets the places chosen (a load, a new map).
    void clear();

private:
    // Where the tree of a piece of furniture stands (or none), as long as the
    // furniture stays as it was.
    struct Spot {
        std::uint16_t shape = 0, frame = 0, flags = 0;
        std::int32_t hx = 0, hy = 0, hz = 0;
        bool tree = false;
        Tree at;
    };
    Spot choose(const World& world, const Item& host, int map) const;
    void make_art(const Palette& palette);

    std::unordered_map<ObjId, Spot> spots_;
    int map_ = -1;
    std::vector<Tree> trees_;
    mutable std::vector<Item> proxies_;  // one per tree, drawn for it
    std::array<ShapeFrame, kVariants * kTwinkles> frames_{};
    std::array<std::vector<std::uint8_t>, kVariants * kTwinkles> data_{};
    std::array<std::vector<std::pair<int, int>>, kVariants * kTwinkles> lit_{};
    bool art_ = false;
};

}  // namespace crusader
