/* Host regression for equirectangular texture sampling.
 *
 * The two wrap modes are the whole interface: longitude wraps (a sphere has no
 * seam you can see from the front) and latitude clamps (walking past a pole
 * must not teleport to the other hemisphere). Both are checked against a 2x2
 * texture whose four texels are all distinct, so a wrong index is obvious.
 */
#include "sandbox_texture.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>

int main(void)
{
    static const uint16_t px[4] = {0x1111, 0x2222, 0x3333, 0x4444}; /* 2x2 */
    const sb_texture_t t = {.pixels = px, .width = 2, .height = 2};

    assert(sb_texture_sample(&t, 0.0f, 0.0f) == 0x1111);
    assert(sb_texture_sample(&t, 0.75f, 0.0f) == 0x2222);
    assert(sb_texture_sample(&t, 0.0f, 0.75f) == 0x3333);
    assert(sb_texture_sample(&t, 0.75f, 0.75f) == 0x4444);

    /* u wraps: 1.0 is the same meridian as 0.0. */
    assert(sb_texture_sample(&t, 1.0f, 0.0f) == 0x1111);
    /* Negative u wraps too, rather than clamping. */
    assert(sb_texture_sample(&t, -1.0f, 0.0f) == 0x1111);

    /* v clamps: past the south pole stays at the last row, past the north pole
     * stays at the first, and neither reads out of bounds. */
    assert(sb_texture_sample(&t, 0.0f, 1.5f) == 0x3333);
    assert(sb_texture_sample(&t, 0.0f, -0.5f) == 0x1111);
    assert(sb_texture_sample(&t, 0.0f, 1.0f) == 0x3333);

    /* Degenerate inputs must not read memory or divide by zero. */
    const sb_texture_t empty = {.pixels = NULL, .width = 0, .height = 0};
    assert(sb_texture_sample(&empty, 0.5f, 0.5f) == 0);
    assert(sb_texture_sample(NULL, 0.5f, 0.5f) == 0);

    /* NaN must not index the array. */
    const uint16_t safe = sb_texture_sample(&t, NAN, NAN);
    assert(safe == 0x1111 || safe == 0x2222 || safe == 0x3333 || safe == 0x4444);

    /* A 1x1 texture returns its only texel for every coordinate. */
    static const uint16_t one = 0xBEEF;
    const sb_texture_t tiny = {.pixels = &one, .width = 1, .height = 1};
    assert(sb_texture_sample(&tiny, 0.3f, 0.7f) == 0xBEEF);
    assert(sb_texture_sample(&tiny, -5.0f, 9.0f) == 0xBEEF);

    /* --- uv_from_normal agrees with the exact trig ---------------------- */
    /* Include normals exponentially close to the poles and the U seam. */
    {
        float worst_u = 0.0f, worst_v = 0.0f;
        unsigned tested = 0;
        for (int i = 0; i < 16000; ++i) {
            const float a = (float)i * 0.61803399f;
            const float s = (float)(i % 113) / 112.0f;
            const float y = (i & 1 ? -1.0f : 1.0f) * (1.0f - s * s * s);
            const float r = sqrtf(1.0f - y * y);
            /* Skip the exact poles, where longitude is undefined and atan2's
             * choice of branch is arbitrary; the renderer never samples there
             * because v is clamped. */
            if (!(r > 1e-3f))
                continue;
            const float nx = r * cosf(a);
            const float ny = y;
            const float nz = r * sinf(a);

            float u, v;
            sb_texture_uv_from_normal(NULL, nx, ny, nz, &u, &v);

            const float lon = atan2f(nx, nz);
            const float lat = asinf(ny > 1.0f ? 1.0f : (ny < -1.0f ? -1.0f : ny));
            const float ue = lon / 6.2831853f + 0.5f;
            const float ve = 0.5f - lat / 3.1415927f;

            /* Compare in texels of a 512x256 map, allowing for the seam wrap. */
            float du = fabsf(u - ue);
            if (du > 0.5f)
                du = 1.0f - du;
            const float tu = du * 512.0f;
            const float tv = fabsf(v - ve) * 256.0f;
            if (tu > worst_u) worst_u = tu;
            if (tv > worst_v) worst_v = tv;
            ++tested;
        }
        printf("  uv approx: worst %.3f/%.3f texels off over %u samples\n",
               worst_u, worst_v, tested);
        assert(tested > 15000);
        assert(worst_u <= 1.0f);
        assert(worst_v <= 1.0f);
    }

    float max_root_error = 0.0f;
    for (unsigned i = 0; i <= 32000; ++i) {
        const float t = (float)i / 32000.0f;
        const float x = t * t;
        max_root_error = fmaxf(max_root_error, fabsf(sb_sqrt_unit(x) - sqrtf(x)));
    }
    assert(max_root_error <= 0.002f);
    puts("PASS texture wrap, pole clamp and spherical LUTs");
    return 0;
}
