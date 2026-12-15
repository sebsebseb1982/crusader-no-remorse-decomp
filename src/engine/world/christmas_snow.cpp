#include "engine/world/christmas_snow.hpp"

#include "engine/world/christmas_rockets.hpp"
#include "engine/world/lighting.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace crusader {

namespace {

constexpr int kNoise = 512;  // the noise's side, in cells of 4 world units (2048 world units)
constexpr int kSoft = 44;    // the noise values over which a drift's edge goes from 1 to kLevels
constexpr int kTopSlack = 3;  // world units: a pixel on a box's top may fall this far off it
constexpr double kPi = 3.14159265358979323846;
// The snow's colour, and how much of it each level lays over what it covers.
constexpr double kSnowRgb[3] = {226, 234, 248};
constexpr double kLevelShare[ChristmasSnow::kLevels + 1] = {0, 0.3, 0.55, 0.78, 0.93};
constexpr double kFlakeRgb[3] = {238, 243, 255};

// @orig none: port addition (Christmas snow)
std::uint32_t mix_bits(std::uint32_t h) {
    h ^= h >> 16;
    h *= 0x7FEB352Du;
    h ^= h >> 15;
    h *= 0x846CA68Bu;
    h ^= h >> 16;
    return h;
}

}  // namespace

// @orig none: port addition (Christmas snow)
bool ChristmasSnow::holds_snow(const World& world, const DrawItem& d) {
    const Item& item = *d.item;
    if (item.id == 0 || item.sprite_only || item.shape == kSlab || is_npc_id(item.id) || is_liquid(item.shape))
        return false;
    const ShapeInfo* info = world.shape_info(item.shape);
    if (!info || !info->is(ShapeInfo::kFixed) || info->is(ShapeInfo::kTranslucent) || info->is(ShapeInfo::kNpc))
        return false;
    // A sprite much taller than its box: the box's top would lie on its front.
    const int box_height = (d.x - d.x_left + d.y - d.y_far) / 8 + (d.z_top - d.z);
    return d.frame->height <= box_height + 12;
}

// @orig none: port addition (Christmas snow)
std::optional<ChristmasSnow::Spot> ChristmasSnow::top_at(const DrawItem& d, int x, int y, int view_left,
                                                         int view_top) {
    // render.hpp: sx = (x - y) / 4, sy = (x + y) / 8 - z (world units); the
    // middle of the pixel, on the plane of the box's top.
    const int px = x + view_left, pz = y + view_top + d.z_top;
    const std::int32_t wx = 2 * px + 4 * pz + 3, wy = 4 * pz - 2 * px + 1;
    if (wx < d.x_left - kTopSlack || wx > d.x + kTopSlack || wy < d.y_far - kTopSlack || wy > d.y + kTopSlack)
        return std::nullopt;
    return Spot{wx, wy, d.z_top};
}

// @orig none: port addition (Christmas snow)
void ChristmasSnow::make_noise() {
    // Value noise in octaves, every one wrapping round the table, then each
    // value replaced by its rank: a threshold at v covers (256 - v) / 256 of it.
    std::vector<float> v(static_cast<std::size_t>(kNoise) * kNoise, 0.0f);
    std::mt19937 random(0x5A0B1E);
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    struct Octave {
        int cell;
        float weight;
    };
    for (const Octave o : {Octave{128, 0.3f}, Octave{64, 0.3f}, Octave{32, 0.2f}, Octave{16, 0.12f},
                           Octave{4, 0.08f}}) {
        const int n = kNoise / o.cell;
        std::vector<float> grid(static_cast<std::size_t>(n) * n);
        for (float& g : grid) g = unit(random);
        const auto at = [&](int gx, int gy) { return grid[static_cast<std::size_t>((gy % n) * n + gx % n)]; };
        for (int y = 0; y < kNoise; ++y) {
            const int gy = y / o.cell;
            float fy = static_cast<float>(y % o.cell) / static_cast<float>(o.cell);
            fy = fy * fy * (3 - 2 * fy);
            for (int x = 0; x < kNoise; ++x) {
                const int gx = x / o.cell;
                float fx = static_cast<float>(x % o.cell) / static_cast<float>(o.cell);
                fx = fx * fx * (3 - 2 * fx);
                const float top = at(gx, gy) + (at(gx + 1, gy) - at(gx, gy)) * fx;
                const float bottom = at(gx, gy + 1) + (at(gx + 1, gy + 1) - at(gx, gy + 1)) * fx;
                v[static_cast<std::size_t>(y) * kNoise + x] += o.weight * (top + (bottom - top) * fy);
            }
        }
    }
    std::vector<std::uint32_t> order(v.size());
    std::iota(order.begin(), order.end(), 0u);
    std::sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) { return v[a] < v[b]; });
    noise_.assign(v.size(), 0);
    for (std::size_t r = 0; r < order.size(); ++r) noise_[order[r]] = static_cast<std::uint8_t>(r * 256 / order.size());
}

// @orig none: port addition (Christmas snow)
void ChristmasSnow::make_colours(const Palette& palette) {
    for (int c = 0; c < 256; ++c) {
        const Rgb& rgb = palette.colors[static_cast<std::size_t>(c)];
        black_[static_cast<std::size_t>(c)] = rgb.r + rgb.g + rgb.b < 12;
        colours_[0][static_cast<std::size_t>(c)] = static_cast<std::uint8_t>(c);
        for (int level = 1; level <= kLevels; ++level) {
            const double a = kLevelShare[level];
            colours_[static_cast<std::size_t>(level)][static_cast<std::size_t>(c)] = static_cast<std::uint8_t>(
                christmas_nearest_colour(palette, rgb.r + (kSnowRgb[0] - rgb.r) * a, rgb.g + (kSnowRgb[1] - rgb.g) * a,
                                         rgb.b + (kSnowRgb[2] - rgb.b) * a));
        }
    }
    // A glint: the whitest.
    colours_[kLevels + 1].fill(static_cast<std::uint8_t>(christmas_nearest_colour(palette, 255, 255, 255)));
    colours_of_ = palette;
    colours_ready_ = true;
    dark_.clear();
}

// @orig none: port addition (Christmas snow)
const std::vector<std::uint8_t>& ChristmasSnow::mask(const ShapeFrame& f) const {
    auto [it, made] = masks_.try_emplace(&f);
    if (made) {
        it->second.assign(static_cast<std::size_t>(f.width) * f.height, 0);
        for (int y = 0; y < f.height; ++y)
            for (int x = 0; x < f.width; ++x) it->second[static_cast<std::size_t>(y) * f.width + x] = f.pixel(x, y) >= 0;
    }
    return it->second;
}

// The black floors over the rooms not entered yet (shape 15, No Regret's
// 538): frames all but black.
// @orig none: port addition (Christmas snow)
bool ChristmasSnow::dark(const ShapeFrame& f) const {
    auto [it, made] = dark_.try_emplace(&f, false);
    if (made) {
        int opaque = 0, black = 0;
        for (int y = 0; y < f.height; ++y) {
            for (int x = 0; x < f.width; ++x) {
                const int c = f.pixel(x, y);
                if (c < 0) continue;
                ++opaque;
                black += black_[static_cast<std::size_t>(c)];
            }
        }
        it->second = opaque > 0 && black * 10 >= opaque * 9;
    }
    return it->second;
}

// @orig none: port addition (Christmas snow)
void ChristmasSnow::prepare(const World& world, const std::vector<DrawItem>& list, std::uint32_t ticks, int view_left,
                            int view_top) {
    world_ = &world;
    view_left_ = view_left;
    view_top_ = view_top;
    now_ = ticks / 60.0;
    if (!started_ || world.current_map() != map_) {
        clear();
        started_ = true;
        map_ = world.current_map();
        start_ = now_;
    }
    start_ = std::min(start_, now_);
    share_ = kMaxCover * (1 - std::exp(-(now_ - start_) / kGrowSeconds));
    threshold_ = 256 - static_cast<int>(std::lround(share_ * 256));
    for (int n = 0; n < 256; ++n) {
        const int over = n - threshold_;
        level_of_[static_cast<std::size_t>(n)] =
            static_cast<std::uint8_t>(over <= 0 ? 0 : std::min(kLevels, 1 + over * kLevels / kSoft));
    }
    glint_turn_ = static_cast<std::uint32_t>(now_ * 2.5);
    if (noise_.empty()) make_noise();
    // The tops not drawn for a while are forgotten.
    ++frame_;
    if (tops_.size() > 20000) std::erase_if(tops_, [&](const auto& e) { return frame_ - e.second.used > 120; });
    const Palette& palette = world.state.game_palette;
    // The cycled entries 1..14 change all the time (lights, screens): the
    // snow's colours are made again only when the others change (a fade).
    bool same = colours_ready_;
    for (std::size_t i = 0; same && i < 256; ++i) {
        if (i >= 1 && i <= 14) continue;
        const Rgb &a = palette.colors[i], &b = colours_of_.colors[i];
        same = a.r == b.r && a.g == b.g && a.b == b.b;
    }
    if (!same) make_colours(palette);

    // The actors' tracks: a footprint every kTrackStep units walked, left and
    // right of the way by turns.
    for (const DrawItem& d : list) {
        const Item& item = *d.item;
        const ShapeInfo* info = world.shape_info(item.shape);
        if (item.id == 0 || !(is_npc_id(item.id) || (info && info->is(ShapeInfo::kNpc)))) continue;
        const std::int32_t cx = (d.x + d.x_left) / 2, cy = (d.y + d.y_far) / 2;
        auto [it, made] = walked_.try_emplace(item.id, cx, cy);
        if (made) continue;
        const double dx = cx - it->second.first, dy = cy - it->second.second;
        const double len = std::hypot(dx, dy);
        if (len < kTrackStep) continue;
        it->second = {cx, cy};
        if (len > 8 * kTrackStep) continue;  // a teleport, a lift
        int& foot = foot_[item.id];
        foot = 1 - foot;
        const double side = (foot ? 6.0 : -6.0) / len;
        tracks_.push_back(Track{static_cast<std::int32_t>(std::lround(cx - dy * side)),
                                static_cast<std::int32_t>(std::lround(cy + dx * side)), d.z, ticks});
    }
    const auto life = static_cast<std::uint32_t>(kTrackSeconds * 60);
    std::erase_if(tracks_, [&](const Track& t) { return ticks - t.tick >= life; });
    if (tracks_.size() > kMaxTracks) tracks_.erase(tracks_.begin(), tracks_.end() - kMaxTracks);
    track_cells_.clear();
    for (std::size_t i = 0; i < tracks_.size(); ++i) {
        const Track& t = tracks_[i];
        track_cells_[track_cell(t.x >> kTrackCellShift, t.y >> kTrackCellShift)].push_back(static_cast<std::uint32_t>(i));
    }
}

// @orig none: port addition (Christmas snow)
std::uint8_t ChristmasSnow::noise_at(std::int32_t x, std::int32_t y) const {
    return noise_[static_cast<std::size_t>((y >> 2) & (kNoise - 1)) * kNoise +
                  static_cast<std::size_t>((x >> 2) & (kNoise - 1))];
}

// @orig none: port addition (Christmas snow)
std::uint32_t ChristmasSnow::glint_hash(std::int32_t x, std::int32_t y, std::int32_t z) {
    return mix_bits(static_cast<std::uint32_t>(x >> 1) * 0x9E3779B1u ^ static_cast<std::uint32_t>(y >> 1) * 0x85EBCA77u ^
                    static_cast<std::uint32_t>(z));
}

// The pixels of `d`'s top (screen offsets from its sprite's corner) and the
// noise there: they change only when the item does, not with the view.
// @orig none: port addition (Christmas snow)
ChristmasSnow::Top ChristmasSnow::make_top(const DrawItem& d) const {
    Top top;
    top.frame = d.frame;
    top.mirrored = d.mirrored;
    top.x = d.x;
    top.y = d.y;
    top.z_top = d.z_top;
    const ShapeFrame& f = *d.frame;
    const std::vector<std::uint8_t>& m = mask(f);
    // Projected coordinates of the sprite's corner, whatever the view.
    const int left = d.left + view_left_, upper = d.top + view_top_;
    const int dx0 = std::max(0, ((d.x_left - d.y) >> 2) - 2 - left);
    const int dx1 = std::min(f.width, ((d.x - d.y_far) >> 2) + 3 - left);
    const int dy0 = std::max(0, ((d.x_left + d.y_far) >> 3) - d.z_top - 2 - upper);
    const int dy1 = std::min(f.height, ((d.x + d.y) >> 3) - d.z_top + 3 - upper);
    for (int dy = dy0; dy < dy1; ++dy) {
        const int pz = upper + dy + d.z_top;
        Run run{static_cast<std::int16_t>(dy), 0, 0, 0};
        const auto close = [&] {
            if (run.len) top.runs.push_back(run);
            run.len = 0;
        };
        for (int dx = dx0; dx < dx1; ++dx) {
            const int fx = d.mirrored ? f.width - 1 - dx : dx;
            bool on = m[static_cast<std::size_t>(dy) * f.width + fx] != 0;
            std::int32_t wx = 0, wy = 0;
            if (on) {
                const int px = left + dx;
                wx = 2 * px + 4 * pz + 3;
                wy = 4 * pz - 2 * px + 1;
                on = wx >= d.x_left - kTopSlack && wx <= d.x + kTopSlack && wy >= d.y_far - kTopSlack &&
                     wy <= d.y + kTopSlack;
            }
            if (!on) {
                close();
                continue;
            }
            if (!run.len) {
                run.dx = static_cast<std::int16_t>(dx);
                run.first = static_cast<std::uint32_t>(top.noise.size());
            }
            ++run.len;
            const std::uint8_t n = noise_at(wx, wy);
            top.noise.push_back(n);
            const std::uint32_t h = glint_hash(wx, wy, d.z_top);
            if (h % kGlintRarity == 0)
                top.glints.push_back(
                    Glint{static_cast<std::int16_t>(dx), static_cast<std::int16_t>(dy), n, h / kGlintRarity});
        }
        close();
    }
    return top;
}

// @orig none: port addition (Christmas snow)
int ChristmasSnow::level(std::int32_t x, std::int32_t y, std::int32_t z) const {
    if (noise_.empty()) return 0;
    const int lv = level_of_[noise_at(x, y)];
    if (lv == kLevels) {
        // Here and there a glint, now and then.
        const std::uint32_t h = glint_hash(x, y, z);
        if (h % kGlintRarity == 0 && (h / kGlintRarity + glint_turn_) % 3 == 0) return kLevels + 1;
    }
    return lv;
}

// @orig none: port addition (Christmas snow)
void ChristmasSnow::cover(Surface8& screen, const DrawItem& d) const {
    if (!world_ || !colours_ready_ || threshold_ >= 256) return;
    // Only where the box's top shows (render.hpp: sx = (x - y) / 4,
    // sy = (x + y) / 8 - z): a lozenge, often a small part of the sprite (a
    // wall's).
    const int x0 = std::max({0, d.left, ((d.x_left - d.y) >> 2) - view_left_ - 2});
    const int x1 = std::min({screen.width, d.right, ((d.x - d.y_far) >> 2) - view_left_ + 3});
    const int y0 = std::max({0, d.top, ((d.x_left + d.y_far) >> 3) - d.z_top - view_top_ - 2});
    const int y1 = std::min({screen.height, d.bottom, ((d.x + d.y) >> 3) - d.z_top - view_top_ + 3});
    if (x0 >= x1 || y0 >= y1 || !holds_snow(*world_, d) || dark(*d.frame)) return;
    // The top as it was worked out.
    // By picture and place: an animated thing keeps one for each of its frames.
    const std::uint64_t key = mix_bits(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(d.frame)) ^
                                       static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(d.frame) >> 32) * 0x9E3779B1u ^
                                       static_cast<std::uint32_t>(d.mirrored)) |
                              static_cast<std::uint64_t>(mix_bits(static_cast<std::uint32_t>(d.x) * 0x85EBCA77u ^
                                                                  static_cast<std::uint32_t>(d.y) * 0xC2B2AE3Du ^
                                                                  static_cast<std::uint32_t>(d.z_top)))
                                  << 32;
    auto [it, made] = tops_.try_emplace(key);
    Top& top = it->second;
    if (made || top.frame != d.frame || top.mirrored != d.mirrored || top.x != d.x || top.y != d.y ||
        top.z_top != d.z_top)
        top = make_top(d);
    top.used = frame_;

    // The fresh tracks on it.
    constexpr int r = kTrackRadius;
    thread_local std::vector<std::pair<const Track*, double>> near;
    near.clear();
    if (!tracks_.empty()) {
        const auto now_tick = static_cast<std::uint32_t>(std::lround(now_ * 60));
        for (std::int32_t cy = (d.y_far - r) >> kTrackCellShift; cy <= (d.y + r) >> kTrackCellShift; ++cy) {
            for (std::int32_t cx = (d.x_left - r) >> kTrackCellShift; cx <= (d.x + r) >> kTrackCellShift; ++cx) {
                const auto found = track_cells_.find(track_cell(cx, cy));
                if (found == track_cells_.end()) continue;
                for (const std::uint32_t i : found->second) {
                    const Track& t = tracks_[i];
                    if (t.x < d.x_left - r || t.x > d.x + r || t.y < d.y_far - r || t.y > d.y + r ||
                        std::abs(t.z - d.z_top) > 4)
                        continue;
                    const double fresh = 1 - (now_tick - t.tick) / (kTrackSeconds * 60);
                    if (fresh > 0) near.emplace_back(&t, fresh);
                }
            }
        }
    }
    // Less snow under the tracks: each one pressed into a picture of the
    // sprite's size, around its spot only.
    const int fw = d.frame->width, fh = d.frame->height;
    thread_local std::vector<std::uint8_t> pressed;
    if (!near.empty()) {
        pressed.assign(static_cast<std::size_t>(fw) * fh, 0);
        for (const auto& [t, fresh] : near) {
            const int cx = ((t->x - t->y) >> 2) - view_left_ - d.left;
            const int cy = ((t->x + t->y) >> 3) - t->z - view_top_ - d.top;
            for (int dy = std::max(0, cy - 4); dy <= std::min(fh - 1, cy + 4); ++dy) {
                const int pz = d.top + dy + view_top_ + d.z_top;
                for (int dx = std::max(0, cx - 7); dx <= std::min(fw - 1, cx + 7); ++dx) {
                    const int px = d.left + dx + view_left_;
                    const double ex = 2 * px + 4 * pz + 3 - t->x, ey = (4 * pz - 2 * px + 1 - t->y) * 1.4;
                    const double d2 = ex * ex + ey * ey;
                    if (d2 >= r * r) continue;
                    std::uint8_t& p = pressed[static_cast<std::size_t>(dy) * fw + dx];
                    p = static_cast<std::uint8_t>(std::min(255L, p + std::lround(4.5 * fresh * (1 - d2 / (r * r)))));
                }
            }
        }
    }
    for (const Run& run : top.runs) {
        const int y = d.top + run.dy;
        if (y < 0 || y >= screen.height) continue;
        std::uint8_t* row = screen.row(y);
        const std::uint8_t* n = top.noise.data() + run.first;
        int a = d.left + run.dx;
        const int b = std::min(a + run.len, screen.width);
        if (a < 0) n -= a, a = 0;
        if (near.empty()) {
            // No test: level 0 leaves the colour as it is (a test mispredicted
            // at every edge of the drifts costs more than the write).
            for (int x = a; x < b; ++x, ++n) row[x] = colours_[level_of_[*n]][row[x]];
            continue;
        }
        const std::uint8_t* press = pressed.data() + static_cast<std::size_t>(run.dy) * fw - d.left;
        for (int x = a; x < b; ++x, ++n) {
            const int lv = level_of_[*n] - press[x];
            if (lv > 0) row[x] = colours_[static_cast<std::size_t>(lv)][row[x]];
        }
    }
    if (!near.empty()) return;
    for (const Glint& g : top.glints) {
        const int x = d.left + g.dx, y = d.top + g.dy;
        if (x < 0 || y < 0 || x >= screen.width || y >= screen.height) continue;
        if (level_of_[g.noise] == kLevels && (g.phase + glint_turn_) % 3 == 0)
            screen.row(y)[x] = colours_[kLevels + 1][0];
    }
}

// @orig none: port addition (Christmas snow)
std::optional<ChristmasSnow::Flake> ChristmasSnow::spawn(const std::vector<DrawItem>& list, const Surface8& screen) {
    std::uniform_real_distribution<double> unit(0.0, 1.0);
    const int w = screen.width, h = screen.height;
    const double px = unit(random_) * w, py = unit(random_) * (h + kFallHeight);
    Flake f;
    f.spot = py < h;
    const int ix = std::min(w - 1, static_cast<int>(px)), iy = static_cast<int>(py);
    if (f.spot) {
        // The topmost item there, and its top.
        const DrawItem* top = nullptr;
        const std::vector<std::uint32_t>& cell =
            cells_[static_cast<std::size_t>((iy >> kCellShift) * cells_wide_ + (ix >> kCellShift))];
        for (auto it = cell.rbegin(); it != cell.rend(); ++it) {
            const DrawItem& d = list[*it];
            if (ix < d.left || ix >= d.right || iy < d.top || iy >= d.bottom) continue;
            const int fx = d.mirrored ? d.right - 1 - ix : ix - d.left;
            if (mask(*d.frame)[static_cast<std::size_t>(iy - d.top) * d.frame->width + fx]) {
                top = &d;
                break;
            }
        }
        if (!top || !holds_snow(*world_, *top) || dark(*top->frame) || !top_at(*top, ix, iy, view_left_, view_top_))
            return std::nullopt;
    }
    f.h0 = 12 + unit(random_) * (kFallHeight - 12);
    // Not out of the void: the way up from the spot shows the world.
    for (int k = std::max(0, iy - (h - 1)); k <= f.h0; ++k) {
        const int yy = iy - k;
        if (yy < 0) break;
        if (black_[screen.pixels[static_cast<std::size_t>(yy) * w + ix]]) {
            f.h0 = k - 1;
            break;
        }
    }
    if (f.h0 < 6) return std::nullopt;
    const double near = unit(random_);
    f.radius = 0.75 + near * near * 1.6;  // the near ones larger, fewer...
    f.speed = 16 + f.radius * 20 + unit(random_) * 8;  // ... and faster
    f.bright = 0.8 + 0.2 * unit(random_);
    f.sway = 1 + unit(random_) * 3.5;
    f.phase = unit(random_) * 2 * kPi;
    f.freq = 0.3 + unit(random_) * 0.5;
    f.t0 = now_;
    f.ax = px + view_left_;
    f.ay = iy + 0.5 + view_top_;
    return f;
}

// @orig none: port addition (Christmas snow)
ChristmasSnow::Place ChristmasSnow::place(const Flake& f) const {
    const double t = std::max(0.0, now_ - f.t0);
    const double falling = f.h0 / f.speed;
    double alpha = std::min(1.0, t / 0.4);
    if (t < falling) {
        const double h = f.h0 - f.speed * t;
        const double x = f.ax + f.sway * std::sin(f.phase + 2 * kPi * f.freq * t) * std::min(1.0, h / 24);
        return Place{x, f.ay - h, false, alpha};
    }
    alpha *= f.spot ? std::max(0.0, 1 - (t - falling) / kMeltSeconds) : 0.0;
    return Place{f.ax, f.ay, true, alpha};
}

// @orig none: port addition (Christmas snow)
void ChristmasSnow::fall(const std::vector<DrawItem>& list, const Surface8& screen) {
    if (!world_) return;
    const int w = screen.width, h = screen.height;
    std::erase_if(flakes_, [&](const Flake& f) {
        const double x = f.ax - view_left_, y = f.ay - view_top_;
        if (x < -8 || x > w + 8 || y < -8 || y > h + kFallHeight + 8) return true;
        const Place p = place(f);
        return p.settled && p.alpha <= 0;
    });
    const std::size_t target =
        std::min(kMaxFlakes, static_cast<std::size_t>(static_cast<double>(w) * h * kFlakesPerPixel));
    if (flakes_.size() >= target) return;
    // The items by cell of the screen, in draw order: the topmost at a pixel
    // is the last of its cell there.
    cells_wide_ = (w >> kCellShift) + 1;
    const int cells_high = (h >> kCellShift) + 1;
    cells_.resize(static_cast<std::size_t>(cells_wide_) * cells_high);
    for (auto& c : cells_) c.clear();
    for (std::size_t i = 0; i < list.size(); ++i) {
        const DrawItem& d = list[i];
        const int cx0 = std::max(0, d.left) >> kCellShift, cx1 = (std::min(w, d.right) - 1) >> kCellShift;
        const int cy0 = std::max(0, d.top) >> kCellShift, cy1 = (std::min(h, d.bottom) - 1) >> kCellShift;
        for (int cy = cy0; cy <= cy1; ++cy)
            for (int cx = cx0; cx <= cx1; ++cx)
                cells_[static_cast<std::size_t>(cy * cells_wide_ + cx)].push_back(static_cast<std::uint32_t>(i));
    }
    // A few tries a frame: the flakes come in over the next frames.
    const std::size_t tries = target / 8 + 32;
    for (std::size_t n = 0; flakes_.size() < target && n < tries; ++n) {
        if (const auto f = spawn(list, screen)) flakes_.push_back(*f);
    }
}

// @orig none: port addition (Christmas snow)
std::vector<ChristmasSnow::Shown> ChristmasSnow::shown() const {
    std::vector<Shown> out;
    out.reserve(flakes_.size());
    for (const Flake& f : flakes_) {
        const Place p = place(f);
        if (p.alpha <= 0.01) continue;
        out.push_back({p, f.ax, f.ay, f.radius, f.bright});
    }
    return out;
}

// @orig none: port addition (Christmas snow)
void ChristmasSnow::draw(std::uint32_t* argb, int width, int height, int view_left, int view_top,
                         const std::uint8_t* world_layer, const std::uint8_t* final_layer) const {
    if (!argb) return;
    draw(shown(), argb, width, height, view_left, view_top, world_layer, final_layer);
}

// @orig none: port addition (Christmas snow)
void ChristmasSnow::draw(const std::vector<Shown>& shown, std::uint32_t* argb, int width, int height,
                         int view_left, int view_top, const std::uint8_t* world_layer,
                         const std::uint8_t* final_layer) {
    if (!argb) return;
    const auto lum_at = [&](double x, double y) {
        const int ix = static_cast<int>(x), iy = static_cast<int>(y);
        if (ix < 0 || iy < 0 || ix >= width || iy >= height) return -1.0;
        const std::uint32_t c = argb[static_cast<std::size_t>(iy) * width + ix];
        return (0.3 * ((c >> 16) & 0xFF) + 0.59 * ((c >> 8) & 0xFF) + 0.11 * (c & 0xFF)) / 255.0;
    };
    for (const Shown& f : shown) {
        const Place& p = f.place;
        const double sx = p.x - view_left, sy = p.y - view_top;
        // Dimmer in the dark: as light as where it falls to.
        double lum = lum_at(f.ax - view_left, f.ay - view_top);
        if (lum < 0) lum = lum_at(sx, sy);
        if (lum < 0) lum = 0.5;
        const auto k = static_cast<float>(f.bright * (0.75 + 0.25 * std::min(1.0, lum * 2.5)));
        const float snow[3] = {static_cast<float>(kFlakeRgb[0]) * k, static_cast<float>(kFlakeRgb[1]) * k,
                               static_cast<float>(kFlakeRgb[2]) * k};
        // A soft disc: (1 - (d / reach)^2)^2, about as a Gaussian of the flake's radius.
        const auto radius = static_cast<float>(p.settled ? f.radius * 0.8 : f.radius);
        const float reach = radius * 2.2f;
        const float inv = 1 / (reach * reach);
        const auto alpha = static_cast<float>(p.alpha);
        const auto fx = static_cast<float>(sx), fy = static_cast<float>(sy);
        const int x0 = std::max(0, static_cast<int>(std::floor(fx - reach))),
                  x1 = std::min(width - 1, static_cast<int>(std::floor(fx + reach)));
        const int y0 = std::max(0, static_cast<int>(std::floor(fy - reach))),
                  y1 = std::min(height - 1, static_cast<int>(std::floor(fy + reach)));
        for (int y = y0; y <= y1; ++y) {
            const float dy = static_cast<float>(y) + 0.5f - fy;
            for (int x = x0; x <= x1; ++x) {
                const std::size_t i = static_cast<std::size_t>(y) * width + x;
                if (world_layer && final_layer && world_layer[i] != final_layer[i]) continue;
                const float dx = static_cast<float>(x) + 0.5f - fx;
                const float q = 1 - (dx * dx + dy * dy) * inv;
                if (q <= 0) continue;
                const float a = alpha * q * q;
                if (a < 0.02f) continue;
                std::uint32_t& c = argb[i];
                const auto to = [&](std::uint32_t from, float target) {
                    const float v = static_cast<float>(from) + (target - static_cast<float>(from)) * a;
                    return static_cast<std::uint32_t>(std::clamp(v, 0.0f, 255.0f));
                };
                c = 0xFF000000u | to((c >> 16) & 0xFF, snow[0]) << 16 | to((c >> 8) & 0xFF, snow[1]) << 8 |
                    to(c & 0xFF, snow[2]);
            }
        }
    }
}

// @orig none: port addition (Christmas snow)
void ChristmasSnow::clear() {
    started_ = false;
    flakes_.clear();
    tracks_.clear();
    track_cells_.clear();
    walked_.clear();
    foot_.clear();
    masks_.clear();
    dark_.clear();
    tops_.clear();
    share_ = 0;
    threshold_ = 256;
}

}  // namespace crusader
