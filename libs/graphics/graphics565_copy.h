#ifndef GRAPHICS565_COPY_PRIVATE_H
#define GRAPHICS565_COPY_PRIVATE_H

#include <stddef.h>
#include <stdint.h>

#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
#include <riscv_aie.h>
typedef aie_vuint16_t graphics565_aie_pixels_t __attribute__((aligned(16), may_alias));
#endif

static inline void graphics565_copy_disjoint(uint16_t *dst, const uint16_t *src, size_t count)
{
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
    if (count >= 16U && (((uintptr_t)dst ^ (uintptr_t)src) & 15U) == 0U) {
        while (count && ((uintptr_t)dst & 15U)) {
            *dst++ = *src++;
            --count;
        }
        while (count >= 32U) {
            graphics565_aie_pixels_t *d = (graphics565_aie_pixels_t *)dst;
            const graphics565_aie_pixels_t *s = (const graphics565_aie_pixels_t *)src;
            const graphics565_aie_pixels_t v0 = s[0];
            const graphics565_aie_pixels_t v1 = s[1];
            const graphics565_aie_pixels_t v2 = s[2];
            const graphics565_aie_pixels_t v3 = s[3];
            d[0] = v0;
            d[1] = v1;
            d[2] = v2;
            d[3] = v3;
            dst += 32;
            src += 32;
            count -= 32U;
        }
        while (count >= 8U) {
            *(graphics565_aie_pixels_t *)dst = *(const graphics565_aie_pixels_t *)src;
            dst += 8;
            src += 8;
            count -= 8U;
        }
    }
#endif
    if ((((uintptr_t)dst ^ (uintptr_t)src) & 3U) == 0U) {
        if (count && ((uintptr_t)dst & 3U)) {
            *dst++ = *src++;
            --count;
        }
        while (count >= 8U) {
            __builtin_memcpy(__builtin_assume_aligned(dst, 4),
                             __builtin_assume_aligned(src, 4), 16U);
            dst += 8;
            src += 8;
            count -= 8U;
        }
        while (count >= 2U) {
            __builtin_memcpy(__builtin_assume_aligned(dst, 4),
                             __builtin_assume_aligned(src, 4), sizeof(uint32_t));
            dst += 2;
            src += 2;
            count -= 2U;
        }
    }
    for (size_t i = 0; i < count; ++i)
        dst[i] = src[i];
}

#endif
