#include "sandbox_texture.h"

#include <math.h>
#include <stddef.h>

uint16_t sb_texture_sample(const sb_texture_t *t, float u, float v)
{
    if (!t || !t->pixels || t->width == 0u || t->height == 0u)
        return 0;

    /* NaN and infinity must not reach the index arithmetic: a NaN compares
     * false against everything, so the floor/round below would produce an
     * undefined index and read outside the buffer. */
    if (!isfinite(u))
        u = 0.0f;
    if (!isfinite(v))
        v = 0.0f;

    /* u is periodic. fmodf keeps the fractional part with the sign of the
     * input, hence the second correction for negatives. */
    float fu = u - floorf(u);
    if (!(fu >= 0.0f) || fu >= 1.0f)
        fu = 0.0f;

    /* v clamps: past either pole the edge row repeats. */
    if (v < 0.0f)
        v = 0.0f;
    if (v > 1.0f)
        v = 1.0f;

    unsigned x = (unsigned)(fu * (float)t->width);
    if (x >= t->width)
        x = t->width - 1u;

    /* v is clamped to [0,1] inclusive, so the exact upper value maps to the
     * last row rather than one past it. */
    unsigned y = (unsigned)(v * (float)(t->height - 1u) + 0.5f);
    if (y >= t->height)
        y = t->height - 1u;

    return t->pixels[(size_t)y * t->width + x];
}

/* Denser latitude samples bound the error at the poles (the derivative
 * of asin tends to infinity there). The square root also has a separate
 * high-density interval next to zero, where a ray grazes the silhouette. */
enum { SB_ATAN_N = 256, SB_ASIN_N = 4096, SB_ROOT_N = 1024, SB_LIMB_N = 256 };
static float s_asin[SB_ASIN_N + 1], s_atan[SB_ATAN_N + 1];
static float s_root[SB_ROOT_N + 1], s_limb[SB_LIMB_N + 1];
static int s_trig_lut_ready;

void sb_texture_init(void)
{
    if (s_trig_lut_ready)
        return;
    for (unsigned i = 0; i <= SB_ATAN_N; ++i)
        s_atan[i] = atanf((float)i / SB_ATAN_N) * (1.0f / 6.283185307f);
    for (unsigned i = 0; i <= SB_ASIN_N; ++i)
        s_asin[i] = asinf((float)i / SB_ASIN_N) * (1.0f / 3.141592654f);
    for (unsigned i = 0; i <= SB_ROOT_N; ++i)
        s_root[i] = sqrtf((float)i / SB_ROOT_N);
    for (unsigned i = 0; i <= SB_LIMB_N; ++i)
        s_limb[i] = sqrtf((float)i / (SB_LIMB_N * 64u));
    s_trig_lut_ready = 1;
}

static inline float lerp_lut(const float *table, float x)
{
    const unsigned i = (unsigned)x;
    const float a = table[i];
    return a + (table[i + 1u] - a) * (x - (float)i);
}

float sb_sqrt_unit(float x)
{
    if (x <= 0.0f) return 0.0f;
    if (x >= 1.0f) return 1.0f;
    if (x < 1.0f / 64.0f)
        return lerp_lut(s_limb, x * (64.0f * SB_LIMB_N));
    return lerp_lut(s_root, x * SB_ROOT_N);
}

static inline void surface_uv(float nx, float ny, float nz, float *u, float *v)
{
    const float ax = fabsf(nx);
    const float az = fabsf(nz);
    const float ay = fabsf(ny);
    float lon = 0.0f;
    if (az >= ax) {
        if (az > 0.0f) {
            const float ratio = ax / az;
            const float base = ratio < 1.0f ? lerp_lut(s_atan, ratio * SB_ATAN_N) : 0.125f;
            lon = nz < 0.0f ? 0.5f - base : base;
        }
    } else {
        const float base = lerp_lut(s_atan, (az / ax) * SB_ATAN_N);
        lon = nz < 0.0f ? 0.25f + base : 0.25f - base;
    }
    const float lat = ay < 1.0f ? lerp_lut(s_asin, ay * SB_ASIN_N) : 0.5f;
    *u = 0.5f + (nx < 0.0f ? -lon : lon);
    *v = 0.5f + (ny < 0.0f ? lat : -lat);
}

uint16_t sb_texture_surface(const sb_texture_t *t, float nx, float ny,
                            float nz, float spin)
{
    float u, v;
    surface_uv(nx, ny, nz, &u, &v);
    u += spin;
    u -= (float)(unsigned)u;
    const unsigned col = (unsigned)(u * (float)t->width);
    const unsigned row = (unsigned)(v * (float)(t->height - 1u) + 0.5f);
    return t->pixels[(size_t)row * t->width + col];
}

void sb_texture_uv_from_normal(const sb_texture_t *t, float nx, float ny,
                               float nz, float *u, float *v)
{
    (void)t;
    sb_texture_init();
    float uu, vv;
    surface_uv(nx, ny, nz, &uu, &vv);
    if (u) *u = uu;
    if (v) *v = vv;
}
