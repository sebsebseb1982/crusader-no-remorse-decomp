#include "platform/gl_lighting.hpp"

#include <SDL.h>

#ifdef __ANDROID__
#include <EGL/egl.h>
#include <dlfcn.h>
#endif

#include <algorithm>
#include <cstring>
#include <vector>

namespace crusader {

namespace {

#if defined(_WIN32)
#define CRU_GLAPI __stdcall
#else
#define CRU_GLAPI
#endif

using GLuint = unsigned int;
using GLint = int;
using GLenum = unsigned int;
using GLsizei = int;
using GLchar = char;
using GLfloat = float;
using GLubyte = unsigned char;
using GLbitfield = unsigned int;
using GLsizeiptr = std::ptrdiff_t;
using GLintptr = std::ptrdiff_t;
using GLuint64 = std::uint64_t;
using GLboolean = unsigned char;
using GLsync = struct __GLsync*;

// The constants used (OpenGL 3.3 / ES 3.0 values).
constexpr GLenum kTexture2D = 0x0DE1, kTextureMinFilter = 0x2801, kTextureMagFilter = 0x2800, kNearest = 0x2600;
constexpr GLenum kTextureWrapS = 0x2802, kTextureWrapT = 0x2803, kClampToEdge = 0x812F;
constexpr GLenum kUnpackAlignment = 0x0CF5, kPackAlignment = 0x0D05;
constexpr GLenum kRgba = 0x1908, kRgba8 = 0x8058, kRgba32f = 0x8814;
constexpr GLenum kR8ui = 0x8232, kR16ui = 0x8234, kR32i = 0x8235, kRedInteger = 0x8D94;
constexpr GLenum kUnsignedByte = 0x1401, kUnsignedShort = 0x1403, kInt = 0x1404, kFloat = 0x1406;
constexpr GLenum kTexture0 = 0x84C0, kFragmentShader = 0x8B30, kVertexShader = 0x8B31;
constexpr GLenum kCompileStatus = 0x8B81, kLinkStatus = 0x8B82, kInfoLogLength = 0x8B84;
constexpr GLenum kFramebuffer = 0x8D40, kColorAttachment0 = 0x8CE0, kFramebufferComplete = 0x8CD5;
constexpr GLenum kTriangles = 0x0004, kVersion = 0x1F02, kRenderer = 0x1F01;
constexpr GLenum kRgba32ui = 0x8D70, kRgbaInteger = 0x8D99, kUnsignedInt = 0x1405;
// The picture read back without waiting (submit / collect).
constexpr GLenum kPixelPackBuffer = 0x88EB, kStreamRead = 0x88E1, kMapReadBit = 0x0001;
constexpr GLenum kSyncGpuCommandsComplete = 0x9117, kSyncFlushCommandsBit = 0x0001;
constexpr GLenum kAlreadySignaled = 0x911A, kConditionSatisfied = 0x911C, kTimeoutExpired = 0x911B;

// The data textures are 1024 texels wide.
constexpr int kDataWidth = 1024;

#ifdef __ANDROID__
// Saves and restores SDL_Renderer's active EGL context around offscreen ES 3.0 shading.
struct EglGuard {
    EGLDisplay prev_display = eglGetCurrentDisplay();
    EGLSurface prev_draw = eglGetCurrentSurface(EGL_DRAW);
    EGLSurface prev_read = eglGetCurrentSurface(EGL_READ);
    EGLContext prev_context = eglGetCurrentContext();
    EGLDisplay active_display = EGL_NO_DISPLAY;

    bool bind(EGLDisplay display, EGLSurface surface, EGLContext context) {
        active_display = display;
        return eglMakeCurrent(display, surface, surface, context) == EGL_TRUE;
    }

    ~EglGuard() {
        if (prev_display != EGL_NO_DISPLAY && prev_context != EGL_NO_CONTEXT) {
            eglMakeCurrent(prev_display, prev_draw, prev_read, prev_context);
        } else if (active_display != EGL_NO_DISPLAY) {
            eglMakeCurrent(active_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        }
    }
};
#endif

const char* const kVertexShaderSource = R"(
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

// The same computations as WorldLighting's processor shading (lighting.cpp).
const char* const kFragmentShaderSource = R"(
uniform highp usampler2D uScreen;
uniform highp usampler2D uCode;
uniform highp sampler2D uPalette;
uniform highp sampler2D uItems;
uniform highp sampler2D uLights;
uniform highp sampler2D uBoxes;
uniform highp isampler2D uTiles;
uniform highp sampler2D uPuffs;
uniform highp sampler2D uAtlas;
uniform highp usampler2D uShadow;
uniform int uViewX, uViewY, uWidth, uHeight, uFlags, uTilesX;
uniform float uAmbient, uTime;
// The quality (LightingQualityParams), defined before this text, a program
// for each (constants, not uniforms: loops unrolled, no registers spent on
// what a quality leaves out): AREA_SAMPLES and AREA_FIRST (soft shadows'
// points), SMOKE_STEPS, SMOKE_OCTAVES, STEAM_PER_STEP (0 or 1), and PASS:
// 0 the picture in one pass, 1 the shadows at half resolution (uShadow's
// uHalfW x uHalfH texels), 2 the picture with them.
uniform int uHalfW, uHalfH;

const float K = 3.266;
const vec3 TO_VIEWER = vec3(0.6124, 0.6124, 0.5);
const vec3 RIGHT = vec3(0.7071, -0.7071, 0.0);
const vec3 UP = vec3(-0.3536, -0.3536, 0.8660);
const vec3 RAY_STEP = vec3(0.5, 0.5, K / 8.0);
const int SHADOWS = 1, SPRITE_CUT = 2, BUMP = 4, SMOKE = 8;
const int TILE = 32, TILE_HEADER = 6;  // LitFrame::kTile, kTileHeader
const vec3 LIQUID_TINT = vec3(0.35, 1.0, 0.15);
const float LIQUID_GLOW = 2.0;
const float LIQUID_DIM = 0.9;  // kLiquidDim
const float HALO_GAIN = 0.1, HALO_DEPTH = 16.0;  // kHaloGain, kHaloDepth

vec4 fetchf(highp sampler2D t, int i) { return texelFetch(t, ivec2(i & 1023, i >> 10), 0); }
vec3 srgb(uint c) { return texelFetch(uPalette, ivec2(int(c), 0), 0).bgr; }
vec3 lin(uint c) { return pow(srgb(c), vec3(2.2)); }
float lum(uint c) { vec3 l = lin(c); return sqrt(l.r * 0.3 + l.g * 0.59 + l.b * 0.11); }
uint screenAt(ivec2 q) { return texelFetch(uScreen, q, 0).r; }
uint codeAt(ivec2 q) { return texelFetch(uCode, q, 0).r; }
// The tiles' lists (LitFrame::tiles).
int tileAt(int i) { return texelFetch(uTiles, ivec2(i & 1023, i >> 10), 0).r; }

// Bump: the luminance of a neighbour of the same item.
float neighbour(ivec2 q, uint code, float own) {
    if (q.x < 0 || q.y < 0 || q.x >= uWidth || q.y >= uHeight || codeAt(q) != code) return own;
    return lum(screenAt(q));
}

void surfacePoint(int item, ivec2 pix, out vec3 p, out vec3 n) {
    vec4 a = fetchf(uItems, item * 4);
    vec4 b = fetchf(uItems, item * 4 + 1);
    vec4 at = fetchf(uItems, item * 4 + 2);
    vec4 fr = fetchf(uItems, item * 4 + 3);
    int flags = int(b.z);
    float sx = float(uViewX + pix.x) + 0.5, sy = float(uViewY + pix.y) + 0.5;
    float ux = 2.0 * a.y - 4.0 * sx, uy = 2.0 * a.w + 4.0 * sx, uz = 8.0 * (b.y + sy);
    float lo = max(max(2.0 * a.x - 4.0 * sx, 2.0 * a.z + 4.0 * sx), 8.0 * (b.x + sy));
    float hi = min(min(ux, uy), uz);
    float s;
    if ((flags & 9) == 8) {
        // Lying on the floor (kLying): the top's plane, past the box too.
        s = uz;
        n = vec3(0.0, 0.0, 1.0);
    } else if ((flags & 1) == 0 && hi >= lo - 24.0) {
        // A box with no height (floor tiles): no sides, its top's plane.
        s = b.y <= b.x ? uz : hi;
        n = s == uz ? vec3(0.0, 0.0, 1.0) : (hi == ux ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0));
    } else {
        // Billboard through the box centre, rounded by the silhouette.
        s = (a.x + a.y + a.z + a.w) * 0.5;
        int ax = uViewX + pix.x, ay = uViewY + pix.y;
        int fx = (flags & 2) != 0 ? int(fr.x) + int(at.z) - 1 - ax : ax - int(fr.x);
        int fy = ay - int(fr.y);
        vec4 t = texelFetch(uAtlas, ivec2(int(at.x) + fx, int(at.y) + fy), 0);
        float nx = (t.g * 255.0 - 128.0) / 127.0, ny = (t.b * 255.0 - 128.0) / 127.0;
        if ((flags & 2) != 0) nx = -nx;
        float nz = sqrt(max(0.05, 1.0 - nx * nx - ny * ny));
        n = normalize(RIGHT * nx + UP * ny + TO_VIEWER * nz);
    }
    p = vec3((s + 4.0 * sx) * 0.5, (s - 4.0 * sx) * 0.5, (s / 8.0 - sy) * K);
    if ((uFlags & BUMP) != 0) {
        uint code = codeAt(pix);
        float own = lum(screenAt(pix));
        float gx = (neighbour(pix + ivec2(1, 0), code, own) - neighbour(pix - ivec2(1, 0), code, own)) * 0.5;
        float gy = (neighbour(pix + ivec2(0, 1), code, own) - neighbour(pix - ivec2(0, 1), code, own)) * 0.5;
        vec3 tr = normalize(RIGHT - n * dot(RIGHT, n));
        vec3 tu = normalize(UP - n * dot(UP, n));
        n = normalize(n - tr * (2.5 * gx) + tu * (2.5 * gy));
    }
}

// Whether a box hides the light from p (boxes cut by their sprites).
vec3 inverseDir(vec3 d) {
    return vec3(1.0 / (abs(d.x) > 1e-6 ? d.x : 1e-6), 1.0 / (abs(d.y) > 1e-6 ? d.y : 1e-6),
                1.0 / (abs(d.z) > 1e-6 ? d.z : 1e-6));
}

// Whether box bi (b0, b1 its first texels) hides the segment from o to o + dir
// (inv = inverseDir(dir); box_hides in lighting.cpp).
bool boxHides(int bi, vec4 b0, vec4 b1, vec3 o, vec3 dir, vec3 inv) {
    vec3 ta = (b0.xyz - o) * inv, tb = (b1.xyz - o) * inv;
    vec3 tmin = min(ta, tb), tmax = max(ta, tb);
    float t0 = max(max(max(tmin.x, tmin.y), tmin.z), 1e-3);
    float t1 = min(min(min(tmax.x, tmax.y), tmax.z), 0.98);
    if (t0 > t1) return false;
    if ((uFlags & SPRITE_CUT) == 0) return true;
    vec4 at = fetchf(uBoxes, bi * 4 + 2), fr = fetchf(uBoxes, bi * 4 + 3);
    if (fr.z == 0.0) return true;
    // A character (fr.w 1): his sprite turned round the box's vertical axis;
    // a body lying (fr.w 2 + z): its sprite on the plane z.
    bool actor = fr.w == 1.0, lying = fr.w >= 2.0;
    int samples = actor ? 8 : 5;
    vec2 c = (b0.xy + b1.xy) * 0.5;
    for (int s = 0; s < samples; ++s) {
        float t = t0 + (t1 - t0) * (float(s) + 0.5) / float(samples);
        vec3 q = o + dir * t;
        vec2 qxy = q.xy;
        if (actor) {
            float across = q.x - c.x - (q.y - c.y), along = q.x - c.x + (q.y - c.y);
            float r = sqrt(across * across + along * along) * 0.5;
            if (across < 0.0) r = -r;
            qxy = c + vec2(r, -r);
        }
        float qz = lying ? fr.w - 2.0 : q.z / K;
        int sx = int(floor((qxy.x - qxy.y) * 0.25)), sy = int(floor((qxy.x + qxy.y) * 0.125 - qz));
        int fx = b1.w != 0.0 ? int(fr.x) + int(at.z) - 1 - sx : sx - int(fr.x);
        int fy = sy - int(fr.y);
        if (fx < 0 || fy < 0 || fx >= int(at.z) || fy >= int(at.w)) continue;
        if (texelFetch(uAtlas, ivec2(int(at.x) + fx, int(at.y) + fy), 0).r > 0.5) return true;
    }
    return false;
}

bool occluded(vec3 p, vec3 n, float self, vec3 lpos, float lowner, int first, int count) {
    vec3 o = p + n * 3.0;
    vec3 dir = lpos - o, inv = inverseDir(dir);
    for (int k = 0; k < count; ++k) {
        int bi = tileAt(first + k);
        vec4 b0 = fetchf(uBoxes, bi * 4), b1 = fetchf(uBoxes, bi * 4 + 1);
        if (b0.w == self || b0.w == lowner) continue;
        if (boxHides(bi, b0, b1, o, dir, inv)) return true;
    }
    return false;
}

// How the soft shadow's samples are turned at a pixel (pixel_jitter in lighting.cpp).
float jitterAt(ivec2 pix) {
    return fract(52.9829189 * fract(0.06711056 * float(uViewX + pix.x) + 0.00583715 * float(uViewY + pix.y)));
}

// Whether a box can hide part of a level rectangle source (centre c, half
// sizes a) from o (beam_meets in lighting.cpp).
bool beamMeets(vec3 lo, vec3 hi, vec3 o, vec3 c, vec2 a) {
    float t0 = 1e-3, t1 = 0.98;
    float dz = c.z - o.z;
    if (abs(dz) > 1e-3) {
        float ta = (lo.z - o.z) / dz, tb = (hi.z - o.z) / dz;
        t0 = max(t0, min(ta, tb));
        t1 = min(t1, max(ta, tb));
        if (t0 > t1) return false;
    } else if (o.z < lo.z || o.z > hi.z) {
        return false;
    }
    vec2 near = c.xy - a - o.xy, far = c.xy + a - o.xy;
    vec2 from = o.xy + min(t0 * near, t1 * near), to = o.xy + max(t0 * far, t1 * far);
    return !(any(lessThan(to, lo.xy)) || any(greaterThan(from, hi.xy)));
}

// The share of light l that p sees (seen_share in lighting.cpp): a spread
// source (L5.xy its half sizes) by AREA_SAMPLES points of it; its occluders
// are the tile's list from `first`, `count` of them.
// From o to point k of a spread source (L0 its centre, L5.xy its half sizes),
// an R2 sequence turned by the pixel's jitter. Found again at each use, not
// kept in arrays: those took registers enough to slow the shader down.
vec3 sampleDir(int k, vec3 o, vec4 L0, vec4 L5, float jitter) {
    float u = fract(jitter + float(k) * 0.7548776662);
    float v = fract(jitter * 0.618034 + float(k) * 0.5698402910);
    return L0.xyz + vec3((2.0 * u - 1.0) * L5.x, (2.0 * v - 1.0) * L5.y, 0.0) - o;
}
float seenShare(vec3 p, vec3 n, float self, int l, vec4 L0, float lowner, int first, int count, float jitter) {
    if (count == 0) return 1.0;
    vec4 L5 = fetchf(uLights, l * 6 + 5);
    if (L5.x <= 0.0 && L5.y <= 0.0) return occluded(p, n, self, L0.xyz, lowner, first, count) ? 0.0 : 1.0;
    vec3 o = p + n * 3.0;
    uint hidden = 0u;  // by bit, the points found hidden
    int nhidden = 0;
    // The first AREA_FIRST points, then the others only where those disagree.
    for (int pass = 0; pass < 2; ++pass) {
        int k0 = pass == 0 ? 0 : AREA_FIRST, k1 = pass == 0 ? AREA_FIRST : AREA_SAMPLES;
        int found = 0;
        for (int j = 0; j < count; ++j) {
            int bi = tileAt(first + j);
            vec4 b0 = fetchf(uBoxes, bi * 4), b1 = fetchf(uBoxes, bi * 4 + 1);
            if (b0.w == self || b0.w == lowner) continue;
            if (!beamMeets(b0.xyz, b1.xyz, o, L0.xyz, L5.xy)) continue;
            for (int k = k0; k < k1; ++k) {
                uint bit = 1u << uint(k);
                if ((hidden & bit) != 0u) continue;
                vec3 dir = sampleDir(k, o, L0, L5, jitter);
                if (!boxHides(bi, b0, b1, o, dir, inverseDir(dir))) continue;
                hidden |= bit;
                ++found;
            }
            if (found == k1 - k0) break;
        }
        nhidden += found;
        if (pass == 0 && (found == 0 || found == AREA_FIRST)) return found == 0 ? 1.0 : 0.0;
    }
    return 1.0 - float(nhidden) / float(AREA_SAMPLES);
}

)"  // two literals: MSVC takes no longer one
R"(
// The smoke's noise (smoke_noise in lighting.cpp).
uint hash32(uint x) {
    x ^= x >> 16u;
    x *= 0x7feb352du;
    x ^= x >> 15u;
    x *= 0x846ca68bu;
    x ^= x >> 16u;
    return x;
}
float lattice(ivec3 c) {
    uint h = hash32(uint(c.x) * 73856093u ^ uint(c.y) * 19349663u ^ uint(c.z) * 83492791u);
    return float(h & 0xFFFFFFu) / 16777215.0;
}
float valueNoise(vec3 v) {
    vec3 f = floor(v);
    ivec3 i = ivec3(f);
    vec3 t = v - f;
    t = t * t * (3.0 - 2.0 * t);
    float x00 = mix(lattice(i), lattice(i + ivec3(1, 0, 0)), t.x);
    float x10 = mix(lattice(i + ivec3(0, 1, 0)), lattice(i + ivec3(1, 1, 0)), t.x);
    float x01 = mix(lattice(i + ivec3(0, 0, 1)), lattice(i + ivec3(1, 0, 1)), t.x);
    float x11 = mix(lattice(i + ivec3(0, 1, 1)), lattice(i + ivec3(1, 1, 1)), t.x);
    return mix(mix(x00, x10, t.y), mix(x01, x11, t.y), t.z);
}
float smokeNoise(vec3 p, float seed, float time, float feature) {
    vec3 v = p * (1.0 / feature) + vec3(seed * 17.3, seed * 9.1, seed * 5.7 - time * 0.35);
#if SMOKE_OCTAVES >= 3
    float third = valueNoise(v * 4.01);
#else
    float third = 0.5;
#endif
    float n = 0.5 * valueNoise(v) + 0.3 * valueNoise(v * 2.03) + 0.2 * third;
#if SMOKE_OCTAVES >= 4
    n += 0.1 * (valueNoise(v * 8.07) - third);
#endif
    return n;
}

// How much a liquid glows (liquid_glow in lighting.cpp).
float liquidGlow(vec3 p, float t) {
#if SIMPLE_LIQUID_GLOW
    float n = 0.5 + 0.25 * sin(p.x * 0.035 + t * 0.9) * cos(p.y * 0.035 - t * 0.7)
                  + 0.25 * sin((p.x + p.y) * 0.025 + t * 1.3);
#else
    vec3 v = vec3(p.x / 170.0 + t * 0.06, p.y / 170.0 - t * 0.04, t * 0.12);
    float n = 0.65 * valueNoise(v) + 0.35 * valueNoise(vec3(v.x * 2.1 + 5.2, v.y * 2.1 + 1.3, v.z * 1.7));
#endif
    return (0.35 + 0.9 * smoothstep(0.3, 0.75, n)) * (0.85 + 0.15 * sin(t * 1.1));
}

// How much of a spot's light reaches `to` away (spot in lighting.cpp).
float spotOf(vec4 L2, vec4 L3, vec3 to, float dist) {
    if (L3.x == 0.0 && L3.y == 0.0 && L3.z == 0.0) return 1.0;
    return smoothstep(L3.w, L2.w, -dot(to, L3.xyz) / max(dist, 1e-3));
}

// How much light l lowers the ambient light at p (liquid_dim in lighting.cpp).
float dimOf(int l, vec3 p) {
    float dim = fetchf(uLights, l * 6 + 4).z;
    if (dim <= 0.0) return 0.0;
    vec4 L0 = fetchf(uLights, l * 6);
    vec3 to = L0.xyz - p;
    float f = 1.0 - dot(to, to) / (L0.w * L0.w);
    return f > 0.0 ? dim * smoothstep(0.0, 0.5, f) : 0.0;
}

// The ambient light at p, lowered round the liquids, by the `count` lights
// of a list of uTiles from `first`, `stride` ints apart (those reaching p).
float ambientIn(vec3 p, int first, int count, int stride) {
    float most = 0.0;
    for (int k = 0; k < count; ++k) most = max(most, dimOf(tileAt(first + k * stride), p));
    return uAmbient * (1.0 - LIQUID_DIM * most);
}

// The light at p, without shadows, of the `count` lights of uTiles from
// `first` (those reaching p).
vec3 lightAt(vec3 p, int first, int count) {
    float a = ambientIn(p, first, count, 1);
    vec3 light = vec3(a, a * 1.02, a * 1.12);
    for (int k = 0; k < count; ++k) {
        int l = tileAt(first + k);
        vec4 L0 = fetchf(uLights, l * 6), L1 = fetchf(uLights, l * 6 + 1);
        vec4 L2 = fetchf(uLights, l * 6 + 2), L3 = fetchf(uLights, l * 6 + 3);
        vec3 to = L0.xyz - p;
        float d2 = dot(to, to), r2 = L0.w * L0.w;
        if (d2 >= r2) continue;
        float f = 1.0 - d2 / r2;
        light += L1.rgb * (f * f * 0.8 * spotOf(L2, L3, to, sqrt(d2)));
    }
    return light;
}

// The lamps' glow over a pixel (halo_over in lighting.cpp): the `count`
// lights of uTiles from `first` (those of its tile).
vec3 haloOver(vec3 colour, ivec2 pix, bool clip, float surfaceS, float self, bool billboard, int first, int count) {
    float sx = float(uViewX + pix.x) + 0.5, sy = float(uViewY + pix.y) + 0.5;
    vec3 A = vec3(2.0 * sx, -2.0 * sx, -sy * K);
    float bb = dot(RAY_STEP, RAY_STEP);
    for (int h = 0; h < count; ++h) {
        int l = tileAt(first + h);
        vec4 L4 = fetchf(uLights, l * 6 + 4);
        if (L4.x <= 0.0) continue;
        vec4 L0 = fetchf(uLights, l * 6), L1 = fetchf(uLights, l * 6 + 1);
        vec3 d = A - L0.xyz;
        float mid = -dot(RAY_STEP, d) / bb;
        float behind = 1.0;
        if (clip && L1.w != self && mid < surfaceS - HALO_DEPTH) {
            if (!billboard) continue;
            float t = (surfaceS - HALO_DEPTH - mid) * sqrt(bb) / L4.x;
            behind = exp(-t * t);
        }
        vec3 e = d + RAY_STEP * mid;
        float k = dot(e, e) / (L4.x * L4.x);
        if (k >= 9.0) continue;
        float edge = 1.0 - k / 9.0;
        colour += L1.rgb * (HALO_GAIN * L4.y * exp(-k) * edge * edge * behind);
    }
    return colour;
}

// The puffs (far to near) over a pixel, the `count` of uTiles from `first`
// (those of its tile); with clip, only in front of its surface.
vec3 smokeOver(vec3 colour, ivec2 pix, bool clip, float surfaceS, int first, int count) {
    float sx = float(uViewX + pix.x) + 0.5, sy = float(uViewY + pix.y) + 0.5;
    vec3 A = vec3(2.0 * sx, -2.0 * sx, -sy * K);
    float bb = dot(RAY_STEP, RAY_STEP);
    float stepLength = sqrt(bb);
    for (int j = 0; j < count; ++j) {
        int i = tileAt(first + j);
        vec4 q0 = fetchf(uPuffs, i * 4), q1 = fetchf(uPuffs, i * 4 + 1), q2 = fetchf(uPuffs, i * 4 + 2);
        vec3 d = A - q0.xyz;
        float mid = -dot(RAY_STEP, d) / bb;
        vec3 e = d + RAY_STEP * mid;
        float perp2 = dot(e, e), r2 = q0.w * q0.w;
        if (perp2 >= r2) continue;
        float half_ = sqrt((r2 - perp2) / bb);
        float s0 = mid - half_, s1 = mid + half_;
        if (clip) s0 = max(s0, surfaceS);
        if (s1 <= s0) continue;
        // The lights reaching the puff.
        vec4 q3 = fetchf(uPuffs, i * 4 + 3);
        int lights = int(q3.x), nlights = int(q3.y);
        // A liquid's steam is thin and small: lit as at its centre (but in
        // high quality).
        bool steam = q2.z > 0.0;
        bool centreLit = steam && STEAM_PER_STEP == 0;
        vec3 centreLight = centreLit ? lightAt(q0.xyz, lights, nlights) : vec3(0.0);
        int steps = steam ? SMOKE_STEPS / 2 : SMOKE_STEPS;
        float ds = (s1 - s0) / float(steps);
        float len = ds * stepLength;
        for (int k = 0; k < steps; ++k) {
            vec3 p = A + RAY_STEP * (s0 + (float(k) + 0.5) * ds);
            float dist = length(p - q0.xyz) / q0.w;
            float shape = 1.0 - smoothstep(0.35, 1.0, dist);
            if (shape <= 0.0) continue;
            float noise = clamp((smokeNoise(p, q1.w, q2.x, q2.y) - 0.3) * 1.8, q2.w, 1.0);
            float sigma = q1.x * shape * noise;
            if (sigma <= 0.0) continue;
            float keep = exp(-sigma * len);
            vec3 glow = vec3(1.0, 0.45, 0.12) * (q1.y * q1.y * 2.5 * shape) + LIQUID_TINT * (q2.z * shape);
            vec3 radiance = (centreLit ? centreLight : lightAt(p, lights, nlights)) * q1.z + glow;
            colour = colour * keep + radiance * (1.0 - keep);
        }
    }
    return colour;
}

// Half-resolution shadows (low quality). Texel h stands for the 2 x 2 block
// of pixels from 2h, all in one tile; its shadows are those of the block's
// first lit pixel, or (-1, -1) when none is.
ivec2 blockPixel(ivec2 h) {
    for (int k = 0; k < 4; ++k) {
        ivec2 q = h * 2 + ivec2(k & 1, k >> 1);
        if (q.x < uWidth && q.y < uHeight && codeAt(q) < 0xFFF0u) return q;
    }
    return ivec2(-1);
}

// The face of item `item` a pixel shows (surface_s in lighting.cpp): 0 top,
// 1 +x, 2 +y, 3 a billboard.
int faceAt(int item, ivec2 pix) {
    vec4 a = fetchf(uItems, item * 4);
    vec4 b = fetchf(uItems, item * 4 + 1);
    if ((int(b.z) & 1) != 0) return 3;
    if ((int(b.z) & 8) != 0) return 0;  // lying on the floor: its top's plane
    float sx = float(uViewX + pix.x) + 0.5, sy = float(uViewY + pix.y) + 0.5;
    float ux = 2.0 * a.y - 4.0 * sx, uy = 2.0 * a.w + 4.0 * sx, uz = 8.0 * (b.y + sy);
    float lo = max(max(2.0 * a.x - 4.0 * sx, 2.0 * a.z + 4.0 * sx), 8.0 * (b.x + sy));
    float hi = min(min(ux, uy), uz);
    if (hi < lo - 24.0) return 3;
    if (b.y <= b.x) return 0;  // no height (floor tiles): no sides
    return hi == uz ? 0 : (hi == ux ? 1 : 2);
}

// A half-resolution texel (uvec4): in x, y, z the share of each of the first
// SHADOW_LIGHTS lights of the tile its block's pixel sees, 4 bits each (15:
// all of it), eight a word; in w the surface it is on (surfaceKey; 0: no lit
// pixel, or a tile with more lights: its pixels find their own).
const int SHADOW_LIGHTS = 24;

// The surface a pixel shows, as pass 2 matches it: a box face by its plane
// (the floor tiles of a level, side by side, are one surface) and whether it
// is a liquid's (lit apart), a billboard by its item. Bit 31 set.
uint surfaceKey(uint code, ivec2 pix) {
    int item = int(code);
    int face = faceAt(item, pix);
    if (face == 3) return code | 0xE0000000u;
    vec4 a = fetchf(uItems, item * 4), b = fetchf(uItems, item * 4 + 1);
    float plane = face == 0 ? b.y : (face == 1 ? a.y : a.w);
    uint liquid = (int(b.z) & 4) != 0 ? 0x10000000u : 0u;
    return (uint(int(plane)) & 0x0FFFFFFFu) | liquid | (uint(face) << 29) | 0x80000000u;
}

#if PASS == 1
out uvec4 outBits;

// Pass 1: the texel of the block at gl_FragCoord.
void shadowPass() {
    ivec2 pix = blockPixel(ivec2(gl_FragCoord.xy));
    uvec4 bits = uvec4(0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0u);
    if (pix.x >= 0) {
        uint code = codeAt(pix);
        int item = int(code);
        int head = ((pix.y / TILE) * uTilesX + pix.x / TILE) * TILE_HEADER;
        int entry = tileAt(head), entries = tileAt(head + 1);
        if (entries <= SHADOW_LIGHTS) {
            bits.w = surfaceKey(code, pix);
            vec3 p, n;
            surfacePoint(item, pix, p, n);
            vec4 b = fetchf(uItems, item * 4 + 1);
            bool liquid = (int(b.z) & 4) != 0;
            float jitter = jitterAt(pix);
            for (int i = 0; i < entries; ++i) {
                int e = entry + i * 3;
                int l = tileAt(e);
                vec4 L0 = fetchf(uLights, l * 6), L1 = fetchf(uLights, l * 6 + 1), L2 = fetchf(uLights, l * 6 + 2);
                vec4 L3 = fetchf(uLights, l * 6 + 3);
                if (liquid && L2.z > 0.5) continue;
                vec3 to = L0.xyz - p;
                float d2 = dot(to, to);
                if (d2 >= L0.w * L0.w) continue;
                float dist = max(sqrt(d2), 1e-3);
                // Well behind the surface: no light to shadow (a little
                // behind still is: the bumps turn the pixels round it).
                if (dot(n, to) <= -0.25 * dist) continue;
                if (spotOf(L2, L3, to, dist) <= 0.0) continue;
                float seen = seenShare(p, n, b.w, l, L0, L1.w, tileAt(e + 1), tileAt(e + 2), jitter);
                int word = i >> 3, shift = (i & 7) * 4;
                bits[word] = (bits[word] & ~(15u << uint(shift))) | (uint(seen * 15.0 + 0.5) << uint(shift));
            }
        }
    }
    outBits = bits;
}
#else
out vec4 outColor;
#endif

void main() {
#if PASS == 1
    shadowPass();
}
#else
    ivec2 pix = ivec2(gl_FragCoord.xy);
    uint code = codeAt(pix);
    uint c = screenAt(pix);
    if (code == 0xFFFFu) {
        // Drawn over the world: as it is.
        vec3 o = srgb(c);
        outColor = vec4(o.b, o.g, o.r, 1.0);
        return;
    }
    // The pixel's tile: its lights, halos and puffs (LitFrame::tiles).
    int head = ((pix.y / TILE) * uTilesX + pix.x / TILE) * TILE_HEADER;
    vec3 col;
    vec3 p = vec3(0.0), n = vec3(0.0, 0.0, 1.0);
    bool lit = code < 0xFFF0u;
    if (code == 0xFFFDu) {
        col = lin(c);
    } else if (!lit) {
        col = lin(c) * uAmbient;
    } else {
        surfacePoint(int(code), pix, p, n);
        vec4 b = fetchf(uItems, int(code) * 4 + 1);
        float self = b.w;
        bool liquid = (int(b.z) & 4) != 0;
        // The lights reaching the pixel's tile.
        int entry = tileAt(head), entries = tileAt(head + 1);
        // The liquid itself is the light: its ambient stays.
        float a = liquid ? uAmbient : ambientIn(p, entry, entries, 3);
        vec3 light = vec3(a, a * 1.02, a * 1.12);
        float jitter = jitterAt(pix);
        // Pass 2: the shadows of the (up to) four half-resolution texels
        // round the pixel, in its tile, weighed bilinearly: those of the same
        // surface; none (an edge, a thin thing, 0.3 % of the pixels on an acid
        // lake): those of any. Finding its own there would cost every pixel
        // (the registers of seenShare), and a tile of more than SHADOW_LIGHTS
        // lights (none seen yet) is lit without shadows.
#if PASS == 2
        uvec4 near[4];
        float weight[4];
        float weights = 0.0;
        if ((uFlags & SHADOWS) != 0 && entries <= SHADOW_LIGHTS) {
            vec2 hc = (vec2(pix) + 0.5) * 0.5 - 0.5;
            ivec2 h0 = ivec2(floor(hc));
            vec2 f = hc - vec2(h0);
            ivec2 tlo = (pix / TILE) * (TILE / 2);
            ivec2 thi = min(tlo + (TILE / 2 - 1), ivec2(uHalfW - 1, uHalfH - 1));
            uint key = surfaceKey(code, pix);
            float any = 0.0;
            float bilinear[4];
            for (int k = 0; k < 4; ++k) {
                ivec2 o = ivec2(k & 1, k >> 1);
                near[k] = texelFetch(uShadow, clamp(h0 + o, tlo, thi), 0);
                bilinear[k] = near[k].w != 0u ? (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y) : 0.0;
                weight[k] = near[k].w == key ? bilinear[k] : 0.0;
                weights += weight[k];
                any += bilinear[k];
            }
            if (weights <= 1e-4) {
                for (int k = 0; k < 4; ++k) weight[k] = bilinear[k];
                weights = any;
            }
        }
#endif
        for (int e = entry; e < entry + entries * 3; e += 3) {
            int l = tileAt(e);
            vec4 L0 = fetchf(uLights, l * 6), L1 = fetchf(uLights, l * 6 + 1), L2 = fetchf(uLights, l * 6 + 2);
            vec4 L3 = fetchf(uLights, l * 6 + 3);
            if (liquid && L2.z > 0.5) continue;
            vec3 to = L0.xyz - p;
            float d2 = dot(to, to), r2 = L0.w * L0.w;
            if (d2 >= r2) continue;
            float dist = max(sqrt(d2), 1e-3);
            float ndl = dot(n, to) / dist;
            if (ndl <= 0.0) continue;
            float cone = spotOf(L2, L3, to, dist);
            if (cone <= 0.0) continue;
            float f = 1.0 - d2 / r2;
            float w = ndl * f * f * cone;
            if ((uFlags & SHADOWS) != 0) {
#if PASS == 2
                if (weights > 1e-4) {
                    int i = (e - entry) / 3;
                    int word = i >> 3;
                    uint shift = uint((i & 7) * 4);
                    float seen = 0.0;
                    for (int k = 0; k < 4; ++k) seen += weight[k] * float((near[k][word] >> shift) & 15u);
                    w *= seen / (15.0 * weights);
                }
#else
                w *= seenShare(p, n, self, l, L0, L1.w, tileAt(e + 1), tileAt(e + 2), jitter);
#endif
                if (w <= 0.0) continue;
            }
            light += L1.rgb * w;
        }
        col = lin(c) * light;
        if (c >= 1u && c <= 14u) col += lin(c);
        if (liquid) col += lin(c) * LIQUID_TINT * (LIQUID_GLOW * liquidGlow(p, uTime));
    }
    vec4 own = lit ? fetchf(uItems, int(code) * 4 + 1) : vec4(0.0, 0.0, 0.0, -1.0);
    col = haloOver(col, pix, lit, p.x + p.y, own.w, (int(own.z) & 1) != 0, tileAt(head + 2), tileAt(head + 3));
    if ((uFlags & SMOKE) != 0) col = smokeOver(col, pix, lit, p.x + p.y, tileAt(head + 4), tileAt(head + 5));
    vec3 o = pow(clamp(col, 0.0, 1.0), vec3(1.0 / 2.2));
    outColor = vec4(o.b, o.g, o.r, 1.0);
}
#endif
)";

}  // namespace

struct GlLighting::Impl {
#ifdef __ANDROID__
    EGLDisplay egl_display = EGL_NO_DISPLAY;
    EGLSurface egl_surface = EGL_NO_SURFACE;
    EGLContext egl_context = EGL_NO_CONTEXT;
    bool egl_initialized = false;
    void* gles_lib = nullptr;
#else
    SDL_Window* window = nullptr;
    SDL_GLContext context = nullptr;
#endif
    bool es = false;

#define CRU_GL_FUNCTIONS(X)                                                                                        \
    X(void, GenTextures, (GLsizei, GLuint*))                                                                        \
    X(void, DeleteTextures, (GLsizei, const GLuint*))                                                               \
    X(void, BindTexture, (GLenum, GLuint))                                                                          \
    X(void, TexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*))               \
    X(void, TexSubImage2D, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void*))            \
    X(void, TexParameteri, (GLenum, GLenum, GLint))                                                                 \
    X(void, PixelStorei, (GLenum, GLint))                                                                           \
    X(void, ActiveTexture, (GLenum))                                                                                \
    X(GLuint, CreateShader, (GLenum))                                                                               \
    X(void, ShaderSource, (GLuint, GLsizei, const GLchar* const*, const GLint*))                                    \
    X(void, CompileShader, (GLuint))                                                                                \
    X(void, GetShaderiv, (GLuint, GLenum, GLint*))                                                                  \
    X(void, GetShaderInfoLog, (GLuint, GLsizei, GLsizei*, GLchar*))                                                 \
    X(void, DeleteShader, (GLuint))                                                                                 \
    X(GLuint, CreateProgram, ())                                                                                    \
    X(void, AttachShader, (GLuint, GLuint))                                                                         \
    X(void, LinkProgram, (GLuint))                                                                                  \
    X(void, GetProgramiv, (GLuint, GLenum, GLint*))                                                                 \
    X(void, GetProgramInfoLog, (GLuint, GLsizei, GLsizei*, GLchar*))                                                \
    X(void, DeleteProgram, (GLuint))                                                                                \
    X(void, UseProgram, (GLuint))                                                                                   \
    X(GLint, GetUniformLocation, (GLuint, const GLchar*))                                                           \
    X(void, Uniform1i, (GLint, GLint))                                                                              \
    X(void, Uniform1f, (GLint, GLfloat))                                                                            \
    X(void, GenFramebuffers, (GLsizei, GLuint*))                                                                    \
    X(void, DeleteFramebuffers, (GLsizei, const GLuint*))                                                           \
    X(void, BindFramebuffer, (GLenum, GLuint))                                                                      \
    X(void, FramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint))                                          \
    X(GLenum, CheckFramebufferStatus, (GLenum))                                                                     \
    X(void, Viewport, (GLint, GLint, GLsizei, GLsizei))                                                             \
    X(void, GenVertexArrays, (GLsizei, GLuint*))                                                                    \
    X(void, DeleteVertexArrays, (GLsizei, const GLuint*))                                                           \
    X(void, BindVertexArray, (GLuint))                                                                              \
    X(void, DrawArrays, (GLenum, GLint, GLsizei))                                                                   \
    X(void, ReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*))                                    \
    X(void, Finish, ())                                                                                             \
    X(void, Flush, ())                                                                                              \
    X(void, GenBuffers, (GLsizei, GLuint*))                                                                         \
    X(void, DeleteBuffers, (GLsizei, const GLuint*))                                                                \
    X(void, BindBuffer, (GLenum, GLuint))                                                                           \
    X(void, BufferData, (GLenum, GLsizeiptr, const void*, GLenum))                                                  \
    X(void*, MapBufferRange, (GLenum, GLintptr, GLsizeiptr, GLbitfield))                                            \
    X(GLboolean, UnmapBuffer, (GLenum))                                                                             \
    X(GLsync, FenceSync, (GLenum, GLbitfield))                                                                      \
    X(GLenum, ClientWaitSync, (GLsync, GLbitfield, GLuint64))                                                       \
    X(void, DeleteSync, (GLsync))                                                                                   \
    X(GLenum, GetError, ())                                                                                         \
    X(const GLubyte*, GetString, (GLenum))

#define CRU_GL_DECLARE(ret, name, args) ret(CRU_GLAPI* name) args = nullptr;
    CRU_GL_FUNCTIONS(CRU_GL_DECLARE)
#undef CRU_GL_DECLARE

    GLuint vao = 0, fbo = 0, target = 0;
    int target_w = 0, target_h = 0;
    // The half-resolution shadows' picture (kShadow) and its framebuffer.
    GLuint shadow_fbo = 0;
    int shadow_w = 0, shadow_h = 0;
    LightingGpu::Times times;
    // Textures, by unit.
    enum Unit { kScreen, kCode, kPalette, kItems, kLights, kBoxes, kTiles, kPuffs, kAtlas, kShadow, kUnits };
    GLuint tex[kUnits] = {};
    int tex_w[kUnits] = {}, tex_h[kUnits] = {};
    // A program for each quality and pass (the fragment shader's constants,
    // kFragmentShaderSource): built the first time it is used.
    enum Variant { kMedium, kLowShadows, kLowPicture, kHigh, kVariants };
    struct Program {
        GLuint id = 0;
        bool failed = false;  // would not build: never tried again
        GLint u_view_x = -1, u_view_y = -1, u_width = -1, u_height = -1, u_flags = -1, u_ambient = -1, u_time = -1,
              u_tiles_x = -1, u_half_w = -1, u_half_h = -1;
    };
    Program programs[kVariants];
    GLuint vertex_shader = 0;
    std::vector<float> scratch;
    std::vector<std::int32_t> scratch_int;
    // Overlapped shading (submit, collect): the frame in flight, read back
    // into `pbo` behind `fence`; the picture of the one before it, read
    // back already (when a frame is submitted, the one in flight is read
    // back first), in `ready`.
    GLuint pbo = 0;
    std::size_t pbo_size = 0;
    GLsync fence = nullptr;
    std::size_t flight_pixels = 0;
    bool has_ready = false, ready_ok = false;
    std::vector<std::uint32_t> ready;
    double wait_ms = 0, map_ms = 0;  // reading the frame in flight back

    // @orig none: port lighting (GPU)
    bool load(std::string* error) {
        bool ok = true;
#ifdef __ANDROID__
        if (!gles_lib) gles_lib = dlopen("libGLESv3.so", RTLD_NOW | RTLD_LOCAL);
#define CRU_GL_LOAD(ret, name, args)                                                                               \
    do {                                                                                                           \
        void* sym = gles_lib ? dlsym(gles_lib, "gl" #name) : nullptr;                                              \
        if (sym) {                                                                                                 \
            std::memcpy(&name, &sym, sizeof(name));                                                                \
        } else {                                                                                                   \
            name = reinterpret_cast<ret(CRU_GLAPI*) args>(eglGetProcAddress("gl" #name));                          \
        }                                                                                                          \
        if (!name) {                                                                                               \
            ok = false;                                                                                            \
            if (error) *error = "missing gl" #name;                                                                \
        }                                                                                                          \
    } while (false);
#else
#define CRU_GL_LOAD(ret, name, args)                                                                               \
    name = reinterpret_cast<ret(CRU_GLAPI*) args>(SDL_GL_GetProcAddress("gl" #name));                             \
    if (!name) {                                                                                                   \
        ok = false;                                                                                                \
        if (error) *error = "missing gl" #name;                                                                    \
    }
#endif
        CRU_GL_FUNCTIONS(CRU_GL_LOAD)
#undef CRU_GL_LOAD
        return ok;
    }

    // @orig none: port lighting (GPU)
    GLuint compile(GLenum kind, const std::string& defines, const char* body, std::string* error) {
        const std::string header =
            std::string(es ? "#version 300 es\nprecision highp float;\nprecision highp int;\n" : "#version 330 core\n") +
            defines;
        const GLuint s = CreateShader(kind);
        const GLchar* parts[2] = {header.c_str(), body};
        ShaderSource(s, 2, parts, nullptr);
        CompileShader(s);
        GLint status = 0;
        GetShaderiv(s, kCompileStatus, &status);
        if (!status) {
            GLint length = 0;
            GetShaderiv(s, kInfoLogLength, &length);
            std::string log(static_cast<std::size_t>(std::max(length, 1)), '\0');
            GetShaderInfoLog(s, length, nullptr, log.data());
            if (error) *error = "shader: " + log;
            DeleteShader(s);
            return 0;
        }
        return s;
    }

    // The fragment shader's constants for a variant (LightingQualityParams).
    // @orig none: port lighting (GPU, quality)
    static std::string defines_of(Variant v) {
        const LightingQualityParams q = lighting_quality_params(v == kHigh     ? LightingQuality::kHigh
                                                                : v == kMedium ? LightingQuality::kMedium
                                                                               : LightingQuality::kLow);
        const int samples = std::clamp(q.area_samples, 1, kMaxAreaSamples);
        char text[256];
        std::snprintf(text, sizeof text,
                      "#define PASS %d\n#define AREA_SAMPLES %d\n#define AREA_FIRST %d\n#define SMOKE_STEPS %d\n"
                      "#define SMOKE_OCTAVES %d\n#define STEAM_PER_STEP %d\n#define SIMPLE_LIQUID_GLOW %d\n",
                      v == kLowShadows ? 1 : v == kLowPicture ? 2 : 0, samples,
                      std::clamp(q.area_first, 1, samples), std::max(q.smoke_steps, 2),
                      std::clamp(q.smoke_octaves, 2, 4), q.steam_lit_per_step ? 1 : 0,
                      q.simple_liquid_glow ? 1 : 0);
        return text;
    }

    // The program of a variant, built if it is not yet; null when it cannot
    // be (`error` then tells why).
    // @orig none: port lighting (GPU)
    Program* program(Variant v, std::string* error = nullptr) {
        Program& p = programs[v];
        if (p.id) return &p;
        if (p.failed) return nullptr;
        p.failed = true;
        const GLuint fs = compile(kFragmentShader, defines_of(v), kFragmentShaderSource, error);
        if (!fs) return nullptr;
        const GLuint id = CreateProgram();
        AttachShader(id, vertex_shader);
        AttachShader(id, fs);
        LinkProgram(id);
        DeleteShader(fs);
        GLint status = 0;
        GetProgramiv(id, kLinkStatus, &status);
        if (!status) {
            GLint length = 0;
            GetProgramiv(id, kInfoLogLength, &length);
            std::string log(static_cast<std::size_t>(std::max(length, 1)), '\0');
            GetProgramInfoLog(id, length, nullptr, log.data());
            if (error) *error = "link: " + log;
            DeleteProgram(id);
            return nullptr;
        }
        p.id = id;
        p.failed = false;
        UseProgram(id);
        const char* samplers[kUnits] = {"uScreen", "uCode",  "uPalette", "uItems", "uLights",
                                        "uBoxes",  "uTiles", "uPuffs",   "uAtlas", "uShadow"};
        for (int i = 0; i < kUnits; ++i) Uniform1i(GetUniformLocation(id, samplers[i]), i);
        p.u_view_x = GetUniformLocation(id, "uViewX");
        p.u_view_y = GetUniformLocation(id, "uViewY");
        p.u_width = GetUniformLocation(id, "uWidth");
        p.u_height = GetUniformLocation(id, "uHeight");
        p.u_flags = GetUniformLocation(id, "uFlags");
        p.u_ambient = GetUniformLocation(id, "uAmbient");
        p.u_time = GetUniformLocation(id, "uTime");
        p.u_tiles_x = GetUniformLocation(id, "uTilesX");
        p.u_half_w = GetUniformLocation(id, "uHalfW");
        p.u_half_h = GetUniformLocation(id, "uHalfH");
        return &p;
    }

    // @orig none: port lighting (GPU)
    bool build(std::string* error) {
        vertex_shader = compile(kVertexShader, {}, kVertexShaderSource, error);
        if (!vertex_shader) return false;
        // The medium quality's, at once: without it, no GPU lighting.
        if (!program(kMedium, error)) return false;
        GenVertexArrays(1, &vao);
        GenFramebuffers(1, &fbo);
        GenFramebuffers(1, &shadow_fbo);
        GenTextures(kUnits, tex);
        GenTextures(1, &target);
        for (GLuint t : tex) {
            BindTexture(kTexture2D, t);
            TexParameteri(kTexture2D, kTextureMinFilter, kNearest);
            TexParameteri(kTexture2D, kTextureMagFilter, kNearest);
            TexParameteri(kTexture2D, kTextureWrapS, kClampToEdge);
            TexParameteri(kTexture2D, kTextureWrapT, kClampToEdge);
        }
        BindTexture(kTexture2D, tex[kAtlas]);
        TexImage2D(kTexture2D, 0, kRgba8, LitFrame::kAtlasSize, LitFrame::kAtlasSize, 0, kRgba, kUnsignedByte,
                   nullptr);
        tex_w[kAtlas] = tex_h[kAtlas] = LitFrame::kAtlasSize;
        return GetError() == 0;
    }

    // The uniforms every pass takes.
    // @orig none: port lighting (GPU)
    void set_uniforms(const Program& p, const LitFrame& f, int half_w, int half_h) {
        const LightingOptions& o = f.options;
        UseProgram(p.id);
        Uniform1i(p.u_view_x, f.view_left);
        Uniform1i(p.u_view_y, f.view_top);
        Uniform1i(p.u_width, f.width);
        Uniform1i(p.u_height, f.height);
        Uniform1i(p.u_tiles_x, f.tiles_x);
        Uniform1i(p.u_flags, (o.shadows ? 1 : 0) | (o.sprite_shadows ? 2 : 0) | (o.bump ? 4 : 0) | (o.smoke ? 8 : 0));
        Uniform1f(p.u_ambient, o.ambient);
        Uniform1f(p.u_time, f.time);
        Uniform1i(p.u_half_w, half_w);
        Uniform1i(p.u_half_h, half_h);
    }

    // A texture of `w` x `h` texels, (re)made when its size changes, then filled.
    // @orig none: port lighting (GPU)
    void upload(Unit unit, GLint internal, GLenum format, GLenum type, int w, int h, const void* data) {
        ActiveTexture(kTexture0 + unit);
        BindTexture(kTexture2D, tex[unit]);
        if (tex_w[unit] != w || tex_h[unit] != h) {
            TexImage2D(kTexture2D, 0, internal, w, h, 0, format, type, data);
            tex_w[unit] = w;
            tex_h[unit] = h;
        } else {
            TexSubImage2D(kTexture2D, 0, 0, 0, w, h, format, type, data);
        }
    }

    // Floats, 4 a texel, in rows of kDataWidth texels (at least one row).
    // @orig none: port lighting (GPU)
    void upload_floats(Unit unit, const std::vector<float>& data) {
        const std::size_t texels = std::max<std::size_t>(data.size() / 4, 1);
        const int rows = static_cast<int>((texels + kDataWidth - 1) / kDataWidth);
        // Rows grow by powers of two, so that the texture is seldom remade.
        int alloc = 1;
        while (alloc < rows) alloc *= 2;
        scratch.assign(static_cast<std::size_t>(alloc) * kDataWidth * 4, 0.0f);
        std::copy(data.begin(), data.end(), scratch.begin());
        upload(unit, kRgba32f, kRgba, kFloat, kDataWidth, alloc, scratch.data());
    }

    // @orig none: port lighting (GPU)
    void upload_ints(Unit unit, const std::vector<std::int32_t>& data) {
        const std::size_t texels = std::max<std::size_t>(data.size(), 1);
        const int rows = static_cast<int>((texels + kDataWidth - 1) / kDataWidth);
        int alloc = 1;
        while (alloc < rows) alloc *= 2;
        scratch_int.assign(static_cast<std::size_t>(alloc) * kDataWidth, 0);
        std::copy(data.begin(), data.end(), scratch_int.begin());
        upload(unit, kR32i, kRedInteger, kInt, kDataWidth, alloc, scratch_int.data());
    }

    // The frame in flight, waited for, read back into `ready`. The context current.
    // @orig none: port lighting (GPU, overlapped)
    void finish_flight() {
        if (!fence) return;
        const double freq = double(SDL_GetPerformanceFrequency());
        const std::uint64_t t0 = SDL_GetPerformanceCounter();
        GLenum status = kTimeoutExpired;
        // A second at a time: a lost GPU fails the wait, it does not hang it.
        for (int tries = 0; tries < 5 && status == kTimeoutExpired; ++tries)
            status = ClientWaitSync(fence, kSyncFlushCommandsBit, 1'000'000'000ull);
        DeleteSync(fence);
        fence = nullptr;
        const std::uint64_t t1 = SDL_GetPerformanceCounter();
        ready_ok = false;
        if (status == kAlreadySignaled || status == kConditionSatisfied) {
            BindBuffer(kPixelPackBuffer, pbo);
            const auto bytes = static_cast<GLsizeiptr>(flight_pixels * 4);
            if (const void* p = MapBufferRange(kPixelPackBuffer, 0, bytes, kMapReadBit)) {
                ready.resize(flight_pixels);
                std::memcpy(ready.data(), p, flight_pixels * 4);
                ready_ok = UnmapBuffer(kPixelPackBuffer) != 0;
            }
            BindBuffer(kPixelPackBuffer, 0);
        }
        has_ready = true;
        wait_ms = 1000.0 * double(t1 - t0) / freq;
        map_ms = 1000.0 * double(SDL_GetPerformanceCounter() - t1) / freq;
    }

    void delete_gl_objects() {
        if (fence && DeleteSync) DeleteSync(fence);
        fence = nullptr;
        if (pbo && DeleteBuffers) DeleteBuffers(1, &pbo);
        for (Program& p : programs)
            if (p.id && DeleteProgram) DeleteProgram(p.id);
        if (vertex_shader && DeleteShader) DeleteShader(vertex_shader);
        if (vao && DeleteVertexArrays) DeleteVertexArrays(1, &vao);
        if (fbo && DeleteFramebuffers) DeleteFramebuffers(1, &fbo);
        if (shadow_fbo && DeleteFramebuffers) DeleteFramebuffers(1, &shadow_fbo);
        if (DeleteTextures) {
            DeleteTextures(kUnits, tex);
            if (target) DeleteTextures(1, &target);
        }
    }

    // @orig none: port lighting (GPU)
    void release() {
#ifdef __ANDROID__
        if (egl_display != EGL_NO_DISPLAY && egl_context != EGL_NO_CONTEXT) {
            {
                EglGuard guard;
                if (guard.bind(egl_display, egl_surface, egl_context)) {
                    delete_gl_objects();
                }
            }
            eglDestroyContext(egl_display, egl_context);
            egl_context = EGL_NO_CONTEXT;
        }
        if (egl_display != EGL_NO_DISPLAY && egl_surface != EGL_NO_SURFACE) {
            eglDestroySurface(egl_display, egl_surface);
            egl_surface = EGL_NO_SURFACE;
        }
        if (egl_initialized && egl_display != EGL_NO_DISPLAY) {
            eglTerminate(egl_display);
            egl_initialized = false;
            egl_display = EGL_NO_DISPLAY;
        }
        if (gles_lib) {
            dlclose(gles_lib);
            gles_lib = nullptr;
        }
#else
        if (!context) return;
        SDL_GL_MakeCurrent(window, context);
        delete_gl_objects();
        SDL_GL_DeleteContext(context);
        context = nullptr;
#endif
    }
};

// @orig none: port lighting (GPU)
std::unique_ptr<GlLighting> GlLighting::create(std::string* error) {
    auto impl = std::make_unique<Impl>();
#ifdef __ANDROID__
    impl->es = true;
    impl->egl_display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (impl->egl_display == EGL_NO_DISPLAY || !eglInitialize(impl->egl_display, nullptr, nullptr)) {
        if (error) *error = "eglInitialize failed";
        return nullptr;
    }
    impl->egl_initialized = true;
    const EGLint config_attrs[] = {
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, 0x0040,  // EGL_OPENGL_ES3_BIT
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_NONE
    };
    EGLConfig config = nullptr;
    EGLint num_configs = 0;
    if (!eglChooseConfig(impl->egl_display, config_attrs, &config, 1, &num_configs) || num_configs < 1) {
        if (error) *error = "no OpenGL ES 3.0 EGL pbuffer config";
        impl->release();
        return nullptr;
    }
    const EGLint pbuffer_attrs[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    impl->egl_surface = eglCreatePbufferSurface(impl->egl_display, config, pbuffer_attrs);
    if (impl->egl_surface == EGL_NO_SURFACE) {
        if (error) *error = "eglCreatePbufferSurface failed";
        impl->release();
        return nullptr;
    }
    const EGLint context_attrs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    impl->egl_context = eglCreateContext(impl->egl_display, config, EGL_NO_CONTEXT, context_attrs);
    if (impl->egl_context == EGL_NO_CONTEXT) {
        if (error) *error = "eglCreateContext (ES 3.0) failed";
        impl->release();
        return nullptr;
    }
    std::string description;
    bool ok = false;
    {
        EglGuard guard;
        ok = guard.bind(impl->egl_display, impl->egl_surface, impl->egl_context) && impl->load(error) &&
             impl->build(error);
        if (ok) {
            const GLubyte* version = impl->GetString(kVersion);
            const GLubyte* renderer = impl->GetString(kRenderer);
            description = std::string(version ? reinterpret_cast<const char*>(version) : "?") + " / " +
                          (renderer ? reinterpret_cast<const char*>(renderer) : "?");
        }
    }
    if (!ok) {
        impl->release();
        return nullptr;
    }
    std::unique_ptr<GlLighting> gl(new GlLighting(std::move(impl)));
    gl->description_ = std::move(description);
    return gl;
#else
    if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) {
        if (error) *error = SDL_GetError();
        return nullptr;
    }
    // OpenGL 3.3 core, else OpenGL ES 3.0 (handhelds).
    for (const bool es : {false, true}) {
        SDL_GL_ResetAttributes();
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, es ? SDL_GL_CONTEXT_PROFILE_ES : SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, es ? 0 : 3);
        impl->window = SDL_CreateWindow("crusader lighting", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, 16,
                                        16, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN | SDL_WINDOW_SKIP_TASKBAR);
        if (impl->window) impl->context = SDL_GL_CreateContext(impl->window);
        if (impl->context) {
            impl->es = es;
            break;
        }
        if (impl->window) SDL_DestroyWindow(impl->window);
        impl->window = nullptr;
    }
    SDL_GL_ResetAttributes();
    if (!impl->context) {
        if (error) *error = SDL_GetError();
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        return nullptr;
    }
    SDL_GL_MakeCurrent(impl->window, impl->context);
    if (!impl->load(error) || !impl->build(error)) {
        impl->release();
        SDL_DestroyWindow(impl->window);
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        return nullptr;
    }
    std::unique_ptr<GlLighting> gl(new GlLighting(std::move(impl)));
    const GLubyte* version = gl->impl_->GetString(kVersion);
    const GLubyte* renderer = gl->impl_->GetString(kRenderer);
    gl->description_ = std::string(version ? reinterpret_cast<const char*>(version) : "?") + " / " +
                       (renderer ? reinterpret_cast<const char*>(renderer) : "?");
    return gl;
#endif
}

GlLighting::GlLighting(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

GlLighting::~GlLighting() {
    if (!impl_) return;
    impl_->release();
#ifndef __ANDROID__
    if (impl_->window) SDL_DestroyWindow(impl_->window);
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
#endif
}

// @orig none: port lighting (GPU)
LightingGpu::Times GlLighting::last_times() const { return impl_->times; }

// The context of the lighting made current for a scope (Android: the
// renderer's given back at its end).
#ifdef __ANDROID__
#define CRU_GL_BIND(g)                                                                                             \
    EglGuard guard;                                                                                                \
    if (!guard.bind((g).egl_display, (g).egl_surface, (g).egl_context)) return false
#else
#define CRU_GL_BIND(g)                                                                                             \
    if (SDL_GL_MakeCurrent((g).window, (g).context) != 0) return false
#endif

// @orig none: port lighting (GPU)
bool GlLighting::shade(const LitFrame& f, std::uint32_t* argb) {
    Impl& g = *impl_;
    g.times = {};
    const double freq = double(SDL_GetPerformanceFrequency());
    const auto ms = [freq](std::uint64_t from, std::uint64_t to) { return 1000.0 * double(to - from) / freq; };
    CRU_GL_BIND(g);
    // A frame in flight is read back first (collect gives it).
    g.finish_flight();
    const std::uint64_t t0 = SDL_GetPerformanceCounter();
    if (!draw(f)) return false;
    const std::uint64_t t1 = SDL_GetPerformanceCounter();
#ifndef __ANDROID__
    // Waited for here, so that the reading back that follows is timed alone
    // (it would wait for the shaders anyway).
    g.Finish();
    const std::uint64_t t2 = SDL_GetPerformanceCounter();
#endif
    // Rows come back from the bottom of the framebuffer, which is the top of
    // the picture (the shader takes gl_FragCoord.y as the row).
    g.ReadPixels(0, 0, f.width, f.height, kRgba, kUnsignedByte, argb);
    g.BindFramebuffer(kFramebuffer, 0);
    const std::uint64_t t3 = SDL_GetPerformanceCounter();
#ifdef __ANDROID__
    // Without Finish(), ReadPixels syncs the shaders too: time draw + readback together.
    g.times = {ms(t0, t1), ms(t1, t3), 0.0};
#else
    g.times = {ms(t0, t1), ms(t1, t2), ms(t2, t3)};
#endif
    return g.GetError() == 0;
}

// The frame drawn into the output picture, without waiting for the GPU:
// its upload and draw calls. The context current, the framebuffer bound
// after.
// @orig none: port lighting (GPU)
bool GlLighting::draw(const LitFrame& f) {
    Impl& g = *impl_;
    g.GetError();  // clear
    g.PixelStorei(kUnpackAlignment, 1);
    g.PixelStorei(kPackAlignment, 4);
    // The picture, the items at each pixel, the palette (0x00RRGGBB, read as B, G, R).
    g.upload(Impl::kScreen, kR8ui, kRedInteger, kUnsignedByte, f.width, f.height, f.screen);
    g.upload(Impl::kCode, kR16ui, kRedInteger, kUnsignedShort, f.width, f.height, f.code.data());
    g.upload(Impl::kPalette, kRgba8, kRgba, kUnsignedByte, 256, 1, f.palette.data());
    g.upload_floats(Impl::kItems, f.items);
    g.upload_floats(Impl::kLights, f.lights);
    g.upload_floats(Impl::kBoxes, f.boxes);
    g.upload_ints(Impl::kTiles, f.tiles);
    g.upload_floats(Impl::kPuffs, f.puffs);
    g.ActiveTexture(kTexture0 + Impl::kAtlas);
    g.BindTexture(kTexture2D, g.tex[Impl::kAtlas]);
    for (const LitFrame::Upload& up : f.uploads)
        g.TexSubImage2D(kTexture2D, 0, up.x, up.y, up.w, up.h, kRgba, kUnsignedByte, up.rgba.data());
    // The output picture.
    if (g.target_w != f.width || g.target_h != f.height) {
        g.ActiveTexture(kTexture0 + Impl::kUnits);
        g.BindTexture(kTexture2D, g.target);
        g.TexImage2D(kTexture2D, 0, kRgba8, f.width, f.height, 0, kRgba, kUnsignedByte, nullptr);
        g.TexParameteri(kTexture2D, kTextureMinFilter, kNearest);
        g.TexParameteri(kTexture2D, kTextureMagFilter, kNearest);
        g.BindFramebuffer(kFramebuffer, g.fbo);
        g.FramebufferTexture2D(kFramebuffer, kColorAttachment0, kTexture2D, g.target, 0);
        if (g.CheckFramebufferStatus(kFramebuffer) != kFramebufferComplete) return false;
        g.target_w = f.width;
        g.target_h = f.height;
    }
    const LightingOptions& o = f.options;
    const int half_w = (f.width + 1) / 2, half_h = (f.height + 1) / 2;
    g.BindVertexArray(g.vao);
    // Low quality: first the shadows at half resolution (when both its
    // programs build; else the medium's single pass).
    Impl::Program* picture = nullptr;
    if (o.quality == LightingQuality::kLow && o.shadows) {
        Impl::Program* shadows = g.program(Impl::kLowShadows);
        Impl::Program* with_them = g.program(Impl::kLowPicture);
        if (shadows && with_them) {
            g.ActiveTexture(kTexture0 + Impl::kShadow);
            g.BindTexture(kTexture2D, 0);  // drawn into: not read meanwhile
            if (g.shadow_w != half_w || g.shadow_h != half_h) {
                g.BindTexture(kTexture2D, g.tex[Impl::kShadow]);
                g.TexImage2D(kTexture2D, 0, kRgba32ui, half_w, half_h, 0, kRgbaInteger, kUnsignedInt, nullptr);
                g.BindFramebuffer(kFramebuffer, g.shadow_fbo);
                g.FramebufferTexture2D(kFramebuffer, kColorAttachment0, kTexture2D, g.tex[Impl::kShadow], 0);
                g.BindTexture(kTexture2D, 0);
                const bool complete = g.CheckFramebufferStatus(kFramebuffer) == kFramebufferComplete;
                g.shadow_w = complete ? half_w : 0;
                g.shadow_h = complete ? half_h : 0;
            }
            if (g.shadow_w == half_w && g.shadow_h == half_h) {
                g.BindFramebuffer(kFramebuffer, g.shadow_fbo);
                g.Viewport(0, 0, half_w, half_h);
                g.set_uniforms(*shadows, f, half_w, half_h);
                g.DrawArrays(kTriangles, 0, 3);
                g.BindTexture(kTexture2D, g.tex[Impl::kShadow]);
                picture = with_them;
            }
        }
    } else if (o.quality == LightingQuality::kHigh) {
        picture = g.program(Impl::kHigh);
    }
    if (!picture) picture = g.program(Impl::kMedium);
    if (!picture) return false;
    g.set_uniforms(*picture, f, half_w, half_h);
    g.BindFramebuffer(kFramebuffer, g.fbo);
    g.Viewport(0, 0, f.width, f.height);
    g.DrawArrays(kTriangles, 0, 3);
    return true;
}

// Port addition (overlapped lighting): the frame drawn, its picture read
// back into a pixel buffer behind a fence; the processor goes on. The
// times: handing it over, then waiting for the frame before it and
// reading that back (the GPU's own time is hidden when all goes well).
// @orig none: port lighting (GPU, overlapped)
bool GlLighting::submit(const LitFrame& f) {
    Impl& g = *impl_;
    g.times = {};
    CRU_GL_BIND(g);
    // One frame in flight: the one before is read back first.
    g.wait_ms = g.map_ms = 0;
    g.finish_flight();
    const double freq = double(SDL_GetPerformanceFrequency());
    const std::uint64_t t0 = SDL_GetPerformanceCounter();
    if (!draw(f)) return false;
    const std::size_t pixels = static_cast<std::size_t>(f.width) * f.height;
    if (!g.pbo) g.GenBuffers(1, &g.pbo);
    g.BindBuffer(kPixelPackBuffer, g.pbo);
    if (g.pbo_size < pixels * 4) {
        g.BufferData(kPixelPackBuffer, static_cast<GLsizeiptr>(pixels * 4), nullptr, kStreamRead);
        g.pbo_size = pixels * 4;
    }
    // Rows from the bottom of the framebuffer, the top of the picture (shade).
    g.ReadPixels(0, 0, f.width, f.height, kRgba, kUnsignedByte, nullptr);
    g.BindBuffer(kPixelPackBuffer, 0);
    g.BindFramebuffer(kFramebuffer, 0);
    g.fence = g.FenceSync(kSyncGpuCommandsComplete, 0);
    g.Flush();  // started now, not at the wait
    g.flight_pixels = pixels;
    g.times = {1000.0 * double(SDL_GetPerformanceCounter() - t0) / freq, g.wait_ms, g.map_ms};
    if (g.GetError() != 0 || !g.fence) {
        if (g.fence) g.DeleteSync(g.fence);
        g.fence = nullptr;
        return false;
    }
    return true;
}

// @orig none: port lighting (GPU, overlapped)
bool GlLighting::collect(std::vector<std::uint32_t>& argb) {
    Impl& g = *impl_;
    if (!g.has_ready) {
        if (!g.fence) return false;
        CRU_GL_BIND(g);
        g.finish_flight();
    }
    g.has_ready = false;
    if (!g.ready_ok) return false;
    argb.swap(g.ready);
    return true;
}

}  // namespace crusader