#include "engine/world/christmas_rockets.hpp"

#include "engine/audio/audio.hpp"
#include "engine/audio/xmas_bells.hpp"
#include "engine/world/projectile.hpp"

#include <algorithm>
#include <cmath>

namespace crusader {

// The nearest colour of the game palette, not one of the cycled entries
// 1..14 nor 255.
// @orig none: port addition (Christmas mode)
int christmas_nearest_colour(const Palette& palette, double r, double g, double b) {
    int best = 15;
    double best_d = 1e18;
    for (int i = 15; i < 255; ++i) {
        const Rgb& c = palette.colors[static_cast<std::size_t>(i)];
        const double dr = c.r - r, dg = c.g - g, db = c.b - b;
        const double d = 2 * dr * dr + 4 * dg * dg + 3 * db * db;
        if (d < best_d) best_d = d, best = i;
    }
    return best;
}

// A frame of `width` x `height` colours (-1 transparent) as uncompressed
// runs, (transparent, length, colours...) per line, kept in `data`.
// @orig none: port addition (Christmas mode)
void christmas_encode_frame(const std::vector<int>& grid, int width, int height, int xoff, int yoff,
                  std::vector<std::uint8_t>& data, ShapeFrame& f) {
    data.clear();
    std::vector<std::uint32_t> lines;
    for (int y = 0; y < height; ++y) {
        lines.push_back(static_cast<std::uint32_t>(data.size()));
        int x = 0;
        while (x < width) {
            int skip = 0;
            while (x + skip < width && grid[static_cast<std::size_t>(y) * width + x + skip] < 0) ++skip;
            data.push_back(static_cast<std::uint8_t>(skip));
            x += skip;
            if (x >= width) break;
            int len = 0;
            while (x + len < width && grid[static_cast<std::size_t>(y) * width + x + len] >= 0) ++len;
            data.push_back(static_cast<std::uint8_t>(len));
            for (int k = 0; k < len; ++k)
                data.push_back(static_cast<std::uint8_t>(grid[static_cast<std::size_t>(y) * width + x + k]));
            x += len;
        }
    }
    f.width = width;
    f.height = height;
    f.xoff = xoff;
    f.yoff = yoff;
    f.compressed = false;
    f.rle = std::span<const std::uint8_t>(data);
    f.lines = std::move(lines);
}

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr ObjId kPlayer = 1;  // DS:7E0E

// The port's own numbers (xorshift), never the game's generators.
// @orig none: port addition (Christmas rockets)
std::uint32_t next_random(std::uint32_t& state) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

// @orig none: port addition (Christmas rockets)
double random01(std::uint32_t& state) { return (next_random(state) >> 8) * (1.0 / 16777216.0); }

// The colours of the sparks (0..1).
constexpr std::array<Vec3, 7> kSparkColours = {{
    {1.00f, 0.16f, 0.10f},  // red
    {0.20f, 1.00f, 0.28f},  // green
    {1.00f, 0.70f, 0.18f},  // gold
    {0.28f, 0.45f, 1.00f},  // blue
    {0.80f, 0.30f, 1.00f},  // violet
    {0.92f, 0.94f, 1.00f},  // silver
    {1.00f, 0.35f, 0.62f},  // pink
}};

// The baubles' colours (0..255): red, gold, blue, green.
constexpr std::array<std::array<double, 3>, ChristmasRockets::kBaubleColours> kBaubleRgb = {{
    {200, 18, 28},
    {222, 165, 34},
    {36, 78, 215},
    {24, 150, 58},
}};

// The candy cane's colours (0..255): red stripes on white.
constexpr std::array<double, 3> kCaneRed = {206, 22, 34};
constexpr std::array<double, 3> kCaneWhite = {244, 242, 236};

// The crackle's length (seconds).
constexpr double kCrackleLength = 2.3;
// A burst is over after this many seconds (its last pops, their flashes).
constexpr double kBurstLife = 2.4;
constexpr double kGlitterLife = 0.09;

// The volume of a sound at `at`, as SoundSources::volume_for gives it for an
// item there (1450:0000): full on screen, else by the distance to the player.
// @orig none: port addition (Christmas rockets), after 1450:0000
int volume_at(const World& world, const World::Point& at) {
    const GameState& s = world.state;
    const int sx = (at.x - at.y) / 2 - s.view_left, sy = (at.x + at.y) / 4 - at.z - s.view_top;
    if (sx >= 0 && sy >= 0 && sx <= s.screen_right && sy <= s.screen_bottom) return 0x40;
    const Item* player = world.get(kPlayer);
    if (!player) return 0x40;
    const int d = std::max(std::abs(at.x - player->x), std::abs(at.y - player->y));
    if (d > 0x3C0) return 8;
    if (d > 0x280) return 0x10;
    if (d > 0x17C) return 0x20;
    return 0x32;
}

// Where sparks are added to the picture: not over the status bar, the
// windows and the cursor (where the final picture differs from the world's).
struct Canvas {
    std::uint32_t* argb;
    int w, h;
    const std::uint8_t* world_layer;
    const std::uint8_t* final_layer;

    // @orig none: port addition (Christmas rockets)
    void add(int x, int y, double r, double g, double b) const {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        const std::size_t i = static_cast<std::size_t>(y) * w + x;
        if (world_layer && final_layer && world_layer[i] != final_layer[i]) return;
        const std::uint32_t c = argb[i];
        const auto channel = [](std::uint32_t v, double add) {
            return static_cast<std::uint32_t>(std::clamp(v + add + 0.5, 0.0, 255.0));
        };
        argb[i] = (c & 0xFF000000u) | channel((c >> 16) & 0xFF, r) << 16 | channel((c >> 8) & 0xFF, g) << 8 |
                  channel(c & 0xFF, b);
    }

    // A glowing point at (cx, cy): a white centre (`core` pixels) in a halo
    // of `colour` (`halo` pixels), `alpha` 0..1.
    // @orig none: port addition (Christmas rockets)
    void glow(double cx, double cy, double core, double halo, const Vec3& colour, double white, double alpha) const {
        if (alpha <= 0.004) return;
        const double reach = std::max(core, halo) * 2.2 + 0.5;
        const double core2 = core * core, halo2 = halo * halo;
        for (int y = static_cast<int>(std::floor(cy - reach)); y <= static_cast<int>(std::ceil(cy + reach)); ++y) {
            for (int x = static_cast<int>(std::floor(cx - reach)); x <= static_cast<int>(std::ceil(cx + reach)); ++x) {
                const double dx = x + 0.5 - cx, dy = y + 0.5 - cy, d2 = dx * dx + dy * dy;
                if (d2 > reach * reach) continue;
                const double k = white * std::exp(-d2 / core2), ring = std::exp(-d2 / halo2);
                add(x, y, alpha * 255 * (k + ring * colour.x), alpha * 255 * (k * 0.95 + ring * colour.y),
                    alpha * 255 * (k * 0.85 + ring * colour.z));
            }
        }
    }
};

}  // namespace

// @orig none: port addition (Christmas rockets)
bool is_rocket_sprite(const Item& item) {
    return item.shape == kProjectileShape && item.frame >= 0x11 && item.frame <= 0x20;
}

// @orig none: port addition (Christmas rockets)
bool is_rocket_fire_type(int fire_type) { return fire_type == 3 || fire_type == 9 || fire_type == 10; }

// The frames of projectile_frame (projectile.cpp, 1130:11DA) for fire types
// 5 (direction + 1), 6 (0x46), 0xE (0x47 + random 0..4) and 0xF (0x4C).
// @orig none: port addition (Christmas candy canes)
bool is_energy_shot_sprite(const Item& item) {
    return item.shape == kProjectileShape &&
           ((item.frame >= 0x01 && item.frame <= 0x10) || (item.frame >= 0x46 && item.frame <= 0x4C));
}

// The pops of the crackle: none during the burst's first third of a second
// (its bang, the rocket's explosion), then thick, then thinning out, often
// in twos and threes.
// @orig none: port addition (Christmas rockets)
const std::vector<double>& crackle_pops() {
    static const std::vector<double> pops = [] {
        std::vector<double> out;
        std::uint32_t r = 0xC0FFEEu;
        double t = 0.32;
        while (t < 1.95) {
            // Density (pops a second): rises to 75 at 0.75 s, then falls.
            const double u = (t - 0.32) / (1.95 - 0.32);
            const double rate = 12 + 63 * std::sin(kPi * std::min(1.0, u * 1.35));
            t += -std::log(std::max(1e-6, random01(r))) / rate;
            if (t >= 1.95) break;
            out.push_back(t);
            const int more = random01(r) < 0.35 ? 1 + static_cast<int>(random01(r) * 2) : 0;
            for (int k = 1; k <= more; ++k) out.push_back(t + k * (0.004 + random01(r) * 0.012));
        }
        std::sort(out.begin(), out.end());
        return out;
    }();
    return pops;
}

// Each pop a crack: a few milliseconds of bright noise dying fast; a faint
// hiss of burning sparks under them.
// @orig none: port addition (Christmas rockets)
const std::vector<std::int8_t>& crackle_sound() {
    static const std::vector<std::int8_t> pcm = [] {
        const std::size_t n = static_cast<std::size_t>(kCrackleLength * kCrackleRate);
        std::vector<double> s(n, 0.0);
        std::uint32_t r = 0xBADC0DEu;
        for (const double t : crackle_pops()) {
            const auto start = static_cast<std::size_t>(t * kCrackleRate);
            const double amp = 0.35 + 0.65 * random01(r);
            const double tau = (0.00045 + 0.0007 * random01(r)) * kCrackleRate;  // samples
            double previous = 0;
            for (std::size_t k = 0; k < static_cast<std::size_t>(tau * 6) && start + k < n; ++k) {
                const double noise = random01(r) * 2 - 1;
                // Differenced noise: the crack is bright, not a thud.
                s[start + k] += amp * (noise - 0.6 * previous) * std::exp(-static_cast<double>(k) / tau);
                previous = noise;
            }
        }
        for (std::size_t i = 0; i < n; ++i) {
            const double t = static_cast<double>(i) / kCrackleRate;
            const double hiss = t < 0.25 ? t / 0.25 : std::max(0.0, 1 - (t - 0.25) / 1.9);
            s[i] += 0.05 * hiss * (random01(r) * 2 - 1);
        }
        double peak = 1e-9;
        for (const double v : s) peak = std::max(peak, std::abs(v));
        std::vector<std::int8_t> out(n);
        for (std::size_t i = 0; i < n; ++i)
            out[i] = static_cast<std::int8_t>(std::clamp(std::lround(s[i] / peak * 118), -128L, 127L));
        return out;
    }();
    return pcm;
}

// The baubles: a ball 11 pixels across lit from the top left, with a
// highlight, under its metal cap and hook; in the game palette's nearest
// colours (not the cycled entries 1..14).
// @orig none: port addition (Christmas rockets)
void ChristmasRockets::make_art(const Palette& palette) {
    constexpr int kDiameter = 11, kCapRows = 3;
    constexpr int kWidth = kDiameter, kHeight = kDiameter + kCapRows;
    const double radius = kDiameter / 2.0, centre = kDiameter / 2.0;
    const auto nearest = [&palette](double r, double g, double b) { return christmas_nearest_colour(palette, r, g, b); };
    // The light: from the top left, towards the viewer.
    const double lx = -0.45, ly = -0.6, lz = 0.66;
    const double ln = std::sqrt(lx * lx + ly * ly + lz * lz);
    const double hx = lx / ln, hy = ly / ln, hz = lz / ln + 1, hn = std::sqrt(hx * hx + hy * hy + hz * hz);
    for (int c = 0; c < kBaubleColours; ++c) {
        std::vector<int> grid(static_cast<std::size_t>(kWidth) * kHeight, -1);
        const auto& base = kBaubleRgb[static_cast<std::size_t>(c)];
        for (int y = 0; y < kDiameter; ++y) {
            for (int x = 0; x < kDiameter; ++x) {
                const double nx = (x + 0.5 - centre) / radius, ny = (y + 0.5 - centre) / radius;
                const double d2 = nx * nx + ny * ny;
                if (d2 > 1.0) continue;
                const double nz = std::sqrt(1 - d2);
                const double lambert = std::max(0.0, (nx * lx + ny * ly + nz * lz) / ln);
                const double spec = std::pow(std::max(0.0, (nx * hx + ny * hy + nz * hz) / hn), 28);
                const double k = 0.2 + 0.9 * lambert;
                const double r = std::min(255.0, base[0] * k + 255 * spec);
                const double g = std::min(255.0, base[1] * k + 255 * spec);
                const double b = std::min(255.0, base[2] * k + 255 * spec);
                grid[static_cast<std::size_t>(y + kCapRows) * kWidth + x] = nearest(r, g, b);
            }
        }
        // The cap (4 pixels wide, 2 high, brushed metal lit from the left) and the hook.
        const int mid = kDiameter / 2;
        for (int y = 1; y < kCapRows; ++y) {
            for (int x = mid - 2; x <= mid + 1; ++x) {
                const double shade = x < mid ? 1.0 : 0.62;
                grid[static_cast<std::size_t>(y) * kWidth + x] = nearest(196 * shade, 178 * shade, 120 * shade);
            }
        }
        grid[static_cast<std::size_t>(mid)] = nearest(120, 120, 128);
        christmas_encode_frame(grid, kWidth, kHeight, mid, kCapRows + mid, data_[static_cast<std::size_t>(c)],
                     frames_[static_cast<std::size_t>(c)]);
    }
    art_ = true;
}

// @orig none: port addition (Christmas rockets)
const ShapeFrame& ChristmasRockets::bauble(ObjId item, const Palette& palette) {
    if (!art_) make_art(palette);
    return frames_[item % kBaubleColours];
}

// The candy canes: a crook 3 pixels thick, a shaft 12 long under a hook
// 6 across ending in a short tail, white with red stripes slanting round it,
// lit from the top left as a cylinder (the light stays there as it turns);
// one frame per 16th of a turn, about the middle of the cane.
// @orig none: port addition (Christmas candy canes)
void ChristmasRockets::make_canes(const Palette& palette) {
    struct Point {
        double x, y;
    };
    // The middle line, y downwards: up the shaft, over the hook, down the tail.
    constexpr double kShaftBottom = 7.5, kShaftTop = -3.5, kHook = 3.0, kTail = 2.2, kHalf = 1.6;
    std::vector<Point> line;
    for (int k = 0; k <= 22; ++k) line.push_back({0, kShaftBottom + (kShaftTop - kShaftBottom) * k / 22});
    for (int k = 1; k <= 30; ++k) {
        const double a = kPi * (1 - k / 30.0);
        line.push_back({kHook + kHook * std::cos(a), kShaftTop - kHook * std::sin(a)});
    }
    for (int k = 1; k <= 5; ++k) line.push_back({2 * kHook, kShaftTop + kTail * k / 5});
    std::vector<double> along(line.size(), 0);
    for (std::size_t i = 1; i < line.size(); ++i)
        along[i] = along[i - 1] + std::hypot(line[i].x - line[i - 1].x, line[i].y - line[i - 1].y);
    // Turned about the middle of what it covers.
    const Point pivot{kHook - kHalf / 2, (kShaftBottom + kShaftTop - kHook) / 2};
    const double lx = -0.45, ly = -0.6, lz = 0.66;
    const double ln = std::sqrt(lx * lx + ly * ly + lz * lz);
    const double hx = lx / ln, hy = ly / ln, hz = lz / ln + 1, hn = std::sqrt(hx * hx + hy * hy + hz * hz);
    constexpr int kMid = kCaneSize / 2;
    for (int turn = 0; turn < kCaneTurns; ++turn) {
        const double angle = 2 * kPi * turn / kCaneTurns, ca = std::cos(angle), sa = std::sin(angle);
        std::vector<int> grid(static_cast<std::size_t>(kCaneSize) * kCaneSize, -1);
        for (int y = 0; y < kCaneSize; ++y) {
            for (int x = 0; x < kCaneSize; ++x) {
                // Back from the screen to the cane (turned clockwise on the screen).
                const double sx = x - kMid, sy = y - kMid;  // pixel centres, the anchor's at 0
                const Point p{pivot.x + sx * ca + sy * sa, pivot.y - sx * sa + sy * ca};
                // The nearest point of the middle line.
                double best = 1e18, s = 0, across = 0;
                Point normal{1, 0};
                for (std::size_t i = 1; i < line.size(); ++i) {
                    const Point a = line[i - 1], b = line[i];
                    const double ex = b.x - a.x, ey = b.y - a.y, len2 = ex * ex + ey * ey;
                    const double u = std::clamp(((p.x - a.x) * ex + (p.y - a.y) * ey) / len2, 0.0, 1.0);
                    const double qx = a.x + ex * u, qy = a.y + ey * u;
                    const double d2 = (p.x - qx) * (p.x - qx) + (p.y - qy) * (p.y - qy);
                    if (d2 >= best) continue;
                    best = d2;
                    const double len = std::sqrt(len2);
                    normal = {-ey / len, ex / len};
                    s = along[i - 1] + len * u;
                    across = (p.x - qx) * normal.x + (p.y - qy) * normal.y;
                }
                if (best > kHalf * kHalf) continue;
                // The stripes slant round the cane.
                const bool red = std::fmod(s + 0.9 * across + 40.0, 3.6) < 1.5;
                const auto& base = red ? kCaneRed : kCaneWhite;
                // The cylinder's normal, turned back to the screen.
                const double t = std::clamp(across / kHalf, -1.0, 1.0);
                const double mx = normal.x * t, my = normal.y * t, nz = std::sqrt(std::max(0.0, 1 - t * t));
                const double nx = mx * ca - my * sa, ny = mx * sa + my * ca;
                const double lambert = std::max(0.0, (nx * lx + ny * ly + nz * lz) / ln);
                const double spec = std::pow(std::max(0.0, (nx * hx + ny * hy + nz * hz) / hn), 20);
                const double k = 0.3 + 0.8 * lambert;
                grid[static_cast<std::size_t>(y) * kCaneSize + x] =
                    christmas_nearest_colour(palette, std::min(255.0, base[0] * k + 200 * spec),
                                   std::min(255.0, base[1] * k + 200 * spec), std::min(255.0, base[2] * k + 200 * spec));
            }
        }
        christmas_encode_frame(grid, kCaneSize, kCaneSize, kMid, kMid, cane_data_[static_cast<std::size_t>(turn)],
                     cane_frames_[static_cast<std::size_t>(turn)]);
    }
    canes_ = true;
}

// @orig none: port addition (Christmas candy canes)
const ShapeFrame& ChristmasRockets::candy_cane(int turn, const Palette& palette) {
    if (!canes_) make_canes(palette);
    return cane_frames_[static_cast<std::size_t>(((turn % kCaneTurns) + kCaneTurns) % kCaneTurns)];
}

// @orig none: port addition (Christmas candy canes)
int ChristmasRockets::cane_turn(ObjId item, std::uint32_t ticks) {
    return static_cast<int>((ticks / 3 + item * 5u) % kCaneTurns);
}

// @orig none: port addition (Christmas rockets)
void ChristmasRockets::dress(std::vector<DrawItem>& list, const Palette& palette, std::uint32_t ticks) {
    for (DrawItem& d : list) {
        if (!d.item) continue;
        if (is_rocket_sprite(*d.item)) d.frame = &bauble(d.item->id, palette);
        else if (is_energy_shot_sprite(*d.item)) d.frame = &candy_cane(cane_turn(d.item->id, ticks), palette);
        else continue;
        d.mirrored = false;
        d.left = d.sx - d.frame->xoff;
        d.top = d.sy - d.frame->yoff;
        d.right = d.left + d.frame->width;
        d.bottom = d.top + d.frame->height;
    }
}

// @orig none: port addition (Christmas rockets)
void ChristmasRockets::ring(const World& world, Audio* audio, const std::vector<ObjId>& rockets) {
    if (!audio) {
        bells_ = -1;
        return;
    }
    if (rockets.empty()) {
        if (bells_ >= 0) audio->voices.stop(bells_);
        bells_ = -1;
        return;
    }
    int volume = 0;
    for (const ObjId id : rockets) volume = std::max(volume, SoundSources::volume_for(world, id));
    if (bells_ < 0 || !audio->voices.is_playing(bells_)) {
        bells_sample_ = SoundSample{std::span<const std::int8_t>(kXmasBells, kXmasBellsLength), 0,
                                    static_cast<std::uint32_t>(kXmasBellsLength),
                                    static_cast<std::uint16_t>(kXmasBellsRate)};
        bells_ = audio->voices.play_sample(bells_sample_, kBellsTag, volume, 0, true);
    } else {
        audio->voices.set_volume(bells_, volume);
    }
}

// @orig none: port addition (Christmas rockets)
void ChristmasRockets::burst(const World& world, Audio* audio, World::Point at) {
    if (bursts_.size() >= kMaxBursts) bursts_.erase(bursts_.begin());
    Burst& b = bursts_.emplace_back();
    b.x = at.x;
    b.y = at.y;
    b.z = at.z + 40;  // over the explosion's cloud
    b.seed = next_random(seed_);
    std::uint32_t r = b.seed | 1;
    const auto pick = [&r] { return kSparkColours[next_random(r) % kSparkColours.size()]; };
    b.colours[0] = pick();
    // Mostly two colours, a few bursts of one.
    b.colours[1] = b.colours[0];
    if (random01(r) < 0.7) {
        for (int k = 0; k < 4 && b.colours[1].x == b.colours[0].x && b.colours[1].y == b.colours[0].y &&
                        b.colours[1].z == b.colours[0].z;
             ++k)
            b.colours[1] = pick();
    }
    b.sparks.reserve(kSparks);
    for (int i = 0; i < kSparks; ++i) {
        // A shell: directions even over the sphere, speeds alike.
        const double cz = random01(r) * 2 - 1, phi = random01(r) * 2 * kPi, sxy = std::sqrt(1 - cz * cz);
        const double speed = 380 * (0.86 + 0.14 * random01(r));
        Spark s;
        s.x = b.x;
        s.y = b.y;
        s.z = b.z;
        s.vx = speed * sxy * std::cos(phi);
        s.vy = speed * sxy * std::sin(phi);
        s.vz = speed * cz * 0.8;
        s.life = 1.4 + 0.55 * random01(r);
        s.colour = i % 2;
        b.sparks.push_back(s);
    }
    if (audio) {
        crackle_sample_ = SoundSample{std::span<const std::int8_t>(crackle_sound()), 0, 0,
                                      static_cast<std::uint16_t>(kCrackleRate)};
        audio->voices.play_sample(crackle_sample_, kCrackleTag, volume_at(world, at), 0, false);
    }
}

// @orig none: port addition (Christmas rockets)
void ChristmasRockets::advance(double dt) {
    if (dt <= 0) return;
    const double drag = std::exp(-2.1 * dt);
    const std::vector<double>& pops = crackle_pops();
    for (Burst& b : bursts_) {
        b.age += dt;
        for (Spark& s : b.sparks) {
            s.vx *= drag;
            s.vy *= drag;
            s.vz = s.vz * drag - 95 * dt;
            s.x += s.vx * dt;
            s.y += s.vy * dt;
            s.z += s.vz * dt;
        }
        // The crackle's pops, each a flash on a spark.
        std::uint32_t r = b.seed ^ static_cast<std::uint32_t>(b.next_pop * 2654435761u) ^ 0x9E3779B9u;
        while (b.next_pop < pops.size() && pops[b.next_pop] <= b.age) {
            ++b.next_pop;
            const Spark& s = b.sparks[next_random(r) % b.sparks.size()];
            glitter_.push_back({s.x + (random01(r) - 0.5) * 10, s.y + (random01(r) - 0.5) * 10,
                                s.z + (random01(r) - 0.5) * 8, 0.0});
        }
    }
    std::erase_if(bursts_, [](const Burst& b) { return b.age > kBurstLife; });
    for (Glitter& g : glitter_) g.age += dt;
    std::erase_if(glitter_, [](const Glitter& g) { return g.age > kGlitterLife; });
}

// @orig none: port addition (Christmas rockets)
void ChristmasRockets::clear(Audio* audio) {
    if (audio && bells_ >= 0) audio->voices.stop(bells_);
    bells_ = -1;
    bursts_.clear();
    glitter_.clear();
}

// @orig none: port addition (Christmas rockets)
void ChristmasRockets::draw(std::uint32_t* argb, int width, int height, int view_left, int view_top,
                            const std::uint8_t* world_layer, const std::uint8_t* final_layer) const {
    draw(bursts_, glitter_, argb, width, height, view_left, view_top, world_layer, final_layer);
}

// @orig none: port addition (Christmas rockets)
void ChristmasRockets::draw(const std::vector<Burst>& bursts, const std::vector<Glitter>& glitter,
                            std::uint32_t* argb, int width, int height, int view_left, int view_top,
                            const std::uint8_t* world_layer, const std::uint8_t* final_layer) {
    if (!argb) return;
    const Canvas c{argb, width, height, world_layer, final_layer};
    // render.hpp: sx = (x - y) / 2, sy = (x + y) / 4 - z, usecode units.
    const auto sx = [&](double x, double y) { return (x - y) / 2 - view_left; };
    const auto sy = [&](double x, double y, double z) { return (x + y) / 4 - z - view_top; };
    for (const Burst& b : bursts) {
        // The flash of the burst.
        if (b.age < 0.2) {
            const double f = 1 - b.age / 0.2;
            c.glow(sx(b.x, b.y), sy(b.x, b.y, b.z), 3 + b.age * 25, 9 + b.age * 70, b.colours[0], 0.9,
                   0.9 * f * f);
        }
        for (std::size_t i = 0; i < b.sparks.size(); ++i) {
            const Spark& s = b.sparks[i];
            if (b.age >= s.life) continue;
            const double u = b.age / s.life;
            double alpha = u < 0.6 ? 1.0 : 1 - (u - 0.6) / 0.4;
            // Twinkling as they burn out.
            if (u > 0.6) {
                const double tw = 0.5 + 0.5 * std::sin(b.age * 38 + static_cast<double>(i) * 2.3);
                alpha *= 0.35 + 0.65 * tw * tw;
            }
            const Vec3& col = b.colours[static_cast<std::size_t>(s.colour)];
            // White hot at first.
            const double white = 0.55 * std::exp(-b.age / 0.15) + 0.18;
            const double hx = sx(s.x, s.y), hy = sy(s.x, s.y, s.z);
            // The trail, back along the way it went.
            for (int k = 1; k <= 6; ++k) {
                const double back = k * 0.03;
                const double tx = sx(s.x - s.vx * back, s.y - s.vy * back);
                const double ty = sy(s.x - s.vx * back, s.y - s.vy * back, s.z - s.vz * back);
                c.glow(tx, ty, 0.55, 1.1, col, 0.15, alpha * (0.75 - 0.11 * k));
            }
            c.glow(hx, hy, 0.8, 2.0, col, white, alpha);
        }
    }
    for (const Glitter& g : glitter) {
        const double f = 1 - g.age / kGlitterLife;
        const double x = sx(g.x, g.y), y = sy(g.x, g.y, g.z);
        const Vec3 gold{1.0f, 0.85f, 0.55f};
        c.glow(x, y, 1.2, 3.0, gold, 1.0, f);
        // The spikes of the flash.
        for (int k = 2; k <= 6; ++k) {
            const double a = f * 0.7 / (k - 1);
            c.add(static_cast<int>(x) + k, static_cast<int>(y), 255 * a, 235 * a, 200 * a);
            c.add(static_cast<int>(x) - k, static_cast<int>(y), 255 * a, 235 * a, 200 * a);
            c.add(static_cast<int>(x), static_cast<int>(y) + k / 2, 255 * a, 235 * a, 200 * a);
            c.add(static_cast<int>(x), static_cast<int>(y) - k / 2, 255 * a, 235 * a, 200 * a);
        }
    }
}

// @orig none: port addition (Christmas rockets)
std::vector<PointLight> ChristmasRockets::lights() const {
    std::vector<PointLight> out;
    for (const Burst& b : bursts_) {
        if (b.age > 1.9) continue;
        double mx = 0, my = 0, mz = 0;
        for (const Spark& s : b.sparks) mx += s.x, my += s.y, mz += s.z;
        const double n = static_cast<double>(std::max<std::size_t>(1, b.sparks.size()));
        const double flash = 3.0 * std::exp(-b.age / 0.12);
        const double glow = 1.5 * std::max(0.0, 1 - b.age / 1.7) * (0.85 + 0.15 * std::sin(b.age * 37));
        const Vec3 col{(b.colours[0].x + b.colours[1].x) / 2, (b.colours[0].y + b.colours[1].y) / 2,
                       (b.colours[0].z + b.colours[1].z) / 2};
        PointLight l;
        l.pos = {static_cast<float>(mx / n * 2), static_cast<float>(my / n * 2),
                 static_cast<float>(mz / n * kLightZScale)};
        l.color = Vec3{static_cast<float>(flash * 0.9 + glow * col.x), static_cast<float>(flash * 0.85 + glow * col.y),
                       static_cast<float>(flash * 0.8 + glow * col.z)};
        l.radius = 650;
        out.push_back(l);
    }
    return out;
}

}  // namespace crusader
