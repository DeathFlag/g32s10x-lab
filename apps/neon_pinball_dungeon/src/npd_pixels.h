/* Fast RGB565 span & alpha-blend helpers for 480x854 rendering. */
#ifndef NPD_PIXELS_H
#define NPD_PIXELS_H

#include <stdint.h>
#include <string.h>

#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
#include <riscv_aie.h>
typedef aie_vuint16_t npd_aie_u16_t __attribute__((aligned(16), may_alias));
#endif

static inline uint16_t npd_rgb565(int r, int g, int b)
{
    if (r < 0) r = 0; else if (r > 255) r = 255;
    if (g < 0) g = 0; else if (g > 255) g = 255;
    if (b < 0) b = 0; else if (b > 255) b = 255;
    return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

static inline void npd_copy_pixels(uint16_t *dst, const uint16_t *src, unsigned n)
{
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
    if (n >= 16u && (((uintptr_t)dst ^ (uintptr_t)src) & 15u) == 0u) {
        while (n && ((uintptr_t)dst & 15u)) { *dst++ = *src++; --n; }
        while (n >= 32u) {
            npd_aie_u16_t *d = (npd_aie_u16_t *)dst;
            const npd_aie_u16_t *s = (const npd_aie_u16_t *)src;
            const npd_aie_u16_t v0 = s[0], v1 = s[1], v2 = s[2], v3 = s[3];
            d[0] = v0; d[1] = v1; d[2] = v2; d[3] = v3;
            dst += 32; src += 32; n -= 32u;
        }
        while (n >= 8u) {
            *(npd_aie_u16_t *)dst = *(const npd_aie_u16_t *)src;
            dst += 8; src += 8; n -= 8u;
        }
    }
    if ((((uintptr_t)dst ^ (uintptr_t)src) & 3u) == 0u) {
        if (n && ((uintptr_t)dst & 3u)) { *dst++ = *src++; --n; }
        while (n >= 8u) {
            __builtin_memcpy(__builtin_assume_aligned(dst, 4),
                             __builtin_assume_aligned(src, 4), 16u);
            dst += 8; src += 8; n -= 8u;
        }
        while (n >= 2u) {
            __builtin_memcpy(__builtin_assume_aligned(dst, 4),
                             __builtin_assume_aligned(src, 4), 4u);
            dst += 2; src += 2; n -= 2u;
        }
    }
    while (n--) *dst++ = *src++;
#else
    memcpy(dst, src, n * sizeof(*dst));
#endif
}

static inline void npd_fill_pixels(uint16_t *p, unsigned n, uint16_t color)
{
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
    if (n >= 16u) {
        while ((uintptr_t)p & 15u) { *p++ = color; --n; }
        const uint32_t pair = (uint32_t)color | ((uint32_t)color << 16);
        const npd_aie_u16_t packed = (npd_aie_u16_t)(aie_vuint32_t){pair, pair, pair, pair};
        while (n >= 32u) {
            npd_aie_u16_t *d = (npd_aie_u16_t *)p;
            d[0] = packed; d[1] = packed; d[2] = packed; d[3] = packed;
            p += 32; n -= 32u;
        }
        while (n >= 8u) {
            *(npd_aie_u16_t *)p = packed;
            p += 8; n -= 8u;
        }
    }
#endif
    if (n && ((uintptr_t)p & 2u)) { *p++ = color; --n; }
    const uint32_t pair = color | ((uint32_t)color << 16);
    while (n >= 2) {
        __builtin_memcpy(__builtin_assume_aligned(p, 4), &pair, 4);
        p += 2;
        n -= 2;
    }
    if (n) *p = color;
}

static inline uint32_t npd_expand(uint16_t c)
{
    return (c | ((uint32_t)c << 16)) & 0x07e0f81fu;
}

/* Alpha blend dst toward pre-expanded src with alpha in 0..32. */
static inline uint16_t npd_over(uint16_t dst, uint32_t src, unsigned a)
{
    const uint32_t c = ((npd_expand(dst) * (32u - a) + src * a) >> 5) & 0x07e0f81fu;
    return (uint16_t)(c | (c >> 16));
}

/* Fast additive RGB565 glow (clamped per channel). */
static inline uint16_t npd_add565(uint16_t dst, uint16_t add)
{
    unsigned r = ((dst >> 11) & 31u) + ((add >> 11) & 31u);
    unsigned g = ((dst >> 5) & 63u) + ((add >> 5) & 63u);
    unsigned b = (dst & 31u) + (add & 31u);
    if (r > 31u) r = 31u;
    if (g > 63u) g = 63u;
    if (b > 31u) b = 31u;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

#endif
