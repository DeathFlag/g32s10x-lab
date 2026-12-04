#include "rt_core.h"
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__riscv_xingenicaie) && (__RISCV_FEATURE_AIE_BITS == 128)
#define RT_HAVE_AIE 1
#include <riscv_aie.h>
#else
#define RT_HAVE_AIE 0
#endif

#if defined(__GNUC__) && !defined(__clang__) && defined(__riscv)
#define RT_HOT __attribute__((optimize("O3")))
#else
#define RT_HOT
#endif

#define RT_TMIN_PRIMARY     1e-4f
#define RT_TMIN_SECONDARY   1e-3f
#define RT_TMAX_SCENE       64.0f
/* Floor fog saturates at 10 + 1/0.035. Leave a small rounding margin. */
#define RT_FULL_FLOOR_FOG   38.58f
#define RT_NORMAL_OFFSET    1.2e-3f
#define RT_SHADOW_END_EPS   2.0e-3f
/* Plane culling uses a lower bound on the original reciprocal result.
 * The relative slack covers the two-step AIE reciprocal and FP rounding. */
#define RT_PLANE_ORDER_MARGIN 0.99975f

/* Fine spacing preserves low-light gradients before final panel quantization. */
#define RT_LUT_SCALE 1024.0f
#define RT_LUT_MAX   4096
static uint8_t s_tonemap_lut[RT_LUT_MAX + 1];
#if RT_HAVE_AIE
static uint8_t s_saver_lut5[RT_LUT_MAX + 1], s_saver_lut6[RT_LUT_MAX + 1];
#endif
/* Two RGB565 phases per word, with each channel already shifted into place. */
typedef struct {
    uint32_t phases01, phases23;
} rt_dither_pair_t;
static rt_dither_pair_t s_dither_red[256], s_dither_green[256], s_dither_blue[256];
static uint8_t s_recover5[125], s_recover6[253];
static uint8_t s_saver_color5[256], s_saver_color6[256];
static uint8_t s_saver_edge5[256], s_saver_edge6[256];
static bool s_lut_ready = false;

/* The SDK builds freestanding, so even basic <math.h> operations otherwise
 * become library calls. These RISC-V F instructions operate on the same
 * rounded single precision values. The host uses its standard library. */
static inline float rt_fp_sqrtf(float x)
{
#if defined(__riscv_flen) && __riscv_flen >= 32
    float y;
    __asm__("fsqrt.s %0, %1" : "=f"(y) : "f"(x));
    return y;
#else
    return sqrtf(x);
#endif
}
static inline float rt_fp_fabsf(float x)
{
    return __builtin_fabsf(x);
}
static inline float rt_fp_fminf(float a, float b)
{
#if defined(__riscv_flen) && __riscv_flen >= 32
    float y;
    __asm__("fmin.s %0, %1, %2" : "=f"(y) : "f"(a), "f"(b));
    return y;
#else
    return fminf(a, b);
#endif
}
static inline float rt_fp_fmaxf(float a, float b)
{
#if defined(__riscv_flen) && __riscv_flen >= 32
    float y;
    __asm__("fmax.s %0, %1, %2" : "=f"(y) : "f"(a), "f"(b));
    return y;
#else
    return fmaxf(a, b);
#endif
}

static inline bool rt_isfinitef(float x)
{
    return (x == x) && (x > -1e30f) && (x < 1e30f);
}

static inline float rt_clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

/* Branchless inline floor-to-int (eliminates 10,000+ newlib floorf() calls per frame) */
static inline int rt_fast_floori(float x)
{
    int i = (int)x;
    return i - (x < (float)i);
}

static inline rt_vec3_t v3(float x, float y, float z)
{
    rt_vec3_t r = {x, y, z};
    return r;
}

static inline rt_vec3_t v3_add(rt_vec3_t a, rt_vec3_t b)
{
    return v3(a.x + b.x, a.y + b.y, a.z + b.z);
}

static inline rt_vec3_t v3_sub(rt_vec3_t a, rt_vec3_t b)
{
    return v3(a.x - b.x, a.y - b.y, a.z - b.z);
}

static inline rt_vec3_t v3_scale(rt_vec3_t a, float s)
{
    return v3(a.x * s, a.y * s, a.z * s);
}

static inline rt_vec3_t v3_madd(rt_vec3_t a, rt_vec3_t b, float s)
{
    return v3(a.x + b.x * s, a.y + b.y * s, a.z + b.z * s);
}

static inline float v3_dot(rt_vec3_t a, rt_vec3_t b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

static inline float rt_rsqrtf(float x)
{
    return 1.0f / rt_fp_sqrtf(x);
}

void rt_core_init(void)
{
    if (s_lut_ready) {
        return;
    }
    for (int i = 0; i <= RT_LUT_MAX; i++) {
        float c = (float)i * (1.0f / RT_LUT_SCALE);
        /* Narkowicz ACES fitted filmic curve */
        float mapped = (c * (2.51f * c + 0.03f)) / (c * (2.43f * c + 0.59f) + 0.14f);
        mapped = rt_clampf(mapped, 0.0f, 1.0f);
        /* Exact sRGB transfer function */
        float srgb = (mapped <= 0.0031308f)
                         ? (12.92f * mapped)
                         : (1.055f * powf(mapped, 1.0f / 2.4f) - 0.055f);
        int q = (int)(srgb * 255.0f + 0.5f);
        if (q < 0) q = 0;
        if (q > 255) q = 255;
        s_tonemap_lut[i] = (uint8_t)q;
    }
    static const unsigned threshold[RT_PANEL_PHASES] = {32, 160, 224, 96};
    for (unsigned v = 0; v < 256U; ++v) {
        uint32_t code5[RT_PANEL_PHASES], code6[RT_PANEL_PHASES];
        for (unsigned k = 0; k < RT_PANEL_PHASES; ++k) {
            code5[k] = (v * 31U + threshold[k]) / 255U;
            code6[k] = (v * 63U + threshold[k]) / 255U;
        }
        uint32_t pair5_lo = code5[0] | (code5[1] << 16);
        uint32_t pair5_hi = code5[2] | (code5[3] << 16);
        uint32_t pair6_lo = code6[0] | (code6[1] << 16);
        uint32_t pair6_hi = code6[2] | (code6[3] << 16);
        s_dither_red[v] = (rt_dither_pair_t){pair5_lo << 11, pair5_hi << 11};
        s_dither_green[v] = (rt_dither_pair_t){pair6_lo << 5, pair6_hi << 5};
        s_dither_blue[v] = (rt_dither_pair_t){pair5_lo, pair5_hi};
    }
    /* Invert the combined four phase codes. The midpoint of the sRGB
     * values producing each sum minimizes the recovered quantization error. */
    uint16_t sum5[125] = {0}, sum6[253] = {0};
    uint8_t n5[125] = {0}, n6[253] = {0};
    for (unsigned v = 0; v < 256; ++v) {
        unsigned a = 0, b = 0;
        for (unsigned k = 0; k < RT_PANEL_PHASES; ++k) {
            a += (v * 31U + threshold[k]) / 255U;
            b += (v * 63U + threshold[k]) / 255U;
        }
        s_saver_color5[v] = (uint8_t)a;
        s_saver_color6[v] = (uint8_t)b;
        sum5[a] += v; ++n5[a];
        sum6[b] += v; ++n6[b];
    }
    for (unsigned i = 0; i < sizeof(s_recover5); ++i) {
        s_recover5[i] = n5[i] ? (unsigned)(sum5[i]+n5[i]/2U)/n5[i] : (255U*i+62U)/124U;
        s_saver_edge5[s_recover5[i]] = (uint8_t)(i >> 2);
    }
    for (unsigned i = 0; i < sizeof(s_recover6); ++i) {
        s_recover6[i] = n6[i] ? (unsigned)(sum6[i]+n6[i]/2U)/n6[i] : (255U*i+126U)/252U;
        s_saver_edge6[s_recover6[i]] = (uint8_t)(i >> 2);
    }
    /* Recover each color at the point of storage. The edge pass can
     * recover its lowest phase from the same color without changing its metric. */
    for (unsigned v = 0; v < 256U; ++v) {
        s_saver_color5[v] = s_recover5[s_saver_color5[v]];
        s_saver_color6[v] = s_recover6[s_saver_color6[v]];
    }
#if RT_HAVE_AIE
    for (unsigned i = 0; i <= RT_LUT_MAX; ++i) {
        s_saver_lut5[i] = s_saver_color5[s_tonemap_lut[i]];
        s_saver_lut6[i] = s_saver_color6[s_tonemap_lut[i]];
    }
#endif
    s_lut_ready = true;
}

bool rt_core_has_aie(void)
{
    return RT_HAVE_AIE != 0;
}

/* Fast deterministic hash (PCG/Murmur3 mix) */
static inline uint32_t rt_hash32(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}

static inline float rt_u32_to_unit_f(uint32_t h)
{
    return (float)(h >> 8) * (1.0f / 16777216.0f);
}

static const uint8_t strata_order[16] = {
    0, 10, 5, 15,  2, 8, 7, 13,  1, 11, 4, 14,  3, 9, 6, 12
};

/* Correlated Multi-Jittered (CMJ) 8x8 permutations (64 disjoint 1D bins on both axes) */
static const uint8_t s_cmj_perm_x[8] = {0, 5, 2, 7, 4, 1, 6, 3};
static const uint8_t s_cmj_perm_z[8] = {3, 6, 1, 4, 7, 2, 5, 0};

/* Precomputed 16x16 toroidal Void-and-Cluster Blue Noise masks (2 decorrelated channels) */
static const uint8_t s_blue_noise_x[256] = {
     39,  12, 237, 107,  73, 158, 115, 217, 178, 245, 109,  32,  84, 102,  54, 136,
    195, 174,  86, 135, 202, 230, 144,  21,  80,   1, 161, 185, 228,   8, 153, 221,
     20,  66, 215,  50,   4,  37,  61, 103, 131, 205,  67,  42, 140, 200,  74, 114,
     94, 160, 243, 119, 186, 172, 248, 193, 222, 149, 251,  91, 175, 123,  29, 253,
     46, 130,  15, 151,  97,  71, 122,   9,  52,  35, 118,  14, 213,  56, 232, 168,
    206,  78, 227,  33, 199, 235,  88, 159, 182,  77, 101, 236, 155,  24, 105, 187,
      3, 111, 179,  58, 141,  23,  44, 208, 241, 139, 171, 194,  69, 134,  85, 146,
     63, 249, 214, 100, 169, 220, 128, 108,  17,  59, 226,   5,  48, 218, 242,  36,
    124, 157,  41,  16,  79, 255,  64, 188, 154,  31, 121,  93, 183, 112, 165, 197,
    231,  89, 137, 191, 116, 162,   0,  92, 216,  82, 201, 250, 147,  19,  75,  10,
    177,  26, 239, 204,  53, 233, 145,  40, 246, 133, 164,  65,  38, 225, 210,  99,
     47, 110,  70,  11, 173,  30, 106, 196, 176,  51,   7, 104, 180, 129,  55, 142,
    192, 219, 152, 132,  83, 224, 125,  72,  18, 117, 209, 238,  27,  87, 254, 163,
     81,  34, 247, 181,  98, 211,  60, 240, 150, 223,  76, 190, 156, 113, 203,   2,
    229,  62, 120,  49,   6, 189, 138,  25, 167,  95,  13, 143,  45,  68,  22, 126,
     96, 148, 207, 166,  28, 252,  90,  43, 198,  57, 127, 234, 212, 170, 244, 184,
};

static const uint8_t s_blue_noise_z[256] = {
     86,  17,  62, 112,  90, 172, 137, 187,  94, 162,  48,  64, 189, 168, 231, 104,
    140, 218, 192, 238,  23, 206, 255,  55, 221,  26, 138, 209,  18, 129,  30, 182,
    251,   6, 123,  50, 159,  70,  31, 126,  79, 178,  99, 248, 148,  77, 201,  45,
     67, 152,  80, 177,  97, 225, 107, 155, 203, 236,  11, 110,  53, 220,  95, 115,
    171, 208,  35, 246,  14, 141, 194,   8,  42,  66, 166, 197,  37, 158, 239,  21,
    223, 103, 130, 190,  46, 214,  83, 244, 118, 145,  87, 224, 122,   3, 186, 139,
     29,  54, 164, 233, 116,  63, 173,  27, 184, 232,  22, 135,  73, 175,  61,  85,
    198,  12,  92,  72,   1, 133, 161,  96,  58, 211, 101,  49, 252, 213, 108, 242,
    119, 181, 254, 150, 202, 222,  38, 250, 128,   5, 193, 169, 146,  15,  39, 154,
    228, 136,  41, 105,  24, 185, 109,  76, 199, 156,  69,  33,  93, 125, 205,  78,
      4,  65, 207, 170,  84, 240,  52, 147,  19, 217, 114, 230, 243, 188,  51, 167,
     91,  28, 237,  57, 127,   9, 179, 227,  88,  44, 134, 180,  60,  10, 106, 219,
    144, 191, 117, 157, 216, 142,  32, 121, 165, 247, 100,  25,  81, 160, 132, 235,
    176,  75,  98,  13, 249,  68, 102, 195,  59,   7, 204, 143, 215, 196,  43,  20,
    245,  34, 200,  47, 183,  82, 212, 234, 151,  74, 174,  36, 111, 253,  71, 120,
    210, 163, 131, 229, 149,   2,  40, 113,  16, 241, 124, 226,  89,   0, 153,  56,
};

#define RT_SHADOW_SUBSAMPLES 4U

/* Map (sample_idx 0..15, sub 0..3) to a unique cell in the 8x8 CMJ grid:
 * - Over 16spp x 4 sub-samples, all 64 2D cells and all 64 1D X/Z bins are hit once.
 * - For sub=0 alone over 16spp, parity flips ensure zero-bias full-light coverage.
 * - Even at 1spp (sample_idx=0), sub=0..3 spans all 4 quadrants of the emitter. */
static inline void rt_light_sub_base(uint32_t sample_idx, uint32_t sub,
                                     uint32_t *bin_x, uint32_t *bin_z)
{
    const uint32_t idx = strata_order[sample_idx & 15U];
    const uint32_t sx4 = idx & 3U;
    const uint32_t sz4 = (idx >> 2) & 3U;
    const uint32_t qx = (sub ^ sz4) & 1U;
    const uint32_t qz = ((sub >> 1) ^ sx4) & 1U;
    const uint32_t sx8 = (qx << 2) | sx4;
    const uint32_t sz8 = (qz << 2) | sz4;
    *bin_x = sx8 * 8U + s_cmj_perm_x[sz8];
    *bin_z = sz8 * 8U + s_cmj_perm_z[sx8];
}

static inline void rt_sample_light_sub(int px, int py, uint32_t sample_idx, uint32_t sub,
                                       float half_size, float *ox, float *oz)
{
    uint32_t bin_x, bin_z;
    rt_light_sub_base(sample_idx, sub, &bin_x, &bin_z);
    const uint32_t bn_idx = (((uint32_t)py & 15U) << 4) | ((uint32_t)px & 15U);
    const float bx = ((float)s_blue_noise_x[bn_idx] + 0.5f) * (1.0f / 256.0f);
    const float bz = ((float)s_blue_noise_z[bn_idx] + 0.5f) * (1.0f / 256.0f);
    const float u = ((float)bin_x + bx) * (1.0f / 64.0f);
    const float v = ((float)bin_z + bz) * (1.0f / 64.0f);
    *ox = (u * 2.0f - 1.0f) * half_size;
    *oz = (v * 2.0f - 1.0f) * half_size;
}

void rt_sample_light_offset(uint32_t seed, int px, int py, uint32_t sample_idx,
                            float half_size, float *ox, float *oz)
{
    (void)seed;
    rt_sample_light_sub(px, py, sample_idx, 0U, half_size, ox, oz);
}

void rt_sample_pixel_offset(uint32_t seed, int px, int py, uint32_t sample_idx,
                            bool jitter, float *ox, float *oy)
{
    if (!jitter || sample_idx == 0U) {
        *ox = 0.5f;
        *oy = 0.5f;
        return;
    }
    uint32_t h1 = rt_hash32(seed ^ ((uint32_t)px * 0x27d4eb2dU) ^
                            ((uint32_t)py * 0x165667b1U) ^ (sample_idx * 0x85ebca6bU));
    uint32_t h2 = rt_hash32(h1 ^ 0x94d049bbU);
    *ox = rt_u32_to_unit_f(h1);
    *oy = rt_u32_to_unit_f(h2);
}

/* ---------- Geometry Primitives ---------- */

bool rt_intersect_sphere(rt_vec3_t orig, rt_vec3_t dir,
                         rt_vec3_t center, float r2,
                         float tmin, float tmax, float *t_out)
{
    if (!rt_isfinitef(orig.x) || !rt_isfinitef(orig.y) || !rt_isfinitef(orig.z) ||
        !rt_isfinitef(dir.x) || !rt_isfinitef(dir.y) || !rt_isfinitef(dir.z) ||
        !(r2 > 0.0f)) {
        return false;
    }
    float a = v3_dot(dir, dir);
    if (!(a > 1e-12f)) {
        return false;
    }
    rt_vec3_t oc = v3_sub(orig, center);
    float b = v3_dot(oc, dir);
    float c = v3_dot(oc, oc) - r2;
    float disc = b * b - a * c;
    if (disc < 0.0f) {
        return false;
    }
    float sqrt_d = rt_fp_sqrtf(disc);
    float inv_a = (rt_fp_fabsf(a - 1.0f) < 1e-4f) ? 1.0f : (1.0f / a);
    float t0 = (-b - sqrt_d) * inv_a;
    if (t0 > tmin && t0 < tmax) {
        *t_out = t0;
        return true;
    }
    float t1 = (-b + sqrt_d) * inv_a;
    if (t1 > tmin && t1 < tmax) {
        *t_out = t1;
        return true;
    }
    return false;
}

bool rt_intersect_plane_y(rt_vec3_t orig, rt_vec3_t dir,
                          float plane_y, float tmin, float tmax, float *t_out)
{
    if (!rt_isfinitef(orig.y) || !rt_isfinitef(dir.y)) {
        return false;
    }
    if (rt_fp_fabsf(dir.y) < 1e-6f) {
        return false;
    }
    float t = (plane_y - orig.y) / dir.y;
    if (t > tmin && t < tmax) {
        *t_out = t;
        return true;
    }
    return false;
}

bool rt_intersect_light_quad(rt_vec3_t orig, rt_vec3_t dir,
                             rt_vec3_t center, float half_size,
                             float tmin, float tmax, float *t_out)
{
    if (!(dir.y > 1e-6f) || !rt_isfinitef(orig.y)) {
        return false;
    }
    float t = (center.y - orig.y) / dir.y;
    if (t <= tmin || t >= tmax) {
        return false;
    }
    float hx = orig.x + dir.x * t - center.x;
    float hz = orig.z + dir.z * t - center.z;
    if (rt_fp_fabsf(hx) <= half_size && rt_fp_fabsf(hz) <= half_size) {
        *t_out = t;
        return true;
    }
    return false;
}

static inline bool sphere_root(float b, float disc, float tmin, float tmax, float *t_out)
{
    float sqrt_d = rt_fp_sqrtf(disc);
    float t0 = -b - sqrt_d;
    if (t0 > tmin && t0 < tmax) {
        *t_out = t0;
        return true;
    }
    float t1 = -b + sqrt_d;
    if (t1 > tmin && t1 < tmax) {
        *t_out = t1;
        return true;
    }
    return false;
}

static inline bool intersect_sphere_cam(rt_vec3_t oc, float c, rt_vec3_t dir,
                                        float tmin, float tmax, float *t_out)
{
    float b = v3_dot(oc, dir);
    if (c > 0.0f && b > 0.0f) {
        return false;
    }
    float disc = b * b - c;
    if (disc < 0.0f) return false;
    return sphere_root(b,disc,tmin,tmax,t_out);
}

static inline bool intersect_sphere_unit(rt_vec3_t orig, rt_vec3_t dir,
                                         rt_vec3_t center, float r2,
                                         float tmin, float tmax, float *t_out)
{
    rt_vec3_t oc = v3_sub(orig, center);
    return intersect_sphere_cam(oc,v3_dot(oc,oc)-r2,dir,tmin,tmax,t_out);
}

#if RT_HAVE_AIE
static int intersect_reflection_spheres_aie(const rt_prepared_scene_t *s,
                                           rt_vec3_t orig, rt_vec3_t dir,
                                           float tmin, float *best_t);
#endif

static inline int intersect_scene_spheres(const rt_prepared_scene_t *s,
                                          rt_vec3_t orig, rt_vec3_t dir,
                                          float tmin, float *best_t)
{
    int best = -1;
    for (int i = 0; i < s->sphere_end; ++i) {
        if (!s->sp_enabled[i]) continue;
        if (intersect_sphere_unit(orig,dir,s->sp_center[i],s->sp_r2[i],tmin,*best_t,best_t))
            best = i;
    }
    return best;
}

static RT_HOT bool intersect_scene(const rt_prepared_scene_t *s, rt_vec3_t orig, rt_vec3_t dir,
                                   float tmin, float tmax, bool include_light,
                                   bool reflected, rt_hit_t *hit)
{
    float best_t = tmax;
    int best_sp;
#if RT_HAVE_AIE
    if (reflected && s->saver_reflect_aie && s->refine_visibility_ready && s->sphere_end > 4)
        best_sp = intersect_reflection_spheres_aie(s,orig,dir,tmin,&best_t);
    else
        best_sp = intersect_scene_spheres(s,orig,dir,tmin,&best_t);
#else
    (void)reflected;
    best_sp = intersect_scene_spheres(s,orig,dir,tmin,&best_t);
#endif
    rt_hit_kind_t kind = best_sp >= 0 ? RT_HIT_SPHERE : RT_HIT_NONE;

    if (s->floor_enabled && rt_fp_fabsf(dir.y) > 1e-6f) {
        float t = (s->floor_y - orig.y) / dir.y;
        if (t > tmin && t < best_t) {
            best_t = t;
            kind = RT_HIT_FLOOR;
            best_sp = -1;
        }
    }

    if (include_light && s->light_visible && dir.y > 1e-6f) {
        float t;
        if (rt_intersect_light_quad(orig, dir, s->light_center, s->light_half_size,
                                    tmin, best_t, &t)) {
            best_t = t;
            kind = RT_HIT_LIGHT;
            best_sp = -1;
        }
    }

    if (kind == RT_HIT_NONE) {
        hit->kind = RT_HIT_NONE;
        return false;
    }

    hit->t = best_t;
    hit->pos = v3_madd(orig, dir, best_t);
    hit->kind = kind;
    hit->sphere_idx = best_sp;

    if (kind == RT_HIT_SPHERE) {
        rt_vec3_t n = v3_scale(v3_sub(hit->pos, s->sp_center[best_sp]), s->sp_inv_r[best_sp]);
        if (v3_dot(n, dir) > 0.0f) {
            n = v3(-n.x, -n.y, -n.z);
        }
        hit->normal = n;
    } else if (kind == RT_HIT_FLOOR) {
        hit->normal = (dir.y <= 0.0f) ? v3(0.0f, 1.0f, 0.0f) : v3(0.0f, -1.0f, 0.0f);
    } else {
        hit->normal = v3(0.0f, -1.0f, 0.0f);
    }
    return true;
}

RT_HOT bool rt_intersect_closest(const rt_prepared_scene_t *s,
                                 rt_vec3_t orig, rt_vec3_t dir,
                                 float tmin, float tmax,
                                 bool include_light, rt_hit_t *hit)
{
    return intersect_scene(s,orig,dir,tmin,tmax,include_light,false,hit);
}

RT_HOT bool rt_occluded_any(const rt_prepared_scene_t *s,
                            rt_vec3_t orig, rt_vec3_t dir,
                            float tmin, float tmax)
{
    if (!s->shadows_enabled) {
        return false;
    }
    for (int i = 0; i < s->sphere_end; i++) {
        if (!s->sp_enabled[i]) {
            continue;
        }
        rt_vec3_t oc = v3_sub(orig, s->sp_center[i]);
        float b = v3_dot(oc, dir);
        float c = v3_dot(oc, oc) - s->sp_r2[i];
        if (c > 0.0f && b > 0.0f) {
            continue;
        }
        float disc = b * b - c;
        if (disc < 0.0f) {
            continue;
        }
        float sqrt_d = rt_fp_sqrtf(disc);
        float t0 = -b - sqrt_d;
        if (t0 > tmin && t0 < tmax) {
            return true;
        }
        float t1 = -b + sqrt_d;
        if (t1 > tmin && t1 < tmax) {
            return true;
        }
    }
    if (s->floor_enabled && rt_fp_fabsf(dir.y) > 1e-6f) {
        float tf = (s->floor_y - orig.y) / dir.y;
        if (tf > tmin && tf < tmax) {
            return true;
        }
    }
    return false;
}

/* ---------- Shading & Background ---------- */

/* A long softbox in the environment, parameterized on a vertical wall
 * at unit direction.z. Only the front hemisphere sees its luminous side. */
static inline float studio_strip(const rt_prepared_scene_t *s, rt_vec3_t dir)
{
    if (!s->studio || dir.z <= 0.02f) return 0.0f;
    float u = dir.x - (-0.92f + 0.32f * s->light_center.x) * dir.z;
    float v = dir.y - (0.64f + 0.12f * s->light_center.z) * dir.z;
    float side = (0.23f + 0.10f * s->light_half_size) * dir.z - rt_fp_fabsf(u);
    float cap = 0.88f * dir.z - rt_fp_fabsf(v);
    return rt_clampf(rt_fp_fminf(side, cap) * 55.0f, 0.0f, 1.0f);
}

static inline rt_vec3_t eval_background(const rt_prepared_scene_t *s, rt_vec3_t dir)
{
    float t = rt_clampf(dir.y * 0.75f + 0.25f, 0.0f, 1.0f);
    float strip = studio_strip(s, dir);
    return v3(s->bg_horizon.x + s->bg_delta.x * t + 1.5f * strip,
              s->bg_horizon.y + s->bg_delta.y * t + 1.70f * strip,
              s->bg_horizon.z + s->bg_delta.z * t + 1.85f * strip);
}

/* Integrate a unit checker over the projected footprint. The triangular
 * primitive is the integral of the alternating +1/-1 square wave. */
static inline float checker_integral(float u)
{
    float phase = u - 2.0f * (float)rt_fast_floori(0.5f * u);
    return 1.0f - rt_fp_fabsf(phase - 1.0f);
}

static inline float checker_axis(float u, float width)
{
    if (width < 0.002f) return (rt_fast_floori(u) & 1) ? -1.0f : 1.0f;
    if (width >= 8.0f) return 0.0f;
    float h = 0.5f * width;
    return (checker_integral(u + h) - checker_integral(u - h)) / width;
}

/* Brushed housing and recessed slot, anchored to the same location as
 * the air pulse. Soft edges avoid a hard subpixel line as the camera orbits. */
static inline rt_vec3_t air_rail_albedo(rt_vec3_t base, float x, float z)
{
    float ends = RT_SAVER_JET_HALF_Z-fabsf(z);
    float edge = rt_fp_fminf(ends,rt_fp_fminf(x-RT_SAVER_JET_X_MIN,RT_SAVER_JET_X_MAX-x));
    if (edge <= 0.0f) return base;
    float blend = rt_clampf(32.0f*edge,0.0f,1.0f);
    float opening = rt_fp_fminf(ends-0.08f,
        rt_fp_fminf(x-(RT_SAVER_JET_X_MIN+0.09f),(RT_SAVER_JET_X_MAX-0.12f)-x));
    float metal = 0.22f-0.182f*rt_clampf(32.0f*opening,0.0f,1.0f);
    return v3_madd(base,v3_sub(v3(metal*0.79f,metal*0.90f,metal),base),blend);
}

static inline rt_vec3_t eval_floor_albedo(const rt_prepared_scene_t *s, rt_vec3_t pos,
                                           rt_vec3_t dir, float distance)
{
    float scale = s->floor_inv_tile;
    float step = distance * s->pixel_angle * scale;
    float projected = step / rt_fp_fmaxf(rt_fp_fabsf(dir.y), 0.01f);
    float cx = checker_axis(pos.x * scale, step + rt_fp_fabsf(dir.x) * projected);
    float cz = checker_axis(pos.z * scale, step + rt_fp_fabsf(dir.z) * projected);
    float mix = 0.5f + 0.5f * cx * cz;
    rt_vec3_t base = v3_madd(s->floor_dark, v3_sub(s->floor_light, s->floor_dark), mix);
    return s->saver_ramp ? air_rail_albedo(base,pos.x,pos.z) : base;
}

/* Sphere masks use at most eight bits. This avoids a libgcc bit-scan
 * call in each shadow and reflection candidate loop on RV32 without Zbb. */
static inline int first_sphere_in_mask(unsigned mask)
{
    _Static_assert(RT_MAX_SPHERES <= 8, "sphere mask must fit the lookup");
#define RT_FIRST_LOW_BIT_BLOCK(bit) bit, 0, 1, 0, 2, 0, 1, 0, 3, 0, 1, 0, 2, 0, 1, 0
    static const uint8_t first[256] = {
        RT_FIRST_LOW_BIT_BLOCK(0), RT_FIRST_LOW_BIT_BLOCK(4), RT_FIRST_LOW_BIT_BLOCK(5), RT_FIRST_LOW_BIT_BLOCK(4),
        RT_FIRST_LOW_BIT_BLOCK(6), RT_FIRST_LOW_BIT_BLOCK(4), RT_FIRST_LOW_BIT_BLOCK(5), RT_FIRST_LOW_BIT_BLOCK(4),
        RT_FIRST_LOW_BIT_BLOCK(7), RT_FIRST_LOW_BIT_BLOCK(4), RT_FIRST_LOW_BIT_BLOCK(5), RT_FIRST_LOW_BIT_BLOCK(4),
        RT_FIRST_LOW_BIT_BLOCK(6), RT_FIRST_LOW_BIT_BLOCK(4), RT_FIRST_LOW_BIT_BLOCK(5), RT_FIRST_LOW_BIT_BLOCK(4)
    };
#undef RT_FIRST_LOW_BIT_BLOCK
    return first[mask];
}

static inline int floor_shadow_bin(const rt_shadow_axis_t *axis, float point)
{
    const float bin = (point-axis->lo)*axis->scale;
    return bin >= RT_SAVER_SHADOW_BINS ? RT_SAVER_SHADOW_BINS-1 : (int)bin;
}

static inline unsigned saver_floor_casters(const rt_prepared_scene_t *s, float x, float z)
{
    const rt_shadow_axis_t *xs = &s->saver_shadow_x, *zs = &s->saver_shadow_z;
    if (x >= xs->lo && x <= xs->hi && z >= zs->lo && z <= zs->hi)
        return s->saver_shadow_unbounded |
               (xs->casters[floor_shadow_bin(xs,x)] & zs->casters[floor_shadow_bin(zs,z)]);
    return s->saver_shadow_unbounded;
}

static inline float motion_visibility_hs(const rt_prepared_scene_t *s, rt_vec3_t origin,
                                         rt_vec3_t light_dir, float inv_dist, float half_size, int omit)
{
    float visible = 1.0f;
    unsigned mask = s->enabled_mask;
    const bool saver_bounds = s->saver_fast && s->refine_visibility_ready;
    if (omit >= 0) {
        mask = saver_bounds ? s->saver_shadow_mask[omit] : mask & ~(1U << omit);
    } else if (saver_bounds && s->saver_shadow_x.scale > 0.0f) {
        mask = saver_floor_casters(s,origin.x,origin.z);
    }
    for (; mask; mask &= mask-1U) {
        int i = first_sphere_in_mask(mask);
        if (omit < 0 && saver_bounds && s->refine_sh_world[i] &&
            (origin.x < s->refine_sh_x0[i] || origin.x > s->refine_sh_x1[i] ||
             origin.z < s->refine_sh_z0[i] || origin.z > s->refine_sh_z1[i])) continue;
        rt_vec3_t oc = v3_sub(s->sp_center[i], origin);
        float along = v3_dot(oc, light_dir);
        float fraction = along * inv_dist;
        if (fraction <= 0.0f || fraction >= 1.0f) continue;
        float edge = v3_dot(oc, oc) - along * along - s->sp_r2[i];
        float band = 2.0f * s->sp_r[i] * half_size * fraction;
        if (edge >= band) continue;
        if (edge <= -band) return 0.0f;
        float u = 0.5f + 0.5f * edge / band;
        visible = rt_fp_fminf(visible, u * u * (3.0f - 2.0f * u));
    }
    return visible;
}

static inline float motion_visibility(const rt_prepared_scene_t *s, rt_vec3_t origin,
                                      rt_vec3_t light_dir, float inv_dist)
{
    return motion_visibility_hs(s, origin, light_dir, inv_dist, s->light_half_size, -1);
}

/* Only diffuse irradiance is cached. Floor geometry, checker coverage,
 * fog and mirror rays remain view-dependent and are evaluated per pixel. */
static inline float floor_irradiance(const rt_prepared_scene_t *s, float x, float z,
                                     bool test_shadows)
{
    if (s->light_center.y <= s->floor_y) return 0.0f;
    rt_vec3_t p = v3(x, s->floor_y, z);
    rt_vec3_t d = v3_sub(s->light_center, p);
    float d2 = v3_dot(d,d);
    float visible = 1.0f;
    if (test_shadows) {
        float inv = rt_rsqrtf(d2);
        p.y += RT_NORMAL_OFFSET;
        visible = motion_visibility(s, p, v3_scale(d,inv), inv);
    }
    return visible * d.y*d.y / (d2*(d2+0.35f));
}

/* Bound all possible penumbra hits by projecting the tangent cone of each
 * sphere expanded to cover the maximum soft-edge term. A light inside this
 * conservative volume keeps the ordinary per-ray shadow test. */
static bool compute_floor_shadow_bounds(const rt_prepared_scene_t *s,
                                        float *out_x0, float *out_x1,
                                        float *out_z0, float *out_z1)
{
    *out_x0 = 0.0f;
    *out_x1 = 0.0f;
    *out_z0 = 0.0f;
    *out_z1 = 0.0f;
    if (!s->shadows_enabled) return false;

    float xmin = 1e10f, xmax = -1e10f, zmin = 1e10f, zmax = -1e10f;
    const float height = s->light_center.y - s->floor_y;
    if (height <= 0.0f) return false;
    for (int i = 0; i < s->sphere_end; ++i) {
        if (!s->sp_enabled[i]) continue;
        /* The diffuse shadow origin is lifted by RT_NORMAL_OFFSET while its
         * direction is computed at floor_y. Shift the sphere for projection. */
        float depth = s->light_center.y - (s->sp_center[i].y - RT_NORMAL_OFFSET);
        float radius2 = s->sp_r2[i] + 2.0f * s->sp_r[i]*s->light_half_size + 0.003f;
        float radius = rt_fp_sqrtf(radius2);
        if (!(depth > radius + 0.003f)) return false;
        float denominator = depth*depth - radius2;
        float x = s->sp_center[i].x - s->light_center.x;
        float z = s->sp_center[i].z - s->light_center.z;
        float tx = radius*rt_fp_sqrtf(x*x + denominator);
        float tz = radius*rt_fp_sqrtf(z*z + denominator);
        float scale = height / denominator;
        xmin = rt_fp_fminf(xmin,s->light_center.x + scale*(x*depth - tx));
        xmax = rt_fp_fmaxf(xmax,s->light_center.x + scale*(x*depth + tx));
        zmin = rt_fp_fminf(zmin,s->light_center.z + scale*(z*depth - tz));
        zmax = rt_fp_fmaxf(zmax,s->light_center.z + scale*(z*depth + tz));
    }
    *out_x0 = xmin - 0.125f;
    *out_x1 = xmax + 0.125f;
    *out_z0 = zmin - 0.125f;
    *out_z1 = zmax + 0.125f;
    return true;
}

static void floor_shadow_bounds(const rt_prepared_scene_t *s, rt_floor_cache_t *cache)
{
    cache->shadow_bounds = compute_floor_shadow_bounds(
        s, &cache->shadow_x0, &cache->shadow_x1, &cache->shadow_z0, &cache->shadow_z1);
}

/* The projection of a fixed caster point is affine in the sampled light
 * coordinate. Test both emitter edges to enclose every point on the square. */
static void shadow_axis_bounds(float center, float emitter, float half, float height,
                               float depth, float radius, float denominator,
                               float *lo, float *hi)
{
    float scale = height / denominator;
    for (int edge = 0; edge < 2; ++edge) {
        float source = emitter + (edge ? half : -half);
        float delta = center - source;
        float span = radius * rt_fp_sqrtf(delta * delta + denominator);
        *lo = rt_fp_fminf(*lo, source + scale * (delta * depth - span));
        *hi = rt_fp_fmaxf(*hi, source + scale * (delta * depth + span));
    }
}

static rt_screen_rect_t refine_floor_shadow(rt_prepared_scene_t *s, int sphere)
{
    rt_screen_rect_t full = {0, s->width, 0, s->height};
    s->refine_sh_world[sphere] = false;
    rt_vec3_t center = s->sp_center[sphere];
    float height = s->light_center.y - s->floor_y;
    /* Shift the caster because the ray origin is lifted while its direction
     * is evaluated on the bare floor. */
    float depth = s->light_center.y - (center.y - RT_NORMAL_OFFSET);
    float reach = RT_TMAX_SCENE * 1.001f + 0.01f +
        rt_fp_sqrtf(v3_dot(s->sp_cam_oc[sphere], s->sp_cam_oc[sphere]));
    /* Allow for rounding in the AIE normalized ray and quadratic. The
     * distance term bounds cancellation error at the farthest floor hit. */
    float pad = 0.00003f * (reach * reach + 1.0f);
    if (s->motion) pad += 2.0f * s->sp_r[sphere] * s->light_half_size;
    float radius = rt_fp_sqrtf(s->sp_r2[sphere] + pad);
    if (!(height > 0.0f && depth > radius + 0.01f && s->light_half_size >= 0.0f)) return full;

    float denominator = depth * depth - radius * radius;
    float min_x = 1e10f, max_x = -1e10f;
    float min_z = 1e10f, max_z = -1e10f;
    /* A saver shadow tests the emitter center. The penumbra expansion is
     * already in radius, so only settled sampling needs the emitter corners. */
    float emitter_half = s->saver_fast && s->motion ? 0.0f : s->light_half_size;
    shadow_axis_bounds(center.x, s->light_center.x, emitter_half, height,
                       depth, radius, denominator, &min_x, &max_x);
    shadow_axis_bounds(center.z, s->light_center.z, emitter_half, height,
                       depth, radius, denominator, &min_z, &max_z);
    if (!(max_x >= min_x && max_z >= min_z)) return full;
    s->refine_sh_x0[sphere] = min_x - 0.125f;
    s->refine_sh_x1[sphere] = max_x + 0.125f;
    s->refine_sh_z0[sphere] = min_z - 0.125f;
    s->refine_sh_z1[sphere] = max_z + 0.125f;
    s->refine_sh_world[sphere] = true;

    float dx = v3_dot(s->ray_du, s->cam_right);
    float dy = -v3_dot(s->ray_dv, s->cam_up);
    if (!(dx > 0.0f && dy > 0.0f)) return full;
    /* Allow for the approximate plane reciprocal before projecting the
     * rectangle, then leave a screen-space margin for jitter and rounding. */
    float lo_x = (float)s->width, hi_x = 0.0f, lo_y = (float)s->height, hi_y = 0.0f;
    for (int corner = 0; corner < 4; ++corner) {
        rt_vec3_t floor = v3((corner & 1) ? max_x + 0.125f : min_x - 0.125f,
                            s->floor_y,
                            (corner & 2) ? max_z + 0.125f : min_z - 0.125f);
        rt_vec3_t rel = v3_sub(floor, s->cam_pos);
        float forward = v3_dot(rel, s->cam_fwd);
        if (!(forward > 0.01f)) return full;
        float x = 0.5f * s->width + v3_dot(rel, s->cam_right) / (forward * dx);
        float y = 0.5f * s->height - v3_dot(rel, s->cam_up) / (forward * dy);
        if (!rt_isfinitef(x) || !rt_isfinitef(y)) return full;
        lo_x = rt_fp_fminf(lo_x, x);
        hi_x = rt_fp_fmaxf(hi_x, x);
        lo_y = rt_fp_fminf(lo_y, y);
        hi_y = rt_fp_fmaxf(hi_y, y);
    }
    return (rt_screen_rect_t){
        (int)rt_clampf(lo_x - 2.0f, 0.0f, (float)s->width),
        (int)rt_clampf(hi_x + 3.0f, 0.0f, (float)s->width),
        (int)rt_clampf(lo_y - 2.0f, 0.0f, (float)s->height),
        (int)rt_clampf(hi_y + 3.0f, 0.0f, (float)s->height)
    };
}

/* A soft-shadow ray from a sphere differs from the center-to-emitter
 * segment by at most the receiver radius plus its origin offset. Expand the
 * caster by the maximum penumbra term before rejecting disjoint pairs. */
static void prepare_saver_shadow_masks(rt_prepared_scene_t *s)
{
    for (unsigned receivers = s->enabled_mask; receivers; receivers &= receivers-1U) {
        int receiver = first_sphere_in_mask(receivers);
        s->saver_shadow_band[receiver] = 2.0f * s->sp_r[receiver] * s->light_half_size;
        float y = s->sp_center[receiver].y - (s->floor_y + RT_NORMAL_OFFSET);
        s->saver_floor_to_caster_y[receiver] = y;
        s->saver_floor_to_caster_y2[receiver] = y*y;
        unsigned mask = s->enabled_mask & ~(1U << receiver);
        rt_vec3_t segment = v3_sub(s->sp_center[receiver],s->light_center);
        float length2 = v3_dot(segment,segment);
        s->saver_shadow_mask[receiver] = mask;
        if (length2 <= 1.0e-6f) continue;
        for (; mask; mask &= mask-1U) {
            int caster = first_sphere_in_mask(mask);
            rt_vec3_t delta = v3_sub(s->sp_center[caster],s->light_center);
            float t = rt_clampf(v3_dot(delta,segment)/length2,0.0f,1.0f);
            rt_vec3_t away = v3_sub(delta,v3_scale(segment,t));
            float soft_radius = rt_fp_sqrtf(s->sp_r2[caster] +
                2.0f*s->sp_r[caster]*rt_fp_fmaxf(0.0f,s->light_half_size));
            float reach = s->sp_r[receiver] + soft_radius + RT_NORMAL_OFFSET + 0.025f;
            if (v3_dot(away,away) > reach*reach)
                s->saver_shadow_mask[receiver] &= ~(1U << caster);
        }
    }
}

/* An axis bin contains a caster if any point in it can lie in that caster's
 * rectangle. Use the same mapping at preparation and lookup, including both
 * endpoint bins. The lighting loop still checks the exact rectangle. */
static void prepare_shadow_axis(rt_shadow_axis_t *axis, const float *minimum,
                                const float *maximum, unsigned mask)
{
    axis->scale = 0.0f;
    if (!mask) return;
    const int first = first_sphere_in_mask(mask);
    axis->lo = minimum[first];
    axis->hi = maximum[first];
    for (unsigned bits = mask & (mask-1U); bits; bits &= bits-1U) {
        const int i = first_sphere_in_mask(bits);
        axis->lo = rt_fp_fminf(axis->lo,minimum[i]);
        axis->hi = rt_fp_fmaxf(axis->hi,maximum[i]);
    }
    const float extent = axis->hi-axis->lo;
    if (!(extent > 1.0e-6f && rt_isfinitef(extent))) return;
    axis->scale = (float)RT_SAVER_SHADOW_BINS/extent;

    uint8_t edges[RT_SAVER_SHADOW_BINS+1] = {0};
    for (; mask; mask &= mask-1U) {
        const int i = first_sphere_in_mask(mask);
        const uint8_t bit = (uint8_t)(1U << i);
        edges[floor_shadow_bin(axis,minimum[i])] ^= bit;
        edges[floor_shadow_bin(axis,maximum[i])+1] ^= bit;
    }
    uint8_t active = 0;
    for (int i = 0; i < RT_SAVER_SHADOW_BINS; ++i) {
        active ^= edges[i];
        axis->casters[i] = active;
    }
}

#if RT_HAVE_AIE
static const float rt_mirror_normal_limit = 1.01f;

/* Directions that move away from a disjoint axis-aligned slab cannot
 * reach its caster from anywhere on the ball's padded reflecting surface. */
static void prepare_mirror_direction_masks(rt_prepared_scene_t *s)
{
    const float mirror_extent = (s->sp_r[0]+RT_NORMAL_OFFSET)*rt_mirror_normal_limit + 0.005f;
    for (int axis = 0; axis < 3; ++axis) {
        s->saver_reflect_positive[axis] = 0U;
        s->saver_reflect_negative[axis] = 0U;
    }
    for (int i = 1; i < s->sphere_end; ++i) {
        if (!s->sp_enabled[i]) continue;
        const rt_vec3_t offset = v3_sub(s->sp_center[i],s->sp_center[0]);
        const float reach = mirror_extent + rt_fp_sqrtf(s->sp_r2[i]+0.001f);
        const float delta[3] = {offset.x,offset.y,offset.z};
        for (int axis = 0; axis < 3; ++axis) {
            if (delta[axis] < -reach) s->saver_reflect_positive[axis] |= 1U << i;
            if (delta[axis] > reach) s->saver_reflect_negative[axis] |= 1U << i;
        }
    }
}
#endif

void rt_prepare_refine_visibility(rt_prepared_scene_t *s)
{
    if (s->saver_fast) {
        prepare_saver_shadow_masks(s);
        float radius = s->sp_r[0];
        float safe_length = (radius+0.0002f)/(radius+RT_NORMAL_OFFSET);
        s->saver_mirror_min_normal2 = rt_fp_fmaxf(0.51f,safe_length*safe_length);
#if RT_HAVE_AIE
        if (s->saver_reflect_aie && s->sphere_end > 4) {
            prepare_mirror_direction_masks(s);
            for (int i = 0; i < RT_MAX_SPHERES; ++i) {
                s->saver_reflect_spheres[0][i] = s->sp_center[i].x;
                s->saver_reflect_spheres[1][i] = s->sp_center[i].y;
                s->saver_reflect_spheres[2][i] = s->sp_center[i].z;
                s->saver_reflect_spheres[3][i] = s->sp_r2[i];
            }
        }
#endif
    }
    unsigned bounded = 0U;
    for (int i = 0; i < s->sphere_end; ++i) {
        if (s->sp_enabled[i] && s->shadows_enabled && s->floor_enabled) {
            s->floor_shadow[i] = refine_floor_shadow(s, i);
            if (s->refine_sh_world[i]) bounded |= 1U << i;
        }
    }
    s->saver_shadow_x.scale = 0.0f;
    if (s->saver_fast && s->sphere_end > 4) {
        prepare_shadow_axis(&s->saver_shadow_x,s->refine_sh_x0,s->refine_sh_x1,bounded);
        prepare_shadow_axis(&s->saver_shadow_z,s->refine_sh_z0,s->refine_sh_z1,bounded);
        if (s->saver_shadow_z.scale == 0.0f) s->saver_shadow_x.scale = 0.0f;
        s->saver_shadow_unbounded = s->enabled_mask & ~bounded;
    }
    s->refine_visibility_ready = true;
}

RT_HOT void rt_prepare_floor_view_shadows(const rt_prepared_scene_t *s, rt_floor_view_t *view)
{
    view->shadow_bounds = compute_floor_shadow_bounds(
        s, &view->shadow_x0, &view->shadow_x1, &view->shadow_z0, &view->shadow_z1);
}

/* Compute tight per-sphere and union world-space area-light shadow bounds on floor_y. */
static bool compute_area_floor_shadow_boxes(const rt_prepared_scene_t *s,
                                            float sp_x0[RT_MAX_SPHERES], float sp_x1[RT_MAX_SPHERES],
                                            float sp_z0[RT_MAX_SPHERES], float sp_z1[RT_MAX_SPHERES],
                                            bool sp_valid[RT_MAX_SPHERES],
                                            float *out_x0, float *out_x1,
                                            float *out_z0, float *out_z1)
{
    *out_x0 = 0.0f; *out_x1 = 0.0f; *out_z0 = 0.0f; *out_z1 = 0.0f;
    for (int i = 0; i < s->sphere_end; ++i) {
        sp_x0[i] = sp_x1[i] = sp_z0[i] = sp_z1[i] = 0.0f;
        sp_valid[i] = false;
    }
    if (!s->shadows_enabled) return false;
    const float height = s->light_center.y - s->floor_y;
    if (!(height > 0.0f && s->light_half_size >= 0.0f)) return false;

    float ux0 = 1e10f, ux1 = -1e10f, uz0 = 1e10f, uz1 = -1e10f;
    bool any = false;
    for (int i = 0; i < s->sphere_end; ++i) {
        if (!s->sp_enabled[i]) continue;
        float depth = s->light_center.y - (s->sp_center[i].y - RT_NORMAL_OFFSET);
        float radius = rt_fp_sqrtf(s->sp_r2[i] + 0.002f);
        if (!(depth > radius + 0.01f)) return false;
        float denom = depth * depth - radius * radius;
        float lo_x = 1e10f, hi_x = -1e10f, lo_z = 1e10f, hi_z = -1e10f;
        shadow_axis_bounds(s->sp_center[i].x, s->light_center.x, s->light_half_size,
                           height, depth, radius, denom, &lo_x, &hi_x);
        shadow_axis_bounds(s->sp_center[i].z, s->light_center.z, s->light_half_size,
                           height, depth, radius, denom, &lo_z, &hi_z);
        if (!(hi_x >= lo_x && hi_z >= lo_z)) return false;
        sp_x0[i] = lo_x - 0.10f;
        sp_x1[i] = hi_x + 0.10f;
        sp_z0[i] = lo_z - 0.10f;
        sp_z1[i] = hi_z + 0.10f;
        sp_valid[i] = true;
        ux0 = rt_fp_fminf(ux0, sp_x0[i]);
        ux1 = rt_fp_fmaxf(ux1, sp_x1[i]);
        uz0 = rt_fp_fminf(uz0, sp_z0[i]);
        uz1 = rt_fp_fmaxf(uz1, sp_z1[i]);
        any = true;
    }
    if (!any) return false;
    /* Pad one extra margin ring so the outer border is 100% unshadowed (zero seam). */
    *out_x0 = ux0 - 0.08f;
    *out_x1 = ux1 + 0.08f;
    *out_z0 = uz0 - 0.08f;
    *out_z1 = uz1 + 0.08f;
    return (*out_x1 > *out_x0 + 1e-3f) && (*out_z1 > *out_z0 + 1e-3f) &&
           (*out_x1 - *out_x0 <= 16.0f) && (*out_z1 - *out_z0 <= 16.0f);
}

static inline float eval_area_floor_scalar_adaptive(const rt_prepared_scene_t *s,
                                                    float wx, float wz,
                                                    const bool caster[RT_MAX_SPHERES])
{
    const float ly = s->light_center.y - s->floor_y;
    if (!(ly > 0.0f)) return 0.0f;
    const float hs = s->light_half_size;
    const float scale64 = hs * (2.0f / 64.0f);
    const float base_lx0 = s->light_center.x - hs + 0.5f * scale64 - wx;
    const float base_lz0 = s->light_center.z - hs + 0.5f * scale64 - wz;
    const float wy = s->floor_y + RT_NORMAL_OFFSET;

    float ocx[RT_MAX_SPHERES], ocy[RT_MAX_SPHERES], ocz[RT_MAX_SPHERES], sc[RT_MAX_SPHERES];
    for (int i = 0; i < s->sphere_end; ++i) {
        if (!caster[i]) continue;
        ocx[i] = wx - s->sp_center[i].x;
        ocy[i] = wy - s->sp_center[i].y;
        ocz[i] = wz - s->sp_center[i].z;
        sc[i] = ocx[i] * ocx[i] + ocy[i] * ocy[i] + ocz[i] * ocz[i] - s->sp_r2[i];
    }

    float sum16 = 0.0f;
    int occ_cnt = 0;
    for (int sz = 0; sz < 8; sz += 2) {
        for (int sx = 0; sx < 8; sx += 2) {
            float tlx = base_lx0 + (float)(sx * 8 + s_cmj_perm_x[sz]) * scale64;
            float tlz = base_lz0 + (float)(sz * 8 + s_cmj_perm_z[sx]) * scale64;
            float d2 = tlx * tlx + ly * ly + tlz * tlz;
            float inv = rt_rsqrtf(d2);
            float ldx = tlx * inv, ldy = ly * inv, ldz = tlz * inv;
            float tmax = d2 * inv - RT_SHADOW_END_EPS;
            bool occ = false;
            for (int i = 0; i < s->sphere_end; ++i) {
                if (!caster[i]) continue;
                float b = ocx[i] * ldx + ocy[i] * ldy + ocz[i] * ldz;
                if (sc[i] > 0.0f && b > 0.0f) continue;
                float disc = b * b - sc[i];
                if (disc < 0.0f) continue;
                float sq = rt_fp_sqrtf(disc);
                float t0 = -b - sq, t1 = -b + sq;
                if ((t0 > RT_TMIN_SECONDARY && t0 < tmax) || (t1 > RT_TMIN_SECONDARY && t1 < tmax)) {
                    occ = true;
                    break;
                }
            }
            if (occ) occ_cnt++;
            else sum16 += (ldy * ldy) / (d2 + 0.35f);
        }
    }
    if (occ_cnt == 0 || occ_cnt == 16) {
        return sum16 * (1.0f / 16.0f);
    }
    float sum64 = sum16;
    for (int sz = 0; sz < 8; ++sz) {
        for (int sx = 0; sx < 8; ++sx) {
            if (((sx | sz) & 1) == 0) continue;
            float tlx = base_lx0 + (float)(sx * 8 + s_cmj_perm_x[sz]) * scale64;
            float tlz = base_lz0 + (float)(sz * 8 + s_cmj_perm_z[sx]) * scale64;
            float d2 = tlx * tlx + ly * ly + tlz * tlz;
            float inv = rt_rsqrtf(d2);
            float ldx = tlx * inv, ldy = ly * inv, ldz = tlz * inv;
            float tmax = d2 * inv - RT_SHADOW_END_EPS;
            bool occ = false;
            for (int i = 0; i < s->sphere_end; ++i) {
                if (!caster[i]) continue;
                float b = ocx[i] * ldx + ocy[i] * ldy + ocz[i] * ldz;
                if (sc[i] > 0.0f && b > 0.0f) continue;
                float disc = b * b - sc[i];
                if (disc < 0.0f) continue;
                float sq = rt_fp_sqrtf(disc);
                float t0 = -b - sq, t1 = -b + sq;
                if ((t0 > RT_TMIN_SECONDARY && t0 < tmax) || (t1 > RT_TMIN_SECONDARY && t1 < tmax)) {
                    occ = true;
                    break;
                }
            }
            if (!occ) sum64 += (ldy * ldy) / (d2 + 0.35f);
        }
    }
    return sum64 * (1.0f / 64.0f);
}

#if !RT_HAVE_AIE
RT_HOT void rt_prepare_floor_cache(const rt_prepared_scene_t *s, rt_floor_cache_t *cache)
{
    cache->has_shadow_grid = false;
    cache->shadow_bounds = false;
    const bool fast = s->light_center.y > s->floor_y;
    if (!fast) {
        memset(cache->value, 0, sizeof(cache->value));
        return;
    }

    float sp_x0[RT_MAX_SPHERES], sp_x1[RT_MAX_SPHERES];
    float sp_z0[RT_MAX_SPHERES], sp_z1[RT_MAX_SPHERES];
    bool sp_valid[RT_MAX_SPHERES];
    bool area_box = compute_area_floor_shadow_boxes(
        s, sp_x0, sp_x1, sp_z0, sp_z1, sp_valid,
        &cache->shadow_x0, &cache->shadow_x1, &cache->shadow_z0, &cache->shadow_z1);

    if (!area_box) {
        floor_shadow_bounds(s, cache);
    } else {
        cache->shadow_bounds = true;
        cache->has_shadow_grid = true;
        cache->shadow_inv_dx = (float)(RT_SHADOW_GRID - 1) / (cache->shadow_x1 - cache->shadow_x0);
        cache->shadow_inv_dz = (float)(RT_SHADOW_GRID - 1) / (cache->shadow_z1 - cache->shadow_z0);
    }

    const float ly = s->light_center.y - s->floor_y;
    const float ly2 = ly * ly;
    float x2[RT_FLOOR_GRID];
    for (int x = 0; x < RT_FLOOR_GRID; ++x) {
        float dx = s->light_center.x - (x - 64) * 0.125f;
        x2[x] = dx * dx;
    }
    const bool cull = cache->shadow_bounds;
    for (int z = 0; z < RT_FLOOR_GRID; ++z) {
        float wz = (z - 64) * 0.125f;
        float dz = s->light_center.z - wz;
        float z2 = dz * dz;
        bool shadow_row = !cache->has_shadow_grid && s->shadows_enabled &&
            (!cull || (wz >= cache->shadow_z0 && wz <= cache->shadow_z1));
        for (int x = 0; x < RT_FLOOR_GRID; ++x) {
            float wx = (x - 64) * 0.125f;
            bool shadow = shadow_row && (!cull || (wx >= cache->shadow_x0 && wx <= cache->shadow_x1));
            if (!shadow) {
                float d2 = (x2[x] + ly2) + z2;
                cache->value[z][x] = ly2 / (d2 * (d2 + 0.35f));
            } else {
                cache->value[z][x] = floor_irradiance(s, wx, wz, true);
            }
        }
    }

    if (cache->has_shadow_grid) {
        const float dx_step = (cache->shadow_x1 - cache->shadow_x0) / (float)(RT_SHADOW_GRID - 1);
        const float dz_step = (cache->shadow_z1 - cache->shadow_z0) / (float)(RT_SHADOW_GRID - 1);
        for (int iz = 0; iz < RT_SHADOW_GRID; ++iz) {
            float wz = cache->shadow_z0 + (float)iz * dz_step;
            float dz = s->light_center.z - wz;
            float z2 = dz * dz;
            for (int ix = 0; ix < RT_SHADOW_GRID; ++ix) {
                float wx = cache->shadow_x0 + (float)ix * dx_step;
                bool caster[RT_MAX_SPHERES];
                bool any_c = false;
                for (int i = 0; i < s->sphere_end; ++i) {
                    caster[i] = sp_valid[i] &&
                        wx >= sp_x0[i] && wx <= sp_x1[i] &&
                        wz >= sp_z0[i] && wz <= sp_z1[i];
                    if (caster[i]) any_c = true;
                }
                if (!any_c) {
                    float dx = s->light_center.x - wx;
                    float d2 = (dx * dx + ly2) + z2;
                    cache->shadow[iz][ix] = ly2 / (d2 * (d2 + 0.35f));
                } else {
                    cache->shadow[iz][ix] = eval_area_floor_scalar_adaptive(s, wx, wz, caster);
                }
            }
        }
    }
}
#endif

static inline float cached_floor(const rt_prepared_scene_t *s, float x, float z)
{
    const rt_floor_cache_t *cache = s->floor_cache;
    if (cache->has_shadow_grid &&
        x >= cache->shadow_x0 && x < cache->shadow_x1 &&
        z >= cache->shadow_z0 && z < cache->shadow_z1) {
        float su = (x - cache->shadow_x0) * cache->shadow_inv_dx;
        float sv = (z - cache->shadow_z0) * cache->shadow_inv_dz;
        int ix = (int)su, iz = (int)sv;
        if (ix >= RT_SHADOW_GRID - 1) ix = RT_SHADOW_GRID - 2;
        if (iz >= RT_SHADOW_GRID - 1) iz = RT_SHADOW_GRID - 2;
        float fx = su - (float)ix, fz = sv - (float)iz;
        const float *q = &cache->shadow[iz][ix];
        float a = q[0] + fx * (q[1] - q[0]);
        const float *next = &cache->shadow[iz + 1][ix];
        float b = next[0] + fx * (next[1] - next[0]);
        return a + fz * (b - a);
    }
    float u = x*8.0f + 64.0f, v = z*8.0f + 64.0f;
    if (u < 0 || v < 0 || u >= RT_FLOOR_GRID-1 || v >= RT_FLOOR_GRID-1) {
        bool shadows = s->shadows_enabled &&
                       (!cache->shadow_bounds ||
                        (x >= cache->shadow_x0 && x <= cache->shadow_x1 &&
                         z >= cache->shadow_z0 && z <= cache->shadow_z1));
        return floor_irradiance(s,x,z,shadows);
    }
    int ix = (int)u, iz = (int)v;
    float fx = u-ix, fz = v-iz;
    const float *q = &cache->value[iz][ix];
    float a = q[0] + fx*(q[1]-q[0]);
    const float *next = &cache->value[iz+1][ix];
    float b = next[0] + fx*(next[1]-next[0]);
    return a + fz*(b-a);
}

static inline rt_vec3_t shade_diffuse_direct(const rt_prepared_scene_t *s,
                                             rt_vec3_t pos, rt_vec3_t normal,
                                             rt_vec3_t albedo,
                                             int px, int py, uint32_t sample_idx,
                                             bool area_light, int sphere,
                                             rt_ray_counts_t *counts)
{
    float hemi = 0.5f * (normal.y + 1.0f);
    rt_vec3_t ambient = v3(albedo.x * (0.07f + 0.09f * hemi),
                           albedo.y * (0.08f + 0.10f * hemi),
                           albedo.z * (0.10f + 0.12f * hemi));

    bool test_shadows = s->shadows_enabled;
    if (test_shadows && sphere < 0 && !s->motion) {
        bool any_in = false;
        for (int i = 0; i < s->sphere_end; ++i) {
            if (!s->sp_enabled[i]) continue;
            if (!s->refine_sh_world[i] ||
                (pos.x >= s->refine_sh_x0[i] && pos.x <= s->refine_sh_x1[i] &&
                 pos.z >= s->refine_sh_z0[i] && pos.z <= s->refine_sh_z1[i])) {
                any_in = true;
                break;
            }
        }
        test_shadows = any_in;
    }

    const bool motion_wrap = s->motion && sphere >= 0 && (s->light_half_size > 1.0e-4f);
    rt_vec3_t sh_orig = v3_madd(pos, normal, RT_NORMAL_OFFSET);
    if (motion_wrap) {
        rt_vec3_t to_c = v3_sub(s->light_center, pos);
        float d2_c = v3_dot(to_c, to_c);
        if (!(d2_c > 1e-8f) || to_c.y <= 0.0f) return ambient;
        float visibility = 1.0f;
        if (s->shadows_enabled) {
            counts->shadow_rays++;
            if (!s->saver_fast || !s->refine_visibility_ready || s->saver_shadow_mask[sphere]) {
                float inv_c = rt_rsqrtf(d2_c);
                rt_vec3_t ldir_c = v3_scale(to_c, inv_c);
                visibility = motion_visibility_hs(s,sh_orig,ldir_c,inv_c,s->light_half_size,sphere);
                if (visibility <= 0.0f) return ambient;
            }
        }
        const float qh = 0.5f * s->light_half_size;
        float sum_atten = 0.0f;
        for (uint32_t q = 0; q < 4U; ++q) {
            rt_vec3_t to_l = v3(to_c.x + ((q & 1U) ? qh : -qh), to_c.y,
                                to_c.z + ((q & 2U) ? qh : -qh));
            float dist2 = v3_dot(to_l, to_l);
            if (!(dist2 > 1e-8f)) continue;
            float ndot = v3_dot(normal,to_l);
            if (ndot <= 0.0f) continue;
            if (s->saver_fast) {
                /* The two normalized factors share the same light distance. */
                sum_atten += (ndot * to_l.y) / (dist2 * (dist2 + 0.35f));
            } else {
                float inv_d = rt_rsqrtf(dist2);
                sum_atten += ((ndot * inv_d) * (to_l.y * inv_d)) / (dist2 + 0.35f);
            }
        }
        float atten = 0.25f * sum_atten * visibility;
        return v3(ambient.x + albedo.x * s->light_radiance.x * atten,
                  ambient.y + albedo.y * s->light_radiance.y * atten,
                  ambient.z + albedo.z * s->light_radiance.z * atten);
    }

    const uint32_t nsub = (!s->motion && area_light && test_shadows) ? RT_SHADOW_SUBSAMPLES : 1U;
    float sum_atten = 0.0f;

    for (uint32_t sub = 0; sub < nsub; ++sub) {
        rt_vec3_t light_pt = s->light_center;
        if (area_light) {
            float lx, lz;
            rt_sample_light_sub(px, py, sample_idx, sub, s->light_half_size, &lx, &lz);
            light_pt.x += lx;
            light_pt.z += lz;
        }
        rt_vec3_t to_l = v3_sub(light_pt, pos);
        float dist2 = v3_dot(to_l, to_l);
        if (!(dist2 > 1e-8f)) continue;
        float inv_dist = rt_rsqrtf(dist2);
        rt_vec3_t ldir = v3_scale(to_l, inv_dist);
        float ndotl = v3_dot(normal, ldir);
        if (ndotl <= 0.0f) continue;
        float light_cos = ldir.y;
        if (light_cos <= 0.0f) continue;

        float dist = dist2 * inv_dist;
        counts->shadow_rays++;
        float visibility = 1.0f;
        if (s->motion && s->shadows_enabled) {
            visibility = motion_visibility_hs(s,sh_orig,ldir,inv_dist,s->light_half_size,sphere);
        } else if (test_shadows &&
                   rt_occluded_any(s, sh_orig, ldir, RT_TMIN_SECONDARY, dist - RT_SHADOW_END_EPS)) {
            continue;
        }
        sum_atten += visibility * (ndotl * light_cos) / (dist2 + 0.35f);
    }

    float atten = (nsub > 1U) ? (sum_atten * (1.0f / (float)nsub)) : sum_atten;
    return v3(ambient.x + albedo.x * s->light_radiance.x * atten,
              ambient.y + albedo.y * s->light_radiance.y * atten,
              ambient.z + albedo.z * s->light_radiance.z * atten);
}

static RT_HOT rt_vec3_t shade_hit_scalar(const rt_prepared_scene_t *s,
                                         const rt_hit_t *hit,
                                         rt_vec3_t ray_dir,
                                         int px, int py, uint32_t sample_idx,
                                         bool area_light,
                                         int depth,
                                         bool count_mirror_warm,
                                         rt_ray_counts_t *counts)
{
    if (hit->kind == RT_HIT_LIGHT) {
        return s->light_emit_rgb;
    }
    if (hit->kind == RT_HIT_FLOOR) {
        rt_vec3_t albedo = eval_floor_albedo(s, hit->pos, ray_dir, hit->t);
        rt_vec3_t col;
        if (s->floor_cache && hit->normal.y > 0) {
            float e = cached_floor(s, hit->pos.x, hit->pos.z);
            col = v3(albedo.x * (0.16f + e*s->light_radiance.x),
                     albedo.y * (0.18f + e*s->light_radiance.y),
                     albedo.z * (0.22f + e*s->light_radiance.z));
        } else {
            col = shade_diffuse_direct(s, hit->pos, hit->normal, albedo,
                                       px, py, sample_idx, area_light, -1, counts);
        }
        float fog = rt_clampf((hit->t - 10.0f) * 0.035f, 0.0f, 1.0f);
        if (fog > 0.0f) {
            rt_vec3_t bg = eval_background(s, ray_dir);
            col = v3(col.x + (bg.x - col.x) * fog,
                     col.y + (bg.y - col.y) * fog,
                     col.z + (bg.z - col.z) * fog);
        }
        return col;
    }

    int sp = hit->sphere_idx;
    if (s->sp_mat[sp] == RT_MAT_MIRROR) {
        rt_vec3_t refl_col;
        float ddotn = v3_dot(ray_dir, hit->normal);
        if (depth < (int)s->max_mirror_depth) {
            rt_vec3_t rdir = v3_sub(ray_dir, v3_scale(hit->normal, 2.0f * ddotn));
            rdir = v3_scale(rdir, rt_rsqrtf(v3_dot(rdir, rdir)));
            rt_vec3_t rorig = v3_madd(hit->pos, hit->normal, RT_NORMAL_OFFSET);

            counts->reflect_rays++;
            rt_hit_t rhit;
            if (intersect_scene(s,rorig,rdir,RT_TMIN_SECONDARY,RT_TMAX_SCENE,true,true,&rhit)) {
                if (count_mirror_warm && rhit.kind == RT_HIT_SPHERE && rhit.sphere_idx == 1) {
                    counts->mirror_hits_warm++;
                }
                refl_col = shade_hit_scalar(s, &rhit, rdir, px, py, sample_idx, area_light,
                                            depth + 1, false, counts);
            } else {
                refl_col = eval_background(s, rdir);
            }
        } else {
            refl_col = eval_background(s, ray_dir);
        }
        float ndotv = rt_clampf(-ddotn, 0.0f, 1.0f);
        float f = 1.0f - ndotv;
        float fres = 0.04f + 0.08f * f * f * f;
        float kr = s->sp_reflect[sp];
        return v3(refl_col.x * s->sp_albedo[sp].x * kr + fres * 0.25f,
                  refl_col.y * s->sp_albedo[sp].y * kr + fres * 0.28f,
                  refl_col.z * s->sp_albedo[sp].z * kr + fres * 0.34f);
    }

    return shade_diffuse_direct(s, hit->pos, hit->normal, s->sp_albedo[sp],
                                px, py, sample_idx, area_light, sp, counts);
}

static inline rt_vec3_t shade_primary_sample(const rt_prepared_scene_t *s,
                                           rt_vec3_t dir, float best_t, rt_hit_kind_t kind,
                                           int best_sp, int px, int py, uint32_t sample_idx,
                                           bool area_light, rt_ray_counts_t *counts)
{
    if (kind == RT_HIT_NONE) {
        return eval_background(s, dir);
    }

    rt_hit_t hit;
    hit.t = best_t;
    hit.pos = v3_madd(s->cam_pos, dir, best_t);
    hit.kind = kind;
    hit.sphere_idx = best_sp;
    if (kind == RT_HIT_SPHERE) {
        rt_vec3_t n = v3_scale(v3_sub(hit.pos, s->sp_center[best_sp]), s->sp_inv_r[best_sp]);
        if (v3_dot(n, dir) > 0.0f) {
            n = v3(-n.x, -n.y, -n.z);
        }
        hit.normal = n;
    } else if (kind == RT_HIT_FLOOR) {
        hit.normal = (dir.y <= 0.0f) ? v3(0.0f, 1.0f, 0.0f) : v3(0.0f, -1.0f, 0.0f);
    } else {
        hit.normal = v3(0.0f, -1.0f, 0.0f);
    }

    bool track_warm = (hit.kind == RT_HIT_SPHERE && hit.sphere_idx == 0);
    return shade_hit_scalar(s, &hit, dir, px, py, sample_idx, area_light, 0, track_warm, counts);
}

static RT_HOT rt_vec3_t trace_subpixel(const rt_prepared_scene_t *s, int px, int py,
                                      uint32_t sample_idx, bool area_light, float ox, float oy,
                                      rt_ray_counts_t *counts)
{
    float u = (float)px + ox;
    float v = (float)py + oy;

    rt_vec3_t dir = v3(s->ray_tl.x + u * s->ray_du.x + v * s->ray_dv.x,
                       s->ray_tl.y + u * s->ray_du.y + v * s->ray_dv.y,
                       s->ray_tl.z + u * s->ray_du.z + v * s->ray_dv.z);
    dir = v3_scale(dir, rt_rsqrtf(v3_dot(dir, dir)));
    counts->primary_rays++;

    float best_t = RT_TMAX_SCENE;
    rt_hit_kind_t kind = RT_HIT_NONE;
    int best_sp = -1;

    for (int i = 0; i < s->sphere_end; i++) {
        if (!s->sp_enabled[i]) continue;
        if (s->motion && (px < s->bounds[i].left || px >= s->bounds[i].right ||
                          py < s->bounds[i].top || py >= s->bounds[i].bottom)) {
            continue;
        }
        float t;
        if (intersect_sphere_cam(s->sp_cam_oc[i], s->sp_cam_c[i], dir,
                                 RT_TMIN_PRIMARY, best_t, &t)) {
            best_t = t;
            kind = RT_HIT_SPHERE;
            best_sp = i;
        }
    }
    if (s->floor_enabled && rt_fp_fabsf(dir.y) > 1e-6f) {
        float t = -s->cam_minus_floor_y / dir.y;
        if (t > RT_TMIN_PRIMARY && t < best_t) {
            best_t = t;
            kind = RT_HIT_FLOOR;
            best_sp = -1;
        }
    }
    if (s->light_visible && dir.y > 1e-6f &&
        (!s->motion || (px >= s->light_bounds.left && px < s->light_bounds.right &&
                        py >= s->light_bounds.top && py < s->light_bounds.bottom))) {
        float t;
        if (rt_intersect_light_quad(s->cam_pos, dir, s->light_center, s->light_half_size,
                                    RT_TMIN_PRIMARY, best_t, &t)) {
            best_t = t;
            kind = RT_HIT_LIGHT;
            best_sp = -1;
        }
    }

    return shade_primary_sample(s, dir, best_t, kind, best_sp, px, py, sample_idx,
                                area_light, counts);
}

rt_vec3_t rt_trace_primary_scalar(const rt_prepared_scene_t *s, int px, int py,
                                  uint32_t sample_idx, bool area_light, bool jitter,
                                  rt_ray_counts_t *counts)
{
    float ox, oy;
    rt_sample_pixel_offset(s->seed, px, py, sample_idx, jitter, &ox, &oy);
    return trace_subpixel(s, px, py, sample_idx, area_light, ox, oy, counts);
}

/* ---------- Zero-Division Tonemap & RGB565 Conversion ---------- */

static inline int tonemap_index(float c)
{
    if (!(c > 0.0f)) return 0;
    int idx = (int)(c * RT_LUT_SCALE);
    return idx < RT_LUT_MAX ? idx : RT_LUT_MAX;
}

static inline uint8_t lut_tonemap(float c)
{
    return s_tonemap_lut[tonemap_index(c)];
}

void rt_tonemap_pixel_rgb8(float r, float g, float b, uint8_t out_rgb[3])
{
    if (!s_lut_ready) {
        rt_core_init();
    }
    out_rgb[0] = lut_tonemap(r);
    out_rgb[1] = lut_tonemap(g);
    out_rgb[2] = lut_tonemap(b);
}

RT_HOT uint16_t rt_tonemap_pixel_rgb565(float r, float g, float b, int px, int py)
{
    static const uint8_t bayer[4] = {0, 4, 6, 2};
    uint32_t d = bayer[((py & 1) << 1) | (px & 1)];

    uint32_t r8 = (uint32_t)lut_tonemap(r) + d;
    uint32_t g8 = (uint32_t)lut_tonemap(g) + (d >> 1);
    uint32_t b8 = (uint32_t)lut_tonemap(b) + d;
    if (r8 > 255U) r8 = 255U;
    if (g8 > 255U) g8 = 255U;
    if (b8 > 255U) b8 = 255U;
    return (uint16_t)(((r8 & 0xF8U) << 8) | ((g8 & 0xFCU) << 3) | (b8 >> 3));
}

typedef uint32_t rt_phase_pair_t __attribute__((may_alias));

/* 2-plane packed layout: plane 0 holds (phase0 | phase1<<16) for even panel Y,
 * plane 1 holds (phase2 | phase3<<16) for odd panel Y. Halves cache write streams
 * and feeds upscale_rgb565 directly with contiguous 32-bit pairs. */
static inline void store_phases(uint16_t *base, int off, int plane,
                                unsigned r8, unsigned g8, unsigned b8)
{
    rt_dither_pair_t r = s_dither_red[r8], g = s_dither_green[g8], b = s_dither_blue[b8];
    uint32_t low = r.phases01 | g.phases01 | b.phases01;
    uint32_t high = r.phases23 | g.phases23 | b.phases23;
    if (((uintptr_t)base & 3U) == 0U) {
        rt_phase_pair_t *p32 = (rt_phase_pair_t *)base;
        p32[off] = low;
        p32[off + plane] = high;
    } else {
        uint16_t *p0 = base + off * 2;
        uint16_t *p1 = p0 + plane * 2;
        p0[0] = (uint16_t)low;
        p0[1] = (uint16_t)(low >> 16);
        p1[0] = (uint16_t)high;
        p1[1] = (uint16_t)(high >> 16);
    }
}

static inline uint32_t load_saver_rgb(const uint16_t *pixels, int i)
{
    return ((const rt_phase_pair_t *)pixels)[i];
}

static inline void store_saver_rgb(uint16_t *pixels, int i, unsigned r, unsigned g, unsigned b)
{
    uint32_t color = ((uint32_t)s_saver_color5[r] << 16) |
                     ((uint32_t)s_saver_color6[g] << 8) | s_saver_color5[b];
    ((rt_phase_pair_t *)pixels)[i] = color;
}

static inline void store_motion_pixel(const rt_prepared_scene_t *s, uint16_t *pixels, int i,
                                      unsigned r, unsigned g, unsigned b)
{
    if (s->saver_rgb) store_saver_rgb(pixels,i,r,g,b);
    else store_phases(pixels,i,s->width*s->height,r,g,b);
}

RT_HOT void rt_pack_fine_tile(const float *accum, uint16_t *phases, int width, int height,
                              const rt_tile_job_t *job)
{
    const int plane = width * height;
    float inv = 1.0f / (float)job->total_samples;
    for (int y = job->y0; y < job->y1; ++y) {
        for (int x = job->x0; x < job->x1; ++x) {
            int off = y * width + x;
            store_phases(phases, off, plane, lut_tonemap(accum[off] * inv),
                         lut_tonemap(accum[off + plane] * inv), lut_tonemap(accum[off + 2*plane] * inv));
        }
    }
}

/* ---------- RISC-V AIE 128-bit 4-Wide SIMD Packet Renderer ---------- */

#if RT_HAVE_AIE

typedef union {
    aie_vfloat32_t v;
    float f[4];
} __attribute__((aligned(16))) aie_f4_u;

typedef union {
    aie_vint32_t v;
    int32_t i[4];
} __attribute__((aligned(16))) aie_i4_u;

static inline aie_vfloat32_t aie_splat_f(float x)
{
    union { float f; int32_t i; } u;
    u.f = x;
    return (aie_vfloat32_t)_aie_mfcpuw(u.i);
}

/* Verified on G32S107 silicon: _aie_eselw(m, x, y) selects y when m==1 and x when m==0!
 * So aie_sel_*(m, when_true, when_false) passes (when_false, when_true). */
static inline aie_vfloat32_t aie_sel_f4(aie_vbool32_t m, aie_vfloat32_t when_true, aie_vfloat32_t when_false)
{
    return (aie_vfloat32_t)_aie_eselw(m, (aie_vuint32_t)when_false, (aie_vuint32_t)when_true);
}

typedef aie_vfloat32_t rt_reflect_vec_t __attribute__((may_alias,aligned(16)));

/* Match the scalar dot-product order. Spill only groups with a potential
 * hit, then select their roots in the same order with the scalar sqrt. */
static RT_HOT int intersect_reflection_spheres_aie(const rt_prepared_scene_t *s,
                                                   rt_vec3_t orig, rt_vec3_t dir,
                                                   float tmin, float *best_t)
{
    const aie_vfloat32_t ox = aie_splat_f(orig.x), oy = aie_splat_f(orig.y), oz = aie_splat_f(orig.z);
    const aie_vfloat32_t dx = aie_splat_f(dir.x), dy = aie_splat_f(dir.y), dz = aie_splat_f(dir.z);
    const aie_vfloat32_t zero = aie_splat_f(0.0f), miss = aie_splat_f(-1.0f);
    int best = -1;
    for (int i = 0; i < s->sphere_end; i += 4) {
        unsigned enabled = (s->enabled_mask >> i) & 15U;
        if (!enabled) continue;
        const aie_vfloat32_t x = _aie_fsubw(ox,*(const rt_reflect_vec_t *)&s->saver_reflect_spheres[0][i]);
        const aie_vfloat32_t y = _aie_fsubw(oy,*(const rt_reflect_vec_t *)&s->saver_reflect_spheres[1][i]);
        const aie_vfloat32_t z = _aie_fsubw(oz,*(const rt_reflect_vec_t *)&s->saver_reflect_spheres[2][i]);
        const aie_vfloat32_t r2 = *(const rt_reflect_vec_t *)&s->saver_reflect_spheres[3][i];
        const aie_vfloat32_t b = _aie_faddw(_aie_faddw(_aie_fmulw(x,dx),_aie_fmulw(y,dy)),_aie_fmulw(z,dz));
        const aie_vfloat32_t c = _aie_fsubw(
            _aie_faddw(_aie_faddw(_aie_fmulw(x,x),_aie_fmulw(y,y)),_aie_fmulw(z,z)),r2);
        const aie_vfloat32_t disc = _aie_fsubw(_aie_fmulw(b,b),c);
        const aie_vbool32_t hits = _aie_pand_b32(_aie_pfclew(zero,disc),
            _aie_por_b32(_aie_pfclew(b,zero),_aie_pfclew(c,zero)));
        if (!_aie_pcpop_b32(hits)) continue;
        const aie_f4_u dot = {.v=b}, det = {.v=aie_sel_f4(hits,disc,miss)};
        for (int lane = 0; lane < 4; ++lane) {
            if (!(enabled & (1U << lane)) || det.f[lane] < 0.0f) continue;
            if (sphere_root(dot.f[lane],det.f[lane],tmin,*best_t,best_t)) best = i+lane;
        }
    }
    return best;
}

static inline aie_vfloat32_t aie_fma(aie_vfloat32_t a, aie_vfloat32_t b, aie_vfloat32_t c)
{
    return _aie_faddw(_aie_fmulw(a, b), c);
}

static inline aie_vfloat32_t aie_fnma(aie_vfloat32_t a, aie_vfloat32_t b, aie_vfloat32_t c)
{
    return _aie_fsubw(c, _aie_fmulw(a, b));
}

static inline aie_vint32_t aie_sel_i4(aie_vbool32_t m, aie_vint32_t when_true, aie_vint32_t when_false)
{
    return (aie_vint32_t)_aie_eselw(m, (aie_vuint32_t)when_false, (aie_vuint32_t)when_true);
}

/* Verified on G32S107 silicon: _aie_pandn_b32(a, b) computes (a & ~b) cleanly on the
 * 4 active 32-bit predicate bits, avoiding _aie_pnot_b32's 12 unused predicate bits! */
static inline aie_vbool32_t aie_not_b32(aie_vbool32_t v_true, aie_vbool32_t m)
{
    return _aie_pandn_b32(v_true, m);
}

static inline aie_vfloat32_t aie_rsqrt_f4(aie_vfloat32_t x)
{
    aie_vfloat32_t half_x = _aie_fmulw(x, aie_splat_f(0.5f));
    aie_vfloat32_t three_half = aie_splat_f(1.5f);
    aie_vint32_t xi = (aie_vint32_t)x;
    aie_vint32_t magic = _aie_mfcpuw(0x5f3759df);
    aie_vint32_t yi = _aie_subw(magic, (aie_vint32_t)_aie_srliw((aie_vuint32_t)xi, 1));
    aie_vfloat32_t y = (aie_vfloat32_t)yi;
    y = _aie_fmulw(y, aie_fnma(half_x, _aie_fmulw(y, y), three_half));
    y = _aie_fmulw(y, aie_fnma(half_x, _aie_fmulw(y, y), three_half));
    return y;
}

static inline aie_vfloat32_t aie_rcp_positive_f4(aie_vfloat32_t x)
{
    aie_vint32_t magic = _aie_mfcpuw(0x7ef311c2);
    aie_vfloat32_t y = (aie_vfloat32_t)_aie_subw(magic, (aie_vint32_t)x);
    aie_vfloat32_t two = aie_splat_f(2.0f);
    y = _aie_fmulw(y, aie_fnma(x, y, two));
    return _aie_fmulw(y, aie_fnma(x, y, two));
}

static inline aie_vfloat32_t aie_rcp_f4(aie_vfloat32_t x)
{
    aie_vuint32_t xi = (aie_vuint32_t)x;
    aie_vuint32_t sign = _aie_andw(xi, (aie_vuint32_t)_aie_mfcpuw((int32_t)0x80000000U));
    aie_vfloat32_t y = aie_rcp_positive_f4((aie_vfloat32_t)_aie_andw(xi, (aie_vuint32_t)_aie_mfcpuw(0x7fffffff)));
    return (aie_vfloat32_t)_aie_orw((aie_vuint32_t)y, sign);
}

static inline aie_vfloat32_t aie_sqrt_f4(aie_vfloat32_t x)
{
    aie_vfloat32_t zero = aie_splat_f(0.0f);
    aie_vfloat32_t safe = _aie_fmaxw(x, aie_splat_f(1e-30f));
    aie_vfloat32_t r = _aie_fmulw(safe, aie_rsqrt_f4(safe));
    aie_vbool32_t pos = _aie_pfcltw(zero, x);
    return aie_sel_f4(pos, r, zero);
}

static inline aie_vuint32_t aie_broadcast_u32(uint32_t x)
{
    return (aie_vuint32_t)_aie_mfcpuw((int32_t)x);
}

static inline aie_vuint32_t aie_mul_u32(aie_vuint32_t x, uint32_t factor)
{
    return (aie_vuint32_t)_aie_mulw((aie_vint32_t)x, (aie_vint32_t)aie_broadcast_u32(factor));
}

static inline aie_vuint32_t aie_hash32(aie_vuint32_t x)
{
    x = aie_mul_u32(_aie_xorw(x, _aie_srliw(x, 16)), 0x7feb352dU);
    x = aie_mul_u32(_aie_xorw(x, _aie_srliw(x, 15)), 0x846ca68bU);
    return _aie_xorw(x, _aie_srliw(x, 16));
}

static inline aie_vfloat32_t aie_hash_unit(aie_vuint32_t x)
{
    return _aie_fmulw(_aie_ffsiw((aie_vint32_t)_aie_srliw(x, 8)),
                      aie_splat_f(1.0f / 16777216.0f));
}

static inline aie_vuint32_t aie_pixel_cols(int px)
{
    const aie_i4_u lanes = {.i = {0, 1, 2, 3}};
    return (aie_vuint32_t)_aie_addw(_aie_mfcpuw(px), lanes.v);
}

static inline void aie_pixel_offset(uint32_t seed, int px, int py, uint32_t sample_idx,
                                    aie_vfloat32_t *ox, aie_vfloat32_t *oy)
{
    uint32_t row = seed ^ ((uint32_t)py * 0x165667b1U) ^ (sample_idx * 0x85ebca6bU);
    aie_vuint32_t h1 = aie_hash32(_aie_xorw(aie_mul_u32(aie_pixel_cols(px), 0x27d4eb2dU),
                                          aie_broadcast_u32(row)));
    aie_vuint32_t h2 = aie_hash32(_aie_xorw(h1, aie_broadcast_u32(0x94d049bbU)));
    *ox = aie_hash_unit(h1);
    *oy = aie_hash_unit(h2);
}

typedef struct {
    aie_vfloat32_t bx[64];
    aie_vfloat32_t bz[64];
    uint8_t valid[64];
} rt_light_hash_cache_t;

static inline void aie_blue_noise_cached(int px, int py,
                                         rt_light_hash_cache_t *hcache, int pkt_idx,
                                         aie_vfloat32_t *bx, aie_vfloat32_t *bz)
{
    if (hcache && hcache->valid[pkt_idx]) {
        *bx = hcache->bx[pkt_idx];
        *bz = hcache->bz[pkt_idx];
        return;
    }
    const uint32_t row = ((uint32_t)py & 15U) << 4;
    aie_f4_u ux, uz;
    for (int k = 0; k < 4; ++k) {
        uint32_t idx = row | ((uint32_t)(px + k) & 15U);
        ux.f[k] = ((float)s_blue_noise_x[idx] + 0.5f) * (1.0f / 256.0f);
        uz.f[k] = ((float)s_blue_noise_z[idx] + 0.5f) * (1.0f / 256.0f);
    }
    *bx = ux.v;
    *bz = uz.v;
    if (hcache) {
        hcache->bx[pkt_idx] = *bx;
        hcache->bz[pkt_idx] = *bz;
        hcache->valid[pkt_idx] = 1U;
    }
}

/* Evaluate 4-wide light sample position for (sample_idx, sub) using 8x8 CMJ + Blue Noise:
 * literally 2 FMAs with zero per-sample hashing and zero wrap branches. */
static inline void aie_light_sub_pos(const rt_prepared_scene_t *s,
                                     aie_vfloat32_t bx, aie_vfloat32_t bz,
                                     uint32_t sample_idx, uint32_t sub,
                                     aie_vfloat32_t *lpx, aie_vfloat32_t *lpz)
{
    uint32_t bin_x, bin_z;
    rt_light_sub_base(sample_idx, sub, &bin_x, &bin_z);
    const float scale64 = s->light_half_size * (2.0f / 64.0f);
    const float base_x = s->light_center.x - s->light_half_size + (float)bin_x * scale64;
    const float base_z = s->light_center.z - s->light_half_size + (float)bin_z * scale64;
    const aie_vfloat32_t v_scale = aie_splat_f(scale64);
    *lpx = aie_fma(bx, v_scale, aie_splat_f(base_x));
    *lpz = aie_fma(bz, v_scale, aie_splat_f(base_z));
}

/* Vectorized 4-pixel tonemap: converts 4x (r, g, b) linear vectors to RGB565 using
 * AIE clamp + ftruncsw -> LUT lookup + 2x2 Bayer dither. */
static inline void aie_tonemap_store_4px(aie_vfloat32_t vr, aie_vfloat32_t vg, aie_vfloat32_t vb,
                                         uint16_t *base, int row_base, int px, int py, int phase_stride)
{
    const aie_vfloat32_t v_zero = aie_splat_f(0.0f);
    const aie_vfloat32_t v_scale = aie_splat_f(RT_LUT_SCALE);
    const aie_vfloat32_t v_max = aie_splat_f((float)RT_LUT_MAX);

    aie_i4_u ir, ig, ib;
    ir.v = _aie_ftruncsw(_aie_fminw(v_max, _aie_fmaxw(v_zero, _aie_fmulw(vr, v_scale))));
    ig.v = _aie_ftruncsw(_aie_fminw(v_max, _aie_fmaxw(v_zero, _aie_fmulw(vg, v_scale))));
    ib.v = _aie_ftruncsw(_aie_fminw(v_max, _aie_fmaxw(v_zero, _aie_fmulw(vb, v_scale))));

    if (phase_stride < 0) {
        rt_phase_pair_t *dst = (rt_phase_pair_t *)base + row_base;
        for (int k = 0; k < 4; ++k) {
            dst[k] = ((uint32_t)s_saver_lut5[ir.i[k]] << 16) |
                     ((uint32_t)s_saver_lut6[ig.i[k]] << 8) | s_saver_lut5[ib.i[k]];
        }
        return;
    }
    if (phase_stride) {
        for (int k = 0; k < 4; ++k) {
            store_phases(base, row_base + k, phase_stride, s_tonemap_lut[ir.i[k]],
                         s_tonemap_lut[ig.i[k]], s_tonemap_lut[ib.i[k]]);
        }
        return;
    }
    uint16_t *dst = base + row_base;
    static const uint8_t bayer[4] = {0, 4, 6, 2};
    uint32_t row_b = (uint32_t)((py & 1) << 1);
    for (int k = 0; k < 4; k++) {
        uint32_t d = bayer[row_b | ((uint32_t)(px + k) & 1U)];
        uint32_t r8 = (uint32_t)s_tonemap_lut[ir.i[k]] + d;
        uint32_t g8 = (uint32_t)s_tonemap_lut[ig.i[k]] + (d >> 1);
        uint32_t b8 = (uint32_t)s_tonemap_lut[ib.i[k]] + d;
        if (r8 > 255U) r8 = 255U;
        if (g8 > 255U) g8 = 255U;
        if (b8 > 255U) b8 = 255U;
        dst[k] = (uint16_t)(((r8 & 0xF8U) << 8) | ((g8 & 0xFCU) << 3) | (b8 >> 3));
    }
}

/* Vectorized 4-pixel commit into 3-plane SoA accum_rgb ([R plane][G plane][B plane])
 * or directly into RGB565 when fuse_preview is true. Supports L1-resident tile
 * accumulators (acc_plane != out_plane) with zero scalar scatter/gather! */
static inline void aie_commit_4px(aie_vfloat32_t cr, aie_vfloat32_t cg, aie_vfloat32_t cb,
                                  float *accum_rgb, int acc_plane, int acc_off,
                                  uint16_t *out_rgb565, int out_off,
                                  int px, int py, uint32_t sample_idx, float inv_spp,
                                  bool fuse_preview, bool write_out, int phase_stride)
{
    if (fuse_preview) {
        aie_tonemap_store_4px(cr, cg, cb, out_rgb565, out_off, px, py, phase_stride);
        return;
    }
    typedef aie_vfloat32_t aie_f4_alias_t __attribute__((may_alias, aligned(16)));
    float *pr = accum_rgb + acc_off;
    float *pg = pr + acc_plane;
    float *pb = pg + acc_plane;

    aie_vfloat32_t sr, sg, sb;
    if ((((uintptr_t)pr) & 15U) == 0U) {
        if (sample_idx == 0U) {
            sr = cr; sg = cg; sb = cb;
        } else {
            sr = _aie_faddw(*(const aie_f4_alias_t *)pr, cr);
            sg = _aie_faddw(*(const aie_f4_alias_t *)pg, cg);
            sb = _aie_faddw(*(const aie_f4_alias_t *)pb, cb);
        }
        *(aie_f4_alias_t *)pr = sr;
        *(aie_f4_alias_t *)pg = sg;
        *(aie_f4_alias_t *)pb = sb;
    } else {
        aie_f4_u ur, ug, ub, or_, og_, ob_;
        ur.v = cr; ug.v = cg; ub.v = cb;
        if (sample_idx == 0U) {
            for (int k = 0; k < 4; k++) {
                pr[k] = ur.f[k]; pg[k] = ug.f[k]; pb[k] = ub.f[k];
            }
            sr = cr; sg = cg; sb = cb;
        } else {
            for (int k = 0; k < 4; k++) {
                pr[k] += ur.f[k]; pg[k] += ug.f[k]; pb[k] += ub.f[k];
                or_.f[k] = pr[k]; og_.f[k] = pg[k]; ob_.f[k] = pb[k];
            }
            sr = or_.v; sg = og_.v; sb = ob_.v;
        }
    }

    if (write_out) {
        if (sample_idx == 0U) {
            aie_tonemap_store_4px(sr, sg, sb, out_rgb565, out_off, px, py, phase_stride);
        } else {
            aie_vfloat32_t v_inv = aie_splat_f(inv_spp);
            aie_tonemap_store_4px(_aie_fmulw(sr, v_inv),
                                  _aie_fmulw(sg, v_inv),
                                  _aie_fmulw(sb, v_inv),
                                  out_rgb565, out_off, px, py, phase_stride);
        }
    }
}

static inline aie_vfloat32_t aie_abs4(aie_vfloat32_t x)
{
    return (aie_vfloat32_t)_aie_andw((aie_vuint32_t)x, (aie_vuint32_t)_aie_mfcpuw(0x7fffffff));
}

static inline aie_vint32_t aie_floor4(aie_vfloat32_t u)
{
    aie_vint32_t i = _aie_ftruncsw(u);
    return aie_sel_i4(_aie_pfcltw(u, _aie_ffsiw(i)), _aie_subw(i, _aie_liw(1)), i);
}

static inline aie_vfloat32_t aie_checker_integral(aie_vfloat32_t u)
{
    /* The period starts at an even coordinate. Clear the low bit of the
     * truncated integer and adjust negative fractions that rounded up. */
    const aie_vint32_t whole = _aie_ftruncsw(u);
    const aie_vfloat32_t even = _aie_ffsiw((aie_vint32_t)_aie_andw(
        (aie_vuint32_t)whole, (aie_vuint32_t)_aie_liw(-2)));
    const aie_vfloat32_t start = aie_sel_f4(_aie_pfcltw(u, even),
        _aie_fsubw(even, aie_splat_f(2.0f)), even);
    const aie_vfloat32_t phase = _aie_fsubw(u, start);
    return _aie_fsubw(aie_splat_f(1.0f), aie_abs4(_aie_fsubw(phase, aie_splat_f(1.0f))));
}

/* Same normalized box integral as checker_axis, following four floor rays. */
static inline aie_vfloat32_t aie_checker_axis(aie_vfloat32_t u, aie_vfloat32_t width)
{
    aie_vfloat32_t zero = aie_splat_f(0.0f);
    aie_vbool32_t resolved = _aie_pfcltw(width, aie_splat_f(8.0f));
    if (!_aie_pcpop_b32(resolved)) return zero;
    aie_vfloat32_t h = _aie_fmulw(width, aie_splat_f(0.5f));
    aie_vfloat32_t integral = _aie_fsubw(aie_checker_integral(_aie_faddw(u,h)),
                                         aie_checker_integral(_aie_fsubw(u,h)));
    aie_vfloat32_t result = _aie_fmulw(integral, aie_rcp_positive_f4(_aie_fmaxw(width, aie_splat_f(0.002f))));
    aie_vbool32_t tiny = _aie_pfcltw(width, aie_splat_f(0.002f));
    if (_aie_pcpop_b32(tiny)) {
        aie_vint32_t parity = (aie_vint32_t)_aie_andw((aie_vuint32_t)aie_floor4(u),
                                                       (aie_vuint32_t)_aie_liw(1));
        aie_vfloat32_t sign = aie_sel_f4(_aie_pceqw(parity, _aie_liw(0)),
                                         aie_splat_f(1.0f), aie_splat_f(-1.0f));
        result = aie_sel_f4(tiny, sign, result);
    }
    return aie_sel_f4(resolved, result, zero);
}

static inline __attribute__((always_inline))
aie_vfloat32_t motion_visibility4_mask(const rt_prepared_scene_t *s,
        aie_vfloat32_t x, aie_vfloat32_t y, aie_vfloat32_t z, aie_vfloat32_t dx,
        aie_vfloat32_t dy, aie_vfloat32_t dz, aie_vfloat32_t inv_dist, unsigned mask, bool saver_floor)
{
    aie_vfloat32_t zero = aie_splat_f(0.0f), one = aie_splat_f(1.0f), vis = one;
    while (mask) {
        int i = first_sphere_in_mask(mask);
        mask &= mask - 1U;
        aie_vfloat32_t ox = _aie_fsubw(aie_splat_f(s->sp_center[i].x), x);
        aie_vfloat32_t oy = saver_floor ? aie_splat_f(s->saver_floor_to_caster_y[i])
                                    : _aie_fsubw(aie_splat_f(s->sp_center[i].y), y);
        aie_vfloat32_t oz = _aie_fsubw(aie_splat_f(s->sp_center[i].z), z);
        aie_vfloat32_t along = aie_fma(ox, dx, aie_fma(oy, dy, _aie_fmulw(oz, dz)));
        aie_vfloat32_t f = _aie_fmulw(along, inv_dist);
        aie_vbool32_t between = _aie_pand_b32(_aie_pfcltw(zero, f), _aie_pfcltw(f, one));
        if (!_aie_pcpop_b32(between)) continue;
        aie_vfloat32_t y2 = saver_floor ? aie_splat_f(s->saver_floor_to_caster_y2[i])
                                    : _aie_fmulw(oy, oy);
        aie_vfloat32_t rr = aie_fma(ox, ox, _aie_faddw(y2, _aie_fmulw(oz, oz)));
        aie_vfloat32_t edge = _aie_fsubw(aie_fnma(along, along, rr), aie_splat_f(s->sp_r2[i]));
        float width = saver_floor ? s->saver_shadow_band[i] : 2.0f * s->sp_r[i] * s->light_half_size;
        aie_vfloat32_t band = _aie_fmulw(f, aie_splat_f(width));
        between = _aie_pand_b32(between, _aie_pfcltw(edge, band));
        const unsigned shaded = (unsigned)_aie_pcpop_b32(between);
        if (!shaded) continue;
        const aie_vfloat32_t safe_band = _aie_fmaxw(band, aie_splat_f(1.e-8f));
        /* Inside the umbra, the old smoothstep clamps to zero. Leave
         * ample slack for the two Newton steps of the reciprocal. */
        if (saver_floor && shaded == 4U &&
            _aie_pcpop_b32(_aie_pfcltw(edge, _aie_fmulw(safe_band, aie_splat_f(-1.001f)))) == 4)
            return zero;
        aie_vfloat32_t u = aie_fma(_aie_fmulw(edge, aie_rcp_positive_f4(safe_band)),
                                   aie_splat_f(0.5f), aie_splat_f(0.5f));
        u = _aie_fminw(one, _aie_fmaxw(zero,u));
        aie_vfloat32_t smooth = _aie_fmulw(_aie_fmulw(u,u), aie_fnma(u,aie_splat_f(2),aie_splat_f(3)));
        vis = _aie_fminw(vis, aie_sel_f4(between, smooth, one));
        if (mask && saver_floor && !_aie_pcpop_b32(_aie_pfcltw(zero,vis))) return zero;
    }
    return vis;
}

static inline aie_vfloat32_t motion_visibility4(const rt_prepared_scene_t *s,
        aie_vfloat32_t x, aie_vfloat32_t y, aie_vfloat32_t z, aie_vfloat32_t dx,
        aie_vfloat32_t dy, aie_vfloat32_t dz, aie_vfloat32_t inv_dist, int omit)
{
    unsigned mask = s->enabled_mask;
    if (omit >= 0) {
        mask = s->saver_fast && s->refine_visibility_ready ?
            s->saver_shadow_mask[omit] : mask & ~(1U << omit);
    }
    return motion_visibility4_mask(s,x,y,z,dx,dy,dz,inv_dist,mask,false);
}

/* 4-wide AIE 2-level adaptive (16 -> 64 CMJ) physical area-light irradiance baker
 * for one 4-cell row packet inside the tight shadow map. */
static inline aie_vfloat32_t aie_bake_area_floor4(const rt_prepared_scene_t *s,
                                                  aie_vfloat32_t v_wx, aie_vfloat32_t v_wz,
                                                  const bool caster[RT_MAX_SPHERES])
{
    const aie_vfloat32_t v_zero = aie_splat_f(0.0f);
    const aie_vbool32_t v_true = _aie_pfceqw(v_zero, v_zero);
    const float ly = s->light_center.y - s->floor_y;
    const aie_vfloat32_t v_ly = aie_splat_f(ly);
    const aie_vfloat32_t v_ly2 = aie_splat_f(ly * ly);
    const aie_vfloat32_t v_wy = aie_splat_f(s->floor_y + RT_NORMAL_OFFSET);
    const aie_vfloat32_t v_035 = aie_splat_f(0.35f);
    const aie_vfloat32_t tmin_sh = aie_splat_f(RT_TMIN_SECONDARY);
    const aie_vfloat32_t sh_eps = aie_splat_f(RT_SHADOW_END_EPS);
    const float hs = s->light_half_size;
    const float scale64 = hs * (2.0f / 64.0f);
    const float base_lx = s->light_center.x - hs + 0.5f * scale64;
    const float base_lz = s->light_center.z - hs + 0.5f * scale64;

    aie_vfloat32_t ocx[RT_MAX_SPHERES], ocy[RT_MAX_SPHERES], ocz[RT_MAX_SPHERES], sc[RT_MAX_SPHERES];
    for (int i = 0; i < s->sphere_end; ++i) {
        if (!caster[i]) continue;
        ocx[i] = _aie_fsubw(v_wx, aie_splat_f(s->sp_center[i].x));
        ocy[i] = _aie_fsubw(v_wy, aie_splat_f(s->sp_center[i].y));
        ocz[i] = _aie_fsubw(v_wz, aie_splat_f(s->sp_center[i].z));
        sc[i] = _aie_fsubw(
            aie_fma(ocx[i], ocx[i], aie_fma(ocy[i], ocy[i], _aie_fmulw(ocz[i], ocz[i]))),
            aie_splat_f(s->sp_r2[i]));
    }

    aie_vfloat32_t sum16 = v_zero;
    aie_vbool32_t any_occ = _aie_pfcltw(v_zero, v_zero);
    aie_vbool32_t any_lit = any_occ;

    /* Pass 1: 4x4 = 16 stratified CMJ samples */
    for (int sz = 0; sz < 8; sz += 2) {
        for (int sx = 0; sx < 8; sx += 2) {
            const aie_vfloat32_t tlx = _aie_fsubw(
                aie_splat_f(base_lx + (float)(sx * 8 + s_cmj_perm_x[sz]) * scale64), v_wx);
            const aie_vfloat32_t tlz = _aie_fsubw(
                aie_splat_f(base_lz + (float)(sz * 8 + s_cmj_perm_z[sx]) * scale64), v_wz);
            const aie_vfloat32_t d2 = aie_fma(tlx, tlx, aie_fma(tlz, tlz, v_ly2));
            const aie_vfloat32_t inv_d = aie_rsqrt_f4(d2);
            const aie_vfloat32_t ldx = _aie_fmulw(tlx, inv_d);
            const aie_vfloat32_t ldy = _aie_fmulw(v_ly, inv_d);
            const aie_vfloat32_t ldz = _aie_fmulw(tlz, inv_d);
            const aie_vfloat32_t tmax_sh = _aie_fsubw(_aie_fmulw(d2, inv_d), sh_eps);
            aie_vbool32_t occ = _aie_pfcltw(v_zero, v_zero);
            for (int i = 0; i < s->sphere_end; ++i) {
                if (!caster[i]) continue;
                const aie_vfloat32_t sb = aie_fma(ocx[i], ldx, aie_fma(ocy[i], ldy, _aie_fmulw(ocz[i], ldz)));
                aie_vbool32_t m_toward = _aie_por_b32(_aie_pfcltw(sb, v_zero), _aie_pfcltw(sc[i], v_zero));
                if (!_aie_pcpop_b32(m_toward)) continue;
                const aie_vfloat32_t sdisc = _aie_fsubw(_aie_fmulw(sb, sb), sc[i]);
                aie_vbool32_t md = _aie_pand_b32(m_toward, _aie_pfclew(v_zero, sdisc));
                if (_aie_pcpop_b32(md)) {
                    const aie_vfloat32_t ssq = aie_sqrt_f4(sdisc);
                    const aie_vfloat32_t sneg_b = _aie_fsubw(v_zero, sb);
                    const aie_vfloat32_t st0 = _aie_fsubw(sneg_b, ssq);
                    const aie_vfloat32_t st1 = _aie_faddw(sneg_b, ssq);
                    aie_vbool32_t h0 = _aie_pand_b32(_aie_pfcltw(tmin_sh, st0), _aie_pfcltw(st0, tmax_sh));
                    aie_vbool32_t h1 = _aie_pand_b32(_aie_pfcltw(tmin_sh, st1), _aie_pfcltw(st1, tmax_sh));
                    occ = _aie_por_b32(occ, _aie_pand_b32(md, _aie_por_b32(h0, h1)));
                }
            }
            any_occ = _aie_por_b32(any_occ, occ);
            any_lit = _aie_por_b32(any_lit, aie_not_b32(v_true, occ));
            const aie_vfloat32_t a = _aie_fmulw(_aie_fmulw(ldy, ldy), aie_rcp_f4(_aie_faddw(d2, v_035)));
            sum16 = _aie_faddw(sum16, aie_sel_f4(occ, v_zero, a));
        }
    }

    if (!_aie_pcpop_b32(_aie_pand_b32(any_occ, any_lit))) {
        return _aie_fmulw(sum16, aie_splat_f(1.0f / 16.0f));
    }

    /* Pass 2: Penumbra packet -> refine with remaining 48 CMJ samples to full 8x8 = 64! */
    aie_vfloat32_t sum64 = sum16;
    for (int sz = 0; sz < 8; ++sz) {
        for (int sx = 0; sx < 8; ++sx) {
            if (((sx | sz) & 1) == 0) continue;
            const aie_vfloat32_t tlx = _aie_fsubw(
                aie_splat_f(base_lx + (float)(sx * 8 + s_cmj_perm_x[sz]) * scale64), v_wx);
            const aie_vfloat32_t tlz = _aie_fsubw(
                aie_splat_f(base_lz + (float)(sz * 8 + s_cmj_perm_z[sx]) * scale64), v_wz);
            const aie_vfloat32_t d2 = aie_fma(tlx, tlx, aie_fma(tlz, tlz, v_ly2));
            const aie_vfloat32_t inv_d = aie_rsqrt_f4(d2);
            const aie_vfloat32_t ldx = _aie_fmulw(tlx, inv_d);
            const aie_vfloat32_t ldy = _aie_fmulw(v_ly, inv_d);
            const aie_vfloat32_t ldz = _aie_fmulw(tlz, inv_d);
            const aie_vfloat32_t tmax_sh = _aie_fsubw(_aie_fmulw(d2, inv_d), sh_eps);
            aie_vbool32_t occ = _aie_pfcltw(v_zero, v_zero);
            for (int i = 0; i < s->sphere_end; ++i) {
                if (!caster[i]) continue;
                const aie_vfloat32_t sb = aie_fma(ocx[i], ldx, aie_fma(ocy[i], ldy, _aie_fmulw(ocz[i], ldz)));
                aie_vbool32_t m_toward = _aie_por_b32(_aie_pfcltw(sb, v_zero), _aie_pfcltw(sc[i], v_zero));
                if (!_aie_pcpop_b32(m_toward)) continue;
                const aie_vfloat32_t sdisc = _aie_fsubw(_aie_fmulw(sb, sb), sc[i]);
                aie_vbool32_t md = _aie_pand_b32(m_toward, _aie_pfclew(v_zero, sdisc));
                if (_aie_pcpop_b32(md)) {
                    const aie_vfloat32_t ssq = aie_sqrt_f4(sdisc);
                    const aie_vfloat32_t sneg_b = _aie_fsubw(v_zero, sb);
                    const aie_vfloat32_t st0 = _aie_fsubw(sneg_b, ssq);
                    const aie_vfloat32_t st1 = _aie_faddw(sneg_b, ssq);
                    aie_vbool32_t h0 = _aie_pand_b32(_aie_pfcltw(tmin_sh, st0), _aie_pfcltw(st0, tmax_sh));
                    aie_vbool32_t h1 = _aie_pand_b32(_aie_pfcltw(tmin_sh, st1), _aie_pfcltw(st1, tmax_sh));
                    occ = _aie_por_b32(occ, _aie_pand_b32(md, _aie_por_b32(h0, h1)));
                }
            }
            const aie_vfloat32_t a = _aie_fmulw(_aie_fmulw(ldy, ldy), aie_rcp_f4(_aie_faddw(d2, v_035)));
            sum64 = _aie_faddw(sum64, aie_sel_f4(occ, v_zero, a));
        }
    }
    return _aie_fmulw(sum64, aie_splat_f(1.0f / 64.0f));
}

RT_HOT void rt_prepare_floor_cache(const rt_prepared_scene_t *s, rt_floor_cache_t *cache)
{
    cache->has_shadow_grid = false;
    cache->shadow_bounds = false;
    if (s->light_center.y <= s->floor_y) {
        memset(cache->value, 0, sizeof(cache->value));
        return;
    }

    float sp_x0[RT_MAX_SPHERES], sp_x1[RT_MAX_SPHERES];
    float sp_z0[RT_MAX_SPHERES], sp_z1[RT_MAX_SPHERES];
    bool sp_valid[RT_MAX_SPHERES];
    const bool area_box = compute_area_floor_shadow_boxes(
        s, sp_x0, sp_x1, sp_z0, sp_z1, sp_valid,
        &cache->shadow_x0, &cache->shadow_x1, &cache->shadow_z0, &cache->shadow_z1);

    if (!area_box) {
        floor_shadow_bounds(s, cache);
    } else {
        cache->shadow_bounds = true;
        cache->has_shadow_grid = true;
        cache->shadow_inv_dx = (float)(RT_SHADOW_GRID - 1) / (cache->shadow_x1 - cache->shadow_x0);
        cache->shadow_inv_dz = (float)(RT_SHADOW_GRID - 1) / (cache->shadow_z1 - cache->shadow_z0);
    }

    const bool cull = cache->shadow_bounds;
    const float ly = s->light_center.y - s->floor_y;
    const float ly2 = ly * ly;
    float wx_arr[RT_FLOOR_GRID + 4] __attribute__((aligned(16)));
    float x2_arr[RT_FLOOR_GRID + 4] __attribute__((aligned(16)));
    for (int x = 0; x < RT_FLOOR_GRID; ++x) {
        float wx = (x - 64) * 0.125f;
        float dx = s->light_center.x - wx;
        wx_arr[x] = wx;
        x2_arr[x] = dx * dx;
    }
    typedef aie_vfloat32_t aie_f4_t __attribute__((may_alias, aligned(16)));
    const aie_vfloat32_t v_ly = aie_splat_f(ly);
    const aie_vfloat32_t v_ly2 = aie_splat_f(ly2);
    const aie_vfloat32_t v_lx = aie_splat_f(s->light_center.x);
    const aie_vfloat32_t v_fy_off = aie_splat_f(s->floor_y + RT_NORMAL_OFFSET);
    const aie_vfloat32_t v_035 = aie_splat_f(0.35f);

    for (int z = 0; z < RT_FLOOR_GRID; ++z) {
        const float wz = (z - 64) * 0.125f;
        const float dz = s->light_center.z - wz;
        const float z2 = dz * dz;
        const aie_vfloat32_t v_wz = aie_splat_f(wz);
        const aie_vfloat32_t v_dz = aie_splat_f(dz);
        const aie_vfloat32_t v_ly2_z2 = aie_splat_f(ly2 + z2);
        const bool shadow_row = !cache->has_shadow_grid && s->shadows_enabled &&
            (!cull || (wz >= cache->shadow_z0 && wz <= cache->shadow_z1));
        float *row = cache->value[z];
        int x = 0;
        for (; x + 4 <= RT_FLOOR_GRID; x += 4) {
            const aie_vfloat32_t v_x2 = *(const aie_f4_t *)(x2_arr + x);
            const aie_vfloat32_t v_d2 = _aie_faddw(v_x2, v_ly2_z2);
            aie_vfloat32_t val = _aie_fmulw(v_ly2, aie_rcp_f4(_aie_fmulw(v_d2, _aie_faddw(v_d2, v_035))));
            const bool shadow4 = shadow_row &&
                (!cull || (wx_arr[x + 3] >= cache->shadow_x0 && wx_arr[x] <= cache->shadow_x1));
            if (shadow4) {
                const aie_vfloat32_t v_wx = *(const aie_f4_t *)(wx_arr + x);
                const aie_vfloat32_t v_inv = aie_rsqrt_f4(v_d2);
                const aie_vfloat32_t v_vis = motion_visibility4(
                    s, v_wx, v_fy_off, v_wz,
                    _aie_fmulw(_aie_fsubw(v_lx, v_wx), v_inv),
                    _aie_fmulw(v_ly, v_inv),
                    _aie_fmulw(v_dz, v_inv), v_inv, -1);
                val = _aie_fmulw(val, v_vis);
            }
            aie_f4_u out = {.v = val};
            row[x + 0] = out.f[0];
            row[x + 1] = out.f[1];
            row[x + 2] = out.f[2];
            row[x + 3] = out.f[3];
        }
        for (; x < RT_FLOOR_GRID; ++x) {
            const float wx = wx_arr[x];
            const bool shadow = shadow_row &&
                (!cull || (wx >= cache->shadow_x0 && wx <= cache->shadow_x1));
            if (!shadow) {
                float d2 = (x2_arr[x] + ly2) + z2;
                row[x] = ly2 / (d2 * (d2 + 0.35f));
            } else {
                row[x] = floor_irradiance(s, wx, wz, true);
            }
        }
    }

    if (cache->has_shadow_grid) {
        const float dx_step = (cache->shadow_x1 - cache->shadow_x0) / (float)(RT_SHADOW_GRID - 1);
        const float dz_step = (cache->shadow_z1 - cache->shadow_z0) / (float)(RT_SHADOW_GRID - 1);
        float swx[RT_SHADOW_GRID + 4] __attribute__((aligned(16)));
        float sx2[RT_SHADOW_GRID + 4] __attribute__((aligned(16)));
        for (int ix = 0; ix < RT_SHADOW_GRID; ++ix) {
            float wx = cache->shadow_x0 + (float)ix * dx_step;
            float dx = s->light_center.x - wx;
            swx[ix] = wx;
            sx2[ix] = dx * dx;
        }
        for (int iz = 0; iz < RT_SHADOW_GRID; ++iz) {
            const float wz = cache->shadow_z0 + (float)iz * dz_step;
            const float dz = s->light_center.z - wz;
            const float z2 = dz * dz;
            const aie_vfloat32_t v_wz = aie_splat_f(wz);
            const aie_vfloat32_t v_ly2_z2 = aie_splat_f(ly2 + z2);
            bool row_sp[RT_MAX_SPHERES];
            bool any_row_sp = false;
            for (int i = 0; i < s->sphere_end; ++i) {
                row_sp[i] = sp_valid[i] && (wz >= sp_z0[i] && wz <= sp_z1[i]);
                if (row_sp[i]) any_row_sp = true;
            }
            float *srow = cache->shadow[iz];
            int ix = 0;
            for (; ix + 4 <= RT_SHADOW_GRID; ix += 4) {
                bool caster[RT_MAX_SPHERES];
                bool any_c = false;
                if (any_row_sp) {
                    for (int i = 0; i < s->sphere_end; ++i) {
                        caster[i] = row_sp[i] && (swx[ix + 3] >= sp_x0[i] && swx[ix] <= sp_x1[i]);
                        if (caster[i]) any_c = true;
                    }
                }
                aie_vfloat32_t val;
                if (!any_c) {
                    const aie_vfloat32_t v_d2 = _aie_faddw(*(const aie_f4_t *)(sx2 + ix), v_ly2_z2);
                    val = _aie_fmulw(v_ly2, aie_rcp_f4(_aie_fmulw(v_d2, _aie_faddw(v_d2, v_035))));
                } else {
                    val = aie_bake_area_floor4(s, *(const aie_f4_t *)(swx + ix), v_wz, caster);
                }
                aie_f4_u out = {.v = val};
                srow[ix + 0] = out.f[0];
                srow[ix + 1] = out.f[1];
                srow[ix + 2] = out.f[2];
                srow[ix + 3] = out.f[3];
            }
            for (; ix < RT_SHADOW_GRID; ++ix) {
                bool caster[RT_MAX_SPHERES];
                bool any_c = false;
                if (any_row_sp) {
                    for (int i = 0; i < s->sphere_end; ++i) {
                        caster[i] = row_sp[i] && (swx[ix] >= sp_x0[i] && swx[ix] <= sp_x1[i]);
                        if (caster[i]) any_c = true;
                    }
                }
                if (!any_c) {
                    float d2 = (sx2[ix] + ly2) + z2;
                    srow[ix] = ly2 / (d2 * (d2 + 0.35f));
                } else {
                    srow[ix] = eval_area_floor_scalar_adaptive(s, swx[ix], wz, caster);
                }
            }
        }
    }
}

static inline aie_vfloat32_t aie_cached_floor(const rt_prepared_scene_t *s, aie_vfloat32_t hx,
                                             aie_vfloat32_t hz)
{
    const rt_floor_cache_t *cache = s->floor_cache;
    const aie_vfloat32_t zero = aie_splat_f(0.0f);
    if (cache->has_shadow_grid) {
        const aie_vfloat32_t su = _aie_fmulw(_aie_fsubw(hx, aie_splat_f(cache->shadow_x0)),
                                             aie_splat_f(cache->shadow_inv_dx));
        const aie_vfloat32_t sv = _aie_fmulw(_aie_fsubw(hz, aie_splat_f(cache->shadow_z0)),
                                             aie_splat_f(cache->shadow_inv_dz));
        const aie_vfloat32_t send = aie_splat_f((float)(RT_SHADOW_GRID - 1));
        aie_vbool32_t in_sh = _aie_pand_b32(
            _aie_pand_b32(_aie_pfclew(zero, su), _aie_pfcltw(su, send)),
            _aie_pand_b32(_aie_pfclew(zero, sv), _aie_pfcltw(sv, send)));
        unsigned sh_pop = (unsigned)_aie_pcpop_b32(in_sh);
        if (sh_pop == 4U) {
            aie_i4_u ix = {.v = _aie_ftruncsw(su)};
            aie_i4_u iz = {.v = _aie_ftruncsw(sv)};
            aie_vfloat32_t fx = _aie_fsubw(su, _aie_ffsiw(ix.v));
            aie_vfloat32_t fz = _aie_fsubw(sv, _aie_ffsiw(iz.v));
            aie_f4_u a0, a1, b0, b1;
            aie_i4_u cell = {.v = (aie_vint32_t)_aie_orw(
                (aie_vuint32_t)_aie_slliw(iz.v, 7), (aie_vuint32_t)ix.v)};
            if (((cell.i[0] ^ cell.i[1]) | (cell.i[0] ^ cell.i[2]) |
                 (cell.i[0] ^ cell.i[3])) == 0) {
                const float *a = &cache->shadow[iz.i[0]][ix.i[0]];
                const float *b = &cache->shadow[iz.i[0] + 1][ix.i[0]];
                a0.v = aie_splat_f(a[0]);
                a1.v = aie_splat_f(a[1]);
                b0.v = aie_splat_f(b[0]);
                b1.v = aie_splat_f(b[1]);
            } else {
                for (int k = 0; k < 4; ++k) {
                    const float *a = &cache->shadow[iz.i[k]][ix.i[k]];
                    const float *b = &cache->shadow[iz.i[k] + 1][ix.i[k]];
                    a0.f[k] = a[0];
                    a1.f[k] = a[1];
                    b0.f[k] = b[0];
                    b1.f[k] = b[1];
                }
            }
            aie_vfloat32_t a = aie_fma(fx, _aie_fsubw(a1.v, a0.v), a0.v);
            aie_vfloat32_t b = aie_fma(fx, _aie_fsubw(b1.v, b0.v), b0.v);
            return aie_fma(fz, _aie_fsubw(b, a), a);
        } else if (sh_pop != 0U) {
            aie_f4_u x = {.v = hx}, z = {.v = hz}, value;
            for (int k = 0; k < 4; ++k) value.f[k] = cached_floor(s, x.f[k], z.f[k]);
            return value.v;
        }
    }

    /* Gather four cached neighborhoods, then interpolate in the ray packet.
     * Outside the grid the original analytic irradiance is still evaluated. */
    aie_vfloat32_t u = aie_fma(hx, aie_splat_f(8.0f), aie_splat_f(64.0f));
    aie_vfloat32_t v = aie_fma(hz, aie_splat_f(8.0f), aie_splat_f(64.0f));
    aie_vfloat32_t end = aie_splat_f((float)(RT_FLOOR_GRID-1));
    aie_vbool32_t inside = _aie_pand_b32(
        _aie_pand_b32(_aie_pfclew(zero,u), _aie_pfcltw(u,end)),
        _aie_pand_b32(_aie_pfclew(zero,v), _aie_pfcltw(v,end)));
    if (_aie_pcpop_b32(inside) == 4) {
        aie_i4_u ix = {.v = _aie_ftruncsw(u)};
        aie_i4_u iz = {.v = _aie_ftruncsw(v)};
        aie_vfloat32_t fx = _aie_fsubw(u,_aie_ffsiw(ix.v)), fz = _aie_fsubw(v,_aie_ffsiw(iz.v));
        aie_f4_u a0, a1, b0, b1;
        /* Adjacent rays often share a cell. Gather its four vertices once
         * while retaining the independent weights for all four lanes. */
        aie_i4_u cell = {.v = (aie_vint32_t)_aie_orw(
            (aie_vuint32_t)_aie_slliw(iz.v, 7), (aie_vuint32_t)ix.v)};
        if (((cell.i[0] ^ cell.i[1]) | (cell.i[0] ^ cell.i[2]) |
             (cell.i[0] ^ cell.i[3])) == 0) {
            const float *a = &cache->value[iz.i[0]][ix.i[0]];
            const float *b = &cache->value[iz.i[0] + 1][ix.i[0]];
            a0.v = aie_splat_f(a[0]);
            a1.v = aie_splat_f(a[1]);
            b0.v = aie_splat_f(b[0]);
            b1.v = aie_splat_f(b[1]);
        } else {
            for (int k = 0; k < 4; ++k) {
                const float *a = &cache->value[iz.i[k]][ix.i[k]];
                const float *b = &cache->value[iz.i[k] + 1][ix.i[k]];
                a0.f[k] = a[0];
                a1.f[k] = a[1];
                b0.f[k] = b[0];
                b1.f[k] = b[1];
            }
        }
        aie_vfloat32_t a = aie_fma(fx,_aie_fsubw(a1.v,a0.v),a0.v);
        aie_vfloat32_t b = aie_fma(fx,_aie_fsubw(b1.v,b0.v),b0.v);
        return aie_fma(fz,_aie_fsubw(b,a),a);
    }
    aie_f4_u x = {.v=hx}, z = {.v=hz}, value;
    for (int k=0; k<4; ++k) value.f[k] = cached_floor(s,x.f[k],z.f[k]);
    return value.v;
}

static inline void aie_studio_strip(const rt_prepared_scene_t *s, aie_vfloat32_t dx,
                                    aie_vfloat32_t dy, aie_vfloat32_t dz,
                                    aie_vfloat32_t *r, aie_vfloat32_t *g, aie_vfloat32_t *b)
{
    if (!s->studio || !_aie_pcpop_b32(_aie_pfcltw(aie_splat_f(0.02f), dz))) return;
    aie_vfloat32_t zero = aie_splat_f(0.0f);
    aie_vfloat32_t u = aie_fnma(aie_splat_f(-0.92f + 0.32f*s->light_center.x), dz, dx);
    aie_vfloat32_t side = _aie_fsubw(_aie_fmulw(aie_splat_f(0.23f + 0.10f*s->light_half_size), dz), aie_abs4(u));
    if (s->saver_fast && !_aie_pcpop_b32(_aie_pfcltw(zero,side))) return;
    aie_vfloat32_t v = aie_fnma(aie_splat_f(0.64f + 0.12f*s->light_center.z), dz, dy);
    aie_vfloat32_t cap = _aie_fsubw(_aie_fmulw(aie_splat_f(0.88f), dz), aie_abs4(v));
    aie_vfloat32_t edge = _aie_fmulw(_aie_fminw(side, cap), aie_splat_f(55.0f));
    aie_vfloat32_t visible = _aie_fminw(aie_splat_f(1.0f), _aie_fmaxw(zero, edge));
    aie_vfloat32_t stripe = aie_sel_f4(_aie_pfcltw(aie_splat_f(0.02f),dz),visible,zero);
    *r = aie_fma(stripe, aie_splat_f(1.50f), *r);
    *g = aie_fma(stripe, aie_splat_f(1.70f), *g);
    *b = aie_fma(stripe, aie_splat_f(1.85f), *b);
}

/* Preserve the scalar grouping for three-term dot products. */
static inline aie_vfloat32_t mirror_dot(aie_vfloat32_t x, aie_vfloat32_t y, aie_vfloat32_t z,
                                        aie_vfloat32_t a, aie_vfloat32_t b, aie_vfloat32_t c)
{
    return _aie_faddw(_aie_faddw(_aie_fmulw(x,a),_aie_fmulw(y,b)),_aie_fmulw(z,c));
}

typedef struct {
    aie_vfloat32_t x, y, z, c;
} rt_aie_shadow_origin_t;

static inline rt_aie_shadow_origin_t aie_shadow_origin(
    const rt_prepared_scene_t *s, int i, aie_vfloat32_t x, aie_vfloat32_t y, aie_vfloat32_t z)
{
    rt_aie_shadow_origin_t o;
    o.x = _aie_fsubw(x,aie_splat_f(s->sp_center[i].x));
    o.y = _aie_fsubw(y,aie_splat_f(s->sp_center[i].y));
    o.z = _aie_fsubw(z,aie_splat_f(s->sp_center[i].z));
    o.c = _aie_fsubw(aie_fma(o.x,o.x,aie_fma(o.y,o.y,_aie_fmulw(o.z,o.z))),
                     aie_splat_f(s->sp_r2[i]));
    return o;
}

static inline aie_vbool32_t aie_shadow_hit(rt_aie_shadow_origin_t o,
    aie_vfloat32_t x, aie_vfloat32_t y, aie_vfloat32_t z,
    aie_vfloat32_t tmax, aie_vbool32_t live)
{
    const aie_vfloat32_t zero = aie_splat_f(0.0f);
    const aie_vfloat32_t tmin = aie_splat_f(RT_TMIN_SECONDARY);
    aie_vfloat32_t b = aie_fma(o.x,x,aie_fma(o.y,y,_aie_fmulw(o.z,z)));
    aie_vfloat32_t disc = _aie_fsubw(_aie_fmulw(b,b),o.c);
    aie_vbool32_t possible = _aie_pand_b32(live,_aie_pfclew(zero,disc));
    if (!_aie_pcpop_b32(possible)) return possible;
    aie_vfloat32_t root = aie_sqrt_f4(disc);
    aie_vfloat32_t neg_b = _aie_fsubw(zero,b);
    aie_vfloat32_t near = _aie_fsubw(neg_b,root);
    aie_vfloat32_t far = _aie_faddw(neg_b,root);
    aie_vfloat32_t t = aie_sel_f4(_aie_pfcltw(tmin,near),near,far);
    return _aie_pand_b32(possible,_aie_pand_b32(_aie_pfcltw(tmin,t),_aie_pfcltw(t,tmax)));
}

static void aie_air_rail_albedo(aie_vfloat32_t x, aie_vfloat32_t z,
                                aie_vfloat32_t *r, aie_vfloat32_t *g, aie_vfloat32_t *b)
{
    aie_vbool32_t on_rail = _aie_pand_b32(_aie_pfcltw(aie_splat_f(RT_SAVER_JET_X_MIN),x),
                                        _aie_pfcltw(x,aie_splat_f(RT_SAVER_JET_X_MAX)));
    if (!_aie_pcpop_b32(on_rail)) return;
    aie_f4_u hx = {.v=x}, hz = {.v=z};
    aie_f4_u cr = {.v=*r}, cg = {.v=*g}, cb = {.v=*b};
    for (unsigned lane = 0; lane < 4; ++lane) {
        rt_vec3_t color = air_rail_albedo(v3(cr.f[lane],cg.f[lane],cb.f[lane]),
                                          hx.f[lane],hz.f[lane]);
        cr.f[lane] = color.x; cg.f[lane] = color.y; cb.f[lane] = color.z;
    }
    *r = cr.v; *g = cg.v; *b = cb.v;
}

/* Shared 4-wide AIE floor direct-lighting evaluator for both primary floor and
 * mirror-reflected floor packets:
 * - Culls against world-space area-light shadow bounds (zero shadow rays outside).
 * - Inside shadow bounds during area-light refine, evaluates 4 stratified 8x8 CMJ
 *   + 16x16 Blue-Noise shadow sub-samples with hoisted caster oc/sc (64 shadow samples @ 16spp!). */
static inline aie_vfloat32_t aie_eval_floor_area_irradiance(
    const rt_prepared_scene_t *s,
    aie_vfloat32_t hx, aie_vfloat32_t hy, aie_vfloat32_t hz,
    int px, int py, uint32_t sample_idx, bool area_light,
    rt_light_hash_cache_t *hcache, int pkt_idx,
    unsigned tile_casters, bool spans_checked,
    rt_ray_counts_t *counts)
{
    const aie_vfloat32_t v_zero = aie_splat_f(0.0f);
    const float tly_s = s->light_center.y - s->floor_y;
    if (!(tly_s > 0.0f)) return v_zero;

    unsigned caster_mask = tile_casters;
    if (!spans_checked && caster_mask && s->saver_fast && s->saver_shadow_x.scale > 0.0f) {
        const rt_shadow_axis_t *xs = &s->saver_shadow_x, *zs = &s->saver_shadow_z;
        aie_vbool32_t in_x = _aie_pand_b32(_aie_pfclew(aie_splat_f(xs->lo),hx),
                                           _aie_pfclew(hx,aie_splat_f(xs->hi)));
        aie_vbool32_t in_z = _aie_pand_b32(_aie_pfclew(aie_splat_f(zs->lo),hz),
                                           _aie_pfclew(hz,aie_splat_f(zs->hi)));
        if (!_aie_pcpop_b32(_aie_pand_b32(in_x,in_z))) caster_mask &= s->saver_shadow_unbounded;
    }
    for (unsigned pending = spans_checked ? 0U : caster_mask; pending; pending &= pending - 1U) {
        int i = first_sphere_in_mask(pending);
        if (!s->refine_sh_world[i]) continue;
        aie_vbool32_t in_x = _aie_pand_b32(_aie_pfclew(aie_splat_f(s->refine_sh_x0[i]),hx),
                                          _aie_pfclew(hx,aie_splat_f(s->refine_sh_x1[i])));
        if (!_aie_pcpop_b32(in_x)) { caster_mask &= ~(1U << i); continue; }
        aie_vbool32_t in_z = _aie_pand_b32(_aie_pfclew(aie_splat_f(s->refine_sh_z0[i]),hz),
                                          _aie_pfclew(hz,aie_splat_f(s->refine_sh_z1[i])));
        if (!_aie_pcpop_b32(_aie_pand_b32(in_x,in_z))) caster_mask &= ~(1U << i);
    }

    aie_vfloat32_t bx = v_zero, bz = v_zero;
    if (area_light) {
        aie_blue_noise_cached(px, py, hcache, pkt_idx, &bx, &bz);
    }

    if (!s->motion && !caster_mask) {
        /* Unshadowed floor packet: analytic ldy^2 = tly^2 / dist2 -> skip rsqrt & shadow rays! */
        aie_vfloat32_t lpx, lpz;
        if (!area_light) {
            lpx = aie_splat_f(s->light_center.x);
            lpz = aie_splat_f(s->light_center.z);
        } else {
            aie_light_sub_pos(s, bx, bz, sample_idx, 0U, &lpx, &lpz);
        }
        const aie_vfloat32_t tlx = _aie_fsubw(lpx, hx);
        const aie_vfloat32_t tlz = _aie_fsubw(lpz, hz);
        const aie_vfloat32_t tly2 = aie_splat_f(tly_s * tly_s);
        const aie_vfloat32_t dist2 = aie_fma(tlx, tlx, aie_fma(tlz, tlz, tly2));
        if (s->shadows_enabled) counts->shadow_rays += 4U;
        return _aie_fmulw(tly2, aie_rcp_f4(_aie_fmulw(dist2, _aie_faddw(dist2, aie_splat_f(0.35f)))));
    }

    const aie_vfloat32_t tly = aie_splat_f(tly_s);
    const aie_vfloat32_t v_035 = aie_splat_f(0.35f);

    if (!s->motion && area_light && s->shadows_enabled) {
        /* Hoist sphere-relative origin & c across all 4 stratified shadow sub-samples! */
        aie_vfloat32_t ocx_a[RT_MAX_SPHERES], ocy_a[RT_MAX_SPHERES], ocz_a[RT_MAX_SPHERES], sc_a[RT_MAX_SPHERES];
        for (unsigned pending = caster_mask; pending; pending &= pending - 1U) {
            int i = first_sphere_in_mask(pending);
            ocx_a[i] = _aie_fsubw(hx, aie_splat_f(s->sp_center[i].x));
            ocy_a[i] = _aie_fsubw(hy, aie_splat_f(s->sp_center[i].y));
            ocz_a[i] = _aie_fsubw(hz, aie_splat_f(s->sp_center[i].z));
            sc_a[i] = _aie_fsubw(
                aie_fma(ocx_a[i], ocx_a[i], aie_fma(ocy_a[i], ocy_a[i], _aie_fmulw(ocz_a[i], ocz_a[i]))),
                aie_splat_f(s->sp_r2[i]));
        }
        const aie_vfloat32_t tmin_sh = aie_splat_f(RT_TMIN_SECONDARY);
        const aie_vfloat32_t sh_eps = aie_splat_f(RT_SHADOW_END_EPS);
        aie_vfloat32_t sum_atten = v_zero;
        counts->shadow_rays += 4U * RT_SHADOW_SUBSAMPLES;

        for (uint32_t sub = 0; sub < RT_SHADOW_SUBSAMPLES; ++sub) {
            aie_vfloat32_t lpx, lpz;
            aie_light_sub_pos(s, bx, bz, sample_idx, sub, &lpx, &lpz);
            const aie_vfloat32_t tlx = _aie_fsubw(lpx, hx);
            const aie_vfloat32_t tlz = _aie_fsubw(lpz, hz);
            const aie_vfloat32_t dist2 = aie_fma(tlx, tlx, aie_fma(tly, tly, _aie_fmulw(tlz, tlz)));
            const aie_vfloat32_t inv_d = aie_rsqrt_f4(dist2);
            const aie_vfloat32_t ldx = _aie_fmulw(tlx, inv_d);
            const aie_vfloat32_t ldy = _aie_fmulw(tly, inv_d);
            const aie_vfloat32_t ldz = _aie_fmulw(tlz, inv_d);
            const aie_vfloat32_t tmax_sh = _aie_fsubw(_aie_fmulw(dist2, inv_d), sh_eps);

            aie_vbool32_t occ = _aie_pfcltw(v_zero, v_zero);
            for (unsigned pending = caster_mask; pending; pending &= pending - 1U) {
                int i = first_sphere_in_mask(pending);
                const aie_vfloat32_t sb = aie_fma(ocx_a[i], ldx, aie_fma(ocy_a[i], ldy, _aie_fmulw(ocz_a[i], ldz)));
                aie_vbool32_t m_toward = _aie_por_b32(_aie_pfcltw(sb, v_zero), _aie_pfcltw(sc_a[i], v_zero));
                if (!_aie_pcpop_b32(m_toward)) continue;
                const aie_vfloat32_t sdisc = _aie_fsubw(_aie_fmulw(sb, sb), sc_a[i]);
                aie_vbool32_t md = _aie_pand_b32(m_toward, _aie_pfclew(v_zero, sdisc));
                if (_aie_pcpop_b32(md)) {
                    const aie_vfloat32_t ssq = aie_sqrt_f4(sdisc);
                    const aie_vfloat32_t sneg_b = _aie_fsubw(v_zero, sb);
                    const aie_vfloat32_t st0 = _aie_fsubw(sneg_b, ssq);
                    const aie_vfloat32_t st1 = _aie_faddw(sneg_b, ssq);
                    aie_vbool32_t h0 = _aie_pand_b32(_aie_pfcltw(tmin_sh, st0), _aie_pfcltw(st0, tmax_sh));
                    aie_vbool32_t h1 = _aie_pand_b32(_aie_pfcltw(tmin_sh, st1), _aie_pfcltw(st1, tmax_sh));
                    occ = _aie_por_b32(occ, _aie_pand_b32(md, _aie_por_b32(h0, h1)));
                }
            }
            const aie_vfloat32_t a = _aie_fmulw(_aie_fmulw(ldy, ldy), aie_rcp_positive_f4(_aie_faddw(dist2, v_035)));
            sum_atten = _aie_faddw(sum_atten, aie_sel_f4(occ, v_zero, a));
        }
        return _aie_fmulw(sum_atten, aie_splat_f(1.0f / (float)RT_SHADOW_SUBSAMPLES));
    }

    /* Motion (light-drag) or non-area-light single shadow ray path */
    aie_vfloat32_t lpx, lpz;
    if (!area_light) {
        lpx = aie_splat_f(s->light_center.x);
        lpz = aie_splat_f(s->light_center.z);
    } else {
        aie_light_sub_pos(s, bx, bz, sample_idx, 0U, &lpx, &lpz);
    }
    const aie_vfloat32_t tlx = _aie_fsubw(lpx, hx);
    const aie_vfloat32_t tlz = _aie_fsubw(lpz, hz);
    const aie_vfloat32_t dist2 = aie_fma(tlx, tlx, aie_fma(tly, tly, _aie_fmulw(tlz, tlz)));
    const aie_vfloat32_t inv_d = aie_rsqrt_f4(dist2);
    const aie_vfloat32_t ldy = _aie_fmulw(tly, inv_d);
    if (s->saver_fast && !caster_mask) {
        if (s->shadows_enabled) counts->shadow_rays += 4U;
        return _aie_fmulw(_aie_fmulw(ldy, ldy), aie_rcp_positive_f4(_aie_faddw(dist2, v_035)));
    }

    const aie_vfloat32_t ldx = _aie_fmulw(tlx, inv_d);
    const aie_vfloat32_t ldz = _aie_fmulw(tlz, inv_d);
    aie_vbool32_t occ = _aie_pfcltw(v_zero, v_zero);
    aie_vfloat32_t visibility = aie_splat_f(1.0f);
    if (s->motion && s->shadows_enabled) {
        if (s->saver_fast && s->refine_visibility_ready) {
            visibility = motion_visibility4_mask(s,hx,hy,hz,ldx,ldy,ldz,inv_d,caster_mask,true);
        } else {
            visibility = motion_visibility4_mask(s,hx,hy,hz,ldx,ldy,ldz,inv_d,caster_mask,false);
        }
        counts->shadow_rays += 4U;
    } else if (s->shadows_enabled) {
        const aie_vfloat32_t tmax_sh = _aie_fsubw(_aie_fmulw(dist2, inv_d), aie_splat_f(RT_SHADOW_END_EPS));
        const aie_vfloat32_t tmin_sh = aie_splat_f(RT_TMIN_SECONDARY);
        counts->shadow_rays += 4U;
        for (unsigned pending = caster_mask; pending; pending &= pending - 1U) {
            int i = first_sphere_in_mask(pending);
            const aie_vfloat32_t ocx = _aie_fsubw(hx, aie_splat_f(s->sp_center[i].x));
            const aie_vfloat32_t ocy = _aie_fsubw(hy, aie_splat_f(s->sp_center[i].y));
            const aie_vfloat32_t ocz = _aie_fsubw(hz, aie_splat_f(s->sp_center[i].z));
            const aie_vfloat32_t sb = aie_fma(ocx, ldx, aie_fma(ocy, ldy, _aie_fmulw(ocz, ldz)));
            const aie_vfloat32_t sc = _aie_fsubw(
                aie_fma(ocx, ocx, aie_fma(ocy, ocy, _aie_fmulw(ocz, ocz))),
                aie_splat_f(s->sp_r2[i]));
            aie_vbool32_t m_toward = _aie_por_b32(_aie_pfcltw(sb, v_zero), _aie_pfcltw(sc, v_zero));
            if (!_aie_pcpop_b32(m_toward)) continue;
            const aie_vfloat32_t sdisc = _aie_fsubw(_aie_fmulw(sb, sb), sc);
            aie_vbool32_t md = _aie_pand_b32(m_toward, _aie_pfclew(v_zero, sdisc));
            if (_aie_pcpop_b32(md)) {
                const aie_vfloat32_t ssq = aie_sqrt_f4(sdisc);
                const aie_vfloat32_t sneg_b = _aie_fsubw(v_zero, sb);
                const aie_vfloat32_t st0 = _aie_fsubw(sneg_b, ssq);
                const aie_vfloat32_t st1 = _aie_faddw(sneg_b, ssq);
                aie_vbool32_t h0 = _aie_pand_b32(_aie_pfcltw(tmin_sh, st0), _aie_pfcltw(st0, tmax_sh));
                aie_vbool32_t h1 = _aie_pand_b32(_aie_pfcltw(tmin_sh, st1), _aie_pfcltw(st1, tmax_sh));
                occ = _aie_por_b32(occ, _aie_pand_b32(md, _aie_por_b32(h0, h1)));
            }
        }
    }
    const aie_vfloat32_t atten = _aie_fmulw(_aie_fmulw(ldy, ldy), aie_rcp_positive_f4(_aie_faddw(dist2, v_035)));
    return aie_sel_f4(occ, v_zero, _aie_fmulw(atten, visibility));
}

static RT_HOT inline void aie_shade_floor_packet(const rt_prepared_scene_t *s,
                                             aie_vfloat32_t fhx, aie_vfloat32_t fhz,
                                             aie_vfloat32_t rx, aie_vfloat32_t ry, aie_vfloat32_t rz,
                                             aie_vfloat32_t dist, aie_vfloat32_t inv_ry,
                                             int px, int py, uint32_t sample_idx, bool area_light,
                                             rt_light_hash_cache_t *hcache, int pkt_idx,
                                             aie_vfloat32_t *cr, aie_vfloat32_t *cg, aie_vfloat32_t *cb,
                                             rt_ray_counts_t *counts)
{
    const aie_vfloat32_t zero = aie_splat_f(0.0f), one = aie_splat_f(1.0f);
    aie_vfloat32_t irr;
    if (s->floor_cache) {
        irr = aie_cached_floor(s, fhx, fhz);
    } else {
        irr = aie_eval_floor_area_irradiance(
            s, fhx, aie_splat_f(s->floor_y + RT_NORMAL_OFFSET), fhz,
            px, py, sample_idx, area_light, hcache, pkt_idx, s->shadows_enabled ? s->enabled_mask : 0U, false, counts);
    }

    const aie_vfloat32_t scale = aie_splat_f(s->floor_inv_tile);
    const aie_vfloat32_t step = _aie_fmulw(dist, aie_splat_f(s->pixel_angle * s->floor_inv_tile));
    const aie_vfloat32_t inv_ay = _aie_fminw(_aie_fsubw(zero, inv_ry), aie_splat_f(100.0f));
    const aie_vfloat32_t proj = _aie_fmulw(step, inv_ay);
    const aie_vfloat32_t cx_f = aie_checker_axis(_aie_fmulw(fhx, scale), aie_fma(aie_abs4(rx), proj, step));
    const aie_vfloat32_t cz_f = aie_checker_axis(_aie_fmulw(fhz, scale), aie_fma(aie_abs4(rz), proj, step));
    const aie_vfloat32_t mix = aie_fma(_aie_fmulw(cx_f, cz_f), aie_splat_f(0.5f), aie_splat_f(0.5f));
    aie_vfloat32_t ar = aie_fma(mix, aie_splat_f(s->floor_light.x - s->floor_dark.x), aie_splat_f(s->floor_dark.x));
    aie_vfloat32_t ag = aie_fma(mix, aie_splat_f(s->floor_light.y - s->floor_dark.y), aie_splat_f(s->floor_dark.y));
    aie_vfloat32_t ab = aie_fma(mix, aie_splat_f(s->floor_light.z - s->floor_dark.z), aie_splat_f(s->floor_dark.z));
    if (s->saver_ramp) aie_air_rail_albedo(fhx,fhz,&ar,&ag,&ab);
    aie_vfloat32_t fr = _aie_fmulw(ar, aie_fma(irr, aie_splat_f(s->light_radiance.x), aie_splat_f(0.16f)));
    aie_vfloat32_t fg = _aie_fmulw(ag, aie_fma(irr, aie_splat_f(s->light_radiance.y), aie_splat_f(0.18f)));
    aie_vfloat32_t fb = _aie_fmulw(ab, aie_fma(irr, aie_splat_f(s->light_radiance.z), aie_splat_f(0.22f)));

    const aie_vfloat32_t fog = _aie_fminw(one, _aie_fmaxw(zero,
        _aie_fmulw(_aie_fsubw(dist, aie_splat_f(10.0f)), aie_splat_f(0.035f))));
    if (_aie_pcpop_b32(_aie_pfcltw(zero, fog))) {
        const aie_vfloat32_t sky = _aie_fminw(one,
            _aie_fmaxw(zero, aie_fma(ry, aie_splat_f(0.75f), aie_splat_f(0.25f))));
        aie_vfloat32_t bgr = aie_fma(aie_splat_f(s->bg_delta.x), sky, aie_splat_f(s->bg_horizon.x));
        aie_vfloat32_t bgg = aie_fma(aie_splat_f(s->bg_delta.y), sky, aie_splat_f(s->bg_horizon.y));
        aie_vfloat32_t bgb = aie_fma(aie_splat_f(s->bg_delta.z), sky, aie_splat_f(s->bg_horizon.z));
        aie_studio_strip(s, rx, ry, rz, &bgr, &bgg, &bgb);
        fr = aie_fma(fog, _aie_fsubw(bgr, fr), fr);
        fg = aie_fma(fog, _aie_fsubw(bgg, fg), fg);
        fb = aie_fma(fog, _aie_fsubw(bgb, fb), fb);
    }
    *cr = fr;
    *cg = fg;
    *cb = fb;
}

static inline unsigned prune_mirror_direction(const rt_prepared_scene_t *s,
                                               unsigned enabled, int axis,
                                               aie_vfloat32_t direction)
{
    const aie_vfloat32_t zero = aie_splat_f(0.0f);
    const unsigned positive = s->saver_reflect_positive[axis];
    const unsigned negative = s->saver_reflect_negative[axis];
    if ((enabled & positive) && _aie_pcpop_b32(_aie_pfclew(zero,direction)) == 4)
        enabled &= ~positive;
    if ((enabled & negative) && _aie_pcpop_b32(_aie_pfclew(direction,zero)) == 4)
        enabled &= ~negative;
    return enabled;
}

/* Prove that all four secondary rays see clear sky or only the floor.
 * Keep the existing scalar material path for mixed packets and possible
 * sphere/light hits so near-silhouette tie handling and warm-sphere
 * reflection accounting remain exact. */
static RT_HOT bool aie_shade_clear_mirror(const rt_prepared_scene_t *s,
                           aie_vfloat32_t dx, aie_vfloat32_t dy, aie_vfloat32_t dz,
                           aie_vfloat32_t t,
                           int px, int py, uint32_t sample_idx, bool area_light,
                           rt_light_hash_cache_t *hcache, int pkt_idx,
                           aie_vfloat32_t *cr, aie_vfloat32_t *cg, aie_vfloat32_t *cb,
                           rt_ray_counts_t *counts)
{
    const aie_vfloat32_t zero = aie_splat_f(0.0f), one = aie_splat_f(1.0f);
    const aie_vfloat32_t hx = aie_fma(dx,t,aie_splat_f(s->cam_pos.x));
    const aie_vfloat32_t hy = aie_fma(dy,t,aie_splat_f(s->cam_pos.y));
    const aie_vfloat32_t hz = aie_fma(dz,t,aie_splat_f(s->cam_pos.z));
    const aie_vfloat32_t ir = aie_splat_f(s->sp_inv_r[0]);
    aie_vfloat32_t nx = _aie_fmulw(_aie_fsubw(hx,aie_splat_f(s->sp_center[0].x)),ir);
    aie_vfloat32_t ny = _aie_fmulw(_aie_fsubw(hy,aie_splat_f(s->sp_center[0].y)),ir);
    aie_vfloat32_t nz = _aie_fmulw(_aie_fsubw(hz,aie_splat_f(s->sp_center[0].z)),ir);
    const aie_vfloat32_t d = mirror_dot(nx,ny,nz,dx,dy,dz);
    if (_aie_pcpop_b32(_aie_pfcltw(aie_splat_f(-1.0e-4f),d))) return false;
    const aie_vfloat32_t k = _aie_fmulw(aie_splat_f(2.0f),d);
    aie_vfloat32_t rx = aie_fnma(nx,k,dx);
    aie_vfloat32_t ry = aie_fnma(ny,k,dy);
    aie_vfloat32_t rz = aie_fnma(nz,k,dz);
    const aie_vfloat32_t e = aie_splat_f(RT_NORMAL_OFFSET);
    const aie_vfloat32_t ox = aie_fma(nx,e,hx);
    const aie_vfloat32_t oy = aie_fma(ny,e,hy);
    const aie_vfloat32_t oz = aie_fma(nz,e,hz);
    unsigned down = (unsigned)_aie_pcpop_b32(_aie_pfcltw(ry,zero));
    bool floor = false;
    if (s->floor_enabled) {
        if (_aie_pcpop_b32(_aie_pfclew(oy,aie_splat_f(s->floor_y)))) return false;
        if (down) {
            if (down != 4U) return false;
            if (!s->floor_cache && s->light_center.y <= s->floor_y + 1.0e-4f) return false;
            floor = true;
        }
    }

    /* Miss tests use the unnormalized direction. The discriminant is then
     * b*b - a*c. The padding keeps grazing cases on the scalar path. */
    const aie_vfloat32_t len2 = mirror_dot(rx,ry,rz,rx,ry,rz);
    unsigned enabled = s->enabled_mask;
    if (s->saver_fast && s->refine_visibility_ready) {
        /* A point outside its own sphere moving outwards cannot strike that
         * sphere again. Keep the original miss test for near-tangent rays. */
        aie_vfloat32_t nn = mirror_dot(nx,ny,nz,nx,ny,nz);
        if (_aie_pcpop_b32(_aie_pfcltw(aie_splat_f(s->saver_mirror_min_normal2),nn)) == 4)
            enabled &= ~1U;
        if (s->saver_reflect_aie && s->sphere_end > 4 &&
            _aie_pcpop_b32(_aie_pfclew(nn,aie_splat_f(rt_mirror_normal_limit*rt_mirror_normal_limit))) == 4) {
            enabled = prune_mirror_direction(s,enabled,0,rx);
            if (down == 4U) enabled &= ~s->saver_reflect_negative[1];
            else if (!down) enabled &= ~s->saver_reflect_positive[1];
            enabled = prune_mirror_direction(s,enabled,2,rz);
        }
    }
    for (; enabled; enabled &= enabled-1U) {
        int i = first_sphere_in_mask(enabled);
        const aie_vfloat32_t cx = _aie_fsubw(ox,aie_splat_f(s->sp_center[i].x));
        const aie_vfloat32_t cy = _aie_fsubw(oy,aie_splat_f(s->sp_center[i].y));
        const aie_vfloat32_t cz = _aie_fsubw(oz,aie_splat_f(s->sp_center[i].z));
        const aie_vfloat32_t c = _aie_fsubw(mirror_dot(cx,cy,cz,cx,cy,cz),aie_splat_f(s->sp_r2[i]));
        const aie_vfloat32_t b = mirror_dot(cx,cy,cz,rx,ry,rz);
        const aie_vfloat32_t eps = aie_splat_f(1.0e-4f);
        aie_vbool32_t outside_away = _aie_pand_b32(_aie_pfcltw(eps,c),_aie_pfcltw(eps,b));
        if (_aie_pcpop_b32(outside_away) == 4) continue;
        const aie_vfloat32_t det = aie_fnma(c,len2,_aie_fmulw(b,b));
        if (_aie_pcpop_b32(_aie_por_b32(outside_away,
                _aie_pfcltw(det,aie_splat_f(-1.e-4f)))) != 4) return false;
    }
    if (!floor && s->light_visible) {
        const aie_vfloat32_t h = _aie_fsubw(aie_splat_f(s->light_center.y),oy);
        const aie_vfloat32_t x = _aie_fsubw(aie_splat_f(s->light_center.x),ox);
        const aie_vfloat32_t z = _aie_fsubw(aie_splat_f(s->light_center.z),oz);
        const aie_vfloat32_t px_d = aie_abs4(aie_fnma(h,rx,_aie_fmulw(x,ry)));
        const aie_vfloat32_t pz_d = aie_abs4(aie_fnma(h,rz,_aie_fmulw(z,ry)));
        const aie_vfloat32_t bound = aie_fma(ry,aie_splat_f(s->light_half_size),aie_splat_f(1.e-4f));
        aie_vbool32_t toward = _aie_pand_b32(_aie_pfcltw(zero,ry),_aie_pfcltw(zero,h));
        if (_aie_pcpop_b32(_aie_pand_b32(toward,
                _aie_pand_b32(_aie_pfclew(px_d,bound),_aie_pfclew(pz_d,bound))))) return false;
    }

    const aie_vfloat32_t inv_len = aie_rsqrt_f4(len2);
    rx = _aie_fmulw(rx, inv_len);
    ry = _aie_fmulw(ry, inv_len);
    rz = _aie_fmulw(rz, inv_len);
    if (floor) {
        if (_aie_pcpop_b32(_aie_pfcltw(ry, aie_splat_f(-1.0e-6f))) != 4) return false;
        const aie_vfloat32_t inv_ry = aie_rcp_f4(ry);
        const aie_vfloat32_t dist = _aie_fmulw(_aie_fsubw(aie_splat_f(s->floor_y), oy), inv_ry);
        if (_aie_pcpop_b32(_aie_pand_b32(
                _aie_pfcltw(aie_splat_f(RT_TMIN_SECONDARY), dist),
                _aie_pfcltw(dist, aie_splat_f(RT_TMAX_SCENE)))) != 4) {
            return false;
        }
        const aie_vfloat32_t fhx = aie_fma(rx, dist, ox);
        const aie_vfloat32_t fhz = aie_fma(rz, dist, oz);

        aie_shade_floor_packet(s,fhx,fhz,rx,ry,rz,dist,inv_ry,px,py,sample_idx,
                               area_light,hcache,pkt_idx,cr,cg,cb,counts);
    } else {
        const aie_vfloat32_t sky = _aie_fminw(one,
            _aie_fmaxw(zero,aie_fma(ry,aie_splat_f(0.75f),aie_splat_f(0.25f))));
        *cr = aie_fma(aie_splat_f(s->bg_delta.x),sky,aie_splat_f(s->bg_horizon.x));
        *cg = aie_fma(aie_splat_f(s->bg_delta.y),sky,aie_splat_f(s->bg_horizon.y));
        *cb = aie_fma(aie_splat_f(s->bg_delta.z),sky,aie_splat_f(s->bg_horizon.z));
        aie_studio_strip(s,rx,ry,rz,cr,cg,cb);
    }
    const aie_vfloat32_t f = _aie_fsubw(one,_aie_fminw(one,_aie_fsubw(zero,d)));
    const aie_vfloat32_t fres = aie_fma(_aie_fmulw(_aie_fmulw(aie_splat_f(0.08f),f),f),
                                       f,aie_splat_f(0.04f));
    const aie_vfloat32_t kr = aie_splat_f(s->sp_reflect[0]);
    *cr = aie_fma(fres,aie_splat_f(0.25f),_aie_fmulw(_aie_fmulw(*cr,aie_splat_f(s->sp_albedo[0].x)),kr));
    *cg = aie_fma(fres,aie_splat_f(0.28f),_aie_fmulw(_aie_fmulw(*cg,aie_splat_f(s->sp_albedo[0].y)),kr));
    *cb = aie_fma(fres,aie_splat_f(0.34f),_aie_fmulw(_aie_fmulw(*cb,aie_splat_f(s->sp_albedo[0].z)),kr));
    return true;
}

typedef aie_vfloat32_t rt_view_vec4_t __attribute__((may_alias,aligned(16)));

/* These packets contained only downward camera rays hitting the floor.
 * Moving an overhead emitter cannot change their primary hit. */
static RT_HOT void aie_cached_view_floor(const rt_prepared_scene_t *s,
                                         const rt_floor_view_t *view,
                                         const rt_floor_view_packet_t *p,
                                         aie_vfloat32_t *r, aie_vfloat32_t *g, aie_vfloat32_t *b,
                                         rt_ray_counts_t *counts)
{
    const aie_vfloat32_t zero = aie_splat_f(0.0f);
    const aie_vfloat32_t hx = *(const rt_view_vec4_t *)p->hx;
    const aie_vfloat32_t hz = *(const rt_view_vec4_t *)p->hz;
    const aie_vfloat32_t lx = _aie_fsubw(aie_splat_f(s->light_center.x), hx);
    const float ly_s = s->light_center.y - s->floor_y;
    const aie_vfloat32_t lz = _aie_fsubw(aie_splat_f(s->light_center.z), hz);
    const aie_vfloat32_t ly2 = aie_splat_f(ly_s * ly_s);
    const aie_vfloat32_t dist2 = aie_fma(lx, lx, aie_fma(lz, lz, ly2));

    bool need_shadow = s->shadows_enabled;
    if (need_shadow && view && view->shadow_bounds) {
        aie_vbool32_t in_x = _aie_pand_b32(_aie_pfclew(aie_splat_f(view->shadow_x0), hx),
                                           _aie_pfclew(hx, aie_splat_f(view->shadow_x1)));
        aie_vbool32_t in_z = _aie_pand_b32(_aie_pfclew(aie_splat_f(view->shadow_z0), hz),
                                           _aie_pfclew(hz, aie_splat_f(view->shadow_z1)));
        need_shadow = (_aie_pcpop_b32(_aie_pand_b32(in_x, in_z)) != 0);
    }

    aie_vfloat32_t atten;
    if (!need_shadow) {
        if (s->shadows_enabled) counts->shadow_rays += 4U;
        atten = (ly_s > 0.0f)
            ? _aie_fmulw(ly2, aie_rcp_f4(_aie_fmulw(dist2, _aie_faddw(dist2, aie_splat_f(0.35f)))))
            : zero;
    } else {
        const aie_vfloat32_t ly = aie_splat_f(ly_s);
        const aie_vfloat32_t inv = aie_rsqrt_f4(dist2);
        const aie_vfloat32_t ldy = _aie_fmulw(ly, inv);
        aie_vfloat32_t visibility = motion_visibility4(
            s, hx, aie_splat_f(s->floor_y + RT_NORMAL_OFFSET), hz,
            _aie_fmulw(lx, inv), ldy, _aie_fmulw(lz, inv), inv, -1);
        counts->shadow_rays += 4U;
        const aie_vfloat32_t py = _aie_fmaxw(zero, ldy);
        atten = _aie_fmulw(
            _aie_fmulw(_aie_fmulw(py, py), aie_rcp_positive_f4(_aie_faddw(dist2, aie_splat_f(0.35f)))),
            visibility);
    }
    const aie_vfloat32_t mix = *(const rt_view_vec4_t *)p->mix;
    const aie_vfloat32_t albr = aie_fma(mix, aie_splat_f(s->floor_light.x - s->floor_dark.x), aie_splat_f(s->floor_dark.x));
    const aie_vfloat32_t albg = aie_fma(mix, aie_splat_f(s->floor_light.y - s->floor_dark.y), aie_splat_f(s->floor_dark.y));
    const aie_vfloat32_t albb = aie_fma(mix, aie_splat_f(s->floor_light.z - s->floor_dark.z), aie_splat_f(s->floor_dark.z));
    *r = _aie_fmulw(albr,aie_fma(atten,aie_splat_f(s->light_radiance.x),aie_splat_f(0.16f)));
    *g = _aie_fmulw(albg,aie_fma(atten,aie_splat_f(s->light_radiance.y),aie_splat_f(0.18f)));
    *b = _aie_fmulw(albb,aie_fma(atten,aie_splat_f(s->light_radiance.z),aie_splat_f(0.22f)));
    const aie_vfloat32_t fog = *(const rt_view_vec4_t *)p->fog;
    if (_aie_pcpop_b32(_aie_pfcltw(zero,fog))) {
        const aie_vfloat32_t dy = *(const rt_view_vec4_t *)p->dy;
        const aie_vfloat32_t tbg = _aie_fminw(aie_splat_f(1.0f),
            _aie_fmaxw(zero,aie_fma(dy,aie_splat_f(0.75f),aie_splat_f(0.25f))));
        aie_vfloat32_t br = aie_fma(aie_splat_f(s->bg_delta.x),tbg,aie_splat_f(s->bg_horizon.x));
        aie_vfloat32_t bg = aie_fma(aie_splat_f(s->bg_delta.y),tbg,aie_splat_f(s->bg_horizon.y));
        aie_vfloat32_t bb = aie_fma(aie_splat_f(s->bg_delta.z),tbg,aie_splat_f(s->bg_horizon.z));
        aie_studio_strip(s,*(const rt_view_vec4_t *)p->dx,dy,*(const rt_view_vec4_t *)p->dz,&br,&bg,&bb);
        *r = aie_fma(_aie_fsubw(br,*r),fog,*r);
        *g = aie_fma(_aie_fsubw(bg,*g),fog,*g);
        *b = aie_fma(_aie_fsubw(bb,*b),fog,*b);
    }
}

static RT_HOT inline aie_vfloat32_t aie_motion_diffuse_atten(const rt_prepared_scene_t *s,
                                                      aie_vfloat32_t hx, aie_vfloat32_t hy, aie_vfloat32_t hz,
                                                      aie_vfloat32_t nx, aie_vfloat32_t ny, aie_vfloat32_t nz,
                                                      aie_vfloat32_t tly, int material, bool prune_casters,
                                                      rt_ray_counts_t *counts)
{
    const aie_vfloat32_t v_zero = aie_splat_f(0.0f);
    /* Single center soft-visibility + lightweight 2x2 area-light wrap on the
     * diffuse sphere: matches settled 16spp terminator at minimal frame cost. */
    const aie_vfloat32_t tcx = _aie_fsubw(aie_splat_f(s->light_center.x), hx);
    const aie_vfloat32_t tcz = _aie_fsubw(aie_splat_f(s->light_center.z), hz);
    const aie_vfloat32_t v_035 = aie_splat_f(0.35f);
    const aie_vbool32_t m_up = _aie_pfcltw(v_zero, tly);
    const unsigned lit = (unsigned)_aie_pcpop_b32(m_up);
    if (s->shadows_enabled) counts->shadow_rays += lit;
    if (!lit) return v_zero;
    const aie_vfloat32_t ny_tly = _aie_fmulw(ny, tly);
    const aie_vfloat32_t qh = aie_splat_f(0.5f * s->light_half_size);
    const aie_vfloat32_t tlx0 = _aie_fsubw(tcx, qh);
    const aie_vfloat32_t tlx1 = _aie_faddw(tcx, qh);
    const aie_vfloat32_t tlz0 = _aie_fsubw(tcz, qh);
    const aie_vfloat32_t tlz1 = _aie_faddw(tcz, qh);
    const aie_vfloat32_t nx0 = _aie_fmulw(nx, tlx0);
    const aie_vfloat32_t nx1 = _aie_fmulw(nx, tlx1);
    const aie_vfloat32_t nz0 = _aie_faddw(_aie_fmulw(nz, tlz0), ny_tly);
    const aie_vfloat32_t nz1 = _aie_faddw(_aie_fmulw(nz, tlz1), ny_tly);

    const aie_vfloat32_t max_dot = _aie_faddw(_aie_fmaxw(nx0,nx1), _aie_fmaxw(nz0,nz1));
    if (prune_casters && !_aie_pcpop_b32(_aie_pand_b32(m_up,_aie_pfcltw(v_zero,max_dot))))
        return v_zero;

    aie_vfloat32_t visibility = aie_splat_f(1.0f);
    if (s->shadows_enabled &&
        (!prune_casters || !s->refine_visibility_ready || s->saver_shadow_mask[material])) {
        const aie_vfloat32_t d2_c = aie_fma(tcx, tcx, aie_fma(tly, tly, _aie_fmulw(tcz, tcz)));
        const aie_vfloat32_t inv_c = aie_rsqrt_f4(d2_c);
        const aie_vfloat32_t offset = aie_splat_f(RT_NORMAL_OFFSET);
        visibility = motion_visibility4(s, aie_fma(nx,offset,hx),
                                        aie_fma(ny,offset,hy), aie_fma(nz,offset,hz),
                                        _aie_fmulw(tcx, inv_c),
                                        _aie_fmulw(tly, inv_c),
                                        _aie_fmulw(tcz, inv_c), inv_c, material);
        if (prune_casters && !_aie_pcpop_b32(_aie_pand_b32(m_up,_aie_pfcltw(v_zero,visibility))))
            return v_zero;
    }

    /* A packet known to be dark does not need these four sample distances. */
    const aie_vfloat32_t tly2 = _aie_fmulw(tly, tly);
    const aie_vfloat32_t x0_2 = _aie_fmulw(tlx0, tlx0);
    const aie_vfloat32_t x1_2 = _aie_fmulw(tlx1, tlx1);
    const aie_vfloat32_t z0_2 = _aie_faddw(_aie_fmulw(tlz0, tlz0), tly2);
    const aie_vfloat32_t z1_2 = _aie_faddw(_aie_fmulw(tlz1, tlz1), tly2);
    /* ndotl * ldy / (d2 + 0.35) = max(0, dot(n, to_l)) * tly / (d2 * (d2 + 0.35)). */
    const aie_vfloat32_t d00 = _aie_faddw(x0_2, z0_2);
    const aie_vfloat32_t d10 = _aie_faddw(x1_2, z0_2);
    const aie_vfloat32_t d01 = _aie_faddw(x0_2, z1_2);
    const aie_vfloat32_t d11 = _aie_faddw(x1_2, z1_2);
    aie_vfloat32_t sum_a = _aie_fmulw(_aie_fmaxw(v_zero, _aie_faddw(nx0, nz0)),
                                      aie_rcp_positive_f4(_aie_fmulw(d00, _aie_faddw(d00, v_035))));
    sum_a = aie_fma(_aie_fmaxw(v_zero, _aie_faddw(nx1, nz0)),
                    aie_rcp_positive_f4(_aie_fmulw(d10, _aie_faddw(d10, v_035))), sum_a);
    sum_a = aie_fma(_aie_fmaxw(v_zero, _aie_faddw(nx0, nz1)),
                    aie_rcp_positive_f4(_aie_fmulw(d01, _aie_faddw(d01, v_035))), sum_a);
    sum_a = aie_fma(_aie_fmaxw(v_zero, _aie_faddw(nx1, nz1)),
                    aie_rcp_positive_f4(_aie_fmulw(d11, _aie_faddw(d11, v_035))), sum_a);
    return aie_sel_f4(m_up,
                       _aie_fmulw(_aie_fmulw(sum_a, tly), _aie_fmulw(aie_splat_f(0.25f), visibility)),
                       v_zero);
}

#define RT_SHADOW_SPAN_PACKETS 16U

static inline void clip_floor_shadow_axis(float minimum, float maximum, float camera,
                                          float ray, float inverse_delta, float inverse_t,
                                          float *left, float *right)
{
    float shift = ray*inverse_delta;
    float scale = inverse_t*inverse_delta;
    /* Keep extra world-space slack for normalized ray rounding. */
    float a = (minimum-camera-0.025f)*scale-shift;
    float b = (maximum-camera+0.025f)*scale-shift;
    *left = rt_fp_fmaxf(*left,rt_fp_fminf(a,b)-2.0f);
    *right = rt_fp_fminf(*right,rt_fp_fmaxf(a,b)+2.0f);
}

static inline void mark_floor_shadow_spans(const rt_prepared_scene_t *s,
                                            int x0, int x1, int y, unsigned casters,
                                            float row_x, float row_z, float inverse_x,
                                            float inverse_z, float inverse_t,
                                            uint8_t *edges)
{
    for (; casters; casters &= casters-1U) {
        int i = first_sphere_in_mask(casters);
        const rt_screen_rect_t *r = &s->floor_shadow[i];
        if (y < r->top || y >= r->bottom) continue;
        float left = rt_fp_fmaxf((float)x0,(float)r->left);
        float right = rt_fp_fminf((float)x1,(float)r->right);
        if (inverse_t > 0.0f && s->refine_sh_world[i]) {
            if (inverse_x != 0.0f)
                clip_floor_shadow_axis(s->refine_sh_x0[i],s->refine_sh_x1[i],s->cam_pos.x,
                                       row_x,inverse_x,inverse_t,&left,&right);
            if (inverse_z != 0.0f)
                clip_floor_shadow_axis(s->refine_sh_z0[i],s->refine_sh_z1[i],s->cam_pos.z,
                                       row_z,inverse_z,inverse_t,&left,&right);
        }
        if (!(left < right)) continue;
        unsigned first = (unsigned)(left-(float)x0)/4U;
        unsigned end = ((unsigned)(right-(float)x0+0.9999f)+3U)/4U;
        uint8_t bit = (uint8_t)(1U << i);
        edges[first] ^= bit;
        edges[end] ^= bit;
    }
}

#endif /* RT_HAVE_AIE */

bool rt_prepare_saver_shadow_band(const rt_prepared_scene_t *s, int y0, int y1,
                                  rt_saver_shadow_band_t *band)
{
#if RT_HAVE_AIE
    if (!s->saver_fast || !s->refine_visibility_ready || !s->floor_enabled ||
        !s->shadows_enabled || s->sphere_end <= 4 || s->ray_du.y != 0.0f ||
        s->cam_minus_floor_y <= 0.0f || s->width <= 0 ||
        s->width > RT_PORTRAIT_FINE_W_MAX || (s->width & 3) ||
        y0 < 0 || y1 > s->height || y1 <= y0 || y1-y0 > RT_SAVER_SHADOW_BAND_ROWS)
        return false;

    const unsigned packets = (unsigned)s->width / 4U;
    const float inv_x = rt_fp_fabsf(s->ray_du.x) > 1.e-6f ? 1.0f/s->ray_du.x : 0.0f;
    const float inv_z = rt_fp_fabsf(s->ray_du.z) > 1.e-6f ? 1.0f/s->ray_du.z : 0.0f;
    const float inv_height = 1.0f/s->cam_minus_floor_y;
    band->y0 = y0;
    band->y1 = y1;
    for (int y = y0; y < y1; ++y) {
        const float v = (float)y + 0.5f;
        const float ray_y = s->ray_tl.y + v*s->ray_dv.y;
        uint8_t *row = band->caster[y-y0];
        if (ray_y >= -1.e-6f) {
            memset(row,0,packets);
            continue;
        }

        uint8_t edges[RT_PORTRAIT_FINE_W_MAX / 4 + 1] = {0};
        const float ray_x = s->ray_tl.x + v*s->ray_dv.x;
        const float ray_z = s->ray_tl.z + v*s->ray_dv.z;
        const float inverse_t = ray_y < -0.025f ? -ray_y*inv_height : 0.0f;
        mark_floor_shadow_spans(s,0,s->width,y,s->enabled_mask,ray_x,ray_z,
                                inv_x,inv_z,inverse_t,edges);
        uint8_t casters = 0;
        for (unsigned p = 0; p < packets; ++p) {
            casters ^= edges[p];
            row[p] = casters;
        }
    }
    return true;
#else
    (void)s; (void)y0; (void)y1; (void)band;
    return false;
#endif
}

#if RT_HAVE_AIE

/* Specialize the shared packet renderer so ordinary camera frames compile
 * without geometry-cache branches and keep their existing hot loop. */
static RT_HOT inline __attribute__((always_inline))
void rt_render_tile_aie_kernel(const rt_prepared_scene_t *s, const rt_tile_job_t *job,
                               float *accum_rgb, uint16_t *out_rgb565,
                               rt_ray_counts_t *counts, const rt_floor_view_t *view,
                               rt_light_hash_cache_t *hcache, bool local_acc,
                               bool refine, bool panel_output, bool saver)
{
    const int x0 = job->x0, y0 = job->y0;
    const int x1 = job->x1, y1 = job->y1;
    const int w = s->width;
    const int plane_stride = s->width * s->height;
    const int acc_plane = local_acc ? 256 : plane_stride;
    const uint32_t sample_idx = saver ? 0U : job->sample_idx;
    const bool area_light = !saver && job->area_light_sample;
    const bool jitter = !saver && job->subpixel_jitter && (sample_idx > 0U);
    const bool fuse_preview = saver || (job->fuse_preview_rgb565 && (out_rgb565 != NULL));
    const bool write_out = saver || ((job->write_rgb565 || panel_output) && (out_rgb565 != NULL));
    const bool phased = panel_output || (fuse_preview && s->motion);
    const int phase_stride = saver || s->saver_rgb ? -1 : (phased ? plane_stride : 0);
    const float inv_spp = (job->total_samples > 0U) ? (1.0f / (float)job->total_samples) : 1.0f;

    const aie_vfloat32_t v_dux = aie_splat_f(s->ray_du.x);
    const aie_vfloat32_t v_duy = aie_splat_f(s->ray_du.y);
    const aie_vfloat32_t v_duz = aie_splat_f(s->ray_du.z);
    const aie_vfloat32_t v_tmin = aie_splat_f(RT_TMIN_PRIMARY);
    const aie_vfloat32_t v_tmax = aie_splat_f(RT_TMAX_SCENE);
    const aie_vfloat32_t v_zero = aie_splat_f(0.0f);
    const aie_vbool32_t  v_true = _aie_pfceqw(v_zero, v_zero);
    const aie_vfloat32_t v_eps_y = aie_splat_f(1e-6f);
    const aie_vfloat32_t v_neg_eps_y = aie_splat_f(-1e-6f);
    const aie_vfloat32_t v_neg_cam_fy = aie_splat_f(-s->cam_minus_floor_y);
    const bool floor_below_camera = saver && s->cam_minus_floor_y > 0.0f;
    const aie_vfloat32_t v_floor_reach = floor_below_camera
        ? aie_splat_f(-s->cam_minus_floor_y * RT_PLANE_ORDER_MARGIN) : v_zero;
    const aie_f4_u u_lane_off = {.f = {0.5f, 1.5f, 2.5f, 3.5f}};
    const aie_vfloat32_t v_lane_off = u_lane_off.v;
    /* A saver tile visits the same columns on every row. Cache just the
     * varying axes when the vertical direction has no horizontal term. */
    aie_vfloat32_t column_x[RT_SHADOW_SPAN_PACKETS], column_z[RT_SHADOW_SPAN_PACKETS];
    const bool cache_columns = saver && s->ray_du.y == 0.0f &&
                               x1-x0 <= (int)(4U*RT_SHADOW_SPAN_PACKETS);
    if (cache_columns) {
        for (int px = x0; px+4 <= x1; px += 4) {
            const unsigned column = (unsigned)(px-x0)/4U;
            const aie_vfloat32_t u = _aie_faddw(aie_splat_f((float)px),v_lane_off);
            column_x[column] = _aie_fmulw(u,v_dux);
            column_z[column] = _aie_fmulw(u,v_duz);
        }
    }
    const bool populate_view = view && view->fill;
    const bool reuse_view = view && !view->fill;
    rt_floor_view_packet_t *view_packets = view ? view->packets : NULL;
    uint8_t *view_valid = view ? view->valid : NULL;
    const aie_vfloat32_t floor_dir_min = aie_splat_f(0.01f);
    const aie_vfloat32_t floor_dir_inv_max = aie_splat_f(100.0f);

    const bool refine_visibility = refine && s->refine_visibility_ready;
    const bool shadow_cull = (refine_visibility || (s->motion && s->refine_visibility_ready)) && s->cam_minus_floor_y > 0.0f;
    const bool light_cull = s->motion || refine_visibility;
    const bool shadow_spans = saver && shadow_cull && x1-x0 <= (int)(4U*RT_SHADOW_SPAN_PACKETS);
    const rt_saver_shadow_band_t *shadow_band = shadow_spans ? s->saver_shadow_scanlines : NULL;
    const bool band_shadows = shadow_band && !(x0 & 3) &&
                              y0 >= shadow_band->y0 && y1 <= shadow_band->y1;
    const bool local_spans = shadow_spans && !band_shadows;
    const float shadow_inv_x = local_spans && rt_fp_fabsf(s->ray_du.x)>1.0e-6f ? 1.0f/s->ray_du.x : 0.0f;
    const float shadow_inv_z = local_spans && rt_fp_fabsf(s->ray_du.z)>1.0e-6f ? 1.0f/s->ray_du.z : 0.0f;
    const float shadow_inv_height = local_spans ? 1.0f/s->cam_minus_floor_y : 0.0f;
    int candidates[RT_MAX_SPHERES], candidate_count = 0;
    unsigned floor_casters = 0U;
    for (int i = 0; i < s->sphere_end; ++i) {
        if (s->sp_enabled[i] && x1 > s->bounds[i].left && x0 < s->bounds[i].right &&
            y1 > s->bounds[i].top && y0 < s->bounds[i].bottom)
            candidates[candidate_count++] = i;
        const rt_screen_rect_t *shadow = &s->floor_shadow[i];
        if (s->shadows_enabled && s->sp_enabled[i] &&
            (!shadow_cull || (x1 > shadow->left && x0 < shadow->right &&
                              y1 > shadow->top && y0 < shadow->bottom)))
            floor_casters |= 1U << i;
    }
    bool test_light = s->light_visible &&
        (!light_cull || (x1 > s->light_bounds.left && x0 < s->light_bounds.right &&
                         y1 > s->light_bounds.top && y0 < s->light_bounds.bottom));
    const aie_vfloat32_t v_bg_hr = aie_splat_f(s->bg_horizon.x);
    const aie_vfloat32_t v_bg_hg = aie_splat_f(s->bg_horizon.y);
    const aie_vfloat32_t v_bg_hb = aie_splat_f(s->bg_horizon.z);
    const aie_vfloat32_t v_bg_dr = aie_splat_f(s->bg_delta.x);
    const aie_vfloat32_t v_bg_dg = aie_splat_f(s->bg_delta.y);
    const aie_vfloat32_t v_bg_db = aie_splat_f(s->bg_delta.z);
    /* Rows farther down cannot reach the fog cutoff even at the longest
     * corner ray. This looser bound only decides whether to test the packet. */
    const float fog_row_y = -s->cam_minus_floor_y*s->ray_length_max*(1.0f/38.0f);

    for (int py = y0; py < y1; py++) {
        float row_v = (float)py + 0.5f;
        float row_x = s->ray_tl.x + row_v * s->ray_dv.x;
        float row_y = s->ray_tl.y + row_v * s->ray_dv.y;
        float row_z = s->ray_tl.z + row_v * s->ray_dv.z;
        /* Exact vertical ray interval across the row (even with oy in [0, 1) jitter!).
         * When ray_du.y == 0, every ray in row py has ry in [ry_min, ry_max]. */
        bool horiz_row = (s->ray_du.y == 0.0f);
        const bool check_full_fog = saver && (!horiz_row || row_y >= fog_row_y);
        float ry_min = row_y, ry_max = row_y;
        if (jitter && horiz_row) {
            float ry_a = s->ray_tl.y + (float)py * s->ray_dv.y;
            float ry_b = s->ray_tl.y + (float)(py + 1) * s->ray_dv.y;
            ry_min = rt_fp_fminf(ry_a, ry_b);
            ry_max = rt_fp_fmaxf(ry_a, ry_b);
        }
        bool floor_in_row = s->floor_enabled && (!horiz_row ||
            ((ry_min < -1e-6f && s->cam_minus_floor_y > 0.0f) ||
             (ry_max >  1e-6f && s->cam_minus_floor_y < 0.0f)));
        bool light_in_row = test_light && (!horiz_row || ry_max > 1e-6f);
        int row_candidate[RT_MAX_SPHERES], row_candidate_count = 0;
        for (int n = 0; n < candidate_count; ++n) {
            int i = candidates[n];
            if (py >= s->bounds[i].top && py < s->bounds[i].bottom)
                row_candidate[row_candidate_count++] = i;
        }
        unsigned row_casters = floor_casters;
        uint8_t shadow_edges[RT_SHADOW_SPAN_PACKETS+1U];
        const uint8_t *shadow_row = band_shadows ? shadow_band->caster[py-shadow_band->y0] : NULL;
        unsigned packet_casters = 0U;
        if (local_spans) {
            memset(shadow_edges,0,sizeof(shadow_edges));
            if (floor_in_row && floor_casters) {
                const float inverse_t = horiz_row && row_y < -0.025f ? -row_y*shadow_inv_height : 0.0f;
                mark_floor_shadow_spans(s,x0,x1,py,floor_casters,row_x,row_z,
                                        shadow_inv_x,shadow_inv_z,inverse_t,shadow_edges);
            }
        } else if (!band_shadows && s->saver_fast && shadow_cull) {
            for (unsigned bits = row_casters; bits; bits &= bits-1U) {
                int i = first_sphere_in_mask(bits);
                if (py < s->floor_shadow[i].top || py >= s->floor_shadow[i].bottom)
                    row_casters &= ~(1U << i);
            }
        }
        const int hits_on_row = s->saver_fast ? row_candidate_count : candidate_count;
        bool only_sky = hits_on_row == 0 && !light_in_row && !floor_in_row;
        bool fixed_vertical_sign = !jitter && horiz_row;
        bool only_planes = s->motion && fixed_vertical_sign && !light_in_row && hits_on_row == 0;
        /* Outside projected geometry, an unnormalized camera ray has the
         * same plane parameter for every x on this horizontal scanline. */
        float row_inv_y = 0.0f, row_floor_t = 0.0f;
        if (only_planes && floor_in_row && (s->floor_cache || s->saver_fast) && row_y < -0.025f &&
            s->cam_minus_floor_y > 0.0f && s->ray_length_max > 0.0f) {
            row_inv_y = -1.0f / row_y;
            row_floor_t = s->cam_minus_floor_y * row_inv_y;
        }
        bool only_floor = row_floor_t > RT_TMIN_PRIMARY &&
                          row_floor_t * s->ray_length_max < RT_TMAX_SCENE - 0.02f;
        const bool cached_plane = only_floor && s->floor_cache;
        const aie_vfloat32_t v_plane_t = cached_plane ? aie_splat_f(row_floor_t) : v_zero;
        const aie_vfloat32_t v_plane_dy = cached_plane ? aie_splat_f(row_inv_y) : v_zero;
        const int row_pkt_base = (py - y0) * 4;
        const int local_row_base = (py - y0) * 16;
        aie_vfloat32_t vx, vy, vz, yy;
        if (cache_columns) {
            vx = aie_splat_f(row_x);
            /* Preserve the signed zero contribution of the old u*ray_du.y. */
            vy = _aie_faddw(v_duy,aie_splat_f(row_y));
            vz = aie_splat_f(row_z);
            yy = _aie_fmulw(vy,vy);
        }

        int px = x0;
        for (; px + 4 <= x1; px += 4) {
            if (local_spans) packet_casters ^= shadow_edges[(unsigned)(px-x0)/4U];
            const int row_base = py * w + px;
            const int acc_off = local_acc ? (local_row_base + (px - x0)) : row_base;
            const unsigned view_index = (unsigned)row_base / 4U;
            if (reuse_view && view_valid[view_index]) {
                aie_vfloat32_t cr,cg,cb;
                aie_cached_view_floor(s,view,&view_packets[view_index],&cr,&cg,&cb,counts);
                counts->primary_rays += 4U;
                aie_commit_4px(cr,cg,cb,accum_rgb,acc_plane,acc_off,out_rgb565,row_base,
                               px,py,sample_idx,inv_spp,fuse_preview,write_out,phase_stride);
                continue;
            }
            aie_vfloat32_t rx, ry, rz;
            if (cache_columns) {
                const unsigned column = (unsigned)(px-x0)/4U;
                rx = _aie_faddw(column_x[column],vx);
                ry = vy;
                rz = _aie_faddw(column_z[column],vz);
            } else if (!jitter) {
                aie_vfloat32_t u = _aie_faddw(aie_splat_f((float)px), v_lane_off);
                rx = aie_fma(u, v_dux, aie_splat_f(row_x));
                ry = aie_fma(u, v_duy, aie_splat_f(row_y));
                rz = aie_fma(u, v_duz, aie_splat_f(row_z));
            } else {
                aie_f4_u u_ux, u_vy;
                if (refine) {
                    aie_vfloat32_t ox, oy;
                    aie_pixel_offset(s->seed, px, py, sample_idx, &ox, &oy);
                    u_ux.v = _aie_faddw(_aie_ffsiw((aie_vint32_t)aie_pixel_cols(px)), ox);
                    u_vy.v = _aie_faddw(aie_splat_f((float)py), oy);
                } else {
                    for (int k = 0; k < 4; k++) {
                        float ox, oy;
                        rt_sample_pixel_offset(s->seed, px + k, py, sample_idx, true, &ox, &oy);
                        u_ux.f[k] = (float)(px + k) + ox;
                        u_vy.f[k] = (float)py + oy;
                    }
                }
                rx = aie_fma(u_ux.v, v_dux, aie_fma(u_vy.v, aie_splat_f(s->ray_dv.x), aie_splat_f(s->ray_tl.x)));
                ry = aie_fma(u_ux.v, v_duy, aie_fma(u_vy.v, aie_splat_f(s->ray_dv.y), aie_splat_f(s->ray_tl.y)));
                rz = aie_fma(u_ux.v, v_duz, aie_fma(u_vy.v, aie_splat_f(s->ray_dv.z), aie_splat_f(s->ray_tl.z)));
            }

            const aie_vfloat32_t yy_packet = cache_columns ? yy : _aie_fmulw(ry,ry);
            aie_vfloat32_t len2 = aie_fma(rx,rx,_aie_faddw(yy_packet,_aie_fmulw(rz,rz)));
            aie_vfloat32_t inv_l = aie_rsqrt_f4(len2);
            aie_vfloat32_t dx = _aie_fmulw(rx, inv_l);
            aie_vfloat32_t dy = _aie_fmulw(ry, inv_l);
            aie_vfloat32_t dz = _aie_fmulw(rz, inv_l);
            counts->primary_rays += 4U;

            aie_vfloat32_t best_t = v_tmax;
            aie_vint32_t best_kind = _aie_liw(RT_HIT_NONE);
            aie_vint32_t best_sp = _aie_liw(-1);

            aie_vfloat32_t inv_floor_dy = v_zero;
            if (cached_plane) {
                aie_vfloat32_t len = _aie_fmulw(len2, inv_l);
                best_t = _aie_fmulw(v_plane_t,len);
                inv_floor_dy = _aie_fmulw(v_plane_dy,len);
            } else if (only_floor) {
                /* All lanes are guaranteed floor hits here. Keep the
                 * ordinary normalized-ray reciprocal and shading inputs. */
                inv_floor_dy = aie_rcp_f4(dy);
                best_t = _aie_fmulw(v_neg_cam_fy,inv_floor_dy);
            } else if (!only_sky) {
                for (int n = 0; n < row_candidate_count; ++n) {
                    int i = row_candidate[n];
                    const rt_screen_rect_t *r = &s->bounds[i];
                    if (px + 4 <= r->left || px >= r->right) continue;
                    rt_vec3_t oc = s->sp_cam_oc[i];
                    aie_vfloat32_t b = aie_fma(aie_splat_f(oc.x), dx, aie_fma(aie_splat_f(oc.y), dy, _aie_fmulw(aie_splat_f(oc.z), dz)));
                    aie_vfloat32_t disc = _aie_fsubw(_aie_fmulw(b, b), aie_splat_f(s->sp_cam_c[i]));
                    aie_vbool32_t m_disc = _aie_pfclew(v_zero, disc);
                    if (_aie_pcpop_b32(m_disc)) {
                        aie_vfloat32_t sq = aie_sqrt_f4(disc);
                        aie_vfloat32_t neg_b = _aie_fsubw(v_zero, b);
                        aie_vfloat32_t t0 = _aie_fsubw(neg_b, sq);
                        aie_vfloat32_t t1 = _aie_faddw(neg_b, sq);
                        /* Among ordered roots only the nearer valid root can win. */
                        aie_vfloat32_t hit_t = aie_sel_f4(_aie_pfcltw(v_tmin, t0), t0, t1);
                        aie_vbool32_t hit = _aie_pand_b32(m_disc,
                            _aie_pand_b32(_aie_pfcltw(v_tmin, hit_t), _aie_pfcltw(hit_t, best_t)));
                        best_t = aie_sel_f4(hit, hit_t, best_t);
                        best_kind = aie_sel_i4(hit, _aie_liw(RT_HIT_SPHERE), best_kind);
                        best_sp = aie_sel_i4(hit, (aie_vint32_t)aie_broadcast_u32((unsigned)i), best_sp);
                    }
                }

                /* When the camera is above the floor, a ray whose
                 * current hit cannot reach its height needs no division. */
                if (floor_in_row && (!floor_below_camera || !row_candidate_count ||
                    _aie_pcpop_b32(_aie_pfcltw(_aie_fmulw(dy,best_t),v_floor_reach)))) {
                    aie_vbool32_t m_nz = _aie_por_b32(_aie_pfcltw(dy, v_neg_eps_y), _aie_pfcltw(v_eps_y, dy));
                    if (_aie_pcpop_b32(m_nz)) {
                        aie_vfloat32_t safe_dy = aie_sel_f4(m_nz, dy, aie_splat_f(-1.0f));
                        inv_floor_dy = aie_rcp_f4(safe_dy);
                        aie_vfloat32_t tf = _aie_fmulw(v_neg_cam_fy, inv_floor_dy);
                        aie_vbool32_t mf = _aie_pand_b32(m_nz, _aie_pand_b32(_aie_pfcltw(v_tmin, tf), _aie_pfcltw(tf, best_t)));
                        best_t = aie_sel_f4(mf, tf, best_t);
                        best_kind = aie_sel_i4(mf, _aie_liw(RT_HIT_FLOOR), best_kind);
                        best_sp = aie_sel_i4(mf, _aie_liw(-1), best_sp);
                    }
                }

                /* 4-wide Ceiling Area Light Quad intersection */
                if (light_in_row) {
                    aie_vbool32_t m_up = _aie_pfcltw(v_eps_y, dy);
                    if (_aie_pcpop_b32(m_up)) {
                        aie_vfloat32_t safe_dy = aie_sel_f4(m_up, dy, aie_splat_f(1.0f));
                        aie_vfloat32_t tl = _aie_fmulw(aie_splat_f(s->light_center.y - s->cam_pos.y), aie_rcp_f4(safe_dy));
                        aie_vbool32_t ml = _aie_pand_b32(m_up, _aie_pand_b32(_aie_pfcltw(v_tmin, tl), _aie_pfcltw(tl, best_t)));
                        if (_aie_pcpop_b32(ml)) {
                            aie_vfloat32_t hx = _aie_fsubw(aie_fma(dx, tl, aie_splat_f(s->cam_pos.x)), aie_splat_f(s->light_center.x));
                            aie_vfloat32_t hz = _aie_fsubw(aie_fma(dz, tl, aie_splat_f(s->cam_pos.z)), aie_splat_f(s->light_center.z));
                            aie_vfloat32_t hs = aie_splat_f(s->light_half_size);
                            aie_vfloat32_t neg_hs = aie_splat_f(-s->light_half_size);
                            aie_vbool32_t in_x = _aie_pand_b32(_aie_pfclew(neg_hs, hx), _aie_pfclew(hx, hs));
                            aie_vbool32_t in_z = _aie_pand_b32(_aie_pfclew(neg_hs, hz), _aie_pfclew(hz, hs));
                            ml = _aie_pand_b32(ml, _aie_pand_b32(in_x, in_z));
                            best_t = aie_sel_f4(ml, tl, best_t);
                            best_kind = aie_sel_i4(ml, _aie_liw(RT_HIT_LIGHT), best_kind);
                            best_sp = aie_sel_i4(ml, _aie_liw(-1), best_sp);
                        }
                    }
                }

            }

            /* The background also covers whole floor packets at full fog. */
            aie_vbool32_t m_none = _aie_pceqw(best_kind, _aie_liw(RT_HIT_NONE));
            if (only_sky || (!only_floor && (unsigned)_aie_pcpop_b32(m_none) == 4U) ||
                (check_full_fog && _aie_pcpop_b32(_aie_pfclew(aie_splat_f(RT_FULL_FLOOR_FOG),best_t)) == 4 &&
                 (only_floor || (floor_below_camera &&
                  _aie_pcpop_b32(_aie_pceqw(best_kind,_aie_liw(RT_HIT_FLOOR))) == 4)))) {
                aie_vfloat32_t tbg = _aie_fminw(aie_splat_f(1.0f),
                    _aie_fmaxw(v_zero, aie_fma(dy, aie_splat_f(0.75f), aie_splat_f(0.25f))));
                aie_vfloat32_t cr = aie_fma(v_bg_dr, tbg, v_bg_hr);
                aie_vfloat32_t cg = aie_fma(v_bg_dg, tbg, v_bg_hg);
                aie_vfloat32_t cb = aie_fma(v_bg_db, tbg, v_bg_hb);
                aie_studio_strip(s, dx, dy, dz, &cr, &cg, &cb);
                aie_commit_4px(cr, cg, cb, accum_rgb, acc_plane, acc_off, out_rgb565, row_base,
                               px, py, sample_idx, inv_spp, fuse_preview, write_out, phase_stride);
                continue;
            }

            /* Fast-path 2: ALL 4 lanes hit floor (~45% of screen!) */
            aie_vbool32_t m_floor = _aie_pceqw(best_kind, _aie_liw(RT_HIT_FLOOR));
            if (only_floor || ((unsigned)_aie_pcpop_b32(m_floor) == 4U && s->cam_minus_floor_y > 0.0f)) {
                aie_vfloat32_t hx = cached_plane ? aie_fma(rx, v_plane_t, aie_splat_f(s->cam_pos.x))
                                               : aie_fma(dx, best_t, aie_splat_f(s->cam_pos.x));
                aie_vfloat32_t hz = cached_plane ? aie_fma(rz, v_plane_t, aie_splat_f(s->cam_pos.z))
                                               : aie_fma(dz, best_t, aie_splat_f(s->cam_pos.z));
                aie_vfloat32_t atten;
                if (s->floor_cache) {
                    atten = aie_cached_floor(s, hx, hz);
                } else {
                    unsigned casters = shadow_row ? shadow_row[(unsigned)px/4U] :
                        (local_spans ? packet_casters : row_casters);
                    if (!shadow_spans && s->saver_fast && shadow_cull) {
                        for (unsigned bits = casters; bits; bits &= bits-1U) {
                            int i = first_sphere_in_mask(bits);
                            if (px + 4 <= s->floor_shadow[i].left || px >= s->floor_shadow[i].right)
                                casters &= ~(1U << i);
                        }
                    }
                    atten = aie_eval_floor_area_irradiance(
                        s, hx, aie_splat_f(s->floor_y + RT_NORMAL_OFFSET), hz,
                        px, py, sample_idx, area_light,
                        hcache, row_pkt_base + ((px - x0) >> 2),
                        casters, shadow_spans, counts);
                }

                aie_vfloat32_t inv_tile = aie_splat_f(s->floor_inv_tile);
                aie_vfloat32_t step = _aie_fmulw(best_t, aie_splat_f(s->pixel_angle * s->floor_inv_tile));
                aie_vfloat32_t abs_dy = aie_abs4(dy);
                /* Reuse inv_floor_dy already computed during floor plane intersection! */
                aie_vfloat32_t inv_dir = aie_sel_f4(_aie_pfcltw(abs_dy, floor_dir_min),
                                                    floor_dir_inv_max, aie_abs4(inv_floor_dy));
                aie_vfloat32_t projected = _aie_fmulw(step, inv_dir);
                aie_vfloat32_t ux = _aie_fmulw(hx, inv_tile);
                aie_vfloat32_t uz = _aie_fmulw(hz, inv_tile);
                aie_vfloat32_t wx = aie_fma(aie_abs4(dx), projected, step);
                aie_vfloat32_t wz = aie_fma(aie_abs4(dz), projected, step);
                aie_vfloat32_t cx = aie_checker_axis(ux, wx);
                aie_vfloat32_t cz = aie_checker_axis(uz, wz);
                aie_vfloat32_t mix = aie_fma(_aie_fmulw(cx, cz), aie_splat_f(0.5f), aie_splat_f(0.5f));
                aie_vfloat32_t albr = aie_fma(mix, aie_splat_f(s->floor_light.x - s->floor_dark.x), aie_splat_f(s->floor_dark.x));
                aie_vfloat32_t albg = aie_fma(mix, aie_splat_f(s->floor_light.y - s->floor_dark.y), aie_splat_f(s->floor_dark.y));
                aie_vfloat32_t albb = aie_fma(mix, aie_splat_f(s->floor_light.z - s->floor_dark.z), aie_splat_f(s->floor_dark.z));
                if (s->saver_ramp) aie_air_rail_albedo(hx,hz,&albr,&albg,&albb);

                aie_vfloat32_t cr = _aie_fmulw(albr, aie_fma(atten, aie_splat_f(s->light_radiance.x), aie_splat_f(0.16f)));
                aie_vfloat32_t cg = _aie_fmulw(albg, aie_fma(atten, aie_splat_f(s->light_radiance.y), aie_splat_f(0.18f)));
                aie_vfloat32_t cb = _aie_fmulw(albb, aie_fma(atten, aie_splat_f(s->light_radiance.z), aie_splat_f(0.22f)));

                /* Horizon fog when best_t > 10 */
                aie_vfloat32_t fog = _aie_fminw(aie_splat_f(1.0f),
                    _aie_fmaxw(v_zero, _aie_fmulw(_aie_fsubw(best_t, aie_splat_f(10.0f)), aie_splat_f(0.035f))));
                if (populate_view && _aie_pcpop_b32(_aie_pfcltw(dy,v_zero)) == 4) {
                    rt_floor_view_packet_t *packet = &view_packets[view_index];
                    *(rt_view_vec4_t *)packet->hx = hx;
                    *(rt_view_vec4_t *)packet->hz = hz;
                    *(rt_view_vec4_t *)packet->dx = dx;
                    *(rt_view_vec4_t *)packet->dy = dy;
                    *(rt_view_vec4_t *)packet->dz = dz;
                    *(rt_view_vec4_t *)packet->mix = mix;
                    *(rt_view_vec4_t *)packet->fog = fog;
                    view_valid[view_index] = 1U;
                }
                if (_aie_pcpop_b32(_aie_pfcltw(v_zero, fog))) {
                    aie_vfloat32_t tbg = _aie_fminw(aie_splat_f(1.0f),
                        _aie_fmaxw(v_zero, aie_fma(dy, aie_splat_f(0.75f), aie_splat_f(0.25f))));
                    aie_vfloat32_t bgr = aie_fma(v_bg_dr, tbg, v_bg_hr);
                    aie_vfloat32_t bgg = aie_fma(v_bg_dg, tbg, v_bg_hg);
                    aie_vfloat32_t bgb = aie_fma(v_bg_db, tbg, v_bg_hb);
                    aie_studio_strip(s, dx, dy, dz, &bgr, &bgg, &bgb);
                    cr = aie_fma(_aie_fsubw(bgr, cr), fog, cr);
                    cg = aie_fma(_aie_fsubw(bgg, cg), fog, cg);
                    cb = aie_fma(_aie_fsubw(bgb, cb), fog, cb);
                }

                aie_commit_4px(cr, cg, cb, accum_rgb, acc_plane, acc_off, out_rgb565, row_base,
                               px, py, sample_idx, inv_spp, fuse_preview, write_out, phase_stride);
                continue;
            }

            /* The packet shares its material and tests all external shadow casters. */
            aie_i4_u object_ids = {.v = best_sp};
            int material = object_ids.i[0];
            if (material >= 0 && s->sp_mat[material] == RT_MAT_DIFFUSE &&
                _aie_pcpop_b32(_aie_pceqw(best_sp, (aie_vint32_t)aie_broadcast_u32((unsigned)material))) == 4) {
                aie_vfloat32_t hx = aie_fma(dx, best_t, aie_splat_f(s->cam_pos.x));
                aie_vfloat32_t hy = aie_fma(dy, best_t, aie_splat_f(s->cam_pos.y));
                aie_vfloat32_t hz = aie_fma(dz, best_t, aie_splat_f(s->cam_pos.z));
                aie_vfloat32_t inv_r = aie_splat_f(s->sp_inv_r[material]);
                aie_vfloat32_t nx = _aie_fmulw(_aie_fsubw(hx, aie_splat_f(s->sp_center[material].x)), inv_r);
                aie_vfloat32_t ny = _aie_fmulw(_aie_fsubw(hy, aie_splat_f(s->sp_center[material].y)), inv_r);
                aie_vfloat32_t nz = _aie_fmulw(_aie_fsubw(hz, aie_splat_f(s->sp_center[material].z)), inv_r);

                const aie_vfloat32_t lpy = aie_splat_f(s->light_center.y);
                const aie_vfloat32_t tly = _aie_fsubw(lpy, hy);
                aie_vfloat32_t bx = v_zero, bz = v_zero;
                if (area_light) {
                    aie_blue_noise_cached(px, py, hcache, row_pkt_base + ((px - x0) >> 2), &bx, &bz);
                }

                aie_vfloat32_t atten;
                if (!s->motion && area_light && s->shadows_enabled) {
                    aie_vfloat32_t sox = aie_fma(nx, aie_splat_f(RT_NORMAL_OFFSET), hx);
                    aie_vfloat32_t soy = aie_fma(ny, aie_splat_f(RT_NORMAL_OFFSET), hy);
                    aie_vfloat32_t soz = aie_fma(nz, aie_splat_f(RT_NORMAL_OFFSET), hz);
                    unsigned mask = s->enabled_mask & ~(1U << material);
                    rt_aie_shadow_origin_t origins[RT_MAX_SPHERES];
                    unsigned caster_count = 0;
                    for (; mask; mask &= mask - 1U) {
                        int i = first_sphere_in_mask(mask);
                        origins[caster_count++] = aie_shadow_origin(s,i,sox,soy,soz);
                    }
                    const aie_vfloat32_t sh_eps = aie_splat_f(RT_SHADOW_END_EPS);
                    const aie_vfloat32_t v_035 = aie_splat_f(0.35f);
                    aie_vfloat32_t sum_atten = v_zero;

                    for (uint32_t sub = 0; sub < RT_SHADOW_SUBSAMPLES; ++sub) {
                        aie_vfloat32_t lpx, lpz;
                        aie_light_sub_pos(s, bx, bz, sample_idx, sub, &lpx, &lpz);
                        aie_vfloat32_t tlx = _aie_fsubw(lpx, hx);
                        aie_vfloat32_t tlz = _aie_fsubw(lpz, hz);
                        aie_vfloat32_t dist2 = aie_fma(tlx, tlx, aie_fma(tly, tly, _aie_fmulw(tlz, tlz)));
                        aie_vfloat32_t inv_d = aie_rsqrt_f4(dist2);
                        aie_vfloat32_t ldx = _aie_fmulw(tlx, inv_d);
                        aie_vfloat32_t ldy = _aie_fmulw(tly, inv_d);
                        aie_vfloat32_t ldz = _aie_fmulw(tlz, inv_d);
                        aie_vfloat32_t ndotl = aie_fma(nx, ldx, aie_fma(ny, ldy, _aie_fmulw(nz, ldz)));
                        aie_vbool32_t m_lit = _aie_pand_b32(_aie_pfcltw(v_zero, ndotl), _aie_pfcltw(v_zero, ldy));
                        unsigned lit_cnt = (unsigned)_aie_pcpop_b32(m_lit);
                        if (!lit_cnt) continue;
                        counts->shadow_rays += lit_cnt;
                        aie_vbool32_t occ = aie_not_b32(v_true, m_lit);
                        aie_vfloat32_t tmax = _aie_fsubw(_aie_fmulw(dist2,inv_d),sh_eps);
                        for (unsigned i = 0; i < caster_count; ++i) {
                            aie_vbool32_t live = aie_not_b32(v_true,occ);
                            if (!_aie_pcpop_b32(live)) break;
                            occ = _aie_por_b32(occ,aie_shadow_hit(origins[i],ldx,ldy,ldz,tmax,live));
                        }
                        aie_vfloat32_t a = _aie_fmulw(_aie_fmulw(ndotl, ldy), aie_rcp_positive_f4(_aie_faddw(dist2, v_035)));
                        sum_atten = _aie_faddw(sum_atten, aie_sel_f4(occ, v_zero, a));
                    }
                    atten = _aie_fmulw(sum_atten, aie_splat_f(1.0f / (float)RT_SHADOW_SUBSAMPLES));
                } else if (s->motion && s->light_half_size > 1.0e-4f) {
                    atten = aie_motion_diffuse_atten(s,hx,hy,hz,nx,ny,nz,tly,material,saver,counts);
                } else {
                    aie_vfloat32_t lpx, lpz;
                    if (!area_light) {
                        lpx = aie_splat_f(s->light_center.x);
                        lpz = aie_splat_f(s->light_center.z);
                    } else {
                        aie_light_sub_pos(s, bx, bz, sample_idx, 0U, &lpx, &lpz);
                    }

                    aie_vfloat32_t tlx = _aie_fsubw(lpx, hx);
                    aie_vfloat32_t tlz = _aie_fsubw(lpz, hz);
                    aie_vfloat32_t dist2 = aie_fma(tlx, tlx, aie_fma(tly, tly, _aie_fmulw(tlz, tlz)));
                    aie_vfloat32_t inv_d = aie_rsqrt_f4(dist2);
                    aie_vfloat32_t ldx = _aie_fmulw(tlx, inv_d);
                    aie_vfloat32_t ldy = _aie_fmulw(tly, inv_d);
                    aie_vfloat32_t ldz = _aie_fmulw(tlz, inv_d);
                    aie_vfloat32_t ndotl = aie_fma(nx, ldx, aie_fma(ny, ldy, _aie_fmulw(nz, ldz)));
                    aie_vbool32_t m_lit = _aie_pand_b32(_aie_pfcltw(v_zero, ndotl), _aie_pfcltw(v_zero, ldy));

                    aie_vbool32_t occ = aie_not_b32(v_true, m_lit);
                    unsigned lit_cnt = (unsigned)_aie_pcpop_b32(m_lit);
                    aie_vfloat32_t visibility = aie_splat_f(1.0f);
                    if (lit_cnt && s->motion && s->shadows_enabled) {
                        const aie_vfloat32_t offset = aie_splat_f(RT_NORMAL_OFFSET);
                        visibility = motion_visibility4(s,aie_fma(nx,offset,hx),
                            aie_fma(ny,offset,hy),aie_fma(nz,offset,hz),ldx,ldy,ldz,inv_d,material);
                        counts->shadow_rays += lit_cnt;
                    } else if (lit_cnt && s->shadows_enabled) {
                        counts->shadow_rays += lit_cnt;
                        aie_vfloat32_t sox = aie_fma(nx, aie_splat_f(RT_NORMAL_OFFSET), hx);
                        aie_vfloat32_t soy = aie_fma(ny, aie_splat_f(RT_NORMAL_OFFSET), hy);
                        aie_vfloat32_t soz = aie_fma(nz, aie_splat_f(RT_NORMAL_OFFSET), hz);
                        aie_vfloat32_t tmax_sh = _aie_fsubw(_aie_fmulw(dist2, inv_d), aie_splat_f(RT_SHADOW_END_EPS));
                        unsigned mask = s->enabled_mask & ~(1U << material);
                        for (; mask; mask &= mask - 1U) {
                            aie_vbool32_t live = aie_not_b32(v_true,occ);
                            if (!_aie_pcpop_b32(live)) break;
                            int i = first_sphere_in_mask(mask);
                            rt_aie_shadow_origin_t origin = aie_shadow_origin(s,i,sox,soy,soz);
                            occ = _aie_por_b32(occ,aie_shadow_hit(origin,ldx,ldy,ldz,tmax_sh,live));
                        }
                    }

                    atten = _aie_fmulw(_aie_fmulw(ndotl, ldy),
                                       aie_rcp_positive_f4(_aie_faddw(dist2, aie_splat_f(0.35f))));
                    atten = aie_sel_f4(occ, v_zero, _aie_fmulw(atten, visibility));
                }
                aie_vfloat32_t hemi = _aie_fmulw(_aie_faddw(ny, aie_splat_f(1.0f)), aie_splat_f(0.5f));
                aie_vfloat32_t ar = aie_splat_f(s->sp_albedo[material].x);
                aie_vfloat32_t ag = aie_splat_f(s->sp_albedo[material].y);
                aie_vfloat32_t ab = aie_splat_f(s->sp_albedo[material].z);
                aie_vfloat32_t cr = _aie_fmulw(ar, _aie_faddw(aie_fma(hemi, aie_splat_f(0.09f), aie_splat_f(0.07f)),
                                                              _aie_fmulw(atten, aie_splat_f(s->light_radiance.x))));
                aie_vfloat32_t cg = _aie_fmulw(ag, _aie_faddw(aie_fma(hemi, aie_splat_f(0.10f), aie_splat_f(0.08f)),
                                                              _aie_fmulw(atten, aie_splat_f(s->light_radiance.y))));
                aie_vfloat32_t cb = _aie_fmulw(ab, _aie_faddw(aie_fma(hemi, aie_splat_f(0.12f), aie_splat_f(0.10f)),
                                                              _aie_fmulw(atten, aie_splat_f(s->light_radiance.z))));

                aie_commit_4px(cr, cg, cb, accum_rgb, acc_plane, acc_off, out_rgb565, row_base,
                               px, py, sample_idx, inv_spp, fuse_preview, write_out, phase_stride);
                continue;
            }

            /* Vectorize clear-sky and floor-reflected mirror packets across both
             * motion (cached camera drag + light drag) and 16spp refine. */
            if (s->max_mirror_depth >= 1U && s->sp_mat[0] == RT_MAT_MIRROR &&
                _aie_pcpop_b32(_aie_pand_b32(_aie_pceqw(best_kind,_aie_liw(RT_HIT_SPHERE)),
                                           _aie_pceqw(best_sp,_aie_liw(0)))) == 4) {
                aie_vfloat32_t cr, cg, cb;
                if (aie_shade_clear_mirror(s,dx,dy,dz,best_t,
                                           px,py,sample_idx,area_light,
                                           hcache,row_pkt_base + ((px - x0) >> 2),
                                           &cr,&cg,&cb,counts)) {
                    counts->reflect_rays += 4U;
                    aie_commit_4px(cr,cg,cb,accum_rgb,acc_plane,acc_off,out_rgb565,row_base,
                                    px,py,sample_idx,inv_spp,fuse_preview,write_out,phase_stride);
                    continue;
                }
            }

            /* Mixed / Mirror sphere packet: primary hits already computed in AIE! */
            aie_f4_u udx, udy, udz, ut;
            aie_i4_u ukind, usp;
            udx.v = dx; udy.v = dy; udz.v = dz; ut.v = best_t;
            ukind.v = best_kind; usp.v = best_sp;

            aie_f4_u ocr, ocg, ocb;
            for (int k = 0; k < 4; k++) {
                rt_vec3_t dir = v3(udx.f[k], udy.f[k], udz.f[k]);
                rt_vec3_t col;
                if (ukind.i[k] == RT_HIT_NONE) {
                    col = eval_background(s, dir);
                } else {
                    rt_hit_t hit;
                    hit.t = ut.f[k];
                    hit.pos = v3_madd(s->cam_pos, dir, hit.t);
                    hit.kind = (rt_hit_kind_t)ukind.i[k];
                    hit.sphere_idx = (int)usp.i[k];
                    if (hit.kind == RT_HIT_SPHERE) {
                        rt_vec3_t n = v3_scale(v3_sub(hit.pos, s->sp_center[hit.sphere_idx]),
                                               s->sp_inv_r[hit.sphere_idx]);
                        if (v3_dot(n, dir) > 0.0f) {
                            n = v3(-n.x, -n.y, -n.z);
                        }
                        hit.normal = n;
                    } else if (hit.kind == RT_HIT_FLOOR) {
                        hit.normal = (dir.y <= 0.0f) ? v3(0.0f, 1.0f, 0.0f) : v3(0.0f, -1.0f, 0.0f);
                    } else {
                        hit.normal = v3(0.0f, -1.0f, 0.0f);
                    }
                    bool track_warm = (hit.kind == RT_HIT_SPHERE && hit.sphere_idx == 0);
                    col = shade_hit_scalar(s, &hit, dir, px + k, py, sample_idx, area_light,
                                           0, track_warm, counts);
                }
                ocr.f[k] = col.x; ocg.f[k] = col.y; ocb.f[k] = col.z;
            }
            aie_commit_4px(ocr.v, ocg.v, ocb.v, accum_rgb, acc_plane, acc_off, out_rgb565, row_base,
                           px, py, sample_idx, inv_spp, fuse_preview, write_out, phase_stride);
        }

        /* Tail pixels if tile width is not a multiple of 4 */
        for (; px < x1; px++) {
            rt_vec3_t col = rt_trace_primary_scalar(s, px, py, sample_idx, area_light, jitter, counts);
            int idx = py * w + px;
            if (fuse_preview) {
                if (s->motion) store_motion_pixel(s,out_rgb565,idx,lut_tonemap(col.x),
                                            lut_tonemap(col.y), lut_tonemap(col.z));
                else out_rgb565[idx] = rt_tonemap_pixel_rgb565(col.x, col.y, col.z, px, py);
            } else {
                float *ar = accum_rgb + idx;
                float *ag = ar + plane_stride;
                float *ab = ag + plane_stride;
                if (sample_idx == 0U) {
                    *ar = col.x; *ag = col.y; *ab = col.z;
                } else {
                    *ar += col.x; *ag += col.y; *ab += col.z;
                }
                if (write_out) {
                    if (panel_output) {
                        store_phases(out_rgb565, idx, plane_stride, lut_tonemap(*ar * inv_spp),
                                     lut_tonemap(*ag * inv_spp), lut_tonemap(*ab * inv_spp));
                    } else {
                        out_rgb565[idx] = rt_tonemap_pixel_rgb565(
                            *ar * inv_spp, *ag * inv_spp, *ab * inv_spp, px, py);
                    }
                }
            }
        }
    }
}
static RT_HOT __attribute__((noinline))
void rt_render_tile_aie(const rt_prepared_scene_t *s, const rt_tile_job_t *job,
                        float *accum_rgb, uint16_t *out_rgb565, rt_ray_counts_t *counts)
{
    rt_render_tile_aie_kernel(s,job,accum_rgb,out_rgb565,counts,NULL,NULL,false,false,false,false);
}

/* Saver tiles always commit the first, unjittered sample to packed colors. */
static RT_HOT __attribute__((noinline))
void rt_render_tile_aie_saver(const rt_prepared_scene_t *s, const rt_tile_job_t *job,
                              uint16_t *pixels, rt_ray_counts_t *counts)
{
    rt_render_tile_aie_kernel(s,job,NULL,pixels,counts,NULL,NULL,false,false,false,true);
}

static RT_HOT __attribute__((noinline))
void rt_render_tile_aie_light_drag(const rt_prepared_scene_t *s, const rt_tile_job_t *job,
                                   float *accum_rgb, uint16_t *out_rgb565, rt_ray_counts_t *counts)
{
    rt_render_tile_aie_kernel(s,job,accum_rgb,out_rgb565,counts,s->floor_view,NULL,false,false,false,false);
}

static RT_HOT __attribute__((noinline))
void rt_render_tile_aie_refine(const rt_prepared_scene_t *s, const rt_tile_job_t *job,
                               float *accum_rgb, uint16_t *out_rgb565, rt_ray_counts_t *counts,
                               rt_light_hash_cache_t *hcache, bool local_acc, bool panel_output)
{
    rt_render_tile_aie_kernel(s, job, accum_rgb, out_rgb565, counts, NULL, hcache, local_acc, true, panel_output,false);
}
#endif /* RT_HAVE_AIE */

/* ---------- Tile Dispatcher ---------- */

RT_HOT void rt_render_tile(const rt_prepared_scene_t *s,
                           const rt_tile_job_t *job,
                           float *accum_rgb,
                           uint16_t *out_rgb565,
                           rt_ray_counts_t *counts,
                           uint32_t *intersect_us_out,
                           uint32_t *shade_us_out,
                           uint32_t *tonemap_us_out)
{
    if (!s_lut_ready) {
        rt_core_init();
    }
    (void)intersect_us_out;
    (void)shade_us_out;
    (void)tonemap_us_out;

#if RT_HAVE_AIE
    if (job->use_aie) {
        if (s->saver_fast && s->saver_rgb && s->motion && out_rgb565 && job->fuse_preview_rgb565 &&
            !job->area_light_sample && !job->subpixel_jitter && job->sample_idx == 0U) {
            rt_render_tile_aie_saver(s,job,out_rgb565,counts);
        } else if (s->floor_view && s->motion && !job->area_light_sample &&
            !job->subpixel_jitter && !s->floor_cache && (s->width & 3) == 0 && (job->x0 & 3) == 0) {
            rt_render_tile_aie_light_drag(s,job,accum_rgb,out_rgb565,counts);
        } else {
            rt_render_tile_aie(s,job,accum_rgb,out_rgb565,counts);
        }
        return;
    }
#endif

    const int x0 = job->x0, y0 = job->y0;
    const int x1 = job->x1, y1 = job->y1;
    const int w = s->width;
    const int plane_stride = s->width * s->height;
    const uint32_t sample_idx = job->sample_idx;
    const bool area_light = job->area_light_sample;
    const bool jitter = job->subpixel_jitter && (sample_idx > 0U);
    const bool fuse_preview = job->fuse_preview_rgb565 && (out_rgb565 != NULL);
    const bool write_out = job->write_rgb565 && (out_rgb565 != NULL);
    const float inv_spp = (job->total_samples > 0U) ? (1.0f / (float)job->total_samples) : 1.0f;

    for (int py = y0; py < y1; py++) {
        int row = py * w;
        for (int px = x0; px < x1; px++) {
            rt_vec3_t col = rt_trace_primary_scalar(s, px, py, sample_idx, area_light, jitter, counts);
            int idx = row + px;
            if (fuse_preview) {
                if (s->motion) store_motion_pixel(s,out_rgb565,idx,lut_tonemap(col.x),
                                            lut_tonemap(col.y), lut_tonemap(col.z));
                else out_rgb565[idx] = rt_tonemap_pixel_rgb565(col.x, col.y, col.z, px, py);
            } else {
                float *ar = accum_rgb + idx;
                float *ag = ar + plane_stride;
                float *ab = ag + plane_stride;
                if (sample_idx == 0U) {
                    *ar = col.x; *ag = col.y; *ab = col.z;
                } else {
                    *ar += col.x; *ag += col.y; *ab += col.z;
                }
                if (write_out) {
                    out_rgb565[idx] = rt_tonemap_pixel_rgb565(
                        *ar * inv_spp, *ag * inv_spp, *ab * inv_spp, px, py);
                }
            }
        }
    }
}

RT_HOT void rt_render_refine_tile(const rt_prepared_scene_t *s, const rt_tile_job_t *job,
                                  float *accum, uint16_t *phases, rt_ray_counts_t *counts)
{
#if RT_HAVE_AIE
    if (job->use_aie) {
        if (!s_lut_ready) rt_core_init();
        rt_render_tile_aie_refine(s, job, accum, phases, counts, NULL, false, phases != NULL);
        return;
    }
#endif
    rt_render_tile(s, job, accum, NULL, counts, NULL, NULL, NULL);
    if (phases) rt_pack_fine_tile(accum, phases, s->width, s->height, job);
}

RT_HOT void rt_render_refine_tile_batch(const rt_prepared_scene_t *s, const rt_tile_job_t *job,
                                        uint32_t samples, bool final_batch,
                                        float *accum, uint16_t *phases,
                                        rt_ray_counts_t *counts)
{
    if (samples == 0U) return;
    rt_tile_job_t cur = *job;
    rt_ray_counts_t earlier = {0};
#if RT_HAVE_AIE
    if (cur.use_aie) {
        if (!s_lut_ready) rt_core_init();
        const int tw = cur.x1 - cur.x0;
        const int th = cur.y1 - cur.y0;
        const bool can_local = (samples > 1U) && (tw <= 16) && (th <= 16) &&
                               ((cur.x0 & 3) == 0) && ((tw & 3) == 0) && (accum != NULL);
        rt_light_hash_cache_t hcache;
        rt_light_hash_cache_t *hptr = NULL;
        if (samples > 1U && cur.area_light_sample && tw <= 16 && th <= 16) {
            memset(hcache.valid, 0, sizeof(hcache.valid));
            hptr = &hcache;
        }
        if (can_local) {
            /* Keep 3x16x16 FP32 tile accumulators L1-resident (3 KiB contiguous)
             * to avoid 182 KiB cross-plane PSRAM cache thrashing across samples. */
            float tile_acc[3][256] __attribute__((aligned(16)));
            const int w = s->width;
            const int gplane = w * s->height;
            typedef aie_vfloat32_t aie_f4_t __attribute__((may_alias, aligned(16)));
            if (cur.sample_idx > 0U) {
                for (int c = 0; c < 3; ++c) {
                    const float *gp = accum + c * gplane + cur.y0 * w + cur.x0;
                    float *lp = tile_acc[c];
                    for (int dy = 0; dy < th; ++dy) {
                        const float *src = gp + dy * w;
                        float *dst = lp + dy * 16;
                        if (((uintptr_t)src & 15U) == 0U) {
                            for (int dx = 0; dx < tw; dx += 4) {
                                *(aie_f4_t *)(dst + dx) = *(const aie_f4_t *)(src + dx);
                            }
                        } else {
                            memcpy(dst, src, (size_t)tw * sizeof(float));
                        }
                    }
                }
            }
            for (uint32_t i = 0; i < samples; ++i) {
                bool last = (i + 1U == samples);
                rt_render_tile_aie_refine(s, &cur, &tile_acc[0][0], last ? phases : NULL,
                                          last ? counts : &earlier, hptr, true,
                                          last && phases != NULL);
                ++cur.sample_idx;
                ++cur.total_samples;
            }
            if (!final_batch) {
                for (int c = 0; c < 3; ++c) {
                    float *gp = accum + c * gplane + cur.y0 * w + cur.x0;
                    const float *lp = tile_acc[c];
                    for (int dy = 0; dy < th; ++dy) {
                        float *dst = gp + dy * w;
                        const float *src = lp + dy * 16;
                        if (((uintptr_t)dst & 15U) == 0U) {
                            for (int dx = 0; dx < tw; dx += 4) {
                                *(aie_f4_t *)(dst + dx) = *(const aie_f4_t *)(src + dx);
                            }
                        } else {
                            memcpy(dst, src, (size_t)tw * sizeof(float));
                        }
                    }
                }
            }
            return;
        }
        for (uint32_t i = 0; i < samples; ++i) {
            bool last = (i + 1U == samples);
            rt_render_tile_aie_refine(s, &cur, accum, last ? phases : NULL,
                                      last ? counts : &earlier, hptr, false,
                                      last && phases != NULL);
            ++cur.sample_idx;
            ++cur.total_samples;
        }
        return;
    }
#endif
    (void)final_batch;
    for (uint32_t i = 0; i < samples; ++i) {
        bool last = (i + 1U == samples);
        rt_render_refine_tile(s, &cur, accum, last ? phases : NULL,
                              last ? counts : &earlier);
        ++cur.sample_idx;
        ++cur.total_samples;
    }
}

/* For each sphere the projected silhouette is a conic. Intersect it with
 * the top and bottom of each pixel row; only the narrow edge spans need
 * extra primary rays. Interior pixels keep the packet renderer's result. */
static inline bool sphere_span(const rt_prepared_scene_t *s, rt_vec3_t oc,
                               float c, float k, float a, float y, float *lo, float *hi)
{
    rt_vec3_t row = v3_madd(s->ray_tl, s->ray_dv, y);
    float h = v3_dot(oc, row);
    float b = k*h - c*v3_dot(row, s->ray_du);
    float q = h*h - c*v3_dot(row,row);
    float disc = b*b - a*q;
    if (disc <= 0.0f) return false;
    float center = -b/a, half = -rt_fp_sqrtf(disc)/a;
    *lo = center-half; *hi = center+half;
    return true;
}

typedef struct {
    int y;
#if RT_HAVE_AIE
    aie_vfloat32_t du[3], dv[3], tl[3], vertical[3];
    uint8_t spheres[RT_MAX_SPHERES];
    uint8_t sphere_count;
    bool light;
#endif
} rt_contour_row_t;

#if RT_HAVE_AIE
/* Fall back when reciprocal rounding can move a mirror sample to a
 * different panel code. The final average is tonemapped once per pixel. */
static inline bool contour_same_bin(float sum, const uint8_t *saver_codes)
{
    float color = sum*0.25f;
    return saver_codes[tonemap_index(color-0.00008f)] ==
           saver_codes[tonemap_index(color+0.00008f)];
}

static inline bool contour_packet_color(aie_f4_u r, aie_f4_u g, aie_f4_u b, rt_vec3_t *rgb)
{
    *rgb = v3(((r.f[0]+r.f[1])+r.f[2])+r.f[3],
              ((g.f[0]+g.f[1])+g.f[2])+g.f[3],
              ((b.f[0]+b.f[1])+b.f[2])+b.f[3]);
    return contour_same_bin(rgb->x,s_saver_lut5) &&
           contour_same_bin(rgb->y,s_saver_lut6) && contour_same_bin(rgb->z,s_saver_lut5);
}

/* Only classify packets whose four rays cannot be intercepted by another
 * surface. Mixed coverage and colors near a quantization edge use the same
 * sample-by-sample shader as the ordinary contour pass. */
static RT_HOT bool shade_saver_contour_packet(const rt_prepared_scene_t *s, int px, int py, bool light,
                                            aie_vint32_t best_sp, aie_vfloat32_t t,
                                            aie_vfloat32_t dx, aie_vfloat32_t dy, aie_vfloat32_t dz,
                                            rt_vec3_t *rgb, rt_ray_counts_t *counts)
{
    const aie_i4_u materials = {.v=best_sp};
    const int material = materials.i[0];
    if (_aie_pcpop_b32(_aie_pceqw(best_sp,(aie_vint32_t)aie_broadcast_u32((unsigned)material))) != 4) return false;
    const aie_vfloat32_t zero = aie_splat_f(0.0f);
    aie_f4_u r,g,b;
    rt_ray_counts_t packet = {0};
    if (material < 0) {
        if (!s->floor_enabled || s->cam_minus_floor_y <= 0.0f ||
            s->light_center.y <= s->floor_y+1.0e-4f ||
            _aie_pcpop_b32(_aie_pfcltw(dy,aie_splat_f(-1.0e-5f))) != 4) return false;
        const aie_vfloat32_t inv_y = aie_rcp_f4(dy);
        t = _aie_fmulw(aie_splat_f(-s->cam_minus_floor_y),inv_y);
        if (_aie_pcpop_b32(_aie_pand_b32(
                _aie_pfcltw(aie_splat_f(RT_TMIN_PRIMARY+0.001f),t),
                _aie_pfcltw(t,aie_splat_f(RT_TMAX_SCENE-0.01f)))) != 4) return false;
        const aie_vfloat32_t hx = aie_fma(dx,t,aie_splat_f(s->cam_pos.x));
        const aie_vfloat32_t hz = aie_fma(dz,t,aie_splat_f(s->cam_pos.z));
        aie_shade_floor_packet(s,hx,hz,dx,dy,dz,t,inv_y,px,py,0U,false,NULL,0,
                               &r.v,&g.v,&b.v,&packet);
    } else {
        const aie_vfloat32_t hy = aie_fma(dy,t,aie_splat_f(s->cam_pos.y));
        const bool no_floor = !s->floor_enabled || (s->cam_minus_floor_y > 0.0f &&
            _aie_pcpop_b32(_aie_pfcltw(aie_splat_f(s->floor_y+0.002f),hy)) == 4);
        const bool no_light = !light ||
            _aie_pcpop_b32(_aie_por_b32(_aie_pfclew(dy,zero),
                           _aie_pfcltw(hy,aie_splat_f(s->light_center.y-0.002f)))) == 4;
        if (!no_floor || !no_light) return false;
        if (s->sp_mat[material] == RT_MAT_MIRROR) {
            if (material != 0 || !s->max_mirror_depth ||
                !aie_shade_clear_mirror(s,dx,dy,dz,t,px,py,0U,false,NULL,0,
                                        &r.v,&g.v,&b.v,&packet)) return false;
            packet.reflect_rays = 4U;
        } else {
            if (s->light_half_size <= 1.0e-4f) return false;
            const aie_vfloat32_t hx = aie_fma(dx,t,aie_splat_f(s->cam_pos.x));
            const aie_vfloat32_t hz = aie_fma(dz,t,aie_splat_f(s->cam_pos.z));
            const aie_vfloat32_t ir = aie_splat_f(s->sp_inv_r[material]);
            aie_vfloat32_t nx = _aie_fmulw(_aie_fsubw(hx,aie_splat_f(s->sp_center[material].x)),ir);
            aie_vfloat32_t ny = _aie_fmulw(_aie_fsubw(hy,aie_splat_f(s->sp_center[material].y)),ir);
            aie_vfloat32_t nz = _aie_fmulw(_aie_fsubw(hz,aie_splat_f(s->sp_center[material].z)),ir);
            aie_vbool32_t entering = _aie_pfclew(mirror_dot(nx,ny,nz,dx,dy,dz),zero);
            nx = aie_sel_f4(entering,nx,_aie_fsubw(zero,nx));
            ny = aie_sel_f4(entering,ny,_aie_fsubw(zero,ny));
            nz = aie_sel_f4(entering,nz,_aie_fsubw(zero,nz));
            aie_vfloat32_t tly = _aie_fsubw(aie_splat_f(s->light_center.y),hy);
            aie_vfloat32_t atten = aie_motion_diffuse_atten(s,hx,hy,hz,nx,ny,nz,tly,material,true,&packet);
            aie_vfloat32_t hemi = _aie_fmulw(_aie_faddw(ny,aie_splat_f(1.0f)),aie_splat_f(0.5f));
            r.v = _aie_fmulw(aie_splat_f(s->sp_albedo[material].x),
                  _aie_faddw(aie_fma(hemi,aie_splat_f(0.09f),aie_splat_f(0.07f)),
                            _aie_fmulw(atten,aie_splat_f(s->light_radiance.x))));
            g.v = _aie_fmulw(aie_splat_f(s->sp_albedo[material].y),
                  _aie_faddw(aie_fma(hemi,aie_splat_f(0.10f),aie_splat_f(0.08f)),
                            _aie_fmulw(atten,aie_splat_f(s->light_radiance.y))));
            b.v = _aie_fmulw(aie_splat_f(s->sp_albedo[material].z),
                  _aie_faddw(aie_fma(hemi,aie_splat_f(0.12f),aie_splat_f(0.10f)),
                            _aie_fmulw(atten,aie_splat_f(s->light_radiance.z))));
        }
    }
    if (!contour_packet_color(r,g,b,rgb)) return false;
    counts->primary_rays += 4U;
    counts->shadow_rays += packet.shadow_rays;
    counts->reflect_rays += packet.reflect_rays;
    if (material < 0) counts->saver_contour_floor++;
    else if (packet.reflect_rays) counts->saver_contour_mirror++;
    else counts->saver_contour_diffuse++;
    return true;
}

static inline void prepare_contour_row(const rt_prepared_scene_t *s, int py,
                                       rt_contour_row_t *row)
{
    if (row->y < 0) {
        row->du[0] = aie_splat_f(s->ray_du.x);
        row->du[1] = aie_splat_f(s->ray_du.y);
        row->du[2] = aie_splat_f(s->ray_du.z);
        row->dv[0] = aie_splat_f(s->ray_dv.x);
        row->dv[1] = aie_splat_f(s->ray_dv.y);
        row->dv[2] = aie_splat_f(s->ray_dv.z);
        row->tl[0] = aie_splat_f(s->ray_tl.x);
        row->tl[1] = aie_splat_f(s->ray_tl.y);
        row->tl[2] = aie_splat_f(s->ray_tl.z);
    }
    const aie_f4_u offsets_y = {.f={.25f,.25f,.75f,.75f}};
    const aie_vfloat32_t v = _aie_faddw(aie_splat_f((float)py),offsets_y.v);
    for (int axis = 0; axis < 3; ++axis)
        row->vertical[axis] = _aie_fmulw(v,row->dv[axis]);
    row->light = s->light_visible &&
        (!s->motion || (py >= s->light_bounds.top && py < s->light_bounds.bottom));
    row->sphere_count = 0;
    for (int i = 0; i < s->sphere_end; ++i) {
        if (s->sp_enabled[i] && (!s->motion || (py >= s->bounds[i].top && py < s->bounds[i].bottom)))
            row->spheres[row->sphere_count++] = (uint8_t)i;
    }
    row->y = py;
}

/* Reuse the rounded vertical products while keeping the original order
 * of the horizontal product and both additions. */
static RT_HOT rt_vec3_t trace_contour4(const rt_prepared_scene_t *s, int px, int py,
                                       rt_ray_counts_t *counts, rt_contour_row_t *row)
{
    if (row->y != py) prepare_contour_row(s,py,row);
    const aie_f4_u offsets_x = {.f={.25f,.75f,.25f,.75f}};
    const aie_vfloat32_t u = _aie_faddw(aie_splat_f((float)px),offsets_x.v);
    aie_vfloat32_t dx = _aie_faddw(row->vertical[0],aie_fma(u,row->du[0],row->tl[0]));
    aie_vfloat32_t dy = _aie_faddw(row->vertical[1],aie_fma(u,row->du[1],row->tl[1]));
    aie_vfloat32_t dz = _aie_faddw(row->vertical[2],aie_fma(u,row->du[2],row->tl[2]));
    const aie_vfloat32_t inv = aie_rsqrt_f4(mirror_dot(dx,dy,dz,dx,dy,dz));
    dx = _aie_fmulw(dx, inv);
    dy = _aie_fmulw(dy, inv);
    dz = _aie_fmulw(dz, inv);

    const aie_vfloat32_t zero = aie_splat_f(0.0f), min_t = aie_splat_f(RT_TMIN_PRIMARY);
    aie_vfloat32_t t_best = aie_splat_f(RT_TMAX_SCENE);
    aie_vint32_t best_sp = _aie_liw(-1);
    const bool light = row->light &&
        (!s->motion || (px >= s->light_bounds.left && px < s->light_bounds.right));
    for (unsigned n = 0; n < row->sphere_count; ++n) {
        int i = row->spheres[n];
        if (s->motion && (px < s->bounds[i].left || px >= s->bounds[i].right)) continue;
        rt_vec3_t oc = s->sp_cam_oc[i];
        const float c = s->sp_cam_c[i];
        aie_vfloat32_t b = mirror_dot(aie_splat_f(oc.x),aie_splat_f(oc.y),aie_splat_f(oc.z),dx,dy,dz);
        aie_vfloat32_t disc = aie_fnma(aie_splat_f(c),aie_splat_f(1.0f),_aie_fmulw(b,b));
        aie_vbool32_t valid = _aie_pfclew(zero,disc);
        if (c > 0.0f) valid = _aie_pand_b32(valid,_aie_pfclew(b,zero));
        if (!_aie_pcpop_b32(valid)) continue;
        const aie_vfloat32_t roots = aie_sqrt_f4(_aie_fmaxw(zero, disc));
        aie_vfloat32_t neg_b = _aie_fsubw(zero,b);
        aie_vfloat32_t t0 = _aie_fsubw(neg_b,roots);
        aie_vfloat32_t t1 = _aie_faddw(neg_b,roots);
        aie_vfloat32_t hit = aie_sel_f4(_aie_pfcltw(min_t,t0),t0,t1);
        valid = _aie_pand_b32(valid,_aie_pand_b32(_aie_pfcltw(min_t,hit),_aie_pfcltw(hit,t_best)));
        t_best = aie_sel_f4(valid,hit,t_best);
        best_sp = aie_sel_i4(valid,(aie_vint32_t)aie_broadcast_u32((unsigned)i),best_sp);
    }
    rt_vec3_t rgb;
    if (s->saver_fast && shade_saver_contour_packet(s,px,py,light,best_sp,t_best,dx,dy,dz,&rgb,counts))
        return rgb;
    aie_f4_u ux={.v=dx},uy={.v=dy},uz={.v=dz}, nearest={.v=t_best};
    aie_i4_u spheres = {.v=best_sp};
    rt_vec3_t sum = {0,0,0};
    for (int k=0; k<4; ++k) {
        const rt_vec3_t dir = v3(ux.f[k],uy.f[k],uz.f[k]);
        int sp = spheres.i[k];
        float hit = nearest.f[k];
        rt_hit_kind_t kind = sp >= 0 ? RT_HIT_SPHERE : RT_HIT_NONE;
        if (s->floor_enabled && rt_fp_fabsf(dir.y) > 1.e-6f &&
            (!s->saver_fast || sp < 0 || s->cam_minus_floor_y <= 0.0f ||
             dir.y*hit <= -s->cam_minus_floor_y*RT_PLANE_ORDER_MARGIN)) {
            float t = -s->cam_minus_floor_y / dir.y;
            if (t > RT_TMIN_PRIMARY && t < hit) {
                hit = t;
                kind = RT_HIT_FLOOR;
                sp = -1;
            }
        }
        if (light && dir.y > 1.e-6f) {
            float t;
            if (rt_intersect_light_quad(s->cam_pos,dir,s->light_center,s->light_half_size,
                                        RT_TMIN_PRIMARY,hit,&t)) {
                hit = t;
                kind = RT_HIT_LIGHT;
                sp = -1;
            }
        }
        sum = v3_add(sum,shade_primary_sample(s,dir,hit,kind,sp,px,py,0U,false,counts));
    }
    counts->primary_rays += 4U;
    return sum;
}
#endif

static inline void resample_motion_pixel(const rt_prepared_scene_t *s, bool use_aie,
                                         uint16_t *dst, rt_ray_counts_t *count, int x, int y,
                                         rt_contour_row_t *row)
{
#if !RT_HAVE_AIE
    (void)use_aie;
    (void)row;
#endif
    rt_vec3_t sum = {0,0,0};
#if RT_HAVE_AIE
    if (use_aie && s->width >= 160) {
        sum = trace_contour4(s,x,y,count,row);
    } else
#endif
    {
        for (int n = 0; n < 4; ++n) {
            float ox = (n & 1) ? 0.75f : 0.25f;
            float oy = (n & 2) ? 0.75f : 0.25f;
            sum = v3_add(sum, trace_subpixel(s,x,y,0,false,ox,oy,count));
        }
    }
    store_motion_pixel(s,dst,y*s->width+x,
                 lut_tonemap(sum.x*0.25f),lut_tonemap(sum.y*0.25f),lut_tonemap(sum.z*0.25f));
}

static RT_HOT void antialias_span(const rt_prepared_scene_t *s, const rt_tile_job_t *j,
                                  uint16_t *dst, rt_ray_counts_t *count, int y, float lo, float hi,
                                  uint32_t *outline, rt_contour_row_t *row)
{
    int start = (int)rt_clampf(lo - 0.25f, (float)j->x0, (float)j->x1);
    int end = (int)rt_clampf(hi + 1.25f, (float)j->x0, (float)j->x1);
    for (int x = start; x < end; ++x) {
        if (outline) {
            unsigned i = (unsigned)(y*s->width+x);
            uint32_t bit = 1U << (i&31U);
            if (outline[i/32U] & bit) continue;
            outline[i/32U] |= bit;
        }
        resample_motion_pixel(s,j->use_aie,dst,count,x,y,row);
    }
}

static RT_HOT void antialias_motion_outline(const rt_prepared_scene_t *s, const rt_tile_job_t *j,
                                uint16_t *dst, rt_ray_counts_t *count, uint32_t *outline)
{
    const float du2 = v3_dot(s->ray_du,s->ray_du);
    rt_contour_row_t row;
    row.y = -1;
    for (int i = 0; i < s->sphere_end; ++i) {
        if (!s->sp_enabled[i] || j->x0 >= s->bounds[i].right || j->x1 <= s->bounds[i].left)
            continue;
        int first = j->y0 > s->bounds[i].top ? j->y0 : s->bounds[i].top;
        int last = j->y1 < s->bounds[i].bottom ? j->y1 : s->bounds[i].bottom;
        if (first >= last) continue;
        const rt_vec3_t origin = s->sp_cam_oc[i];
        const float c = s->sp_cam_c[i];
        const float k = v3_dot(origin,s->ray_du);
        const float a = k*k - c*du2;
        if (a >= -1.e-10f) continue;

        float l0 = 0, r0 = 0, l1 = 0, r1 = 0;
        bool top = sphere_span(s,origin,c,k,a,(float)first,&l0,&r0);
        for (int y = first; y < last; ++y) {
            bool bottom = sphere_span(s,origin,c,k,a,(float)y+1.0f,&l1,&r1);
            if (top && bottom) {
                float left = rt_fp_fminf(l0,l1), left_end = rt_fp_fmaxf(l0,l1);
                float right = rt_fp_fminf(r0,r1), right_end = rt_fp_fmaxf(r0,r1);
                /* The padded intervals can overlap at a silhouette tip.
                 * Shade their union so every pixel is sampled only once. */
                if (j->use_aie && s->width >= 160 && left_end + 1.25f >= right - 0.25f) {
                    antialias_span(s,j,dst,count,y,left,right_end,outline,&row);
                } else {
                    antialias_span(s,j,dst,count,y,left,left_end,outline,&row);
                    antialias_span(s,j,dst,count,y,right,right_end,outline,&row);
                }
            } else if (top || bottom) {
                antialias_span(s,j,dst,count,y,top?l0:l1,top?r0:r1,outline,&row);
            }
            top = bottom; l0 = l1; r0 = r1;
        }
    }
}

/* ---------- Diagnostic & Fast RGB565 Upscaler ---------- */

void rt_core_aie_diag(char *buf, int buf_len)
{
#if RT_HAVE_AIE
    aie_f4_u ua = {.f = {1.0f, 4.0f, 9.0f, 16.0f}};
    aie_f4_u ub = {.f = {2.0f, 3.0f, 10.0f, 12.0f}};
    aie_vfloat32_t v_zero = aie_splat_f(0.0f);
    aie_vbool32_t v_true = _aie_pfceqw(v_zero, v_zero);
    aie_f4_u ursq, urcp, usel;
    ursq.v = aie_rsqrt_f4(ua.v);
    urcp.v = aie_rcp_f4(ub.v);
    aie_vbool32_t mlt = _aie_pfcltw(ua.v, ub.v); /* T, F, T, F */
    usel.v = aie_sel_f4(mlt, ua.v, ub.v);        /* expect 1, 3, 9, 12 */
    int pop_lt = (int)_aie_pcpop_b32(mlt);
    int pop_not = (int)_aie_pcpop_b32(aie_not_b32(v_true, mlt)); /* expect 2 */
    snprintf(buf, (size_t)buf_len,
             "rsq=(%.3f,%.3f,%.3f,%.3f) rcp=(%.3f,%.3f) lt=%d not=%d sel=(%.0f,%.0f,%.0f,%.0f)",
             (double)ursq.f[0], (double)ursq.f[1], (double)ursq.f[2], (double)ursq.f[3],
             (double)urcp.f[0], (double)urcp.f[1],
             pop_lt, pop_not,
             (double)usel.f[0], (double)usel.f[1], (double)usel.f[2], (double)usel.f[3]);
#else
    snprintf(buf, (size_t)buf_len, "AIE not enabled");
#endif
}

void rt_antialias_motion(const rt_prepared_scene_t *s, const rt_tile_job_t *j,
                         uint16_t *dst, rt_ray_counts_t *count)
{
    antialias_motion_outline(s,j,dst,count,NULL);
}

static inline unsigned saver_phase0_channels(uint32_t rgb)
{
    /* Keep one lowest-phase channel per byte for the edge metric. */
    return ((uint32_t)s_saver_edge5[rgb >> 16] << 16) |
           ((uint32_t)s_saver_edge6[(rgb >> 8)&255U] << 8) | s_saver_edge5[rgb&255U];
}

static inline unsigned saver_rgb_edge(unsigned a, unsigned b)
{
    const uint32_t guards = 0x00808080U;
    const uint32_t ab = (a | guards) - b;
    const uint32_t ba = (b | guards) - a;
    /* Each guard prevents a borrow into the next channel. Expand each
     * sign into a byte mask and choose the larger-minus-smaller distance. */
    const uint32_t sign = ab & guards;
    const uint32_t take_ab = sign | (sign - (sign >> 7));
    const uint32_t diff = (ba ^ ((ab ^ ba) & take_ab)) & 0x007f7f7fU;
    const uint32_t weighted = ((diff & 0x007f007fU) << 1) | (diff & 0x00007f00U);
    return ((weighted * 0x00010101U) >> 16) & 255U;
}

static inline unsigned saver_approx_phase0(uint32_t rgb)
{
    return ((rgb >> 3)&0x001f001fU) | ((rgb >> 2)&0x00003f00U);
}

static inline bool saver_edge_crosses(uint32_t a, unsigned approx_a,
                                     uint32_t b, unsigned approx_b, unsigned threshold)
{
    /* For every recovered color, truncation is either the lowest phase
     * or one higher. Each absolute difference can therefore change by
     * one code at most, giving a total bound of 2 + 1 + 2. */
    const unsigned error_bound = 5U;
    const unsigned estimate = saver_rgb_edge(approx_a,approx_b);
    if (estimate + error_bound < threshold) return false;
    if (estimate >= threshold + error_bound) return true;
    return saver_rgb_edge(saver_phase0_channels(a),saver_phase0_channels(b)) >= threshold;
}

static inline bool saver_edge_to_neighbor(uint32_t at, unsigned approx_at,
                                         const uint16_t *dst, int i, unsigned threshold)
{
    const uint32_t neighbor = load_saver_rgb(dst,i);
    return saver_edge_crosses(at,approx_at,neighbor,saver_approx_phase0(neighbor),threshold);
}

static RT_HOT void mark_packed_detail_span(const uint16_t *dst, int row,
                                           int w, int start, int end, unsigned threshold,
                                           uint32_t *selected)
{
    if (start >= end) return;

    uint32_t at = load_saver_rgb(dst,row+start);
    unsigned approx_at = saver_approx_phase0(at);
    bool left = saver_edge_to_neighbor(at,approx_at,dst,row+start-1,threshold);
    for (int x = start; x < end; ++x) {
        const int i = row+x;
        const uint32_t next = load_saver_rgb(dst,i+1);
        const unsigned approx_next = saver_approx_phase0(next);
        const bool right = saver_edge_crosses(at,approx_at,next,approx_next,threshold);
        if (left || right ||
            saver_edge_to_neighbor(at,approx_at,dst,i-w,threshold) ||
            saver_edge_to_neighbor(at,approx_at,dst,i+w,threshold))
            selected[(unsigned)x/32U] |= 1U << (x&31);
        left = right;
        at = next;
        approx_at = approx_next;
    }
}

static unsigned rgb565_edge(uint16_t a, uint16_t b)
{
    return (unsigned)(abs((a >> 11) - (b >> 11))*2 +
             abs(((a >> 5)&63) - ((b >> 5)&63)) + abs((a&31)-(b&31))*2);
}

static void mark_saver_detail_row(const rt_prepared_scene_t *s, const rt_tile_job_t *j,
                                  const uint16_t *dst, int y, uint32_t *selected)
{
    const int w = s->width;
    memset(selected,0,((unsigned)w+31U)/32U*sizeof(selected[0]));
    if (y < 1 || y >= s->height-1) return;
    for (int object = -1; object < s->sphere_end; ++object) {
        if (object < 0 ? !s->light_visible :
                         (!s->sp_enabled[object] || s->sp_mat[object] != RT_MAT_MIRROR)) continue;
        const rt_screen_rect_t r = object < 0 ? s->light_bounds : s->bounds[object];
        if (y < r.top || y >= r.bottom) continue;
        int x0 = r.left > j->x0 ? r.left : j->x0;
        int x1 = r.right < j->x1 ? r.right : j->x1;
        const int start = x0 < 1 ? 1 : x0;
        const int end = x1 < w-1 ? x1 : w-1;
        const unsigned threshold = object < 0 ? 36U : 26U;
        if (s->saver_rgb) {
            mark_packed_detail_span(dst,y*w,w,start,end,threshold,selected);
            continue;
        }
        for (int x = start; x < end; ++x) {
            unsigned i = (unsigned)(y*w+x)*2U;
            uint16_t at = dst[i];
            if (rgb565_edge(dst[i-2U],at) >= threshold ||
                rgb565_edge(at,dst[i+2U]) >= threshold ||
                rgb565_edge(dst[i-(unsigned)w*2U],at) >= threshold ||
                rgb565_edge(at,dst[i+(unsigned)w*2U]) >= threshold)
                selected[(unsigned)x/32U] |= 1U << (x&31);
        }
    }
}

/* Use original colors for all edge decisions. The next row's selection is
 * saved before this row's supersampled pixels overwrite its neighbors. */
static void antialias_saver_details(const rt_prepared_scene_t *s, const rt_tile_job_t *j,
                                  uint16_t *dst, rt_ray_counts_t *count, const uint32_t *outline)
{
    int w = s->width;
    if (w > RT_STRESS_W_MAX || w < 3 || s->height < 3) return;
    unsigned words = ((unsigned)w+31U)/32U;
    uint32_t selected[2][(RT_STRESS_W_MAX+31)/32];
    rt_contour_row_t row;
    row.y = -1;
    mark_saver_detail_row(s,j,dst,j->y0,selected[j->y0&1]);
    for (int y = j->y0; y < j->y1; ++y) {
        if (y+1 < j->y1) mark_saver_detail_row(s,j,dst,y+1,selected[(y+1)&1]);
        for (unsigned i = 0; i < words; ++i) {
            for (unsigned pending=selected[y&1][i]; pending; pending &= pending-1U) {
                int x = (int)(i*32U+(unsigned)__builtin_ctz(pending));
                unsigned pixel = (unsigned)(y*w+x);
                if (!outline || !(outline[pixel/32U] & (1U << (pixel&31U))))
                    resample_motion_pixel(s,j->use_aie,dst,count,x,y,&row);
            }
        }
    }
}

void rt_antialias_saver_details(const rt_prepared_scene_t *s, const rt_tile_job_t *j,
                                uint16_t *dst, rt_ray_counts_t *count)
{
    antialias_saver_details(s,j,dst,count,NULL);
}

void rt_antialias_saver(const rt_prepared_scene_t *s, const rt_tile_job_t *j,
                        uint16_t *dst, rt_ray_counts_t *count, uint32_t *outline)
{
    memset(outline,0,RT_COVERAGE_WORDS((unsigned)(s->width*s->height))*sizeof(*outline));
    antialias_motion_outline(s,j,dst,count,outline);
    antialias_saver_details(s,j,dst,count,outline);
}

static inline void rt_copy_row_fast(uint16_t *dst, const uint16_t *src, int n)
{
#if RT_HAVE_AIE
    if ((((uintptr_t)dst | (uintptr_t)src) & 15U) == 0U && n >= 16) {
        typedef aie_vuint16_t aie_px8_t __attribute__((may_alias, aligned(16)));
        aie_px8_t *d = (aie_px8_t *)dst;
        const aie_px8_t *s = (const aie_px8_t *)src;
        while (n >= 32) {
            d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = s[3];
            d += 4; s += 4; n -= 32;
        }
        while (n >= 8) {
            *d++ = *s++;
            n -= 8;
        }
        dst = (uint16_t *)d;
        src = (const uint16_t *)s;
    }
#endif
    if (n > 0) {
        memcpy(dst, src, (size_t)n * sizeof(uint16_t));
    }
}

static RT_HOT void upscale_rgb565(const uint16_t *src, int src_w, int src_h,
                              uint16_t *dst, int dst_stride_px,
                              int dst_x, int dst_y, int dst_w, int dst_h,
                              uint8_t brightness, bool fine)
{
    if (!src || !dst || src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0) {
        return;
    }
    if (dst_w > 854) {
        dst_w = 854;
    }

    static uint16_t s_x_map[854];
    static int s_cached_sw = 0, s_cached_dw = 0;
    if (s_cached_sw != src_w || s_cached_dw != dst_w) {
        for (int x = 0; x < dst_w; x++) {
            s_x_map[x] = (uint16_t)((x * src_w) / dst_w);
        }
        s_cached_sw = src_w;
        s_cached_dw = dst_w;
    }

    bool dim = (brightness < 100U);
    uint16_t red[32], green[64], blue[32];
    if (dim) {
        for (unsigned i = 0; i < 64U; i++) {
            unsigned v = (i * (unsigned)brightness) / 100U;
            green[i] = (uint16_t)((v > 63U ? 63U : v) << 5);
            if (i < 32U) {
                blue[i] = (uint16_t)(v > 31U ? 31U : v);
                red[i] = (uint16_t)(blue[i] << 11);
            }
        }
    }

    const int repeat = fine ? 2 : 1;
    const int plane = src_w * src_h;
    int sy = 0, sy_acc = 0;
    int prev_sy1 = -1, prev_sy2 = -1;
    for (int y = 0; y < dst_h; y++) {
        uint16_t *drow = dst + (dst_y + y) * dst_stride_px + dst_x;
        int match_sy = (repeat == 2) ? prev_sy2 : prev_sy1;
        if (y >= repeat && sy == match_sy) {
            rt_copy_row_fast(drow, drow - repeat * dst_stride_px, dst_w);
            prev_sy2 = prev_sy1;
            prev_sy1 = sy;
            sy_acc += src_h;
            while (sy_acc >= dst_h) { sy_acc -= dst_h; sy++; }
            continue;
        }
        if (fine) {
            const int y_plane = ((dst_y + y) & 1) * plane;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
            if (!dim && !((uintptr_t)drow & 3U) && !((uintptr_t)src & 3U) && !(dst_x & 1)) {
                const rt_phase_pair_t *row32 = ((const rt_phase_pair_t *)src) + y_plane + sy * src_w;
                rt_phase_pair_t *out = (rt_phase_pair_t *)drow;
                if (dst_w == 4 * src_w) {
                    int sx = 0;
                    for (; sx + 4 <= src_w; sx += 4) {
                        uint32_t p0 = row32[sx + 0], p1 = row32[sx + 1];
                        uint32_t p2 = row32[sx + 2], p3 = row32[sx + 3];
                        out[0] = p0; out[1] = p0;
                        out[2] = p1; out[3] = p1;
                        out[4] = p2; out[5] = p2;
                        out[6] = p3; out[7] = p3;
                        out += 8;
                    }
                    for (; sx < src_w; ++sx) {
                        uint32_t p0 = row32[sx];
                        out[0] = p0; out[1] = p0;
                        out += 2;
                    }
                    prev_sy2 = prev_sy1; prev_sy1 = sy;
                    sy_acc += src_h; while (sy_acc >= dst_h) { sy_acc -= dst_h; sy++; }
                    continue;
                }
                if (dst_w == 3 * src_w && !(src_w & 1)) {
                    for (int sx = 0; sx < src_w; sx += 2) {
                        uint32_t p0 = row32[sx], p1 = row32[sx + 1];
                        out[0] = p0;
                        out[1] = (p0 & 0xFFFFU) | (p1 & 0xFFFF0000U);
                        out[2] = p1;
                        out += 3;
                    }
                    prev_sy2 = prev_sy1; prev_sy1 = sy;
                    sy_acc += src_h; while (sy_acc >= dst_h) { sy_acc -= dst_h; sy++; }
                    continue;
                }
                if (2 * dst_w == 5 * src_w && !(src_w & 3)) {
                    /* 5:2 ratio: repeats 3, 2, 3, 2 source pixels in groups of ten
                     * output pixels, reading a single contiguous uint32_t phase stream. */
                    for (int sx = 0; sx < src_w; sx += 4) {
                        uint32_t p0 = row32[sx + 0], p1 = row32[sx + 1];
                        uint32_t p2 = row32[sx + 2], p3 = row32[sx + 3];
                        out[0] = p0;
                        out[1] = (p0 & 0xFFFFU) | (p1 & 0xFFFF0000U);
                        out[2] = (p1 & 0xFFFFU) | (p2 & 0xFFFF0000U);
                        out[3] = p2;
                        out[4] = p3;
                        out += 5;
                    }
                    prev_sy2 = prev_sy1; prev_sy1 = sy;
                    sy_acc += src_h; while (sy_acc >= dst_h) { sy_acc -= dst_h; sy++; }
                    continue;
                }
                if (dst_w == 5 * src_w && !(src_w & 1)) {
                    for (int sx = 0; sx < src_w; sx += 2) {
                        uint32_t p0 = row32[sx], p1 = row32[sx + 1];
                        out[0] = p0; out[1] = p0;
                        out[2] = (p0 & 0xFFFFU) | (p1 & 0xFFFF0000U);
                        out[3] = p1; out[4] = p1;
                        out += 5;
                    }
                    prev_sy2 = prev_sy1; prev_sy1 = sy;
                    sy_acc += src_h; while (sy_acc >= dst_h) { sy_acc -= dst_h; sy++; }
                    continue;
                }
                if (dst_w == 6 * src_w) {
                    for (int sx = 0; sx < src_w; ++sx) {
                        uint32_t p0 = row32[sx];
                        out[0] = p0; out[1] = p0; out[2] = p0;
                        out += 3;
                    }
                    prev_sy2 = prev_sy1; prev_sy1 = sy;
                    sy_acc += src_h; while (sy_acc >= dst_h) { sy_acc -= dst_h; sy++; }
                    continue;
                }
            }
#endif
            const uint16_t *prow = src + (y_plane + sy * src_w) * 2;
            for (int x = 0; x < dst_w; ++x) {
                uint16_t v = prow[s_x_map[x] * 2 + ((dst_x + x) & 1)];
                drow[x] = dim ? (uint16_t)(red[v >> 11] | green[(v >> 5) & 63U] | blue[v & 31U]) : v;
            }
        } else {
            const uint16_t *srow = src + sy * src_w;
            if (!dim) {
                int x = 0;
                for (; x + 8 <= dst_w; x += 8) {
                    drow[x + 0] = srow[s_x_map[x + 0]];
                    drow[x + 1] = srow[s_x_map[x + 1]];
                    drow[x + 2] = srow[s_x_map[x + 2]];
                    drow[x + 3] = srow[s_x_map[x + 3]];
                    drow[x + 4] = srow[s_x_map[x + 4]];
                    drow[x + 5] = srow[s_x_map[x + 5]];
                    drow[x + 6] = srow[s_x_map[x + 6]];
                    drow[x + 7] = srow[s_x_map[x + 7]];
                }
                for (; x < dst_w; x++) {
                    drow[x] = srow[s_x_map[x]];
                }
            } else {
                for (int x = 0; x < dst_w; x++) {
                    uint16_t v = srow[s_x_map[x]];
                    drow[x] = (uint16_t)(red[v >> 11] | green[(v >> 5) & 63U] | blue[v & 31U]);
                }
            }
        }
        prev_sy2 = prev_sy1;
        prev_sy1 = sy;
        sy_acc += src_h;
        while (sy_acc >= dst_h) { sy_acc -= dst_h; sy++; }
    }
}

void rt_upscale_rgb565(const uint16_t *src, int sw, int sh, uint16_t *dst, int stride,
                       int x, int y, int w, int h, uint8_t brightness)
{
    upscale_rgb565(src, sw, sh, dst, stride, x, y, w, h, brightness, false);
}

void rt_upscale_fine_rgb565(const uint16_t *src, int sw, int sh, uint16_t *dst, int stride,
                            int x, int y, int w, int h, uint8_t brightness)
{
    upscale_rgb565(src, sw, sh, dst, stride, x, y, w, h, brightness, true);
}

/* Recover the color before interpolation, then quantize once at panel
 * coordinates. Interpolating individual RGB565 phases would filter the
 * panel dither pattern along with the image. */
static inline uint32_t recover_phase_rgb(const uint16_t *src, int plane, int i)
{
    uint32_t sum = 0;
    for (int phase_row = 0; phase_row < 2; ++phase_row) {
        const uint16_t *p = src + (i + phase_row * plane)*2;
        uint32_t a = p[0], b = p[1];
        sum += (a & 0xf81fU) + (b & 0xf81fU) + (((a & 0x07e0U) + (b & 0x07e0U)) << 16);
    }
    /* R and B have gaps between them and the sum of four G's fits at bit 21. */
    return ((uint32_t)s_recover5[(sum >> 11) & 127U] << 16) |
           ((uint32_t)s_recover6[sum >> 21] << 8) | s_recover5[sum & 127U];
}

static inline uint32_t filter_source_rgb(const uint16_t *src, int plane, int i, bool saver_rgb)
{
    if (!saver_rgb) return recover_phase_rgb(src,plane,i);
    return load_saver_rgb(src,i);
}

typedef struct {
    uint16_t first, second;
    uint16_t weight;
} rt_filter_coord_t;

static inline unsigned filter_weight(unsigned fraction)
{
    return (fraction*fraction*(768U-2U*fraction) + 32768U) >> 16;
}

static rt_filter_coord_t filter_coord(int x, int source, int target)
{
    /* Map the centers of the two pixel grids, extending the endpoint colors. */
    int q = ((2 * x + 1) * source * 128) / target - 128;
    if (q <= 0) return (rt_filter_coord_t){0,0,0};
    if (q >= (source - 1)*256)
        return (rt_filter_coord_t){(uint16_t)(source - 1),(uint16_t)(source - 1),0};
    unsigned t = (unsigned)q & 255U;
    /* Keep the center of a reconstructed edge sharp without negative lobes
     * or overshoot around the softbox and reflected highlights. */
    return (rt_filter_coord_t){(uint16_t)(q >> 8),(uint16_t)((q >> 8)+1),(uint16_t)filter_weight(t)};
}

static inline uint32_t mix_rgb8(uint32_t a, uint32_t b, unsigned w)
{
    const uint32_t rb = 0x00ff00ffU;
    unsigned v = 256U - w;
    uint32_t packed = (((a & rb)*v + (b & rb)*w + 0x00800080U) >> 8) & rb;
    uint32_t green = ((((a >> 8) & 255U)*v + ((b >> 8) & 255U)*w + 128U) >> 8) << 8;
    return packed | green;
}

uint32_t rt_reconstruct_pixel(const uint16_t *phases, bool saver_rgb, int sw, int sh, int w, int h, int x, int y)
{
    rt_filter_coord_t u = filter_coord(x,sw,w), v = filter_coord(y,sh,h);
    int plane = sw*sh;
    uint32_t top = mix_rgb8(filter_source_rgb(phases,plane,v.first*sw+u.first,saver_rgb),
                            filter_source_rgb(phases,plane,v.first*sw+u.second,saver_rgb),u.weight);
    uint32_t bottom = mix_rgb8(filter_source_rgb(phases,plane,v.second*sw+u.first,saver_rgb),
                               filter_source_rgb(phases,plane,v.second*sw+u.second,saver_rgb),u.weight);
    return mix_rgb8(top,bottom,v.weight);
}

enum { RT_FILTER_ROW_WORDS = 856 };
typedef struct {
    _Alignas(16) uint16_t r[RT_FILTER_ROW_WORDS];
    _Alignas(16) uint16_t g[RT_FILTER_ROW_WORDS];
    _Alignas(16) uint16_t b[RT_FILTER_ROW_WORDS];
} rt_filter_row_t;

static rt_filter_row_t filter_rows[2];

typedef struct {
    uint16_t first, second, end;
} rt_filter_run_t;

static int make_horizontal_runs(int sw, int w, rt_filter_run_t *runs, uint16_t *weights)
{
    int count = 0;
    for (int x = 0; x < w; ++x) {
        rt_filter_coord_t u = filter_coord(x,sw,w);
        if (!count || u.first != runs[count-1].first || u.second != runs[count-1].second) {
            runs[count++] = (rt_filter_run_t){.first=u.first,.second=u.second,.end=(uint16_t)(x+1)};
        } else {
            runs[count-1].end = (uint16_t)(x+1);
        }
        weights[x] = u.weight;
    }
    return count;
}

typedef struct {
    uint32_t rb_base, rb_delta, g_base, g_delta;
} rt_filter_pair_t;

static inline rt_filter_pair_t filter_pair(uint32_t left, uint32_t right)
{
    const uint32_t rb_mask = 0x00ff00ffU;
    return (rt_filter_pair_t){
        ((left & rb_mask)<<8) + 0x00800080U,
        (right & rb_mask) - (left & rb_mask),
        (left & 0x0000ff00U) + 128U,
        ((right>>8)&255U) - ((left>>8)&255U),
    };
}

static inline void store_horizontal_mix(rt_filter_row_t *out, int x,
                                       rt_filter_pair_t pair, unsigned weight)
{
    uint32_t rb = (pair.rb_base+pair.rb_delta*weight)>>8;
    out->r[x] = (uint16_t)(rb>>16);
    out->g[x] = (uint16_t)((pair.g_base+pair.g_delta*weight)>>8);
    out->b[x] = (uint16_t)(rb&255U);
}

static RT_HOT void reconstruct_row(const uint16_t *src, bool saver_rgb, int sw, int plane, int y,
                                   const rt_filter_run_t *runs, int count, const uint16_t *weights,
                                   rt_filter_row_t *out)
{
    int x = 0, last_right = -1, row = y*sw;
    uint32_t right = 0;
    for (int i = 0; i < count; ++i) {
        rt_filter_run_t run = runs[i];
        uint32_t left = run.first == last_right ? right : filter_source_rgb(src,plane,row+run.first,saver_rgb);
        right = run.second == run.first ? left : filter_source_rgb(src,plane,row+run.second,saver_rgb);
        last_right = run.second;
        const rt_filter_pair_t pair = filter_pair(left,right);
        for (; x < run.end; ++x)
            store_horizontal_mix(out,x,pair,weights[x]);
    }
}

/* Centered 5:2 mapping repeats after each five destination pixels. The
 * interior fractions from filter_coord are 25, 128, 230, 76, 179 in Q8.
 * The first and last destination centers extend their endpoint color. */
static RT_HOT void reconstruct_5x2_row(const uint16_t *src, int sw, int y, rt_filter_row_t *out)
{
    const int row = y*sw;
    uint32_t left = filter_source_rgb(src,0,row,true);
    store_horizontal_mix(out,0,filter_pair(left,left),0);
    int x = 1;
    for (int j = 1; j < sw-1; j += 2, x += 5) {
        const uint32_t center = filter_source_rgb(src,0,row+j,true);
        const uint32_t right = filter_source_rgb(src,0,row+j+1,true);
        const rt_filter_pair_t first = filter_pair(left,center);
        const rt_filter_pair_t second = filter_pair(center,right);
        store_horizontal_mix(out,x,first,filter_weight(25));
        store_horizontal_mix(out,x+1,first,filter_weight(128));
        store_horizontal_mix(out,x+2,first,filter_weight(230));
        store_horizontal_mix(out,x+3,second,filter_weight(76));
        store_horizontal_mix(out,x+4,second,filter_weight(179));
        left = right;
    }
    const uint32_t right = filter_source_rgb(src,0,row+sw-1,true);
    const rt_filter_pair_t last = filter_pair(left,right);
    store_horizontal_mix(out,x,last,filter_weight(25));
    store_horizontal_mix(out,x+1,last,filter_weight(128));
    store_horizontal_mix(out,x+2,last,filter_weight(230));
    store_horizontal_mix(out,x+3,filter_pair(right,right),0);
}

typedef enum {
    RT_FILTER_GENERAL, RT_FILTER_5_OVER_2, RT_FILTER_3_OVER_1, RT_FILTER_4_OVER_1,
} rt_filter_ratio_t;

/* With a centered 3:1 grid one output coincides with each source pixel.
 * The other two use the same Q8 coordinates (85 and 170) on every pair. */
static RT_HOT void reconstruct_3x_row(const uint16_t *src, int sw, int y, rt_filter_row_t *out)
{
    const int row = y*sw;
    uint32_t left = filter_source_rgb(src,0,row,true);
    store_horizontal_mix(out,0,filter_pair(left,left),0);
    int x = 1;
    for (int j = 1; j < sw; ++j, x += 3) {
        const uint32_t right = filter_source_rgb(src,0,row+j,true);
        const rt_filter_pair_t pair = filter_pair(left,right);
        store_horizontal_mix(out,x,pair,0);
        store_horizontal_mix(out,x+1,pair,filter_weight(85));
        store_horizontal_mix(out,x+2,pair,filter_weight(170));
        left = right;
    }
    const rt_filter_pair_t end = filter_pair(left,left);
    store_horizontal_mix(out,x,end,0);
    store_horizontal_mix(out,x+1,end,0);
}

/* The centered 4:1 grid extends each endpoint by two pixels. */
static RT_HOT void reconstruct_4x_row(const uint16_t *src, int sw, int y, rt_filter_row_t *out)
{
    const int row = y*sw;
    uint32_t left = filter_source_rgb(src,0,row,true);
    const rt_filter_pair_t start = filter_pair(left,left);
    store_horizontal_mix(out,0,start,0);
    store_horizontal_mix(out,1,start,0);
    int x = 2;
    for (int j = 1; j < sw; ++j, x += 4) {
        const uint32_t right = filter_source_rgb(src,0,row+j,true);
        const rt_filter_pair_t pair = filter_pair(left,right);
        store_horizontal_mix(out,x,pair,filter_weight(32));
        store_horizontal_mix(out,x+1,pair,filter_weight(96));
        store_horizontal_mix(out,x+2,pair,filter_weight(160));
        store_horizontal_mix(out,x+3,pair,filter_weight(224));
        left = right;
    }
    const rt_filter_pair_t end = filter_pair(left,left);
    store_horizontal_mix(out,x,end,0);
    store_horizontal_mix(out,x+1,end,0);
}

static inline rt_filter_ratio_t panel_filter_ratio(bool saver_rgb, int sw, int w)
{
    if (!saver_rgb || sw > w) return RT_FILTER_GENERAL;
    if (sw*5 == w*2) return RT_FILTER_5_OVER_2;
    if (sw*3 == w) return RT_FILTER_3_OVER_1;
    if (sw*4 == w) return RT_FILTER_4_OVER_1;
    return RT_FILTER_GENERAL;
}

static inline void reconstruct_panel_row(const uint16_t *src, bool saver_rgb, int sw, int plane,
                                         int y, const rt_filter_run_t *runs, int count,
                                         const uint16_t *weights, rt_filter_row_t *out, rt_filter_ratio_t ratio)
{
    switch (ratio) {
        case RT_FILTER_5_OVER_2: reconstruct_5x2_row(src,sw,y,out); break;
        case RT_FILTER_3_OVER_1: reconstruct_3x_row(src,sw,y,out); break;
        case RT_FILTER_4_OVER_1: reconstruct_4x_row(src,sw,y,out); break;
        default: reconstruct_row(src,saver_rgb,sw,plane,y,runs,count,weights,out); break;
    }
}

static inline uint16_t filter_output_pixel(uint32_t rgb, bool odd_x, bool odd_y, uint8_t brightness)
{
    unsigned r = rgb >> 16, g = (rgb >> 8) & 255U, b = rgb & 255U;
    if (brightness < 100U) {
        r = (r*brightness + 50U)/100U;
        g = (g*brightness + 50U)/100U;
        b = (b*brightness + 50U)/100U;
    }
    rt_dither_pair_t c0 = s_dither_red[r], c1 = s_dither_green[g], c2 = s_dither_blue[b];
    uint32_t pair = odd_y ? c0.phases23 | c1.phases23 | c2.phases23 :
                           c0.phases01 | c1.phases01 | c2.phases01;
    return (uint16_t)(pair >> (odd_x*16));
}

static inline uint32_t filter_row_rgb(const rt_filter_row_t *row, int x)
{
    return ((uint32_t)row->r[x] << 16) | ((uint32_t)row->g[x] << 8) | row->b[x];
}

#if RT_HAVE_AIE
typedef aie_vuint16_t rt_filter_vec_t __attribute__((may_alias,aligned(16)));

static inline aie_vuint16_t filter_add8(aie_vuint16_t a, aie_vuint16_t b)
{
    return (aie_vuint16_t)_aie_addh((aie_vint16_t)a,(aie_vint16_t)b);
}

/* Exact for 0..25550, the full domain of a brightness product plus
 * rounding. The shifted estimate is low and leaves a remainder below 800. */
static inline aie_vuint16_t filter_div100(aie_vuint16_t n)
{
    aie_vuint16_t q = filter_add8(_aie_srlih(n,7),_aie_srlih(n,9));
    aie_vint16_t rem = _aie_subh((aie_vint16_t)n,_aie_mulh((aie_vint16_t)q,_aie_lih(100)));
    return filter_add8(q,_aie_srlih((aie_vuint16_t)_aie_mulh(rem,_aie_lih(41)),12));
}

static inline aie_vuint16_t filter_quantize8(aie_vuint16_t v, aie_vuint16_t d,
                                           aie_vint16_t levels)
{
    aie_vuint16_t n = filter_add8((aie_vuint16_t)_aie_mulh((aie_vint16_t)v,levels),d);
    /* For these nonnegative numerators this is exactly floor(n / 255). */
    return _aie_srlih(filter_add8(filter_add8(n,(aie_vuint16_t)_aie_lih(1)),_aie_srlih(n,8)),8);
}

static inline aie_vuint16_t filter_channel8(const uint16_t *a, const uint16_t *b, int x,
    aie_vint16_t wa, aie_vint16_t wb, aie_vuint16_t d, aie_vint16_t levels,
    bool dim, aie_vint16_t brightness)
{
    aie_vint16_t ca = (aie_vint16_t)*(const rt_filter_vec_t *)(a+x);
    aie_vint16_t cb = (aie_vint16_t)*(const rt_filter_vec_t *)(b+x);
    aie_vuint16_t v = filter_add8((aie_vuint16_t)_aie_mulh(ca,wa),(aie_vuint16_t)_aie_mulh(cb,wb));
    v = _aie_srlih(filter_add8(v,(aie_vuint16_t)_aie_lih(128)),8);
    if (dim) {
        aie_vuint16_t scaled = (aie_vuint16_t)_aie_mulh((aie_vint16_t)v,brightness);
        v = filter_div100(filter_add8(scaled,(aie_vuint16_t)_aie_lih(50)));
    }
    return filter_quantize8(v,d,levels);
}

static inline aie_vuint16_t filter_pack8(aie_vuint16_t r, aie_vuint16_t g, aie_vuint16_t b)
{
    return _aie_orh(b,_aie_orh((aie_vuint16_t)_aie_sllih((aie_vint16_t)r,11),
                              (aie_vuint16_t)_aie_sllih((aie_vint16_t)g,5)));
}

_Alignas(16) static const uint16_t filter_thresholds[4][8] = {
    {32,160,32,160,32,160,32,160}, {160,32,160,32,160,32,160,32},
    {224,96,224,96,224,96,224,96}, {96,224,96,224,96,224,96,224}
};

static inline __attribute__((always_inline))
void filter_scanline_aie_kernel(const rt_filter_row_t *a, const rt_filter_row_t *b,
                                uint16_t *dst, int w, unsigned weight, int x, int y,
                                bool dim, uint8_t brightness)
{
    const aie_vuint16_t d = *(const rt_filter_vec_t *)filter_thresholds[2*(y&1)+(x&1)];
    const aie_vint16_t wb = _aie_mfcpuh((int16_t)weight);
    const aie_vint16_t wa = _aie_mfcpuh((int16_t)(256U-weight));
    const aie_vint16_t light = dim ? _aie_mfcpuh((int16_t)brightness) : _aie_lih(100);
    for (int i = 0; i < w; i += 8) {
        aie_vuint16_t r = filter_channel8(a->r,b->r,i,wa,wb,d,_aie_lih(31),dim,light);
        aie_vuint16_t g = filter_channel8(a->g,b->g,i,wa,wb,d,_aie_lih(63),dim,light);
        aie_vuint16_t b8 = filter_channel8(a->b,b->b,i,wa,wb,d,_aie_lih(31),dim,light);
        *(rt_filter_vec_t *)(dst+i) = filter_pack8(r,g,b8);
    }
}

static RT_HOT void filter_scanline_aie(const rt_filter_row_t *a, const rt_filter_row_t *b,
                                     uint16_t *dst, int w, unsigned weight, int x, int y,
                                     uint8_t brightness)
{
    if (brightness < 100U)
        filter_scanline_aie_kernel(a,b,dst,w,weight,x,y,true,brightness);
    else
        filter_scanline_aie_kernel(a,b,dst,w,weight,x,y,false,100U);
}

typedef struct {
    aie_vuint16_t base;
    aie_vint16_t delta;
} rt_filter_blend8_t;

static inline rt_filter_blend8_t filter_blend8(const uint16_t *a, const uint16_t *b, int x)
{
    const aie_vint16_t top = (aie_vint16_t)*(const rt_filter_vec_t *)(a+x);
    const aie_vint16_t bottom = (aie_vint16_t)*(const rt_filter_vec_t *)(b+x);
    return (rt_filter_blend8_t) {
        filter_add8((aie_vuint16_t)_aie_sllih(top,8),(aie_vuint16_t)_aie_lih(128)),
        _aie_subh(bottom,top)
    };
}

static inline aie_vuint16_t filter_blended8(rt_filter_blend8_t blend, aie_vint16_t weight,
                                           aie_vuint16_t dither, aie_vint16_t levels)
{
    /* The final numerator fits in 16 bits. Modular arithmetic also
     * covers a negative delta product before adding the base. */
    const aie_vuint16_t n = filter_add8(blend.base,(aie_vuint16_t)_aie_mulh(blend.delta,weight));
    return filter_quantize8(_aie_srlih(n,8),dither,levels);
}

static inline void filter_store_blended8(uint16_t *dst, rt_filter_blend8_t r,
                                        rt_filter_blend8_t g, rt_filter_blend8_t b,
                                        aie_vint16_t weight, aie_vuint16_t dither)
{
    const aie_vuint16_t red = filter_blended8(r,weight,dither,_aie_lih(31));
    const aie_vuint16_t green = filter_blended8(g,weight,dither,_aie_lih(63));
    const aie_vuint16_t blue = filter_blended8(b,weight,dither,_aie_lih(31));
    *(rt_filter_vec_t *)dst = filter_pack8(red,green,blue);
}

static inline __attribute__((always_inline))
void filter_scanline_group_kernel(const rt_filter_row_t *a, const rt_filter_row_t *b,
                                  uint16_t *dst, int stride, int w, const unsigned *weights,
                                  int dx, int dy, bool third_line)
{
    const int phase = 2*(dy&1)+(dx&1);
    const aie_vuint16_t d0 = *(const rt_filter_vec_t *)filter_thresholds[phase];
    const aie_vuint16_t d1 = *(const rt_filter_vec_t *)filter_thresholds[phase^2];
    const aie_vint16_t w0 = _aie_mfcpuh((int16_t)weights[0]);
    const aie_vint16_t w1 = _aie_mfcpuh((int16_t)weights[1]);
    const aie_vint16_t w2 = third_line ? _aie_mfcpuh((int16_t)weights[2]) : _aie_lih(0);
    for (int x = 0; x < w; x += 8) {
        const rt_filter_blend8_t r = filter_blend8(a->r,b->r,x);
        const rt_filter_blend8_t g = filter_blend8(a->g,b->g,x);
        const rt_filter_blend8_t blue = filter_blend8(a->b,b->b,x);
        filter_store_blended8(dst+x,r,g,blue,w0,d0);
        filter_store_blended8(dst+stride+x,r,g,blue,w1,d1);
        if (third_line) filter_store_blended8(dst+2*stride+x,r,g,blue,w2,d0);
    }
}

static RT_HOT void filter_scanline_group_aie(const rt_filter_row_t *a, const rt_filter_row_t *b,
                                            uint16_t *dst, int stride, int w, const unsigned *weights,
                                            int dx, int dy, int lines)
{
    if (lines == 3)
        filter_scanline_group_kernel(a,b,dst,stride,w,weights,dx,dy,true);
    else
        filter_scanline_group_kernel(a,b,dst,stride,w,weights,dx,dy,false);
}

/* Keep the portable scaler as a fallback if a toolchain or silicon change
 * alters halfword arithmetic or the order of a vector store. */
static bool check_filter_aie(void)
{
    rt_filter_row_t *a = &filter_rows[0], *b = &filter_rows[1];
    _Alignas(16) uint16_t actual[16];
    _Alignas(16) uint16_t group[3*16];
    uint32_t state = 0xa7e883bcU;
    for (unsigned n = 0; n <= 256; ++n) {
        for (int k = 0; k < 16; ++k) {
            state = state*1664525U + 1013904223U;
            a->r[k] = (uint16_t)(state >> 24);
            a->g[k] = (uint16_t)((state >> 16)&255U);
            a->b[k] = (uint16_t)((state >> 8)&255U);
            state = state*1664525U + 1013904223U;
            b->r[k] = (uint16_t)(state >> 24);
            b->g[k] = (uint16_t)((state >> 16)&255U);
            b->b[k] = (uint16_t)((state >> 8)&255U);
        }
        a->r[0] = a->g[0] = a->b[0] = b->r[15] = b->g[15] = b->b[15] = 0;
        b->r[0] = b->g[0] = b->b[0] = a->r[15] = a->g[15] = a->b[15] = 255;
        for (int y = 0; y < 2; ++y) {
            for (int x = 0; x < 2; ++x) {
                uint8_t brightnesses[] = {100U,(uint8_t)((n*61U+3U*(unsigned)(y*2+x))%100U)};
                for (unsigned p = 0; p < 2U; ++p) {
                    uint8_t brightness = brightnesses[p];
                    filter_scanline_aie(a,b,actual,16,n,x,y,brightness);
                    for (int k = 0; k < 16; ++k) {
                        uint32_t rgb = mix_rgb8(filter_row_rgb(a,k),filter_row_rgb(b,k),n);
                        if (actual[k] != filter_output_pixel(rgb,((k+x)&1)!=0,y!=0,brightness)) return false;
                    }
                }
                const unsigned weights[] = {n,256U-n,(n*37U)%257U};
                for (int lines = 2; lines <= 3; ++lines) {
                    filter_scanline_group_aie(a,b,group,16,16,weights,x,y,lines);
                    for (int line = 0; line < lines; ++line) {
                        for (int k = 0; k < 16; ++k) {
                            const uint32_t rgb = mix_rgb8(filter_row_rgb(a,k),filter_row_rgb(b,k),weights[line]);
                            if (group[line*16+k] != filter_output_pixel(rgb,((k+x)&1)!=0,((y+line)&1)!=0,100U))
                                return false;
                        }
                    }
                }
            }
        }
    }
    return true;
}
#endif

bool rt_saver_filter_has_aie(void)
{
#if RT_HAVE_AIE
    static uint8_t checked;
    if (!checked) {
        if (!s_lut_ready) rt_core_init();
        checked = check_filter_aie() ? 1U : 2U;
    }
    return checked == 1U;
#else
    return false;
#endif
}

void rt_upscale_saver_rgb565(const uint16_t *src, bool saver_rgb, int sw, int sh, uint16_t *dst, int stride,
                             int dx, int dy, int w, int h, uint8_t brightness)
{
    if (!src || !dst || sw <= 0 || sh <= 0 || w <= 0 || w > 854 || h <= 0) return;
    if (!s_lut_ready) rt_core_init();
    /* Renderer and panel compose use distinct buffers. The panel thread is
     * the sole caller of this scanline workspace. Keep it off the RX stack. */
    static rt_filter_run_t runs[RT_FILTER_ROW_WORDS];
    static uint16_t weights[RT_FILTER_ROW_WORDS];
    static int cached_sw, cached_w, run_count;
    const rt_filter_ratio_t ratio = panel_filter_ratio(saver_rgb,sw,w);
    if (ratio == RT_FILTER_GENERAL && (cached_sw != sw || cached_w != w)) {
        run_count = make_horizontal_runs(sw,w,runs,weights);
        cached_sw = sw;
        cached_w = w;
    }
    int source_row[2] = {-1,-1};
    const int plane = sw * sh;
#if RT_HAVE_AIE
    const bool use_aie = w >= 8 && rt_saver_filter_has_aie();
#endif
    for (int y = 0; y < h; ) {
        rt_filter_coord_t v = filter_coord(y,sh,h);
        int top = v.first & 1, bottom = v.second & 1;
        if (source_row[top] != v.first) {
            reconstruct_panel_row(src,saver_rgb,sw,plane,v.first,runs,run_count,weights,
                                  &filter_rows[top],ratio);
            source_row[top] = v.first;
        }
        if (source_row[bottom] != v.second) {
            reconstruct_panel_row(src,saver_rgb,sw,plane,v.second,runs,run_count,weights,
                                  &filter_rows[bottom],ratio);
            source_row[bottom] = v.second;
        }
        uint16_t *line = dst + (dy+y)*stride + dx;
        int x = 0;
        int lines = 1;
        unsigned vertical_weights[3] = {v.weight};
#if RT_HAVE_AIE
        if (use_aie && ((uintptr_t)line & 15U) == 0U) {
            x = w & ~7;
            if (brightness >= 100U && stride%8 == 0) {
                for (; lines < 3 && y+lines < h; ++lines) {
                    const rt_filter_coord_t next = filter_coord(y+lines,sh,h);
                    if (next.first != v.first || next.second != v.second) break;
                    vertical_weights[lines] = next.weight;
                }
            }
            if (lines > 1)
                filter_scanline_group_aie(&filter_rows[top],&filter_rows[bottom],line,stride,x,
                                          vertical_weights,dx,dy+y,lines);
            else
                filter_scanline_aie(&filter_rows[top],&filter_rows[bottom],line,x,v.weight,dx,dy+y,brightness);
        }
#endif
        for (; x < w; ++x) {
            const uint32_t a = filter_row_rgb(&filter_rows[top],x);
            const uint32_t b = filter_row_rgb(&filter_rows[bottom],x);
            const bool odd_x = ((dx+x)&1)!=0;
            for (int j = 0; j < lines; ++j)
                line[j*stride+x] = filter_output_pixel(mix_rgb8(a,b,vertical_weights[j]),
                                                      odd_x,((dy+y+j)&1)!=0,brightness);
        }
        y += lines;
    }
}
