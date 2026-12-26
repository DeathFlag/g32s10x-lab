#include "npd_math.h"

/* Bit-trick reciprocal (no libm / no soft-float library dependency).
 * Three Newton iterations bring a ~5% seed down to < 1e-6 relative error,
 * which keeps atan2/fmod deterministic and accurate on wasm32 & RV32. */
static float npd_divf(float num, float den)
{
    if (den == 0.f) return 0.f;
    float c = den < 0.f ? -den : den;
    float n = den < 0.f ? -num : num;
    union { float f; uint32_t u; } bits;
    bits.f = c;
    bits.u = 0x7EF311C3u - bits.u;
    float y = bits.f;
    y = y * (2.f - c * y);
    y = y * (2.f - c * y);
    y = y * (2.f - c * y);
    return n * y;
}

static float reduce_quadrant(float x, int *quadrant)
{
    *quadrant = 0;
    if (!(x > -1.0e30f && x < 1.0e30f)) return 0.f;
    double n = (double)x * 0.63661977236758134308;
    if (n > 2000000000.0) n = 2000000000.0;
    if (n < -2000000000.0) n = -2000000000.0;
    const int32_t ni = (int32_t)(n >= 0.0 ? n + 0.5 : n - 0.5);
    int q = ni % 4;
    if (q < 0) q += 4;
    *quadrant = q;
    const double r = (double)x - (double)ni * 1.5707963267948966;
    return (float)r;
}

static float sin_poly(float x)
{
    const float x2 = x * x;
    return x * (1.f + x2 * (-0.16666666666666666f + x2 * (0.008333333333333333f +
        x2 * (-0.0001984126984126984f + x2 * (2.7557319223985893e-6f +
        x2 * (-2.505210838544172e-8f))))));
}

static float cos_poly(float x)
{
    const float x2 = x * x;
    return 1.f + x2 * (-0.5f + x2 * (0.041666666666666664f + x2 * (-0.001388888888888889f +
        x2 * (2.48015873015873e-5f + x2 * (-2.7557319223985893e-7f +
        x2 * 2.08767569878681e-9f)))));
}

float npd_sin(float x)
{
    int q;
    const float r = reduce_quadrant(x, &q);
    switch (q) {
    case 0: return sin_poly(r);
    case 1: return cos_poly(r);
    case 2: return -sin_poly(r);
    default: return -cos_poly(r);
    }
}

float npd_cos(float x)
{
    int q;
    const float r = reduce_quadrant(x, &q);
    switch (q) {
    case 0: return cos_poly(r);
    case 1: return -sin_poly(r);
    case 2: return -cos_poly(r);
    default: return sin_poly(r);
    }
}

float npd_sqrt(float x)
{
    if (x <= 0.f) return 0.f;
#if defined(__clang__) || defined(__GNUC__)
    return __builtin_sqrtf(x);
#else
    float r = x > 1.f ? x : 1.f;
    for (int i = 0; i < 12; ++i) r = 0.5f * (r + x / r);
    return r;
#endif
}

float npd_atan2(float y, float x)
{
    if (x == 0.f && y == 0.f) return 0.f;
    const float ax = npd_absf(x), ay = npd_absf(y);
    float z = (ax >= ay) ? npd_divf(ay, ax) : npd_divf(ax, ay);
    float bias = 0.f;
    if (z > 0.41421356237f) {
        z = npd_divf(z - 1.f, z + 1.f);
        bias = NPD_PI * 0.25f;
    }
    const float u = z * z;
    float a = bias + z * (1.f + u * (-1.f / 3.f + u * (1.f / 5.f + u * (-1.f / 7.f +
              u * (1.f / 9.f + u * (-1.f / 11.f + u * (1.f / 13.f - u / 15.f)))))));
    if (ay > ax) a = 0.5f * NPD_PI - a;
    if (x < 0.f) a = NPD_PI - a;
    return y < 0.f ? -a : a;
}

float npd_floor(float x)
{
    const int32_t i = (int32_t)x;
    return (float)(x < (float)i ? i - 1 : i);
}

float npd_fmod(float x, float y)
{
    if (y == 0.f) return 0.f;
    const float q = (float)(int32_t)npd_divf(x, y);
    return x - q * y;
}
