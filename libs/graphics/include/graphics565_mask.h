#ifndef GRAPHICS565_MASK_H
#define GRAPHICS565_MASK_H

#include <stdint.h>

/* AIE mask operations for RAM-backed RGB565. No job queue or frame allocation.
 * Each of the eight interpolation weights is in [0,32]. */
#if defined(GFX_VECTOR_HEADER) && !defined(GRAPHICS565_PIXELS_SCALAR)
#include GFX_VECTOR_HEADER
#elif !defined(GRAPHICS565_PIXELS_SCALAR) && defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
#include <riscv_aie.h>
#define GRAPHICS565_PIXEL_VECTOR 1
typedef aie_vuint16_t graphics565_u16x8_t __attribute__((aligned(16), may_alias));
typedef aie_vuint32_t graphics565_u32x4_t __attribute__((aligned(16), may_alias));
#elif defined(GRAPHICS565_MASK_VECTOR_TEST) && !defined(GRAPHICS565_PIXELS_SCALAR)
#define GRAPHICS565_PIXEL_VECTOR 1
typedef uint16_t graphics565_u16x8_t __attribute__((vector_size(16), aligned(16), may_alias));
typedef uint32_t graphics565_u32x4_t __attribute__((vector_size(16), aligned(16), may_alias));
#endif

#ifdef GRAPHICS565_PIXEL_VECTOR
static inline graphics565_u16x8_t graphics565_splat16(unsigned value)
{
    const uint16_t v = (uint16_t)value;
    return (graphics565_u16x8_t){v, v, v, v, v, v, v, v};
}

static inline graphics565_u16x8_t graphics565_mix8_q5(graphics565_u16x8_t dst, graphics565_u16x8_t src,
                                                      graphics565_u16x8_t weight)
{
#ifdef GFX_ISA_MIX8
    return GFX_ISA_MIX8(dst,src,weight);
#else
    typedef graphics565_u16x8_t lanes;
    const lanes full = {32, 32, 32, 32, 32, 32, 32, 32};
    const lanes inv = full - weight;
    const lanes r = ((((dst >> 11) * inv + (src >> 11) * weight) >> 5) << 11);
    const lanes g = (((((dst >> 5) & 63) * inv + ((src >> 5) & 63) * weight) >> 5) << 5);
    const lanes b = (((dst & 31) * inv + (src & 31) * weight) >> 5);
    return r | g | b;
#endif
}

#endif

static inline uint16_t graphics565_mix_q5(uint16_t a, uint16_t b, unsigned t)
{
    unsigned rb = (((a & 0xf81f) * (32 - t) + (b & 0xf81f) * t) >> 5) & 0xf81f;
    unsigned g = (((a & 0x07e0) * (32 - t) + (b & 0x07e0) * t) >> 5) & 0x07e0;
    return (uint16_t)(rb | g);
}

/* Blend a clipped RAM row, with 0..256 per-pixel coverage and layer opacity.
 * Only identical or disjoint pixel spans are supported. Each vector stays
 * within the row even if all three inputs have different alignment. */
static inline void graphics565_mask_blend_q8(uint16_t *dst, const uint16_t *src, const uint16_t *coverage,
                                             int count, unsigned opacity)
{
#ifdef GRAPHICS565_PIXEL_VECTOR
    while (count >= 8) {
        graphics565_u16x8_t weights, pixels, under;
        __builtin_memcpy(&weights, coverage, 16);
        if (opacity != 256)
            weights = (weights * graphics565_splat16(opacity)) >> 8;
        weights = (weights + 4) >> 3;
        __builtin_memcpy(&pixels, src, 16);
        __builtin_memcpy(&under, dst, 16);
        pixels = graphics565_mix8_q5(under, pixels, weights);
        __builtin_memcpy(dst, &pixels, 16);
        dst += 8;
        src += 8;
        coverage += 8;
        count -= 8;
    }
#endif
    for (int i = 0; i < count; ++i) {
        if (coverage[i]) {
            unsigned t = (coverage[i] * opacity / 256 + 4) / 8;
            dst[i] = graphics565_mix_q5(dst[i], src[i], t > 32 ? 32 : t);
        }
    }
}

static inline unsigned graphics565_scale_alpha(unsigned op, unsigned a)
{
    /* Exact for all op in 0..32 and a in 0..255 (t <= 8287 < 65535). */
    const unsigned t = op * a + 127U;
    return (t + (t >> 8) + 1U) >> 8;
}

/* Standard 8-bit coverage, command opacity 0..32. This uses the
 * graphics565 command blender's /255 rounding, distinct from Q8 above. */
#ifndef GRAPHICS565_AIE_MASK
#define GRAPHICS565_AIE_MASK 1
#endif
static inline void graphics565_mask_blend_a8(uint16_t *dst, const uint16_t *src, const uint8_t *mask,
                                             unsigned count, unsigned op)
{
    if (op > 32 || !op)
        return;
    uint32_t i = 0;
#if GRAPHICS565_AIE_MASK && defined(GRAPHICS565_PIXEL_VECTOR)
    if (count >= 16U && (((uintptr_t)dst ^ (uintptr_t)src) & 15U) == 0U) {
        for (; i < count && ((uintptr_t)(dst + i) & 15U); ++i) {
            const uint8_t a = mask[i];
            if (!a)
                continue;
            const unsigned value = graphics565_scale_alpha(op, a);
            if (value)
                dst[i] = value == 32U ? src[i] : graphics565_mix_q5(dst[i], src[i], value);
        }
        const graphics565_u16x8_t v_op = {op, op, op, op, op, op, op, op};
        const graphics565_u16x8_t v_bias = {127, 127, 127, 127, 127, 127, 127, 127};
        const graphics565_u16x8_t v_one = {1, 1, 1, 1, 1, 1, 1, 1};
        for (; count - i >= 8U; i += 8U) {
            const uint8_t m0 = mask[i];
            const uint8_t m1 = mask[i + 1];
            const uint8_t m2 = mask[i + 2];
            const uint8_t m3 = mask[i + 3];
            const uint8_t m4 = mask[i + 4];
            const uint8_t m5 = mask[i + 5];
            const uint8_t m6 = mask[i + 6];
            const uint8_t m7 = mask[i + 7];
            if (!(m0 | m1 | m2 | m3 | m4 | m5 | m6 | m7))
                continue;
            graphics565_u16x8_t *d = (graphics565_u16x8_t *)(dst + i);
            const graphics565_u16x8_t b = *d;
            const graphics565_u16x8_t s = *(const graphics565_u16x8_t *)(src + i);
            const graphics565_u16x8_t a = {m0, m1, m2, m3, m4, m5, m6, m7};
            const graphics565_u16x8_t t = a * v_op + v_bias;
            const graphics565_u16x8_t value = (t + (t >> 8) + v_one) >> 8;
            *d = graphics565_mix8_q5(b, s, value);
        }
    }
#endif
    for (; i < count; ++i) {
        const uint8_t a = mask[i];
        if (!a)
            continue;
        const unsigned value = graphics565_scale_alpha(op, a);
        if (value)
            dst[i] = value == 32U ? src[i] : graphics565_mix_q5(dst[i], src[i], value);
    }
}
#endif
