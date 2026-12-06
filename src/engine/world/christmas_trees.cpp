#include "engine/world/christmas_trees.hpp"

#include "engine/world/christmas_rockets.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace crusader {

namespace {

// The furniture a tree may stand on (STATIC/TYPEFLAG.DAT: solid, items stand
// on it), with its unbroken frames (bit n: frame n); the others are broken.
struct Furniture {
    std::uint16_t shape;
    std::uint32_t frames;
};
constexpr std::uint32_t kAnyFrame = 0xFFFFFFFFu;
constexpr Furniture kFurniture[] = {
    {0x1D4, 0x3},  {0x1DC, 0x3},  {0x20E, 0x3},  {0x20F, 0x3},  // MDESKEW, MDESKNS and the large desks
    {0x02D, 0x1},  {0x06D, 0x1},  {0x2EB, 0x1},                 // small round tables (SMALLTAB)
    {0x345, 0x3},  {0x34A, 0x3},                                // wooden tables
    {0x0F0, 0x1},  {0x1CA, 0x1},                                // mesh tables
    {0x230, 0x1},  {0x231, 0x1},                                // steel tables
    {0x2EC, 0x1},  {0x342, 0x1},                                // blue tables
    {0x4F2, kAnyFrame}, {0x535, kAnyFrame},                     // grey tables
    {0x1EF, 0xF},  {0x1F8, 0xF},                                // metal cabinets with drawers
};

// The tree, lit from the left: L light, G mid, D and d (tips) dark green;
// S, s the star; y the garland; 1..4 the baubles; a, b, c the lights (three
// strings); t, T the trunk; r, R the pot's rim; p, h, P, q the pot.
constexpr const char* kTree[ChristmasTrees::kHeight] = {
    ".......S.......",
    ".....SSsSS.....",
    "......SSS......",
    "......S.S......",
    ".......G.......",
    "......LGD......",
    "......LGa......",
    ".....LL1DD.....",
    ".....LbGDD.....",
    "....LLDGDDD....",
    "....dGdDdDd....",
    ".....2LGcD.....",
    "....yLGGDyy....",
    "...LLyyyyDDD...",
    "...cLLaDG1bD...",
    "..LLLGGGGGDDD..",
    "..d.dGdbdDdad..",
    "...L4L3GGD4D...",
    "...LLcGG2GDD...",
    "..LyyGGGDDyyD..",
    ".LbLLyyyyyDD3D.",
    "LLL1GGGaGcDDDaD",
    "d.d.d.tTT.d.d.d",
    "....rrrrrrR....",
    "....pphPPqq....",
    "....ppPPPqq....",
    ".....pPPPq.....",
};
// The anchor: the middle of the pot's foot, kSide / 8 pixels above the
// box's corner nearest to the viewer (the box's middle is there).
constexpr int kAnchorX = 7;
constexpr int kAnchorY = ChristmasTrees::kHeight - 1 + ChristmasTrees::kSide / 8;

using Rgb3 = std::array<double, 3>;
// Each variant: the garland, the pot (light, mid, dark), the baubles.
struct Dress {
    Rgb3 garland;
    Rgb3 pot_light, pot, pot_dark;
    std::array<Rgb3, 4> baubles;
};
constexpr Rgb3 kRed = {214, 22, 32}, kBlue = {44, 96, 232}, kSilver = {234, 234, 244}, kGold = {232, 170, 36},
               kViolet = {150, 60, 206};
constexpr std::array<Dress, ChristmasTrees::kVariants> kDresses = {{
    {{240, 206, 72}, {236, 96, 80}, {196, 36, 32}, {112, 14, 14}, {kRed, kBlue, kSilver, kGold}},
    {{222, 228, 238}, {238, 204, 110}, {196, 150, 52}, {116, 82, 24}, {kRed, kGold, kBlue, kSilver}},
    {{226, 44, 50}, {232, 232, 238}, {176, 178, 190}, {98, 100, 114}, {kGold, kSilver, kRed, kViolet}},
    {{240, 206, 72}, {120, 150, 236}, {50, 80, 176}, {22, 34, 92}, {kSilver, kRed, kGold, kBlue}},
}};
// The lights' colours; at twinkle k the string g shows kBulbs[(g + k) % 4]
// and the string k % 3 is off.
constexpr std::array<Rgb3, 4> kBulbs = {{{255, 84, 60}, {255, 236, 120}, {120, 200, 255}, {130, 255, 140}}};

// The port's own numbers, from a place.
// @orig none: port addition (Christmas trees)
std::uint32_t mix(std::uint32_t h) {
    h ^= h >> 16;
    h *= 0x7FEB352Du;
    h ^= h >> 15;
    h *= 0x846CA68Bu;
    h ^= h >> 16;
    return h;
}

// @orig none: port addition (Christmas trees)
std::uint32_t place_hash(const Item& item, int map) {
    std::uint32_t h = mix(static_cast<std::uint32_t>(item.x) * 0x9E3779B1u ^ static_cast<std::uint32_t>(map) << 24);
    h = mix(h ^ static_cast<std::uint32_t>(item.y) * 0x85EBCA77u);
    h = mix(h ^ static_cast<std::uint32_t>(item.z) * 0xC2B2AE3Du ^ item.shape);
    return h;
}

// An item's box in world units (as the display list places it).
struct Box {
    std::int32_t x0, y0, z0, x1, y1, z1;
};
// @orig none: port addition (Christmas trees)
Box box_of(const World& world, const Item& item) {
    const ShapeInfo* info = world.shape_info(item.shape);
    const bool mirrored = item.flags & kItemFlipped;
    const int fx = info ? info->footpad_x : 0, fy = info ? info->footpad_y : 0;
    const std::int32_t x = world_from_usecode(item.x), y = world_from_usecode(item.y);
    return {x - (mirrored ? fy : fx) * kFootpadXY, y - (mirrored ? fx : fy) * kFootpadXY, item.z, x, y,
            item.z + (info ? info->footpad_z : 0) * kFootpadZ};
}

// @orig none: port addition (Christmas trees)
bool shown(const Item& item) {
    return !item.off_map && item.parent == 0 && !item.sprite_only &&
           !(item.flags & (kItemInvisible | kItemContained | kItemEthereal));
}

}  // namespace

// @orig none: port addition (Christmas trees)
bool ChristmasTrees::is_furniture(std::uint16_t shape, std::uint16_t frame) {
    // Asked of every item every frame: the frames by shape.
    static const std::array<std::uint32_t, 0x800> frames = [] {
        std::array<std::uint32_t, 0x800> t{};
        for (const Furniture& f : kFurniture) t[f.shape] = f.frames;
        return t;
    }();
    return shape < frames.size() && frame < 32 && (frames[shape] >> frame & 1);
}

// @orig none: port addition (Christmas trees)
bool ChristmasTrees::chosen(const Item& item, int map) {
    return static_cast<int>(place_hash(item, map) % 100) < kChance;
}

// @orig none: port addition (Christmas trees)
int ChristmasTrees::twinkle(const Tree& tree, std::uint32_t ticks) {
    return static_cast<int>((ticks / kTwinkleTicks + static_cast<std::uint32_t>(tree.phase)) % kTwinkles);
}

// @orig none: port addition (Christmas trees)
void ChristmasTrees::make_art(const Palette& palette) {
    art_ = true;
    for (int v = 0; v < kVariants; ++v) {
        const Dress& dress = kDresses[static_cast<std::size_t>(v)];
        for (int k = 0; k < kTwinkles; ++k) {
            const std::size_t index = static_cast<std::size_t>(v * kTwinkles + k);
            std::vector<int> grid(static_cast<std::size_t>(kWidth * kHeight), -1);
            std::vector<std::pair<int, int>>& lit = lit_[index];
            lit.clear();
            for (int y = 0; y < kHeight; ++y) {
                for (int x = 0; x < kWidth; ++x) {
                    const char c = kTree[y][x];
                    if (c == '.') continue;
                    Rgb3 rgb{};
                    bool glows = false;
                    switch (c) {
                    case 'L': rgb = {78, 158, 66}; break;
                    case 'G': rgb = {34, 114, 44}; break;
                    case 'D': case 'd': rgb = {16, 68, 30}; break;
                    case 'S': rgb = {244, 192, 40}, glows = true; break;
                    // The star's heart flashes white every other picture.
                    case 's': rgb = k % 2 ? Rgb3{255, 214, 90} : Rgb3{255, 252, 222}, glows = true; break;
                    case 'y': rgb = dress.garland; break;
                    case '1': case '2': case '3': case '4': rgb = dress.baubles[static_cast<std::size_t>(c - '1')]; break;
                    case 'a': case 'b': case 'c': {
                        const int string = c - 'a';
                        if (string == k % 3) {
                            rgb = {34, 114, 44};  // off: the branch shows
                        } else {
                            rgb = kBulbs[static_cast<std::size_t>((string + k) % 4)];
                            glows = true;
                        }
                        break;
                    }
                    case 't': rgb = {130, 86, 40}; break;
                    case 'T': rgb = {96, 60, 28}; break;
                    case 'r': rgb = {222, 190, 96}; break;
                    case 'R': rgb = {160, 130, 50}; break;
                    case 'h': rgb = dress.pot_light; break;
                    case 'p': case 'P': rgb = dress.pot; break;
                    case 'q': rgb = dress.pot_dark; break;
                    default: continue;
                    }
                    // The pot's left side a shade darker than its front.
                    if (c == 'p') rgb = {rgb[0] * 0.8, rgb[1] * 0.8, rgb[2] * 0.8};
                    grid[static_cast<std::size_t>(y * kWidth + x)] = christmas_nearest_colour(palette, rgb[0], rgb[1], rgb[2]);
                    if (glows) lit.emplace_back(x, y);
                }
            }
            christmas_encode_frame(grid, kWidth, kHeight, kAnchorX, kAnchorY, data_[index], frames_[index]);
        }
    }
}

// @orig none: port addition (Christmas trees)
const ShapeFrame& ChristmasTrees::frame(int variant, int twinkle, const Palette& palette) {
    if (!art_) make_art(palette);
    const int v = ((variant % kVariants) + kVariants) % kVariants, k = ((twinkle % kTwinkles) + kTwinkles) % kTwinkles;
    return frames_[static_cast<std::size_t>(v * kTwinkles + k)];
}

// @orig none: port addition (Christmas trees)
const std::vector<std::pair<int, int>>& ChristmasTrees::glowing_pixels(int variant, int twinkle,
                                                                      const Palette& palette) {
    const ShapeFrame& f = frame(variant, twinkle, palette);
    return lit_[static_cast<std::size_t>(&f - frames_.data())];
}

// The first free spot of the top, among a few by place, then its middle.
// @orig none: port addition (Christmas trees)
ChristmasTrees::Spot ChristmasTrees::choose(const World& world, const Item& host, int map) const {
    Spot s;
    s.shape = host.shape;
    s.frame = host.frame;
    s.flags = host.flags;
    s.hx = host.x;
    s.hy = host.y;
    s.hz = host.z;
    if (!chosen(host, map)) return s;
    const Box top = box_of(world, host);
    std::uint32_t h = place_hash(host, map);
    // Room kept round the tree on the top, and round it for what is there.
    constexpr int kEdge = 8, kHalf = kSide / 2, kClear = kHalf + 10;
    const auto range = [&](std::int32_t lo, std::int32_t hi) {
        // The tree's middle, from lo + kEdge + kHalf to hi - kEdge - kHalf.
        return std::pair<std::int32_t, std::int32_t>{lo + kEdge + kHalf, hi - kEdge - kHalf};
    };
    const auto [x_lo, x_hi] = range(top.x0, top.x1);
    const auto [y_lo, y_hi] = range(top.y0, top.y1);
    std::vector<std::pair<std::int32_t, std::int32_t>> candidates;
    const std::int32_t mid_x = (top.x0 + top.x1) / 2, mid_y = (top.y0 + top.y1) / 2;
    constexpr int kTries = 8;
    for (int k = 0; k < kTries; ++k) {
        h = mix(h + 0x9E3779B9u);
        const std::int32_t cx = x_hi > x_lo ? x_lo + static_cast<std::int32_t>(h % static_cast<std::uint32_t>(x_hi - x_lo + 1)) : mid_x;
        const std::int32_t cy =
            y_hi > y_lo ? y_lo + static_cast<std::int32_t>((h >> 16) % static_cast<std::uint32_t>(y_hi - y_lo + 1)) : mid_y;
        candidates.emplace_back(cx, cy);
    }
    candidates.emplace_back(mid_x, mid_y);
    // What stands on the top or over it, near enough to be in the way.
    std::vector<Box> near;
    world.for_each([&](const Item& item) {
        if (item.id == host.id || !shown(item)) return;
        const ShapeInfo* info = world.shape_info(item.shape);
        if (info && (info->is(ShapeInfo::kEditor) || info->is(ShapeInfo::kNpc))) return;
        const Box b = box_of(world, item);
        if (b.x1 <= top.x0 - kClear || b.x0 >= top.x1 + kClear || b.y1 <= top.y0 - kClear || b.y0 >= top.y1 + kClear)
            return;
        // On the top (flat papers too) or across the tree's height.
        if (b.z0 >= top.z1 + kTall || (b.z1 <= top.z1 && b.z0 < top.z1 - 2)) return;
        near.push_back(b);
    });
    for (const auto& [cx, cy] : candidates) {
        const bool blocked = std::any_of(near.begin(), near.end(), [&, cx = cx, cy = cy](const Box& b) {
            return b.x1 > cx - kClear && b.x0 < cx + kClear && b.y1 > cy - kClear && b.y0 < cy + kClear;
        });
        if (blocked) continue;
        s.tree = true;
        s.at.host = host.id;
        s.at.x = cx + kHalf;
        s.at.y = cy + kHalf;
        s.at.z = top.z1;
        const std::uint32_t look = mix(place_hash(host, map) ^ 0x24122026u);
        s.at.variant = static_cast<int>(look % kVariants);
        s.at.phase = static_cast<int>((look >> 8) % kTwinkles);
        break;
    }
    return s;
}

// @orig none: port addition (Christmas trees)
void ChristmasTrees::extras(const World& world, const View& view, int w, int h, std::uint32_t ticks,
                            DisplayExtras& out) {
    if (world.current_map() != map_) {
        spots_.clear();
        map_ = world.current_map();
    }
    trees_.clear();
    // The furniture whose box shows on the screen, widened by a tree.
    constexpr int kMargin = kHeight + 8;
    world.for_each([&](const Item& item) {
        if (!is_furniture(item.shape, item.frame) || !shown(item)) return;
        const Box b = box_of(world, item);
        const int left = ((b.x0 - b.y1) >> 2) - view.left, right = ((b.x1 - b.y0) >> 2) - view.left;
        const int top = ((b.x0 + b.y0) >> 3) - b.z1 - view.top, bottom = ((b.x1 + b.y1) >> 3) - b.z0 - view.top;
        if (right < -kMargin || left > w + kMargin || bottom < -kMargin || top > h + kMargin) return;
        auto found = spots_.find(item.id);
        if (found == spots_.end() || found->second.shape != item.shape || found->second.frame != item.frame ||
            found->second.flags != item.flags || found->second.hx != item.x || found->second.hy != item.y ||
            found->second.hz != item.z) {
            found = spots_.insert_or_assign(item.id, choose(world, item, map_)).first;
        }
        if (found->second.tree) trees_.push_back(found->second.at);
    });
    // The order of the list does not depend on the item table's.
    std::sort(trees_.begin(), trees_.end(), [](const Tree& a, const Tree& b) { return a.host < b.host; });
    if (trees_.empty()) return;
    proxies_.assign(trees_.size(), Item{});
    const Palette& palette = world.state.game_palette;
    for (std::size_t i = 0; i < trees_.size(); ++i) {
        const Tree& t = trees_[i];
        const Item* host = world.get(t.host);
        Item& proxy = proxies_[i];
        proxy.shape = host ? host->shape : 0;  // as the debris: the shape it stands for
        proxy.x = t.x / 2;
        proxy.y = t.y / 2;
        proxy.z = t.z;
        ExtraSprite e;
        e.proxy = &proxy;
        e.frame = &frame(t.variant, twinkle(t, ticks), palette);
        e.x = t.x;
        e.y = t.y;
        e.z = t.z;
        e.x_left = t.x - kSide;
        e.y_far = t.y - kSide;
        e.z_top = t.z + kTall;
        out.sprites.push_back(e);
    }
}

// @orig none: port addition (Christmas trees)
const ChristmasTrees::Tree* ChristmasTrees::tree_of(const DrawItem& d) const {
    if (proxies_.empty() || d.item < proxies_.data() || d.item >= proxies_.data() + proxies_.size()) return nullptr;
    const std::size_t i = static_cast<std::size_t>(d.item - proxies_.data());
    return i < trees_.size() ? &trees_[i] : nullptr;
}

// @orig none: port addition (Christmas trees)
std::vector<std::pair<std::uint32_t, std::uint8_t>> ChristmasTrees::glowing(const std::vector<DrawItem>& list,
                                                                            int width, int height) const {
    std::vector<std::pair<std::uint32_t, std::uint8_t>> out;
    if (!art_) return out;
    for (const DrawItem& d : list) {
        if (!tree_of(d) || d.frame < frames_.data() || d.frame >= frames_.data() + frames_.size()) continue;
        const std::size_t index = static_cast<std::size_t>(d.frame - frames_.data());
        for (const auto& [fx, fy] : lit_[index]) {
            const int x = d.left + fx, y = d.top + fy;
            if (x < 0 || y < 0 || x >= width || y >= height) continue;
            out.emplace_back(static_cast<std::uint32_t>(y) * static_cast<std::uint32_t>(width) + static_cast<std::uint32_t>(x),
                             static_cast<std::uint8_t>(d.frame->pixel(fx, fy)));
        }
    }
    return out;
}

// @orig none: port addition (Christmas trees)
std::vector<PointLight> ChristmasTrees::lights(std::uint32_t ticks) const {
    std::vector<PointLight> out;
    for (const Tree& t : trees_) {
        // In front of the tree, halfway up: the lights' colours mixed, warm.
        const int k = twinkle(t, ticks);
        const double flicker = 0.85 + 0.15 * std::sin((ticks + static_cast<std::uint32_t>(t.phase) * 17) * 0.21);
        PointLight l;
        l.pos = {static_cast<float>(t.x + 4), static_cast<float>(t.y + 4),
                 static_cast<float>((t.z + kTall / 2) * kLightZScale)};
        const Rgb3& a = kBulbs[static_cast<std::size_t>((k + 1) % 4)];
        const Rgb3& b = kBulbs[static_cast<std::size_t>((k + 2) % 4)];
        const double s = 0.55 * flicker / 255;
        l.color = Vec3{static_cast<float>((a[0] + b[0] + 220) / 3 * s), static_cast<float>((a[1] + b[1] + 180) / 3 * s),
                       static_cast<float>((a[2] + b[2] + 110) / 3 * s)};
        l.radius = 170;
        out.push_back(l);
    }
    return out;
}

// @orig none: port addition (Christmas trees)
void ChristmasTrees::clear() {
    spots_.clear();
    trees_.clear();
    map_ = -1;
}

}  // namespace crusader
