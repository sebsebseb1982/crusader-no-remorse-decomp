#include "engine/world/enemy_moves.hpp"

#include "core/surface.hpp"
#include "engine/world/actor_anim.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <utility>

namespace crusader {

namespace {

constexpr std::uint16_t kStance = 4, kWalk = 0x24;

// A picture of an action: frame `index`, in each direction.
struct Pose {
    std::uint16_t shape = 0, action = 0;
    int index = 0;
};

struct Maker {
    std::uint16_t shape;
    int waist;        // the height of the belt over the feet, in pixels
    bool bare_hands;  // they swing below the belt when it walks
    bool dark;        // in dark clothes: all that is bright there is a hand or a cuff
    Pose bending;     // on the way down and up
    Pose kneeling;    // action 0: made from the bust and kKnees
};

// The legs of a kneeling soldier, for the shapes that never kneel.
constexpr Pose kKnees{0x528, 4, 0};
constexpr int kKneesWaist = 36;

constexpr Maker kMakers[] = {
    {0x2FD, 50, true, false, {0x2FD, 0x12, 4}, {0x319, 4, 0}},
    {0x4D1, 48, false, false, {0x4D1, 0x12, 2}, {0x528, 4, 0}},
    {0x371, 48, false, false, {0x371, 0x14, 1}, {0x371, 0x14, 2}},
    {0x3AC, 46, true, true, {0x3AC, 0x12, 1}, {0x3AC, 0x12, 3}},
    {0x384, 46, false, false, {0x384, 0x14, 4}, {}},
    {0x1B4, 48, false, false, {0x1B4, 0x14, 2}, {}},
    {0x2DF, 45, true, true, {0x2DF, 0x14, 3}, {}},
};

// A picture spread on a canvas, its anchor (the feet) always at the same place.
constexpr int kWidth = 192, kHeight = 160, kFeetX = 96, kFeetY = 132;

struct Canvas {
    std::vector<std::int16_t> at = std::vector<std::int16_t>(std::size_t{kWidth} * kHeight, std::int16_t{-1});
    std::int16_t* row(int y) { return at.data() + static_cast<std::size_t>(y) * kWidth; }
    const std::int16_t* row(int y) const { return at.data() + static_cast<std::size_t>(y) * kWidth; }
};

// Drawn on two grounds, what does not change is the picture.
// @orig none: port addition (advanced AI)
Canvas spread(const ShapeFrame& frame, bool mirrored) {
    Surface8 a(kWidth, kHeight, 0x00), b(kWidth, kHeight, 0xFF);
    frame.draw(a, kFeetX, kFeetY, mirrored);
    frame.draw(b, kFeetX, kFeetY, mirrored);
    Canvas out;
    for (std::size_t i = 0; i < out.at.size(); ++i)
        if (a.pixels[i] == b.pixels[i]) out.at[i] = a.pixels[i];
    return out;
}

int brightness(const Rgb& c) { return (c.r * 30 + c.g * 59 + c.b * 11) / 100; }

// The middle of the hips, on the rows under `waist`: of the widest run, two
// legs apart being one.
// @orig none: port addition (advanced AI)
std::optional<double> hips(const Canvas& c, int waist) {
    constexpr int kApart = 9;
    double sum = 0;
    int rows = 0;
    for (int y = waist; y < waist + 6; ++y) {
        const std::int16_t* row = c.row(y);
        int best = 0, from = 0;
        for (int x = 0; x < kWidth;) {
            if (row[x] < 0) {
                ++x;
                continue;
            }
            const int start = x;
            int last = x;
            for (; x < kWidth && x - last <= kApart; ++x)
                if (row[x] >= 0) last = x;
            if (last + 1 - start > best) best = last + 1 - start, from = start;
        }
        if (best == 0) continue;
        sum += from + (best - 1) / 2.0;
        ++rows;
    }
    return rows == 0 ? std::nullopt : std::optional<double>(sum / rows);
}

// Takes off the bits that hold to nothing else (the tip of a gun or of a hand).
// @orig none: port addition (advanced AI)
void drop_crumbs(Canvas& c) {
    constexpr std::size_t kCrumb = 25;
    std::vector<bool> seen(c.at.size());
    std::vector<int> part;
    for (std::size_t i = 0; i < c.at.size(); ++i) {
        if (c.at[i] < 0 || seen[i]) continue;
        part.assign(1, static_cast<int>(i));
        seen[i] = true;
        for (std::size_t k = 0; k < part.size(); ++k) {
            const int x = part[k] % kWidth, y = part[k] / kWidth;
            for (int ny = std::max(0, y - 1); ny <= std::min(kHeight - 1, y + 1); ++ny) {
                for (int nx = std::max(0, x - 1); nx <= std::min(kWidth - 1, x + 1); ++nx) {
                    const std::size_t n = static_cast<std::size_t>(ny) * kWidth + static_cast<std::size_t>(nx);
                    if (c.at[n] < 0 || seen[n]) continue;
                    seen[n] = true;
                    part.push_back(static_cast<int>(n));
                }
            }
        }
        if (part.size() < kCrumb)
            for (int p : part) c.at[static_cast<std::size_t>(p)] = -1;
    }
}

// Takes the hands off the thighs: the cloth beside them instead, or nothing
// where they stick out.
// @orig none: port addition (advanced AI)
void drop_hands(Canvas& c, int waist, bool dark, const Palette& palette) {
    const auto hand = [&](std::int16_t index) {
        const Rgb& p = palette.colors[static_cast<std::size_t>(index)];
        return (p.r > (dark ? 60 : 90) && p.r * 10 > p.g * 12 && p.r * 10 > p.b * 14) || (dark && brightness(p) > 100);
    };
    for (int y = waist - 2; y < waist + 24; ++y) {
        std::int16_t* row = c.row(y);
        const std::vector<std::int16_t> was(row, row + kWidth);
        const auto cloth = [&](int x) { return was[static_cast<std::size_t>(x)] >= 0 && !hand(was[static_cast<std::size_t>(x)]); };
        for (int x = 0; x < kWidth; ++x) {
            if (row[x] < 0 || cloth(x)) continue;
            int l = x, r = x;
            while (l >= 0 && !cloth(l)) --l;
            while (r < kWidth && !cloth(r)) ++r;
            row[x] = l >= 0 && r < kWidth && r - l < 14 ? was[static_cast<std::size_t>(x - l <= r - x ? l : r)]
                                                        : std::int16_t{-1};
        }
    }
}

// `bust` down to its belt, lowered by `drop`, over `legs` from the row
// `hips_at`, moved aside by `dx`.
// @orig none: port addition (advanced AI)
Canvas join(const Canvas& bust, int waist, int drop, const Canvas& legs, int hips_at, int dx) {
    Canvas out;
    for (int y = hips_at; y < kHeight; ++y)
        for (int x = std::max(0, dx); x < std::min(kWidth, kWidth + dx); ++x) out.row(y)[x] = legs.row(y)[x - dx];
    for (int y = 0; y < waist; ++y)
        for (int x = 0; x < kWidth; ++x)
            if (bust.row(y)[x] >= 0) out.row(y + drop)[x] = bust.row(y)[x];
    drop_crumbs(out);
    return out;
}

double length_of(int dir) { return std::hypot(double(kDirectionDx[dir & 15]), double(kDirectionDy[dir & 15])); }

class Workshop {
public:
    Workshop(ShapeCache& shapes, AnimDat& anims, const Palette& palette, std::deque<std::vector<std::uint8_t>>& pixels)
        : shapes_(shapes), anims_(anims), palette_(palette), pixels_(pixels) {}

    bool make(const Maker& m);
    std::size_t added() const { return added_; }

private:
    // What the action shows; nullptr when the data lacks it.
    const AnimFrame* step(const Pose& pose, int dir) const {
        const AnimAction* a = anims_.action(pose.shape, pose.action);
        return a ? a->frame(dir, static_cast<std::size_t>(pose.index)) : nullptr;
    }
    const ShapeFrame* picture(const Pose& pose, int dir) const {
        const AnimFrame* f = step(pose, dir);
        const Shape* s = f ? shapes_.get(pose.shape) : nullptr;
        return s && f->frame < s->frames().size() ? &s->frames()[f->frame] : nullptr;
    }
    std::optional<Canvas> canvas(const Pose& pose, int dir) const {
        const ShapeFrame* p = picture(pose, dir);
        return p ? std::optional<Canvas>(spread(*p, step(pose, dir)->mirrored)) : std::nullopt;
    }
    // The number the picture will have in the shape being made.
    std::uint16_t keep(const ShapeFrame& f) {
        made_.push_back(f);
        return static_cast<std::uint16_t>(first_ + made_.size() - 1);
    }
    std::uint16_t keep(const Canvas& c);
    int light(std::int16_t i) const { return brightness(palette_.colors[static_cast<std::size_t>(i)]); }
    bool side_steps(const Maker& m);
    bool kneeling(const Maker& m);
    std::vector<std::int16_t> cloth(const Maker& m) const;
    std::optional<Canvas> on_its_knees(const Maker& m, const std::vector<std::int16_t>& colours, int dir) const;
    static AnimAction action(int frames, int ticks, bool sideways);

    ShapeCache& shapes_;
    AnimDat& anims_;
    const Palette& palette_;
    std::deque<std::vector<std::uint8_t>>& pixels_;
    std::size_t first_ = 0, added_ = 0;
    std::vector<ShapeFrame> made_;
    std::array<std::optional<AnimAction>, 7> actions_;
};

// The canvas cut to its picture, in the shapes' own format (not packed).
// @orig none: port addition (advanced AI)
std::uint16_t Workshop::keep(const Canvas& c) {
    int x0 = kWidth, x1 = -1, y0 = kHeight, y1 = -1;
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            if (c.row(y)[x] < 0) continue;
            x0 = std::min(x0, x), x1 = std::max(x1, x);
            y0 = std::min(y0, y), y1 = std::max(y1, y);
        }
    }
    ShapeFrame f;
    std::vector<std::uint8_t> rle;
    if (x1 >= 0) {
        f.width = x1 - x0 + 1;
        f.height = y1 - y0 + 1;
        f.xoff = kFeetX - x0;
        f.yoff = kFeetY - y0;
    }
    for (int y = y0; y <= y1; ++y) {
        f.lines.push_back(static_cast<std::uint32_t>(rle.size()));
        const std::int16_t* row = c.row(y);
        for (int x = x0; x <= x1;) {
            const int skipped = x;
            while (x <= x1 && row[x] < 0) ++x;
            rle.push_back(static_cast<std::uint8_t>(x - skipped));
            if (x > x1) break;
            const int from = x;
            while (x <= x1 && row[x] >= 0) ++x;
            rle.push_back(static_cast<std::uint8_t>(x - from));
            for (int i = from; i < x; ++i) rle.push_back(static_cast<std::uint8_t>(row[i]));
        }
    }
    pixels_.push_back(std::move(rle));
    f.rle = pixels_.back();
    return keep(f);
}

// @orig none: port addition (advanced AI)
AnimAction Workshop::action(int frames, int ticks, bool sideways) {
    AnimAction a;
    a.header = {static_cast<std::uint8_t>(frames), 0, static_cast<std::uint8_t>(ticks | (sideways ? 0x10 : 0)), 0x40};
    a.frames.resize(static_cast<std::size_t>(frames) * a.directions());
    return a;
}

// To the right, then mirrored to the left: facing `d`, the left one is the
// right one facing 12 - d, as the game's own pictures are.
// @orig none: port addition (advanced AI)
bool Workshop::side_steps(const Maker& m) {
    const AnimAction* walk = anims_.action(m.shape, kWalk);
    if (!walk || walk->frame_count() < 6 || walk->sixteen_directions()) return false;
    // The frame 0 of a walk is its stand: half a stride is 1..half, the other the rest.
    const int count = static_cast<int>(walk->frame_count()), half = count / 2, waist = kFeetY - m.waist;
    const int ticks = std::max<int>(1, walk->ticks_per_frame());
    AnimAction right[2] = {action(half, ticks, true), action(count - 1 - half, ticks, true)};
    AnimAction left[2] = {right[0], right[1]};
    for (int d = 0; d < 16; ++d) {
        const auto bust = canvas({m.shape, kStance, 0}, d);
        const auto own = bust ? hips(*bust, waist) : std::nullopt;
        if (!own) return false;
        // The legs have 8 directions: the one before for the others, with the
        // same ground covered.
        const int way = (d + 4) & 15, legs_dir = way & 14;
        std::vector<Canvas> legs;
        std::vector<double> middles;
        for (int i = 1; i < count; ++i) {
            auto c = canvas({m.shape, kWalk, i}, legs_dir);
            if (!c) return false;
            if (m.bare_hands) {
                drop_crumbs(*c);
                drop_hands(*c, waist, m.dark, palette_);
            }
            if (const auto h = hips(*c, waist)) middles.push_back(*h);
            legs.push_back(std::move(*c));
        }
        if (middles.empty()) return false;
        // One shift for the whole stride, or the bust would shake.
        std::sort(middles.begin(), middles.end());
        const int dx = static_cast<int>(std::lround(*own - middles[middles.size() / 2]));
        double ground = 0;
        for (int i = 1; i < count; ++i) {
            const AnimFrame& from = *walk->frame(legs_dir, static_cast<std::size_t>(i));
            AnimFrame f;
            f.frame = keep(join(*bust, waist, 0, legs[static_cast<std::size_t>(i - 1)], waist - 2, dx));
            f.sfx = from.sfx;
            f.ground_check = true;
            ground += (way & 1) ? from.distance * (length_of(way - 1) + length_of(way + 1)) / 2 / length_of(way)
                                : from.distance;
            f.distance = static_cast<std::int16_t>(std::lround(ground));
            ground -= f.distance;
            const int k = i <= half ? 0 : 1;
            const std::size_t n = right[k].frame_count(), at = static_cast<std::size_t>(i <= half ? i - 1 : i - 1 - half);
            right[k].frames[static_cast<std::size_t>(d) * n + at] = f;
            f.mirrored = true;
            f.distance = static_cast<std::int16_t>(-f.distance);
            left[k].frames[static_cast<std::size_t>((12 - d) & 15) * n + at] = f;
        }
    }
    actions_[0] = std::move(right[0]);
    actions_[1] = std::move(right[1]);
    actions_[2] = std::move(left[0]);
    actions_[3] = std::move(left[1]);
    return true;
}

// The colours of the thighs, from the darkest to the brightest.
// @orig none: port addition (advanced AI)
std::vector<std::int16_t> Workshop::cloth(const Maker& m) const {
    std::vector<std::int16_t> out;
    const AnimAction* walk = anims_.action(m.shape, kWalk);
    const int waist = kFeetY - m.waist;
    for (int d = 0; walk && d < 16; d += 2) {
        for (int i = 1; i < static_cast<int>(walk->frame_count()); i += 2) {
            auto c = canvas({m.shape, kWalk, i}, d);
            if (!c) continue;
            if (m.bare_hands) drop_hands(*c, waist, m.dark, palette_);
            for (int y = waist + 6; y < waist + 20; ++y)
                for (int x = 0; x < kWidth; ++x)
                    if (c->row(y)[x] >= 0) out.push_back(c->row(y)[x]);
        }
    }
    std::stable_sort(out.begin(), out.end(), [&](std::int16_t a, std::int16_t b) { return light(a) < light(b); });
    return out;
}

// Its bust on the soldier's knees: each shade of them takes the colour that
// has the same rank among those of the shape's own legs.
// @orig none: port addition (advanced AI)
std::optional<Canvas> Workshop::on_its_knees(const Maker& m, const std::vector<std::int16_t>& colours, int dir) const {
    const auto bust = canvas({m.shape, kStance, 0}, dir);
    auto legs = canvas(kKnees, dir);
    if (!bust || !legs) return std::nullopt;
    const int waist = kFeetY - m.waist, knees = kFeetY - kKneesWaist;
    // The soldier's own belly: under it, seen from behind, a thigh hides the other.
    const auto own = hips(*bust, waist), theirs = hips(*legs, knees - 7);
    std::vector<int> shades;
    for (int y = knees; y < kHeight; ++y)
        for (int x = 0; x < kWidth; ++x)
            if (legs->row(y)[x] >= 0) shades.push_back(light(legs->row(y)[x]));
    if (!own || !theirs || shades.empty()) return std::nullopt;
    std::sort(shades.begin(), shades.end());
    for (std::int16_t& p : legs->at) {
        if (p < 0) continue;
        const auto rank =
            static_cast<std::size_t>(std::lower_bound(shades.begin(), shades.end(), light(p)) - shades.begin());
        p = colours[std::min(colours.size() - 1, rank * colours.size() / shades.size())];
    }
    // Seen from behind, facing the side, the thigh in front is above the belly.
    int top = knees - 3;
    if (dir == 0 || dir == 12) {
        constexpr int kThigh = 17, kBeside = 6;
        for (int y = top - kThigh; y < top; ++y)
            for (int x = 0; x < kWidth; ++x)
                if ((dir == 0 ? x - *theirs : *theirs - x) < kBeside) legs->row(y)[x] = -1;
        top -= kThigh;
    }
    return join(*bust, waist, knees - waist + 3, *legs, top, static_cast<int>(std::lround(*own - *theirs)));
}

// @orig none: port addition (advanced AI)
bool Workshop::kneeling(const Maker& m) {
    constexpr int kTicks = 4, kFeetGap = 8;
    AnimAction down = action(2, kTicks, false), stay = action(1, kTicks, false), up = action(2, kTicks, false);
    const bool made = m.kneeling.action == 0;
    const std::vector<std::int16_t> colours = made ? cloth(m) : std::vector<std::int16_t>{};
    if (made && colours.empty()) return false;
    const auto shown = [](const AnimFrame& from) {
        AnimFrame f;
        f.frame = from.frame;
        f.mirrored = from.mirrored;
        return f;
    };
    for (int d = 0; d < 16; ++d) {
        const AnimFrame* bending = step(m.bending, d);
        const AnimFrame* stance = step({m.shape, kStance, 0}, d);
        if (!bending || !stance) return false;
        AnimFrame knee;
        if (made) {
            const auto c = on_its_knees(m, colours, d);
            if (!c) return false;
            knee.frame = keep(*c);
        } else {
            const ShapeFrame* p = picture(m.kneeling, d);
            if (!p) return false;
            knee = shown(*step(m.kneeling, d));
            // Another shape's picture is added to this one's.
            if (m.kneeling.shape != m.shape) knee.frame = keep(*p);
        }
        // The kneeling shapes are drawn above the ground, up to 16 pixels: as
        // low as the feet of those that stand.
        if (made || m.kneeling.shape != m.shape) {
            ShapeFrame& f = made_[knee.frame - first_];
            f.yoff -= std::max(0, f.yoff - f.height - kFeetGap);
        }
        const auto at = static_cast<std::size_t>(d);
        down.frames[at * 2] = up.frames[at * 2] = shown(*bending);
        down.frames[at * 2 + 1] = stay.frames[at] = knee;
        up.frames[at * 2 + 1] = shown(*stance);
    }
    actions_[4] = std::move(down);
    actions_[5] = std::move(stay);
    actions_[6] = std::move(up);
    return true;
}

// @orig none: port addition (advanced AI)
bool Workshop::make(const Maker& m) {
    const Shape* shape = shapes_.get(m.shape);
    const AnimAction* stance = anims_.action(m.shape, kStance);
    if (!shape || !stance || !stance->sixteen_directions()) return false;
    first_ = shape->frames().size();
    made_.clear();
    if (!side_steps(m) || !kneeling(m) || first_ + made_.size() > 0xFFFF) return false;
    if (shapes_.append_frames(m.shape, made_) != static_cast<int>(first_)) return false;
    for (std::size_t i = 0; i < actions_.size(); ++i)
        anims_.set_action(m.shape, static_cast<std::uint16_t>(EnemyMoves::kStepRight + i), std::move(actions_[i]));
    added_ += made_.size();
    return true;
}

}  // namespace

// @orig none: port addition (advanced AI)
int EnemyMoves::install(ShapeCache& shapes, AnimDat& anims, const Palette& palette) {
    int made = 0;
    Workshop shop(shapes, anims, palette, pixels_);
    for (const Maker& m : kMakers) made += shop.make(m);
    added_frames_ = shop.added();
    return made;
}

// @orig none: port addition (advanced AI)
bool can_side_step(const AnimDat& anims, std::uint16_t shape) {
    return anims.action(shape, EnemyMoves::kStepRight) && anims.action(shape, EnemyMoves::kStepLeftOn);
}

// @orig none: port addition (advanced AI)
bool can_kneel(const AnimDat& anims, std::uint16_t shape) { return anims.action(shape, EnemyMoves::kKneel) != nullptr; }

}  // namespace crusader
