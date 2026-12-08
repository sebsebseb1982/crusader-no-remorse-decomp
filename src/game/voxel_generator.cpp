#include "game/voxel_generator.hpp"

#include "core/anim_dat.hpp"
#include "core/flex.hpp"
#include "core/no_regret.hpp"
#include "core/shape.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <exception>
#include <fstream>
#include <limits>
#include <map>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <unordered_map>
#include <utility>

// The fit compares single-precision sums to thresholds: as the original
// tool, no fused multiply-add (CMakeLists.txt sets it for GCC).
#if defined(_MSC_VER) && !defined(__clang__)
#pragma fp_contract(off)
#elif defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif

namespace crusader {
namespace {

using Mat3 = std::array<std::array<float, 3>, 3>;
using Vec2 = std::array<float, 2>;
using Int3 = std::array<int, 3>;

constexpr std::array<Int3, 6> kNormals{{{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}};
// The Silencer's actions with a voxel clip, in the library's order.
constexpr std::array<std::uint16_t, 47> kClipActions{
    0x00, 0x01, 0x02, 0x03, 0x04, 0x07, 0x08, 0x0B, 0x0C, 0x0D, 0x0F, 0x10, 0x12, 0x14, 0x17, 0x18,
    0x19, 0x1A, 0x1C, 0x1D, 0x1F, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x2B, 0x2C,
    0x2D, 0x2E, 0x2F, 0x30, 0x31, 0x32, 0x33, 0x34, 0x36, 0x38, 0x3A, 0x3B, 0x3D, 0x3E, 0x37};
// No Regret's moves (engine/world/no_regret_moves.hpp): its forward roll, kept
// under its own action, and its crouched steps, whose actions are No
// Remorse's kneeling ones: kept under kNoRegretStepClip + action.
constexpr std::uint16_t kForwardRoll = 0x05;
constexpr std::array<std::uint16_t, 5> kRegretActions{kForwardRoll, 0x34, 0x33, 0x35, 0x1B};
constexpr std::uint16_t kFallForwards = 0x14;
constexpr std::uint16_t kElectricShock = 0x37;
constexpr std::array<std::uint16_t, 4> kMotionClips{0x12, 0x14, 0x38, 0x3A};
constexpr std::uint16_t kMissingPose = 0xffff;
constexpr std::uint16_t kMirror = 0x8000;
constexpr double kPitchDegrees = 26;
constexpr Vec2 kOffset{-0.4f, -12.0f};
constexpr double kStep = 0.5;

// The fit throws this when carving leaves nothing: the next setting is tried.
struct NoVoxels {};

struct Cancel {
    const std::atomic<bool>* flag = nullptr;
    // @orig none: voxel generation
    void check() const {
        if (flag && flag->load(std::memory_order_relaxed)) throw VoxelGenerationCancelled{};
    }
};

// The generation's flag, for the loops of the fit (set in each worker).
thread_local const std::atomic<bool>* t_cancel = nullptr;
void check_cancelled() { Cancel{t_cancel}.check(); }

// A decoded sprite: palette indices, -1 transparent; (x, y) its anchor.
struct View {
    int width = 0, height = 0, x = 0, y = 0;
    std::vector<std::int16_t> pixels;
    std::int16_t at(int c, int r) const { return pixels[std::size_t(r) * std::size_t(width) + std::size_t(c)]; }
    bool opaque(int c, int r) const { return c >= 0 && r >= 0 && c < width && r < height && at(c, r) >= 0; }
    std::size_t opaque_count() const {
        return std::size_t(std::count_if(pixels.begin(), pixels.end(), [](std::int16_t p) { return p >= 0; }));
    }
};
using Views = std::vector<const View*>;

struct Clip {
    std::uint16_t action = 0;
    std::vector<int> poses;  // source indices
};

struct Inputs {
    std::vector<Clip> clips;
    std::vector<Views> sources;                          // the views of each unique pose
    std::vector<std::vector<std::uint16_t>> references;  // their frame references (0x8000 mirrored)
    std::map<std::uint16_t, View> views;
};

struct Palette {
    std::array<std::array<std::uint8_t, 3>, 256> rgb{};
    std::vector<int> candidates;  // first index of each distinct colour, in colour order
};

// An offset in pixels, single precision unless `f64` (the original tool
// mixed them; it changes the last bits of the rasterized faces).
struct Offset {
    double x = 0, y = 0;
    bool f64 = false;
};
Offset single(Vec2 v) { return {v[0], v[1], false}; }

struct Geometry {
    std::vector<Int3> voxels;
    std::vector<std::int32_t> owners;  // face -> voxel
    std::vector<std::uint8_t> sides;   // face -> normal
};

// Voxel grid: index (ix * ny + iy) * nz + iz, coordinates lower + i.
struct Grid {
    Int3 lower{};
    Int3 size{};
    std::size_t count() const { return std::size_t(size[0]) * std::size_t(size[1]) * std::size_t(size[2]); }
    // @orig none: voxel generation
    void point(std::int32_t i, float& x, float& y, float& z) const {
        const int iz = i % size[2];
        const int t = i / size[2];
        y = float(lower[1] + t % size[1]);
        x = float(lower[0] + t / size[1]);
        z = float(lower[2] + iz);
    }
};

// The distance field of a silhouette, at 4 samples a pixel.
struct Field {
    int width = 0, height = 0;
    std::vector<float> d;
};

constexpr int kMaskScale = 4;
constexpr int kMaskPad = 4;

// ---------------------------------------------------------------- numbers

float dot3(const std::array<float, 3>& r, float x, float y, float z) {
    float s = x * r[0];
    s = s + y * r[1];
    return s + z * r[2];
}

// numpy.round: halves to even.
float round_even(float v) { return std::nearbyint(v); }
double round_even(double v) { return std::nearbyint(v); }

std::int64_t floor_div(std::int64_t a, std::int64_t b) {
    std::int64_t q = a / b;
    if ((a % b != 0) && ((a < 0) != (b < 0))) --q;
    return q;
}

// Symmetric eigen decomposition (Jacobi): eigenvalues in `values`, vectors
// in the columns of `vectors` (n x n, row-major).
// @orig none: voxel generation
void eigen_symmetric(std::vector<double> a, int n, std::vector<double>& values, std::vector<double>& vectors) {
    vectors.assign(std::size_t(n) * n, 0.0);
    for (int i = 0; i < n; ++i) vectors[std::size_t(i) * n + i] = 1.0;
    for (int sweep = 0; sweep < 100; ++sweep) {
        double off = 0;
        for (int p = 0; p < n; ++p)
            for (int q = p + 1; q < n; ++q) off += a[std::size_t(p) * n + q] * a[std::size_t(p) * n + q];
        if (off < 1e-300) break;
        for (int p = 0; p < n; ++p) {
            for (int q = p + 1; q < n; ++q) {
                const double apq = a[std::size_t(p) * n + q];
                if (std::abs(apq) < 1e-300) continue;
                const double app = a[std::size_t(p) * n + p], aqq = a[std::size_t(q) * n + q];
                const double theta = (aqq - app) / (2 * apq);
                const double t = (theta >= 0 ? 1.0 : -1.0) / (std::abs(theta) + std::sqrt(theta * theta + 1));
                const double c = 1 / std::sqrt(t * t + 1), s = t * c;
                for (int k = 0; k < n; ++k) {
                    const double akp = a[std::size_t(k) * n + p], akq = a[std::size_t(k) * n + q];
                    a[std::size_t(k) * n + p] = c * akp - s * akq;
                    a[std::size_t(k) * n + q] = s * akp + c * akq;
                }
                for (int k = 0; k < n; ++k) {
                    const double apk = a[std::size_t(p) * n + k], aqk = a[std::size_t(q) * n + k];
                    a[std::size_t(p) * n + k] = c * apk - s * aqk;
                    a[std::size_t(q) * n + k] = s * apk + c * aqk;
                }
                for (int k = 0; k < n; ++k) {
                    const double vkp = vectors[std::size_t(k) * n + p], vkq = vectors[std::size_t(k) * n + q];
                    vectors[std::size_t(k) * n + p] = c * vkp - s * vkq;
                    vectors[std::size_t(k) * n + q] = s * vkp + c * vkq;
                }
            }
        }
    }
    values.resize(std::size_t(n));
    for (int i = 0; i < n; ++i) values[std::size_t(i)] = a[std::size_t(i) * n + i];
}

// numpy.linalg.lstsq: the least-squares solution of A x = b of least norm
// (A is m x n, row-major); singular values under rcond times the largest
// count as zero.
// @orig none: voxel generation
std::vector<double> lstsq(const std::vector<double>& a, int m, int n, const std::vector<double>& b, double rcond) {
    std::vector<double> normal(std::size_t(n) * n, 0.0), atb(std::size_t(n), 0.0);
    for (int r = 0; r < m; ++r) {
        for (int i = 0; i < n; ++i) {
            const double ari = a[std::size_t(r) * n + i];
            atb[std::size_t(i)] += ari * b[std::size_t(r)];
            for (int j = 0; j < n; ++j) normal[std::size_t(i) * n + j] += ari * a[std::size_t(r) * n + j];
        }
    }
    std::vector<double> values, vectors;
    eigen_symmetric(normal, n, values, vectors);
    double largest = 0;
    for (const double v : values) largest = std::max(largest, v);
    const double cutoff = rcond * rcond * largest;
    std::vector<double> x(std::size_t(n), 0.0);
    for (int k = 0; k < n; ++k) {
        if (!(values[std::size_t(k)] > cutoff)) continue;
        double projection = 0;
        for (int i = 0; i < n; ++i) projection += vectors[std::size_t(i) * n + k] * atb[std::size_t(i)];
        projection /= values[std::size_t(k)];
        for (int i = 0; i < n; ++i) x[std::size_t(i)] += vectors[std::size_t(i) * n + k] * projection;
    }
    return x;
}

// numpy.quantile, linear method, of sorted values.
// @orig none: voxel generation
double quantile(const std::vector<double>& sorted, double q) {
    const auto n = sorted.size();
    const double index = double(n - 1) * q;
    double previous = std::floor(index);
    const double gamma = index - previous;
    std::size_t lo = std::size_t(std::max(0.0, previous));
    std::size_t hi = std::min(lo + 1, n - 1);
    lo = std::min(lo, n - 1);
    const double a = sorted[lo], b = sorted[hi];
    const double diff = b - a;
    return gamma >= 0.5 ? b - diff * (1 - gamma) : a + diff * gamma;
}

// numpy.interp.
// @orig none: voxel generation
double interp(double x, const std::vector<double>& xp, const std::vector<double>& fp) {
    if (x < xp.front()) return fp.front();
    if (x >= xp.back()) return fp.back();
    std::size_t j = 0;
    while (j + 1 < xp.size() && xp[j + 1] <= x) ++j;
    if (xp[j] == x) return fp[j];
    const double slope = (fp[j + 1] - fp[j]) / (xp[j + 1] - xp[j]);
    return slope * (x - xp[j]) + fp[j];
}

// ---------------------------------------------------------------- data

void put_u16(std::vector<std::uint8_t>& out, unsigned v) {
    out.push_back(std::uint8_t(v));
    out.push_back(std::uint8_t(v >> 8));
}
void put_u32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(std::uint8_t(v >> (8 * i)));
}
void put_f32(std::vector<std::uint8_t>& out, float v) {
    std::uint32_t bits;
    std::memcpy(&bits, &v, 4);
    put_u32(out, bits);
}
unsigned get_u16(const std::vector<std::uint8_t>& in, std::size_t at) { return in.at(at) | in.at(at + 1) << 8; }
std::int16_t get_i16(const std::vector<std::uint8_t>& in, std::size_t at) { return std::int16_t(get_u16(in, at)); }

// @orig none: voxel generation
Palette read_palette(const std::vector<std::uint8_t>& pal) {
    if (pal.size() < 768) throw std::runtime_error("GAMEPAL.PAL is too short");
    Palette p;
    for (int i = 0; i < 256; ++i)
        for (int k = 0; k < 3; ++k) {
            const std::uint8_t v = pal[std::size_t(i) * 3 + k];
            p.rgb[std::size_t(i)][std::size_t(k)] = std::uint8_t((v << 2) | (v >> 4));
        }
    std::vector<int> order(256);
    for (int i = 0; i < 256; ++i) order[std::size_t(i)] = i;
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return p.rgb[std::size_t(a)] < p.rgb[std::size_t(b)]; });
    for (std::size_t i = 0; i < order.size(); ++i)
        if (i == 0 || p.rgb[std::size_t(order[i])] != p.rgb[std::size_t(order[i - 1])]) p.candidates.push_back(order[i]);
    return p;
}

// @orig none: voxel generation
Inputs read_inputs(const std::vector<std::uint8_t>& anim_bytes, const std::vector<std::uint8_t>& shape_bytes,
                   std::span<const std::uint16_t> actions) {
    const AnimDat anim = AnimDat::parse(anim_bytes);
    const Shape shape = Shape::parse(shape_bytes);
    Inputs in;
    std::map<std::vector<std::uint16_t>, int> lookup;
    const auto decode = [&](std::uint16_t ref) -> const View* {
        if (auto it = in.views.find(ref); it != in.views.end()) return &it->second;
        const std::size_t index = ref & 4095;
        if (index >= shape.frames().size()) throw std::runtime_error("Silencer frame out of range");
        const ShapeFrame& frame = shape.frames()[index];
        View view;
        view.width = frame.width;
        view.height = frame.height;
        view.x = frame.xoff;
        view.y = frame.yoff;
        view.pixels.resize(std::size_t(std::max(0, frame.width)) * std::size_t(std::max(0, frame.height)));
        const bool mirrored = (ref & kMirror) != 0;
        for (int r = 0; r < frame.height; ++r)
            for (int c = 0; c < frame.width; ++c)
                view.pixels[std::size_t(r) * frame.width + c] =
                    std::int16_t(frame.pixel(mirrored ? frame.width - 1 - c : c, r));
        if (mirrored) view.x = frame.width - 1 - frame.xoff;
        return &in.views.emplace(ref, std::move(view)).first->second;
    };
    for (const std::uint16_t action : actions) {
        const AnimAction* a = anim.action(1, action);
        if (!a) continue;
        const std::size_t count = a->frame_count();
        const std::size_t directions = a->directions();
        Clip clip{action, {}};
        for (std::size_t phase = 0; phase < count; ++phase) {
            std::vector<std::uint16_t> refs;
            for (std::size_t d = 0; d < directions; ++d) {
                const auto& raw = a->frames.at(d * count + phase).raw;
                refs.push_back(std::uint16_t((raw[0] | raw[1] << 8) & 0x8fff));
            }
            auto [it, added] = lookup.emplace(refs, int(in.sources.size()));
            if (added) {
                Views views;
                for (const auto ref : refs) views.push_back(decode(ref));
                in.sources.push_back(std::move(views));
                in.references.push_back(refs);
            }
            clip.poses.push_back(it->second);
        }
        in.clips.push_back(std::move(clip));
    }
    return in;
}

// ---------------------------------------------------------------- fitting

// @orig none: voxel generation
Mat3 camera(int direction, double pitch, int directions) {
    const double azimuth = std::numbers::pi / 4 + direction * (2 * std::numbers::pi / directions);
    const double rx = std::cos(azimuth), ry = -std::sin(azimuth);
    const double ax = -ry, ay = rx;
    const double sp = std::sin(pitch), cp = std::cos(pitch);
    return {{{float(rx), float(ry), 0.0f},
             {float(ax * sp), float(ay * sp), float(-cp)},
             {float(ax * cp), float(ay * cp), float(sp)}}};
}

// @orig none: voxel generation
Mat3 scaled(const Mat3& m, double step) {
    Mat3 r = m;
    for (auto& row : r)
        for (auto& v : row) v = v * float(step);
    return r;
}

// Euclidean distance of each pixel to the nearest pixel that is not set
// (OpenCV's precise distanceTransform; exact).
// @orig none: voxel generation
std::vector<float> distance_to_unset(const std::vector<std::uint8_t>& set, int w, int h) {
    constexpr double kInf = std::numeric_limits<double>::infinity();
    std::vector<double> column(std::size_t(w) * h);
    for (int x = 0; x < w; ++x) {
        double d = kInf;
        for (int y = 0; y < h; ++y) {
            d = set[std::size_t(y) * w + x] ? d + 1 : 0;
            column[std::size_t(y) * w + x] = d;
        }
        d = kInf;
        for (int y = h - 1; y >= 0; --y) {
            d = set[std::size_t(y) * w + x] ? d + 1 : 0;
            double& c = column[std::size_t(y) * w + x];
            c = std::min(c, d);
        }
    }
    std::vector<float> out(std::size_t(w) * h);
    std::vector<int> v(std::size_t(w) + 1);
    std::vector<double> z(std::size_t(w) + 2);
    std::vector<double> f(static_cast<std::size_t>(w));
    for (int y = 0; y < h; ++y) {
        int k = -1;
        for (int q = 0; q < w; ++q) {
            const double g = column[std::size_t(y) * w + q];
            f[std::size_t(q)] = g * g;
            if (g == kInf) continue;
            while (k >= 0) {
                const int p = v[std::size_t(k)];
                const double s = ((f[std::size_t(q)] + double(q) * q) - (f[std::size_t(p)] + double(p) * p)) / (2.0 * q - 2.0 * p);
                if (s <= z[std::size_t(k)]) {
                    --k;
                    continue;
                }
                ++k;
                v[std::size_t(k)] = q;
                z[std::size_t(k)] = s;
                z[std::size_t(k) + 1] = kInf;
                break;
            }
            if (k < 0) {
                k = 0;
                v[0] = q;
                z[0] = -kInf;
                z[1] = kInf;
            }
        }
        if (k < 0) {
            for (int q = 0; q < w; ++q) out[std::size_t(y) * w + q] = std::sqrt(1e15f);
            continue;
        }
        int j = 0;
        for (int q = 0; q < w; ++q) {
            while (z[std::size_t(j) + 1] < q) ++j;
            const int p = v[std::size_t(j)];
            const double d = double(q - p) * (q - p) + f[std::size_t(p)];
            out[std::size_t(y) * w + q] = std::sqrt(float(d));
        }
    }
    return out;
}

// @orig none: voxel generation
Field distance_field(const View& view) {
    Field field;
    field.width = (view.width + 2 * kMaskPad) * kMaskScale;
    field.height = (view.height + 2 * kMaskPad) * kMaskScale;
    std::vector<std::uint8_t> mask(std::size_t(field.width) * field.height), outside(mask.size());
    for (int y = 0; y < field.height; ++y)
        for (int x = 0; x < field.width; ++x) {
            const bool in = view.opaque(x / kMaskScale - kMaskPad, y / kMaskScale - kMaskPad);
            mask[std::size_t(y) * field.width + x] = in;
            outside[std::size_t(y) * field.width + x] = !in;
        }
    const auto inside = distance_to_unset(mask, field.width, field.height);
    const auto out = distance_to_unset(outside, field.width, field.height);
    field.d.resize(mask.size());
    for (std::size_t i = 0; i < mask.size(); ++i) {
        const float t = inside[i] - out[i];
        const float sign = t > 0 ? 1.0f : t < 0 ? -1.0f : 0.0f;
        field.d[i] = (t - sign * 0.5f) / float(kMaskScale);
    }
    return field;
}

// The signed distance (pixels, positive inside) at a point of the view.
// @orig none: voxel generation
double sample_distance(const Field& f, float px, float py) {
    const float sx = ((px + float(kMaskPad)) + 0.5f) * float(kMaskScale) - 0.5f;
    const float sy = ((py + float(kMaskPad)) + 0.5f) * float(kMaskScale) - 0.5f;
    const float u = std::min(std::max(sx, 0.0f), float(double(f.width) - 1.01));
    const float v = std::min(std::max(sy, 0.0f), float(double(f.height) - 1.01));
    const int x = int(u), y = int(v);
    const double a = double(u) - x, b = double(v) - y;
    const float* r0 = &f.d[std::size_t(y) * f.width];
    const float* r1 = r0 + f.width;
    return (double(r0[x]) * (1 - a) + double(r0[x + 1]) * a) * (1 - b) +
           (double(r1[x]) * (1 - a) + double(r1[x + 1]) * a) * b;
}

// The view's pixel of a grid point.
// @orig none: voxel generation
inline void project(const Grid& g, std::int32_t i, const Mat3& cam, Vec2 offset, float& px, float& py) {
    float x, y, z;
    g.point(i, x, y, z);
    px = dot3(cam[0], x, y, z) + offset[0];
    py = dot3(cam[1], x, y, z) + offset[1];
}

// @orig none: voxel generation
Grid silhouette_grid(double step, const std::vector<Mat3>& cams, const Views& views, const std::vector<Vec2>& offsets) {
    std::array<double, 3> lower{-24, -24, -10}, upper{24, 24, 108};
    const std::size_t n = views.size();
    // The axis-aligned views bound the body even when it lies flat or leaps
    // well outside the standing envelope. Leave room for anchor refinement.
    for (int axis = 0; axis < 2; ++axis) {
        double lo = std::numeric_limits<double>::infinity(), hi = -lo;
        for (std::size_t i = 0; i < n; ++i) {
            if (!(std::abs(cams[i][0][std::size_t(axis)]) > 0.99)) continue;
            const double c = cams[i][0][std::size_t(axis)];
            const double edges[2] = {double(-offsets[i][0]), double(views[i]->width - 1) - double(offsets[i][0])};
            for (const double e : edges) {
                lo = std::min(lo, e * c);
                hi = std::max(hi, e * c);
            }
        }
        if (!(lo <= hi)) throw std::runtime_error("no camera faces an axis");
        lower[std::size_t(axis)] = lo - 4;
        upper[std::size_t(axis)] = hi + 4;
    }
    const double corners[4][2] = {{lower[0], lower[1]}, {lower[0], upper[1]}, {upper[0], lower[1]}, {upper[0], upper[1]}};
    double low_z = -std::numeric_limits<double>::infinity(), high_z = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < n; ++i) {
        double vmin = std::numeric_limits<double>::infinity(), vmax = -vmin;
        for (const auto& corner : corners) {
            const double v = double(cams[i][1][0]) * corner[0] + double(cams[i][1][1]) * corner[1];
            vmin = std::min(vmin, v);
            vmax = std::max(vmax, v);
        }
        const float depth_scale = -cams[i][1][2];
        low_z = std::max(low_z, (vmin - double(views[i]->height - 1) + double(offsets[i][1])) / double(depth_scale));
        high_z = std::min(high_z, (vmax + double(offsets[i][1])) / double(depth_scale));
    }
    lower[2] = low_z - 5;
    upper[2] = high_z + 5;
    Grid g;
    for (int k = 0; k < 3; ++k) {
        g.lower[std::size_t(k)] = int(std::floor(lower[std::size_t(k)] / step));
        g.size[std::size_t(k)] = std::max(0, int(std::ceil(upper[std::size_t(k)] / step)) - g.lower[std::size_t(k)]);
    }
    if (g.count() > std::size_t(std::numeric_limits<std::int32_t>::max()))
        throw std::runtime_error("voxel grid too large");
    return g;
}

// @orig none: voxel generation
std::vector<Vec2> initial_registration(const Views& views, const Views& standing, const std::vector<Mat3>& cams,
                                       bool views_are_standing) {
    const std::size_t n = views.size();
    std::vector<double> b0(n), vertical(n);
    const auto top_row = [](const View& v) {
        for (int r = 0; r < v.height; ++r)
            for (int c = 0; c < v.width; ++c)
                if (v.at(c, r) >= 0) return r;
        return 0;
    };
    for (std::size_t i = 0; i < n; ++i) {
        const View& v = *views[i];
        int cmin = std::numeric_limits<int>::max(), cmax = std::numeric_limits<int>::min();
        for (int r = 0; r < v.height; ++r)
            for (int c = 0; c < v.width; ++c)
                if (v.at(c, r) >= 0) {
                    cmin = std::min(cmin, c);
                    cmax = std::max(cmax, c);
                }
        b0[i] = double(cmin + cmax - 2 * v.x);
        vertical[i] = double(top_row(v) - v.y);
    }
    std::vector<double> horizontal(n);
    // Opposite cameras see the same horizontal extrema in mirror order.
    for (std::size_t i = 0; i < n; ++i) horizontal[i] = (b0[i] + b0[(i + n - n / 2) % n]) * 0.25;
    if (!views_are_standing) {
        std::vector<double> reference;
        for (const View* v : standing) reference.push_back(double(top_row(*v) - v->y));
        if (n != standing.size()) {
            std::vector<double> both;
            for (std::size_t j = 0; j < reference.size(); ++j) {
                both.push_back(reference[j]);
                both.push_back((reference[j] + reference[(j + 1) % reference.size()]) / 2);
            }
            reference = both;
        }
        std::vector<double> a(n * 3), rhs(n);
        for (std::size_t i = 0; i < n; ++i) {
            for (int k = 0; k < 3; ++k) a[i * 3 + std::size_t(k)] = cams[i][1][std::size_t(k)];
            rhs[i] = vertical[i] - reference[i];
        }
        const auto motion = lstsq(a, int(n), 3, rhs, std::numeric_limits<double>::epsilon() * double(std::max<std::size_t>(n, 3)));
        for (std::size_t i = 0; i < n; ++i)
            vertical[i] -= double(cams[i][1][0]) * motion[0] + double(cams[i][1][1]) * motion[1] +
                           double(cams[i][1][2]) * motion[2];
    }
    double mean = 0;
    for (const double v : vertical) mean += v;
    mean /= double(n);
    std::vector<Vec2> out(n);
    for (std::size_t i = 0; i < n; ++i) out[i] = {float(horizontal[i]), float(vertical[i] - mean)};
    return out;
}

// @orig none: voxel generation
std::vector<int> carving_order(const std::vector<Field>& fields) {
    std::vector<int> order(fields.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = int(i);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        return fields[std::size_t(a)].d.size() < fields[std::size_t(b)].d.size();
    });
    return order;
}

std::vector<std::int32_t> all_points(const Grid& g) {
    std::vector<std::int32_t> active(g.count());
    for (std::size_t i = 0; i < active.size(); ++i) active[i] = std::int32_t(i);
    return active;
}

// @orig none: voxel generation
std::vector<std::int32_t> carve_samples(const Grid& g, const std::vector<Mat3>& cams, const std::vector<Field>& fields,
                                        const std::vector<Vec2>& offsets, double tolerance, const std::vector<int>& order) {
    auto active = all_points(g);
    for (const int d : order) {
        check_cancelled();
        std::size_t kept = 0;
        for (const std::int32_t p : active) {
            float px, py;
            project(g, p, cams[std::size_t(d)], offsets[std::size_t(d)], px, py);
            if (sample_distance(fields[std::size_t(d)], px, py) >= -tolerance) active[kept++] = p;
        }
        active.resize(kept);
    }
    return active;
}

// @orig none: voxel generation
std::vector<std::int32_t> restore_silhouette_details(const Grid& g, const std::vector<Mat3>& cams, const Views& views,
                                                     const std::vector<Field>& fields, const std::vector<Vec2>& offsets,
                                                     const std::vector<int>& order,
                                                     const std::vector<std::int32_t>& core) {
    // Fast poses can disagree around a foot or hand. Admit nearby voxels only
    // when they explain gaps in more source views than they spill outside.
    const std::size_t n = views.size();
    std::vector<std::uint8_t> support(g.count(), 0), far(g.count(), 0);
    auto active = all_points(g);
    for (const int d : order) {
        check_cancelled();
        for (const std::int32_t p : active) {
            float px, py;
            project(g, p, cams[std::size_t(d)], offsets[std::size_t(d)], px, py);
            const double distance = sample_distance(fields[std::size_t(d)], px, py);
            support[std::size_t(p)] += distance < -0.10;
            far[std::size_t(p)] += distance < -2.5;
        }
        std::size_t kept = 0;
        for (const std::int32_t p : active)
            if (far[std::size_t(p)] <= 1 && support[std::size_t(p)] <= n / 4 + 1) active[kept++] = p;
        active.resize(kept);
    }
    std::vector<std::int32_t> candidates;
    for (const std::int32_t p : active)
        if (support[std::size_t(p)] != 0) candidates.push_back(p);
    std::vector<std::int16_t> missing(candidates.size(), 0), spills(candidates.size(), 0);
    for (std::size_t d = 0; d < n; ++d) {
        const View& image = *views[d];
        const int width = image.width, height = image.height;
        std::vector<std::uint8_t> seen(std::size_t(width) * height, 0);
        const auto pixel = [&](std::int32_t p, int& x, int& y) {
            float px, py;
            project(g, p, cams[d], offsets[d], px, py);
            x = int(std::floor(px + 0.5f));
            y = int(std::floor(py + 0.5f));
        };
        for (const std::int32_t p : core) {
            int x, y;
            pixel(p, x, y);
            if (x >= 0 && y >= 0 && x < width && y < height) seen[std::size_t(y) * width + x] = 1;
        }
        for (std::size_t c = 0; c < candidates.size(); ++c) {
            int x, y;
            pixel(candidates[c], x, y);
            const bool valid = x >= 0 && y >= 0 && x < width && y < height;
            const int u = std::clamp(x, 0, width - 1), v = std::clamp(y, 0, height - 1);
            const bool inside = valid && image.at(u, v) >= 0;
            missing[c] += inside && !seen[std::size_t(v) * width + u];
            spills[c] += !inside;
        }
    }
    const int needed = std::max<int>(2, int(n / 6));
    std::vector<std::int32_t> added;
    for (std::size_t c = 0; c < candidates.size(); ++c)
        if (missing[c] >= needed && missing[c] > spills[c]) added.push_back(candidates[c]);
    std::vector<std::int32_t> merged;
    std::set_union(core.begin(), core.end(), added.begin(), added.end(), std::back_inserter(merged));
    merged.erase(std::unique(merged.begin(), merged.end()), merged.end());
    return merged;
}

// Register each silhouette against a volume fitted from the other views.
// @orig none: voxel generation
std::vector<Vec2> snap_registration(const Grid& g, const std::vector<Mat3>& cams, const Views& views,
                                    const std::vector<Field>& fields, const std::vector<Vec2>& offsets,
                                    const std::vector<Vec2>& shifts, const std::vector<int>& order) {
    // The points outside at most one view, and which.
    auto active = all_points(g);
    std::vector<std::int8_t> missed(g.count(), -1);
    for (const int d : order) {
        check_cancelled();
        std::size_t kept = 0;
        for (const std::int32_t p : active) {
            float px, py;
            project(g, p, cams[std::size_t(d)], offsets[std::size_t(d)], px, py);
            const bool outside = sample_distance(fields[std::size_t(d)], px, py) < -0.12;
            if (outside && missed[std::size_t(p)] >= 0) continue;
            if (outside) missed[std::size_t(p)] = std::int8_t(d);
            active[kept++] = p;
        }
        active.resize(kept);
    }
    std::vector<Vec2> out(shifts.size());
    constexpr int kInset = 4;
    for (std::size_t d = 0; d < views.size(); ++d) {
        check_cancelled();
        const View& image = *views[d];
        const int height = image.height + 6, width = image.width + 6;
        const int fh = height * 4 + kInset * 2, fw = width * 4 + kInset * 2;
        std::vector<std::uint8_t> fine(std::size_t(fh) * fw, 0);
        for (const std::int32_t p : active) {
            const int m = missed[std::size_t(p)];
            if (m != -1 && m != int(d)) continue;
            float px, py;
            project(g, p, cams[d], offsets[d], px, py);
            const int x = int(std::floor((px + 3.5f) * 4.0f)) + kInset;
            const int y = int(std::floor((py + 3.5f) * 4.0f)) + kInset;
            if (x >= 0 && y >= 0 && x < fw && y < fh) fine[std::size_t(y) * fw + x] = 1;
        }
        // Summed area table: whether a 4 x 4 window holds a point.
        std::vector<int> sum(std::size_t(fh + 1) * (fw + 1), 0);
        for (int y = 0; y < fh; ++y)
            for (int x = 0; x < fw; ++x)
                sum[std::size_t(y + 1) * (fw + 1) + x + 1] = fine[std::size_t(y) * fw + x] +
                                                             sum[std::size_t(y) * (fw + 1) + x + 1] +
                                                             sum[std::size_t(y + 1) * (fw + 1) + x] -
                                                             sum[std::size_t(y) * (fw + 1) + x];
        const auto window = [&](int y, int x) {
            const int y1 = std::min(y + 4, fh), x1 = std::min(x + 4, fw);
            return sum[std::size_t(y1) * (fw + 1) + x1] - sum[std::size_t(y) * (fw + 1) + x1] -
                   sum[std::size_t(y1) * (fw + 1) + x] + sum[std::size_t(y) * (fw + 1) + x];
        };
        double best = std::numeric_limits<double>::infinity();
        Vec2 correction{0, 0};
        for (int dy = -3; dy <= 3; ++dy) {
            for (int dx = -3; dx <= 3; ++dx) {
                const int x0 = kInset - dx, y0 = kInset - dy;
                std::int64_t differ = 0;
                for (int r = 0; r < height; ++r)
                    for (int c = 0; c < width; ++c)
                        differ += (window(y0 + 4 * r, x0 + 4 * c) != 0) != image.opaque(c - 3, r - 3);
                const double cost = double(differ) + 1.25 * (dx * dx + dy * dy);
                if (cost < best) {
                    best = cost;
                    correction = {float(dx / 4.0), float(dy / 4.0)};
                }
            }
        }
        out[d] = {shifts[d][0] + correction[0], shifts[d][1] + correction[1]};
    }
    return out;
}

// Keeps the largest solid of face-connected voxels.
// @orig none: voxel generation
void keep_largest(std::vector<std::uint8_t>& volume, const Int3& size) {
    const int nx = size[0], ny = size[1], nz = size[2];
    std::vector<std::int32_t> label(volume.size(), 0);
    std::vector<std::int32_t> queue;
    std::int32_t labels = 0, best = 0;
    std::size_t best_mass = 0;
    for (int z = 0; z < nz; ++z)
        for (int x = 0; x < nx; ++x)
            for (int y = 0; y < ny; ++y) {
                const std::size_t start = (std::size_t(x) * ny + y) * nz + z;
                if (!volume[start] || label[start]) continue;
                ++labels;
                std::size_t mass = 0;
                queue.assign(1, std::int32_t(start));
                label[start] = labels;
                while (!queue.empty()) {
                    const std::int32_t i = queue.back();
                    queue.pop_back();
                    ++mass;
                    const int iz = i % nz, iy = (i / nz) % ny, ix = i / nz / ny;
                    for (const auto& n : kNormals) {
                        const int px = ix + n[0], py = iy + n[1], pz = iz + n[2];
                        if (px < 0 || py < 0 || pz < 0 || px >= nx || py >= ny || pz >= nz) continue;
                        const std::size_t j = (std::size_t(px) * ny + py) * nz + pz;
                        if (!volume[j] || label[j]) continue;
                        label[j] = labels;
                        queue.push_back(std::int32_t(j));
                    }
                }
                if (mass > best_mass) {
                    best_mass = mass;
                    best = labels;
                }
            }
    if (labels == 0) throw NoVoxels{};
    for (std::size_t i = 0; i < volume.size(); ++i) volume[i] = label[i] == best;
}

// @orig none: voxel generation
Geometry surface(const std::vector<std::uint8_t>& volume, const Int3& size, const Int3& lower) {
    Geometry geo;
    std::vector<std::size_t> occupied;
    for (std::size_t i = 0; i < volume.size(); ++i)
        if (volume[i]) occupied.push_back(i);
    const int ny = size[1], nz = size[2];
    for (const std::size_t i : occupied) {
        const int iz = int(i % nz), iy = int(i / nz % ny), ix = int(i / nz / ny);
        geo.voxels.push_back({ix + lower[0], iy + lower[1], iz + lower[2]});
    }
    for (std::size_t side = 0; side < kNormals.size(); ++side) {
        const auto& n = kNormals[side];
        for (std::size_t k = 0; k < occupied.size(); ++k) {
            const std::size_t i = occupied[k];
            const int iz = int(i % nz), iy = int(i / nz % ny), ix = int(i / nz / ny);
            const int px = ix + n[0], py = iy + n[1], pz = iz + n[2];
            const bool inside = px >= 0 && py >= 0 && pz >= 0 && px < size[0] && py < ny && pz < nz;
            if (inside && volume[(std::size_t(px) * ny + py) * nz + pz]) continue;
            geo.owners.push_back(std::int32_t(k));
            geo.sides.push_back(std::uint8_t(side));
        }
    }
    return geo;
}

// The faces of one side, as the screen sees them.
struct SideRaster {
    std::vector<std::int32_t> faces;
    float t[3][2]{};       // the screen tangents of the face
    float inv[2][2]{};     // inverse of their screen part
    float extent[2]{};
    std::array<float, 3> half{};  // from a voxel's centre to the face's
    int steps_x = 0, steps_y = 0;
};

// Inverse of a 2 x 2 matrix as LAPACK's gesv finds it (LU, partial pivoting).
// @orig none: voxel generation
void inverse2(float a, float b, float c, float d, float inv[2][2]) {
    const bool swap = std::abs(c) > std::abs(a);
    if (swap) {
        std::swap(a, c);
        std::swap(b, d);
    }
    const float l = c * (1.0f / a);
    const float u22 = d - l * b;
    for (int j = 0; j < 2; ++j) {
        const float e0 = (j == 0) != swap ? 1.0f : 0.0f;
        const float e1 = (j == 1) != swap ? 1.0f : 0.0f;
        const float x1 = (e1 - l * e0) / u22;
        inv[0][j] = (e0 - x1 * b) / a;
        inv[1][j] = x1;
    }
}

// Rasterizes the exposed cube faces and returns the visible face at every
// sample of the view (padded by 3 pixels, `samples` per pixel), -1 none.
// @orig none: voxel generation
std::vector<std::int32_t> projected_faces(const Geometry& geo, const Mat3& camera_pixels, Offset offset, int h, int w,
                                          int samples, int& width, int& height) {
    constexpr int kRegionPad = 3;
    width = (w + kRegionPad * 2) * samples;
    height = (h + kRegionPad * 2) * samples;
    const std::size_t pixels = std::size_t(width) * std::size_t(height);
    std::vector<float> front_depth(pixels, -std::numeric_limits<float>::infinity());
    std::vector<std::int32_t> front_face(pixels, -1);
    Mat3 screen = camera_pixels;
    for (int k = 0; k < 2; ++k)
        for (auto& v : screen[std::size_t(k)]) v = v * float(samples);
    std::vector<std::array<float, 3>> projected(geo.voxels.size());
    for (std::size_t i = 0; i < geo.voxels.size(); ++i) {
        const float x = float(geo.voxels[i][0]), y = float(geo.voxels[i][1]), z = float(geo.voxels[i][2]);
        auto& p = projected[i];
        for (int k = 0; k < 3; ++k) p[std::size_t(k)] = dot3(screen[std::size_t(k)], x, y, z);
        if (offset.f64) {
            p[0] = float(double(p[0]) + (((offset.x + kRegionPad) + 0.5) * samples - 0.5));
            p[1] = float(double(p[1]) + (((offset.y + kRegionPad) + 0.5) * samples - 0.5));
        } else {
            p[0] = p[0] + (((float(offset.x) + float(kRegionPad)) + 0.5f) * float(samples) - 0.5f);
            p[1] = p[1] + (((float(offset.y) + float(kRegionPad)) + 0.5f) * float(samples) - 0.5f);
        }
    }
    std::vector<SideRaster> sides;
    for (std::size_t side = 0; side < kNormals.size(); ++side) {
        const int axis = int(side / 2);
        const float sign = float(kNormals[side][std::size_t(axis)]);
        if (double(camera_pixels[2][std::size_t(axis)]) * sign <= 1e-5) continue;
        SideRaster r;
        for (std::size_t f = 0; f < geo.sides.size(); ++f)
            if (geo.sides[f] == side) r.faces.push_back(std::int32_t(f));
        const int tu = (axis + 1) % 3, tv = (axis + 2) % 3;
        for (int k = 0; k < 3; ++k) {
            r.t[k][0] = screen[std::size_t(k)][std::size_t(tu)];
            r.t[k][1] = screen[std::size_t(k)][std::size_t(tv)];
        }
        inverse2(r.t[0][0], r.t[0][1], r.t[1][0], r.t[1][1], r.inv);
        for (int k = 0; k < 2; ++k) r.extent[k] = (std::abs(r.t[k][0]) + std::abs(r.t[k][1])) * 0.5f;
        r.steps_x = int(r.extent[0] * 2.0f) + 1;
        r.steps_y = int(r.extent[1] * 2.0f) + 1;
        for (int k = 0; k < 3; ++k) r.half[std::size_t(k)] = screen[std::size_t(k)][std::size_t(axis)] * (sign * 0.5f);
        sides.push_back(std::move(r));
    }
    // Twice in the same order: the depths in front, then the last face at
    // that depth wins.
    for (const bool assign : {false, true}) {
        for (const SideRaster& r : sides)
            for (int dy = 0; dy < r.steps_y; ++dy)
                for (int dx = 0; dx < r.steps_x; ++dx)
                    for (const std::int32_t f : r.faces) {
                        const auto& p = projected[std::size_t(geo.owners[std::size_t(f)])];
                        const float cx = p[0] + r.half[0], cy = p[1] + r.half[1], cz = p[2] + r.half[2];
                        const int x = int(std::ceil(cx - r.extent[0])) + dx;
                        const int y = int(std::ceil(cy - r.extent[1])) + dy;
                        if (x < 0 || y < 0 || x >= width || y >= height) continue;
                        const double pxd = double(x) - double(cx), pyd = double(y) - double(cy);
                        const double u = pxd * double(r.inv[0][0]) + pyd * double(r.inv[0][1]);
                        const double v = pxd * double(r.inv[1][0]) + pyd * double(r.inv[1][1]);
                        if (!(std::abs(u) <= 0.50001 && std::abs(v) <= 0.50001)) continue;
                        const float depth = float(double(cz) + u * double(r.t[2][0]) + v * double(r.t[2][1]));
                        const std::size_t index = std::size_t(y) * width + x;
                        if (!assign) front_depth[index] = std::max(front_depth[index], depth);
                        else if (depth >= front_depth[index]) front_face[index] = f;
                    }
    }
    return front_face;
}

struct FitScore {
    std::int64_t extra = 0, missing = 0, total = 0;
};

// How the faces cover a view: pixels drawn outside the sprite, sprite
// pixels left out, and the sprite's pixels.
// @orig none: voxel generation
void score_view(const std::vector<std::int32_t>& face, int width, const View& image, int samples, FitScore& score) {
    const int oh = image.height + 6, ow = image.width + 6;
    for (int r = 0; r < oh; ++r)
        for (int c = 0; c < ow; ++c) {
            int covered = 0;
            for (int sy = 0; sy < samples; ++sy)
                for (int sx = 0; sx < samples; ++sx)
                    covered += face[std::size_t(r * samples + sy) * width + std::size_t(c * samples + sx)] >= 0;
            const bool found = covered * 2 >= samples * samples;
            const bool target = image.opaque(c - 3, r - 3);
            score.extra += found && !target;
            score.missing += target && !found;
            score.total += target;
        }
}

// The palette colour of each face (Geometry::owners order) from the views,
// and how well the solid covers them.
// @orig none: voxel generation
std::vector<std::uint8_t> surface_colors(const Geometry& geo, const std::vector<Mat3>& cams, const Views& views,
                                         const std::vector<Offset>& offsets, const Palette& palette, FitScore& fit) {
    constexpr int kSamples = 4;
    const std::size_t nv = geo.voxels.size();
    // Accumulate samples by surface voxel instead of picking a different, often
    // occluded, sprite pixel for each of the cube's six sides.
    std::vector<float> count(nv, 0.0f);
    std::vector<std::array<float, 3>> color(nv, {0, 0, 0});
    for (std::size_t d = 0; d < views.size(); ++d) {
        check_cancelled();
        const View& image = *views[d];
        int width = 0, height = 0;
        const auto face = projected_faces(geo, cams[d], offsets[d], image.height, image.width, kSamples, width, height);
        const auto& c2 = cams[d][2];
        const float norm = std::sqrt(c2[0] * c2[0] + c2[1] * c2[1] + c2[2] * c2[2]);
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x) {
                const std::int32_t f = face[std::size_t(y) * width + x];
                if (f < 0) continue;
                const int sc = x / kSamples - 3, sr = y / kSamples - 3;
                if (!image.opaque(sc, sr)) continue;
                const int side = geo.sides[std::size_t(f)];
                const int axis = side / 2;
                const double facing = double(c2[std::size_t(axis)]) * kNormals[std::size_t(side)][std::size_t(axis)] / double(norm);
                const float weight = float(0.12 + facing * facing);
                const auto& rgb = palette.rgb[std::size_t(image.at(sc, sr))];
                const std::size_t voxel = std::size_t(geo.owners[std::size_t(f)]);
                count[voxel] = count[voxel] + weight;
                for (int k = 0; k < 3; ++k)
                    color[voxel][std::size_t(k)] = color[voxel][std::size_t(k)] + float(rgb[std::size_t(k)]) * weight;
            }
        score_view(face, width, image, kSamples, fit);
    }
    // The surface voxels and their neighbours (themselves where none).
    std::vector<std::int32_t> surface_ids(geo.owners.begin(), geo.owners.end());
    std::sort(surface_ids.begin(), surface_ids.end());
    surface_ids.erase(std::unique(surface_ids.begin(), surface_ids.end()), surface_ids.end());
    const auto key = [](const Int3& p) {
        return (std::int64_t(p[0] + 4096) << 26) | (std::int64_t(p[1] + 4096) << 13) | std::int64_t(p[2] + 4096);
    };
    std::unordered_map<std::int64_t, std::int32_t> indexed;
    indexed.reserve(surface_ids.size() * 2);
    for (const std::int32_t id : surface_ids) indexed.emplace(key(geo.voxels[std::size_t(id)]), id);
    std::vector<std::array<std::int32_t, 6>> neighbors(surface_ids.size());
    for (std::size_t s = 0; s < surface_ids.size(); ++s) {
        const Int3& p = geo.voxels[std::size_t(surface_ids[s])];
        for (std::size_t j = 0; j < kNormals.size(); ++j) {
            const auto it = indexed.find(key({p[0] + kNormals[j][0], p[1] + kNormals[j][1], p[2] + kNormals[j][2]}));
            neighbors[s][j] = it != indexed.end() ? it->second : surface_ids[s];
        }
    }
    std::vector<std::uint8_t> known(nv);
    for (std::size_t i = 0; i < nv; ++i) {
        const float c = std::max(0.001f, count[i]);
        for (auto& v : color[i]) v = v / c;
        known[i] = count[i] > 0;
    }
    // Fill unseen underside voxels from the closest known surface without
    // pulling black into the seams between armour and the backpack.
    for (int pass = 0; pass < 5; ++pass) {
        std::vector<std::pair<std::int32_t, std::array<float, 3>>> filled;
        for (std::size_t s = 0; s < surface_ids.size(); ++s) {
            const std::int32_t id = surface_ids[s];
            if (known[std::size_t(id)]) continue;
            std::array<float, 3> sum{0, 0, 0};
            int valid = 0;
            for (const std::int32_t nb : neighbors[s]) {
                if (!known[std::size_t(nb)]) continue;
                ++valid;
                for (int k = 0; k < 3; ++k) sum[std::size_t(k)] = sum[std::size_t(k)] + color[std::size_t(nb)][std::size_t(k)];
            }
            if (!valid) continue;
            for (auto& v : sum) v = float(double(v) / valid);
            filled.emplace_back(id, sum);
        }
        for (const auto& [id, c] : filled) {
            color[std::size_t(id)] = c;
            known[std::size_t(id)] = 1;
        }
    }
    for (std::size_t i = 0; i < nv; ++i)
        if (!known[i])
            for (int k = 0; k < 3; ++k) color[i][std::size_t(k)] = palette.rgb[118][std::size_t(k)];
    // Keep colour boundaries while reducing one-voxel palette noise.
    std::vector<std::array<float, 3>> smoothed(surface_ids.size());
    for (std::size_t s = 0; s < surface_ids.size(); ++s) {
        const auto& current = color[std::size_t(surface_ids[s])];
        std::array<float, 3> sum{0, 0, 0};
        float weights = 0;
        for (const std::int32_t nb : neighbors[s]) {
            const auto& near = color[std::size_t(nb)];
            float distance = 0;
            for (int k = 0; k < 3; ++k) {
                const float diff = near[std::size_t(k)] - current[std::size_t(k)];
                distance = distance + diff * diff;
            }
            const float w = std::exp(-distance / float(2 * 24 * 24)) * 0.22f;
            weights = weights + w;
            for (int k = 0; k < 3; ++k) sum[std::size_t(k)] = sum[std::size_t(k)] + near[std::size_t(k)] * w;
        }
        for (int k = 0; k < 3; ++k)
            smoothed[s][std::size_t(k)] = (current[std::size_t(k)] + sum[std::size_t(k)]) / (1.0f + weights);
    }
    std::vector<std::uint8_t> index(nv, 0);
    for (std::size_t s = 0; s < surface_ids.size(); ++s) {
        float best = std::numeric_limits<float>::infinity();
        int chosen = 0;
        for (const int c : palette.candidates) {
            float d = 0;
            for (int k = 0; k < 3; ++k) {
                const float diff = smoothed[s][std::size_t(k)] - float(palette.rgb[std::size_t(c)][std::size_t(k)]);
                d = d + diff * diff;
            }
            if (d < best) {
                best = d;
                chosen = c;
            }
        }
        index[std::size_t(surface_ids[s])] = std::uint8_t(chosen);
    }
    std::vector<std::uint8_t> faces(geo.owners.size());
    for (std::size_t f = 0; f < faces.size(); ++f) faces[f] = index[std::size_t(geo.owners[f])];
    return faces;
}

struct Fit {
    Geometry geo;
    std::vector<Mat3> cams;       // pixel cameras, every view
    std::vector<Vec2> offsets;    // every view
    std::vector<Vec2> shifts;     // every view
};

// @orig none: voxel generation
Fit fit_pose(const Views& views, const Views& standing, bool views_are_standing, double pitch, Vec2 offset, double step,
             int passes, double tolerance, bool restore, const std::vector<int>& visible,
             const std::vector<Field>& fields, const Cancel& cancel) {
    const std::size_t n = views.size();
    std::vector<Mat3> cams(n), pixel(n);
    std::vector<Vec2> anchors(n);
    for (std::size_t i = 0; i < n; ++i) {
        cams[i] = camera(int(i), pitch, int(n));
        pixel[i] = scaled(cams[i], step);
        anchors[i] = {float(views[i]->x) + offset[0], float(views[i]->y) + offset[1]};
    }
    Views used;
    std::vector<Mat3> used_cams, used_pixel;
    for (const int i : visible) {
        used.push_back(views[std::size_t(i)]);
        used_cams.push_back(cams[std::size_t(i)]);
        used_pixel.push_back(pixel[std::size_t(i)]);
    }
    const auto order = carving_order(fields);
    std::vector<int> missing;
    for (std::size_t i = 0, k = 0; i < n; ++i) {
        if (k < visible.size() && visible[k] == int(i)) ++k;
        else missing.push_back(int(i));
    }
    Views registration = views;
    for (const int i : missing) registration[std::size_t(i)] = standing[std::size_t(i) * standing.size() / n];
    auto shifts = initial_registration(registration, standing, cams, views_are_standing && missing.empty());
    const auto offsets_of = [&](const std::vector<Vec2>& s) {
        std::vector<Vec2> out;
        for (std::size_t k = 0; k < visible.size(); ++k) {
            const std::size_t i = std::size_t(visible[k]);
            out.push_back({anchors[i][0] + s[k][0], anchors[i][1] + s[k][1]});
        }
        return out;
    };
    std::vector<Vec2> current;
    for (const int i : visible) current.push_back(shifts[std::size_t(i)]);
    const Grid grid = silhouette_grid(step, used_cams, used, offsets_of(current));
    // Moving limbs leave weaker landmarks and benefit from extra alignment passes.
    for (int p = 0; p < passes; ++p) {
        cancel.check();
        current.clear();
        for (const int i : visible) current.push_back(shifts[std::size_t(i)]);
        current = snap_registration(grid, used_pixel, used, fields, offsets_of(current), current, order);
        for (std::size_t k = 0; k < visible.size(); ++k)
            for (int a = 0; a < 2; ++a)
                shifts[std::size_t(visible[k])][std::size_t(a)] = round_even(current[k][std::size_t(a)] * 4.0f) / 4.0f;
    }
    const auto is_visible = [&](int i) { return std::find(visible.begin(), visible.end(), i) != visible.end(); };
    for (const int i : missing) {
        int before = -1, after = -1;
        for (int j = 1; j < int(n) && before < 0; ++j)
            if (is_visible((i - j + int(n)) % int(n))) before = (i - j + int(n)) % int(n);
        for (int j = 1; j < int(n) && after < 0; ++j)
            if (is_visible((i + j) % int(n))) after = (i + j) % int(n);
        for (int a = 0; a < 2; ++a)
            shifts[std::size_t(i)][std::size_t(a)] =
                round_even((shifts[std::size_t(before)][std::size_t(a)] + shifts[std::size_t(after)][std::size_t(a)]) * 2.0f) / 4.0f;
    }
    std::vector<Vec2> view_offsets(n);
    for (std::size_t i = 0; i < n; ++i)
        view_offsets[i] = {anchors[i][0] + shifts[i][0], anchors[i][1] + shifts[i][1]};
    std::vector<Vec2> used_offsets;
    for (const int i : visible) used_offsets.push_back(view_offsets[std::size_t(i)]);
    cancel.check();
    auto active = carve_samples(grid, used_pixel, fields, used_offsets, tolerance, order);
    if (restore) active = restore_silhouette_details(grid, used_pixel, used, fields, used_offsets, order, active);
    std::vector<std::uint8_t> volume(grid.count(), 0);
    for (const std::int32_t p : active) volume[std::size_t(p)] = 1;
    keep_largest(volume, grid.size);
    return {surface(volume, grid.size, grid.lower), pixel, view_offsets, shifts};
}

// @orig none: voxel generation
std::vector<std::uint8_t> pack_pose(const Geometry& geo, const std::vector<std::array<double, 2>>& shifts,
                                    const std::vector<std::uint8_t>& colors, unsigned mirror_mask = 0) {
    Int3 lo{std::numeric_limits<int>::max(), std::numeric_limits<int>::max(), std::numeric_limits<int>::max()};
    Int3 hi{std::numeric_limits<int>::min(), std::numeric_limits<int>::min(), std::numeric_limits<int>::min()};
    for (const auto& v : geo.voxels)
        for (int k = 0; k < 3; ++k) {
            lo[std::size_t(k)] = std::min(lo[std::size_t(k)], v[std::size_t(k)]);
            hi[std::size_t(k)] = std::max(hi[std::size_t(k)], v[std::size_t(k)]);
        }
    Int3 bias{};
    for (int k = 0; k < 3; ++k)
        bias[std::size_t(k)] = int(floor_div(std::int64_t(lo[std::size_t(k)]) + hi[std::size_t(k)], 2));
    std::vector<std::uint8_t> out;
    put_u32(out, std::uint32_t(geo.owners.size()));
    out.push_back(std::uint8_t(shifts.size() | (mirror_mask ? 0x80 : 0)));
    for (const int b : bias) {
        if (b < -32768 || b > 32767) throw std::runtime_error("Pose exceeds the voxel format range");
        put_u16(out, unsigned(std::uint16_t(std::int16_t(b))));
    }
    if (mirror_mask) put_u16(out, mirror_mask);
    for (const auto& s : shifts)
        for (const double v : s) {
            const double units = round_even(v * 4);
            if (std::abs(units) > 127) throw std::runtime_error("Pose exceeds the voxel format range");
            out.push_back(std::uint8_t(std::int8_t(units)));
        }
    for (std::size_t f = 0; f < geo.owners.size(); ++f) {
        const Int3& v = geo.voxels[std::size_t(geo.owners[f])];
        for (int k = 0; k < 3; ++k) {
            const int c = v[std::size_t(k)] - bias[std::size_t(k)];
            if (c < -128 || c > 127) throw std::runtime_error("Pose exceeds the voxel format range");
            out.push_back(std::uint8_t(std::int8_t(c)));
        }
        out.push_back(geo.sides[f]);
        out.push_back(colors[f]);
    }
    return out;
}

std::vector<std::array<double, 2>> widen(const std::vector<Vec2>& v) {
    std::vector<std::array<double, 2>> out;
    for (const auto& s : v) out.push_back({double(s[0]), double(s[1])});
    return out;
}

// @orig none: voxel generation
std::optional<std::vector<std::uint8_t>> fit_and_pack(int index, const Views& views, const Views& standing,
                                                      bool views_are_standing, double pitch, Vec2 offset, double step,
                                                      bool allow_blank_view, const Palette& palette, const Cancel& cancel) {
    std::vector<int> visible;
    for (std::size_t j = 0; j < views.size(); ++j)
        if (views[j]->opaque_count() >= 12) visible.push_back(int(j));
    if (visible.size() < views.size() - std::size_t(allow_blank_view)) return std::nullopt;
    std::vector<Field> fields;
    for (const int i : visible) fields.push_back(distance_field(*views[std::size_t(i)]));
    struct Attempt {
        int passes;
        double tolerance;
        bool restore;
    };
    const Attempt attempts[] = {{index == 0 ? 1 : 3, .08, false}, {5, .08, false}, {3, .08, true},
                                {5, .08, true}, {5, .20, false}};
    std::optional<std::pair<double, std::vector<std::uint8_t>>> best;
    for (const Attempt& attempt : attempts) {
        cancel.check();
        Fit fit;
        try {
            fit = fit_pose(views, standing, views_are_standing, pitch, offset, step, attempt.passes, attempt.tolerance,
                           attempt.restore, visible, fields, cancel);
        } catch (const NoVoxels&) {
            continue;
        }
        std::vector<Mat3> cams;
        Views used;
        std::vector<Offset> offsets;
        for (const int i : visible) {
            cams.push_back(fit.cams[std::size_t(i)]);
            used.push_back(views[std::size_t(i)]);
            offsets.push_back(single(fit.offsets[std::size_t(i)]));
        }
        FitScore score;
        const auto colors = surface_colors(fit.geo, cams, used, offsets, palette, score);
        const double error = (double(score.extra) + 1.1 * double(score.missing)) / double(score.total);
        if (!best || error < best->first) best.emplace(error, pack_pose(fit.geo, widen(fit.shifts), colors));
        if (error <= .08) break;
    }
    if (!best) return std::nullopt;
    return std::move(best->second);
}

// ---------------------------------------------------------------- refits

struct Unpacked {
    Geometry geo;
    std::vector<std::array<double, 2>> shifts;
    std::vector<std::uint8_t> colors;  // per face
    unsigned mirrors = 0;
};

// @orig none: voxel generation
Unpacked unpack_pose(const std::vector<std::uint8_t>& record) {
    Unpacked u;
    const std::uint32_t count = record.at(0) | record.at(1) << 8 | record.at(2) << 16 | std::uint32_t(record.at(3)) << 24;
    const unsigned flags = record.at(4);
    const std::size_t directions = flags & 0x7f;
    const Int3 origin{get_i16(record, 5), get_i16(record, 7), get_i16(record, 9)};
    std::size_t at = 11;
    if (flags & 0x80) {
        u.mirrors = get_u16(record, at);
        at += 2;
    }
    for (std::size_t d = 0; d < directions; ++d) {
        u.shifts.push_back({std::int8_t(record.at(at)) * 0.25, std::int8_t(record.at(at + 1)) * 0.25});
        at += 2;
    }
    std::vector<Int3> raw(count);
    for (std::uint32_t f = 0; f < count; ++f, at += 5) {
        raw[f] = {std::int8_t(record.at(at)), std::int8_t(record.at(at + 1)), std::int8_t(record.at(at + 2))};
        u.geo.sides.push_back(record.at(at + 3));
        u.colors.push_back(record.at(at + 4));
    }
    std::vector<Int3> unique = raw;
    std::sort(unique.begin(), unique.end());
    unique.erase(std::unique(unique.begin(), unique.end()), unique.end());
    for (const auto& r : raw)
        u.geo.owners.push_back(std::int32_t(std::lower_bound(unique.begin(), unique.end(), r) - unique.begin()));
    for (const auto& v : unique) u.geo.voxels.push_back({v[0] + origin[0], v[1] + origin[1], v[2] + origin[2]});
    return u;
}

// Outside and missing shares of the views (mirrored cameras for the views
// in `mirror_mask`).
// @orig none: voxel generation
std::array<double, 2> measure_pose(const Views& views, const std::vector<Mat3>& cams, const std::vector<Offset>& offsets,
                                   const Geometry& geo, unsigned mirror_mask) {
    FitScore score;
    for (std::size_t i = 0; i < views.size(); ++i) {
        check_cancelled();
        Mat3 cam = cams[i];
        if (mirror_mask & (1u << i))
            for (auto& row : cam) row[0] = -row[0];
        int width = 0, height = 0;
        const auto face = projected_faces(geo, cam, offsets[i], views[i]->height, views[i]->width, 4, width, height);
        score_view(face, width, *views[i], 4, score);
    }
    return {double(score.extra) / double(score.total), double(score.missing) / double(score.total)};
}

// The views drawn as such and those drawn mirrored (and from which).
// @orig none: voxel generation
void source_views(const std::vector<std::uint16_t>& refs, std::vector<int>& originals, std::map<int, int>& reflected) {
    const int n = int(refs.size());
    for (int i = 0; i < n; ++i)
        if (!(refs[std::size_t(i)] & kMirror)) originals.push_back(i);
    for (int i = 0; i < n; ++i) {
        if (!(refs[std::size_t(i)] & kMirror)) continue;
        // Reflection across the character's sagittal plane negates X.
        const int source = (((-n / 4 - (n % 4 != 0 ? 1 : 0)) - i) % n + n) % n;
        if (refs[std::size_t(source)] != (refs[std::size_t(i)] & ~kMirror))
            throw std::runtime_error("Mirrored sprite has no matching original camera view");
        reflected[i] = source;
    }
}

// @orig none: voxel generation
std::vector<Vec2> align_original_views(const Views& views, const std::vector<Mat3>& cams) {
    const std::size_t n = views.size();
    // The ends of each row: the extremes of any direction are among them.
    std::vector<std::vector<Vec2>> outlines(n);
    for (std::size_t i = 0; i < n; ++i) {
        const View& v = *views[i];
        for (int r = 0; r < v.height; ++r) {
            int first = -1, last = -1;
            for (int c = 0; c < v.width; ++c)
                if (v.at(c, r) >= 0) {
                    if (first < 0) first = c;
                    last = c;
                }
            if (first < 0) continue;
            outlines[i].push_back({float(first - v.x), float(r - v.y)});
            if (last != first) outlines[i].push_back({float(last - v.x), float(r - v.y)});
        }
    }
    std::vector<std::vector<float>> rows;
    std::vector<float> deltas, differences;
    for (std::size_t first = 0; first < n; ++first) {
        for (std::size_t second = first + 1; second < n; ++second) {
            // The two cameras share this projection axis. The silhouette limits
            // along it must agree regardless of which limb forms the edge.
            const auto& p = cams[first][2];
            const auto& q = cams[second][2];
            const std::array<float, 3> axis{p[1] * q[2] - p[2] * q[1], p[2] * q[0] - p[0] * q[2], p[0] * q[1] - p[1] * q[0]};
            const float length = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
            if (length < 1e-6f) continue;
            const std::array<float, 3> unit{axis[0] / length, axis[1] / length, axis[2] / length};
            const Vec2 a{dot3(cams[first][0], unit[0], unit[1], unit[2]), dot3(cams[first][1], unit[0], unit[1], unit[2])};
            const Vec2 b{dot3(cams[second][0], unit[0], unit[1], unit[2]), dot3(cams[second][1], unit[0], unit[1], unit[2])};
            const auto limits = [](const std::vector<Vec2>& outline, Vec2 dir) {
                float lo = std::numeric_limits<float>::infinity(), hi = -lo;
                for (const auto& pt : outline) {
                    const float v = pt[0] * dir[0] + pt[1] * dir[1];
                    lo = std::min(lo, v);
                    hi = std::max(hi, v);
                }
                return std::array<float, 2>{lo, hi};
            };
            const auto left = limits(outlines[first], a), right = limits(outlines[second], b);
            const float low = left[0] - right[0], high = left[1] - right[1];
            std::vector<float> row(2 * n, 0.0f);
            row[2 * first] = a[0];
            row[2 * first + 1] = a[1];
            row[2 * second] = -b[0];
            row[2 * second + 1] = -b[1];
            rows.push_back(std::move(row));
            deltas.push_back((low + high) * 0.5f);
            differences.push_back(high - low);
        }
    }
    const int m = int(rows.size()), cols = int(2 * n);
    std::vector<float> width_weight(static_cast<std::size_t>(m));
    std::vector<float> weights;
    for (int r = 0; r < m; ++r) {
        const float half = differences[std::size_t(r)] / 2.0f;
        width_weight[std::size_t(r)] = 1.0f / (1.0f + half * half);
    }
    weights = width_weight;
    std::vector<float> shifts(std::size_t(cols), 0.0f);
    for (int iteration = 0; iteration < 4; ++iteration) {
        std::vector<double> a(std::size_t(m) * cols);
        std::vector<double> b(static_cast<std::size_t>(m));
        for (int r = 0; r < m; ++r) {
            const float scale = std::sqrt(weights[std::size_t(r)]);
            for (int c = 0; c < cols; ++c) a[std::size_t(r) * cols + c] = rows[std::size_t(r)][std::size_t(c)] * scale;
            b[std::size_t(r)] = deltas[std::size_t(r)] * scale;
        }
        const auto x = lstsq(a, m, cols, b, 1e-5);
        for (int c = 0; c < cols; ++c) shifts[std::size_t(c)] = float(x[std::size_t(c)]);
        for (int r = 0; r < m; ++r) {
            float residual = 0;
            for (int c = 0; c < cols; ++c) residual = residual + rows[std::size_t(r)][std::size_t(c)] * shifts[std::size_t(c)];
            residual = residual - deltas[std::size_t(r)];
            weights[std::size_t(r)] = width_weight[std::size_t(r)] / (1.0f + residual * residual);
        }
    }
    std::vector<Vec2> out(n);
    for (std::size_t i = 0; i < n; ++i) out[i] = {shifts[2 * i], shifts[2 * i + 1]};
    return out;
}

// @orig none: voxel generation
Geometry carve_geometry(const Grid& grid, const std::vector<Mat3>& cams, const std::vector<Field>& fields,
                        const std::vector<Vec2>& offsets, double tolerance, const std::vector<int>& order, bool& empty) {
    const auto core = carve_samples(grid, cams, fields, offsets, tolerance, order);
    empty = core.empty();
    if (empty) return {};
    std::vector<std::uint8_t> volume(grid.count(), 0);
    for (const std::int32_t p : core) volume[std::size_t(p)] = 1;
    keep_largest(volume, grid.size);
    return surface(volume, grid.size, grid.lower);
}

// Refit a jump or fall pose while preserving the original sprite anchors.
// @orig none: voxel generation
std::optional<std::vector<std::uint8_t>> refit(const Views& views, const std::vector<std::uint16_t>& refs,
                                               const std::optional<std::vector<std::uint8_t>>& record, double pitch,
                                               Vec2 base, double step, const Palette& palette, const Cancel& cancel) {
    std::vector<int> originals;
    std::map<int, int> reflected;
    source_views(refs, originals, reflected);
    if (reflected.empty() || !record) return record;
    const std::size_t n = views.size();
    std::vector<Mat3> cams(n), pixel(n);
    std::vector<Vec2> anchors(n);
    for (std::size_t i = 0; i < n; ++i) {
        cams[i] = camera(int(i), pitch, int(n));
        pixel[i] = scaled(cams[i], step);
        anchors[i] = {float(views[i]->x) + base[0], float(views[i]->y) + base[1]};
    }
    const Unpacked old = unpack_pose(*record);
    std::vector<Offset> before_offsets;
    for (std::size_t i = 0; i < n; ++i)
        before_offsets.push_back({double(anchors[i][0]) + old.shifts[i][0], double(anchors[i][1]) + old.shifts[i][1], true});
    const auto before = measure_pose(views, pixel, before_offsets, old.geo, old.mirrors);

    Views used;
    std::vector<Mat3> used_cams, used_pixel;
    std::vector<Field> fields;
    for (const int i : originals) {
        used.push_back(views[std::size_t(i)]);
        used_cams.push_back(cams[std::size_t(i)]);
        used_pixel.push_back(pixel[std::size_t(i)]);
        fields.push_back(distance_field(*views[std::size_t(i)]));
    }
    const auto order = carving_order(fields);
    const auto initial = align_original_views(used, used_cams);
    const auto offsets_of = [&](const std::vector<Vec2>& s) {
        std::vector<Vec2> out;
        for (std::size_t k = 0; k < originals.size(); ++k) {
            const auto& a = anchors[std::size_t(originals[k])];
            out.push_back({a[0] + s[k][0], a[1] + s[k][1]});
        }
        return out;
    };
    const Grid grid = silhouette_grid(step, used_cams, used, offsets_of(initial));
    auto shifts = initial;
    for (int pass = 0; pass < 4; ++pass) {
        cancel.check();
        shifts = snap_registration(grid, used_pixel, used, fields, offsets_of(shifts), shifts, order);
    }
    // A change common to the cameras represents real root translation. Keep
    // the original ground and jump motion, and correct view registration only.
    {
        const int m = int(2 * originals.size());
        std::vector<double> a(std::size_t(m) * 3);
        std::vector<double> d(static_cast<std::size_t>(m));
        for (std::size_t k = 0; k < originals.size(); ++k)
            for (int r = 0; r < 2; ++r) {
                for (int c = 0; c < 3; ++c)
                    a[(2 * k + std::size_t(r)) * 3 + std::size_t(c)] = cams[std::size_t(originals[k])][std::size_t(r)][std::size_t(c)];
                d[2 * k + std::size_t(r)] = shifts[k][std::size_t(r)] - initial[k][std::size_t(r)];
            }
        const auto t = lstsq(a, m, 3, d, double(std::numeric_limits<float>::epsilon()) * std::max(m, 3));
        const float tf[3] = {float(t[0]), float(t[1]), float(t[2])};
        for (std::size_t k = 0; k < originals.size(); ++k)
            for (int r = 0; r < 2; ++r) {
                const auto& row = cams[std::size_t(originals[k])][std::size_t(r)];
                shifts[k][std::size_t(r)] = shifts[k][std::size_t(r)] - dot3(row, tf[0], tf[1], tf[2]);
            }
    }
    unsigned mirrors = 0;
    for (const auto& [direction, source] : reflected) mirrors |= 1u << direction;
    struct Best {
        double error;
        Geometry geo;
        std::vector<Vec2> aligned;
    };
    std::optional<Best> best;
    for (const std::vector<Vec2>* registration : std::array<const std::vector<Vec2>*, 2>{&shifts, &initial}) {
        std::vector<Vec2> aligned(n, Vec2{0, 0});
        for (std::size_t k = 0; k < originals.size(); ++k) aligned[std::size_t(originals[k])] = (*registration)[k];
        for (const auto& [direction, source] : reflected)
            aligned[std::size_t(direction)] = {-aligned[std::size_t(source)][0] - 2.0f * base[0], aligned[std::size_t(source)][1]};
        for (auto& a : aligned)
            for (auto& v : a) v = round_even(v * 4.0f) / 4.0f;
        std::vector<Vec2> offsets(n);
        for (std::size_t i = 0; i < n; ++i) offsets[i] = {anchors[i][0] + aligned[i][0], anchors[i][1] + aligned[i][1]};
        std::vector<Vec2> used_offsets;
        for (const int i : originals) used_offsets.push_back(offsets[std::size_t(i)]);
        for (const double tolerance : {.03, .08}) {
            cancel.check();
            bool empty = false;
            Geometry geo = carve_geometry(grid, used_pixel, fields, used_offsets, tolerance, order, empty);
            if (empty) continue;
            std::vector<Offset> all;
            for (const auto& o : offsets) all.push_back(single(o));
            const auto score = measure_pose(views, pixel, all, geo, mirrors);
            const double error = score[0] + 1.15 * score[1];
            if (!best || error < best->error) best = Best{error, std::move(geo), aligned};
        }
    }
    if (!best || best->error >= before[0] + 1.15 * before[1]) return record;
    std::vector<Offset> offsets;
    for (const int i : originals) {
        const auto& a = anchors[std::size_t(i)];
        const auto& s = best->aligned[std::size_t(i)];
        offsets.push_back(single({a[0] + s[0], a[1] + s[1]}));
    }
    FitScore unused;
    const auto colors = surface_colors(best->geo, used_pixel, used, offsets, palette, unused);
    return pack_pose(best->geo, widen(best->aligned), colors, mirrors);
}

// The late forward fall lies on the ground: trim what the silhouettes left
// below the boots, and on its last frame a spurious branch by the thigh.
// @orig none: voxel generation
std::vector<std::uint8_t> clean_forward_landing(const std::vector<std::uint8_t>& record, const Views& views,
                                                const std::vector<std::uint16_t>& refs, double pitch, Vec2 base,
                                                double step, bool terminal, const Palette& palette) {
    const Unpacked old = unpack_pose(record);
    const auto& points = old.geo.voxels;
    Int3 lower{std::numeric_limits<int>::max(), std::numeric_limits<int>::max(), std::numeric_limits<int>::max()};
    Int3 upper{std::numeric_limits<int>::min(), std::numeric_limits<int>::min(), std::numeric_limits<int>::min()};
    for (const auto& p : points)
        for (int k = 0; k < 3; ++k) {
            lower[std::size_t(k)] = std::min(lower[std::size_t(k)], p[std::size_t(k)]);
            upper[std::size_t(k)] = std::max(upper[std::size_t(k)], p[std::size_t(k)]);
        }
    const Int3 dims{upper[0] - lower[0] + 1, upper[1] - lower[1] + 1, upper[2] - lower[2] + 1};
    // Recover the original solid from its bottom and top faces. This also
    // preserves separated intervals in a column where one limb crosses another.
    const int dz1 = dims[2] + 1;
    std::vector<int> events(std::size_t(dims[0]) * dims[1] * dz1, 0);
    for (std::size_t f = 0; f < old.geo.owners.size(); ++f) {
        const int side = old.geo.sides[f];
        if (side != 4 && side != 5) continue;
        const auto& p = points[std::size_t(old.geo.owners[f])];
        const int x = p[0] - lower[0], y = p[1] - lower[1], z = p[2] - lower[2] + (side == 4 ? 1 : 0);
        events[(std::size_t(x) * dims[1] + y) * dz1 + z] += side == 5 ? 1 : -1;
    }
    std::vector<std::uint8_t> volume(std::size_t(dims[0]) * dims[1] * dims[2], 0);
    for (int x = 0; x < dims[0]; ++x)
        for (int y = 0; y < dims[1]; ++y) {
            int sum = 0;
            for (int z = 0; z < dims[2]; ++z) {
                sum += events[(std::size_t(x) * dims[1] + y) * dz1 + z];
                volume[(std::size_t(x) * dims[1] + y) * dims[2] + z] = sum > 0;
            }
        }
    // The late fall is already on the ground. Use the low part of the
    // original boots to locate that plane and trim the hull below it.
    std::vector<double> ys;
    for (const auto& p : points) ys.push_back(p[1]);
    std::sort(ys.begin(), ys.end());
    const double rear = quantile(ys, .90);
    std::vector<double> boots;
    for (const auto& p : points)
        if (p[1] > rear) boots.push_back(p[2]);
    std::sort(boots.begin(), boots.end());
    const double floor = quantile(boots, .035) - (terminal ? 2.0 : 3.0) / step;
    const std::vector<double> xp{-5, 2, 8, 13, 20, 27, 33}, fp{32, 22, 15, 11, 8, 7, 32};
    for (int x = 0; x < dims[0]; ++x)
        for (int y = 0; y < dims[1]; ++y) {
            // The original five independent silhouettes hide a spurious high
            // branch alongside the right thigh. Taper its height from the hip
            // down to the shin, retaining both legs and their splayed boots.
            const double maximum = interp(double(y + lower[1]) * step, xp, fp);
            for (int z = 0; z < dims[2]; ++z) {
                auto& v = volume[(std::size_t(x) * dims[1] + y) * dims[2] + z];
                if (double(z + lower[2]) < floor) v = 0;
                if (terminal && x + lower[0] >= 0 && double(z + lower[2]) * step > maximum) v = 0;
            }
        }
    keep_largest(volume, dims);
    const Geometry revised = surface(volume, dims, lower);
    std::vector<int> originals;
    std::map<int, int> reflected;
    source_views(refs, originals, reflected);
    std::vector<Mat3> cams;
    Views used;
    std::vector<Offset> offsets;
    for (const int i : originals) {
        cams.push_back(scaled(camera(i, pitch, int(views.size())), step));
        used.push_back(views[std::size_t(i)]);
        const float ax = float(views[std::size_t(i)]->x) + base[0], ay = float(views[std::size_t(i)]->y) + base[1];
        offsets.push_back({double(ax) + old.shifts[std::size_t(i)][0], double(ay) + old.shifts[std::size_t(i)][1], true});
    }
    FitScore unused;
    auto colors = surface_colors(revised, cams, used, offsets, palette, unused);
    // Keep the colours of existing faces and use the refit for cuts.
    const auto face_key = [&](const Int3& p, int side) {
        return ((std::int64_t(p[0] - lower[0]) * dims[1] + (p[1] - lower[1])) * dims[2] + (p[2] - lower[2])) * 6 + side;
    };
    std::unordered_map<std::int64_t, std::uint8_t> original;
    for (std::size_t f = 0; f < old.geo.owners.size(); ++f)
        original.emplace(face_key(points[std::size_t(old.geo.owners[f])], old.geo.sides[f]), old.colors[f]);
    for (std::size_t f = 0; f < revised.owners.size(); ++f) {
        const auto it = original.find(face_key(revised.voxels[std::size_t(revised.owners[f])], revised.sides[f]));
        if (it != original.end()) colors[f] = it->second;
    }
    return pack_pose(revised, old.shifts, colors, old.mirrors);
}

// ---------------------------------------------------------------- driver

// @orig none: voxel generation
template <class Body>
void parallel_for(std::size_t count, unsigned threads, const Cancel& cancel, Body&& body) {
    std::atomic<std::size_t> next{0};
    std::exception_ptr error;
    std::mutex mutex;
    const auto work = [&] {
        const auto* previous = t_cancel;
        t_cancel = cancel.flag;
        struct Restore {
            const std::atomic<bool>* value;
            ~Restore() { t_cancel = value; }
        } restore{previous};
        for (;;) {
            const std::size_t i = next.fetch_add(1);
            if (i >= count) return;
            try {
                cancel.check();
                body(i);
            } catch (...) {
                std::lock_guard lock(mutex);
                if (!error) error = std::current_exception();
                next = count;
                return;
            }
        }
    };
    std::vector<std::thread> pool;
    const unsigned n = unsigned(std::min<std::size_t>(std::max(1u, threads), std::max<std::size_t>(count, 1)));
    for (unsigned t = 1; t < n; ++t) pool.emplace_back(work);
    work();
    for (auto& t : pool) t.join();
    if (error) std::rethrow_exception(error);
}

}  // namespace

// @orig none: voxel generation
VoxelGeneratorInput read_voxel_generator_input(const std::filesystem::path& anim_dat,
                                               const std::filesystem::path& shapes_flx,
                                               const std::filesystem::path& palette,
                                               const std::optional<std::filesystem::path>& no_regret) {
    VoxelGeneratorInput input;
    input.anim_dat = read_file(anim_dat);
    const FlexArchive shapes = FlexArchive::open(shapes_flx);
    const auto silencer = shapes.entry(1);
    input.silencer.assign(silencer.begin(), silencer.end());
    input.palette = read_file(palette);
    if (no_regret) {
        if (auto regret = find_no_regret(*no_regret)) {
            input.regret_anim_dat = std::move(regret->anim_dat);
            input.regret_silencer = std::move(regret->silencer);
        }
    }
    return input;
}

// @orig none: voxel generation
std::vector<std::uint8_t> generate_voxel_library(const VoxelGeneratorInput& input, unsigned threads,
                                                 const std::function<void(std::size_t, std::size_t)>& progress,
                                                 const std::atomic<bool>* cancel_flag) {
    const Cancel cancel{cancel_flag};
    if (threads == 0) threads = std::max(1u, std::thread::hardware_concurrency() - 1);
    const Palette palette = read_palette(input.palette);
    const Inputs remorse = read_inputs(input.anim_dat, input.silencer, kClipActions);
    if (remorse.clips.empty() || remorse.clips.front().action != 0)
        throw std::runtime_error("the Silencer's standing animation is missing");
    std::optional<Inputs> regret;
    if (!input.regret_anim_dat.empty() && !input.regret_silencer.empty()) {
        try {
            regret = read_inputs(input.regret_anim_dat, input.regret_silencer, kRegretActions);
            const bool usable = !regret->clips.empty() && regret->clips.front().action == kForwardRoll &&
                                std::all_of(regret->sources.begin(), regret->sources.end(),
                                            [](const Views& v) { return v.size() == 8; });
            if (!usable) regret.reset();
        } catch (const std::exception&) {
            regret.reset();
        }
    }
    std::vector<int> targets;
    for (const Clip& clip : remorse.clips)
        if (std::find(kMotionClips.begin(), kMotionClips.end(), clip.action) != kMotionClips.end())
            targets.insert(targets.end(), clip.poses.begin(), clip.poses.end());
    std::sort(targets.begin(), targets.end());
    targets.erase(std::unique(targets.begin(), targets.end()), targets.end());
    const Clip* fall = nullptr;
    for (const Clip& clip : remorse.clips)
        if (clip.action == kFallForwards) fall = &clip;
    const std::size_t landing = fall ? std::min<std::size_t>(5, fall->poses.size()) : 0;
    const std::size_t total = remorse.sources.size() + targets.size() + landing + (regret ? regret->sources.size() : 0);
    std::atomic<std::size_t> done{0};
    const auto step_done = [&] {
        const std::size_t d = ++done;
        if (progress) progress(d, total);
    };
    if (progress) progress(0, total);

    // The poses, from their silhouettes.
    const double pitch = kPitchDegrees * (std::numbers::pi / 180.0);
    const int standing_index = remorse.clips.front().poses.front();
    const Views& standing = remorse.sources[std::size_t(standing_index)];
    std::vector<int> shock;
    for (const Clip& clip : remorse.clips)
        if (clip.action == kElectricShock) shock.insert(shock.end(), clip.poses.begin(), clip.poses.end());
    std::vector<std::optional<std::vector<std::uint8_t>>> records(remorse.sources.size());
    parallel_for(remorse.sources.size(), threads, cancel, [&](std::size_t i) {
        // One stock shock image is fully transparent. Its other seven views
        // reconstruct the pose without making the player blink at that angle.
        const bool blank = std::find(shock.begin(), shock.end(), int(i)) != shock.end();
        records[i] = fit_and_pack(int(i), remorse.sources[i], standing, int(i) == standing_index, pitch, kOffset,
                                  kStep, blank, palette, cancel);
        step_done();
    });

    // The jumps and falls again, from their original views (the library
    // keeps its projection in single precision: so do the refits).
    const double stored_pitch = double(float(pitch));
    parallel_for(targets.size(), threads, cancel, [&](std::size_t k) {
        const auto i = std::size_t(targets[k]);
        records[i] = refit(remorse.sources[i], remorse.references[i], records[i], stored_pitch, kOffset, kStep, palette, cancel);
        step_done();
    });
    if (fall) {
        for (std::size_t k = fall->poses.size() - landing; k < fall->poses.size(); ++k) {
            cancel.check();
            const auto i = std::size_t(fall->poses[k]);
            if (records[i])
                records[i] = clean_forward_landing(*records[i], remorse.sources[i], remorse.references[i], stored_pitch,
                                                   kOffset, kStep, int(i) == fall->poses.back(), palette);
            step_done();
        }
    }

    // No Regret's moves: each clip whose poses all fit.
    std::vector<Clip> clips = remorse.clips;
    if (regret) {
        const std::size_t first = records.size();
        std::vector<std::optional<std::vector<std::uint8_t>>> moves(regret->sources.size());
        parallel_for(moves.size(), threads, cancel, [&](std::size_t i) {
            moves[i] = fit_and_pack(int(first + i), regret->sources[i], remorse.sources[0], false, stored_pitch, kOffset,
                                    kStep, false, palette, cancel);
            step_done();
        });
        std::vector<bool> used(moves.size(), false);
        for (Clip clip : regret->clips) {
            if (!std::all_of(clip.poses.begin(), clip.poses.end(),
                             [&](int p) { return moves[std::size_t(p)].has_value(); }))
                continue;
            for (int& p : clip.poses) {
                used[std::size_t(p)] = true;
                p += int(first);
            }
            if (clip.action != kForwardRoll) clip.action = std::uint16_t(kNoRegretStepClip + clip.action);
            clips.push_back(std::move(clip));
        }
        for (std::size_t i = 0; i < moves.size(); ++i)
            if (!used[i]) moves[i].reset();
        records.insert(records.end(), moves.begin(), moves.end());
    }

    // The library.
    std::vector<std::uint8_t> out{'S', 'V', 'X', '4'};
    std::vector<std::uint16_t> native(records.size(), kMissingPose);
    std::uint16_t count = 0;
    for (std::size_t i = 0; i < records.size(); ++i) {
        if (!records[i]) continue;
        native[i] = count++;
        if ((*records[i])[4] & 0x80) out[3] = '5';
    }
    if (count == 0) throw std::runtime_error("no pose could be fit");
    put_u16(out, count);
    put_u16(out, 0);
    put_f32(out, float(pitch));
    put_f32(out, kOffset[0]);
    put_f32(out, kOffset[1]);
    put_f32(out, float(kStep));
    for (const auto& r : records)
        if (r) out.insert(out.end(), r->begin(), r->end());
    put_u16(out, unsigned(clips.size()));
    for (const Clip& clip : clips) {
        put_u16(out, clip.action);
        put_u16(out, unsigned(clip.poses.size()));
        for (const int p : clip.poses) put_u16(out, native[std::size_t(p)]);
    }
    return out;
}

// @orig none: voxel generation
VoxelGeneration::VoxelGeneration(std::function<VoxelGeneratorInput()> load, std::filesystem::path output) {
    thread_ = std::thread([this, load = std::move(load), output = std::move(output)] {
        bool ok = false;
        std::string error;
        try {
            const VoxelGeneratorInput input = load();
            const auto bytes = generate_voxel_library(input, 0, [this](std::size_t d, std::size_t t) {
                total_ = t;
                std::size_t seen = done_.load();
                while (d > seen && !done_.compare_exchange_weak(seen, d)) {
                }
            }, &cancel_);
            std::filesystem::create_directories(output.parent_path());
            auto temporary = output;
            temporary += ".part";
            {
                std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
                file.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
                if (!file) throw std::runtime_error("cannot write " + temporary.string());
            }
            std::filesystem::rename(temporary, output);
            ok = true;
        } catch (const VoxelGenerationCancelled&) {
            error = "cancelled";
        } catch (const std::exception& e) {
            error = e.what();
        }
        {
            std::lock_guard lock(mutex_);
            succeeded_ = ok;
            error_ = std::move(error);
        }
        finished_ = true;
    });
}

VoxelGeneration::~VoxelGeneration() {
    cancel_ = true;
    if (thread_.joinable()) thread_.join();
}

// @orig none: voxel generation
void VoxelGeneration::cancel() { cancel_ = true; }

// @orig none: voxel generation
float VoxelGeneration::progress() const {
    const std::size_t total = total_.load();
    return total ? std::min(1.0f, float(done_.load()) / float(total)) : 0.0f;
}

bool VoxelGeneration::succeeded() const {
    std::lock_guard lock(mutex_);
    return succeeded_;
}

std::string VoxelGeneration::error() const {
    std::lock_guard lock(mutex_);
    return error_;
}

}  // namespace crusader
