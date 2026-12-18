#ifndef GRAPHICS565_BLUR_H
#define GRAPHICS565_BLUR_H

#include "graphics565_pixels.h"
#include <stdbool.h>
#include <limits.h>

static inline int graphics565_blur_clamp(int x, int low, int high)
{
    return x < low ? low : (x > high ? high : x);
}

/* One separable box pass over packed 0x00RRGGBB, edges repeated. Use two
 * distinct non-overlapping w*h buffers and swap them between passes. */
static inline bool graphics565_blur_axis_rgb888(const uint32_t *src, uint32_t *dst, int w, int h,
                                                bool vertical, int radius)
{
    if (!src || !dst || src == dst || w <= 0 || h <= 0 || (radius != 4 && radius != 5) || w > INT_MAX - 6 ||
        h > INT_MAX - 6 || w > INT_MAX / h || (size_t)w > SIZE_MAX / sizeof(*src) / (size_t)h)
        return false;
    int start = 0;
#ifdef GRAPHICS565_PIXEL_VECTOR
    if (vertical) {
        /* Four independent columns, RGB888 running sums with exact division.
         * memcpy permits the quarter-image's unaligned row strides. */
        graphics565_u32x4_t round =
            radius == 4 ? (graphics565_u32x4_t){4, 4, 4, 4} : (graphics565_u32x4_t){5, 5, 5, 5};
        graphics565_u32x4_t reciprocal = radius == 4 ? (graphics565_u32x4_t){7282, 7282, 7282, 7282}
                                                     : (graphics565_u32x4_t){5958, 5958, 5958, 5958};
        int x = 0;
        for (; x + 4 <= w; x += 4) {
            graphics565_u32x4_t r = {0}, g = {0}, b = {0};
            for (int k = -radius; k <= radius; k++) {
                graphics565_u32x4_t v;
                __builtin_memcpy(&v, src + graphics565_blur_clamp(k, 0, h - 1) * w + x, 16);
                r += (v >> 16) & 255;
                g += (v >> 8) & 255;
                b += v & 255;
            }
            for (int y = 0; y < h; y++) {
                graphics565_u32x4_t value = ((((r + round) * reciprocal) >> 16) << 16) |
                                            ((((g + round) * reciprocal) >> 16) << 8) |
                                            (((b + round) * reciprocal) >> 16);
                __builtin_memcpy(dst + y * w + x, &value, 16);
                graphics565_u32x4_t old, next;
                __builtin_memcpy(&old, src + graphics565_blur_clamp(y - radius, 0, h - 1) * w + x, 16);
                __builtin_memcpy(&next, src + graphics565_blur_clamp(y + radius + 1, 0, h - 1) * w + x, 16);
                r += ((next >> 16) & 255) - ((old >> 16) & 255);
                g += ((next >> 8) & 255) - ((old >> 8) & 255);
                b += (next & 255) - (old & 255);
            }
        }
        /* The same scalar kernel handles up to three remaining columns. */
        start = x;
    }
#endif
    int lines = vertical ? w : h, len = vertical ? h : w, step = vertical ? w : 1;
    for (int line = start; line < lines; line++) {
        int origin = vertical ? line : line * w;
        unsigned r = 0, g = 0, b = 0;
        for (int k = -radius; k <= radius; k++) {
            uint32_t v = src[origin + graphics565_blur_clamp(k, 0, len - 1) * step];
            r += (v >> 16) & 255;
            g += (v >> 8) & 255;
            b += v & 255;
        }
        for (int i = 0; i < len; i++) {
            /* Fixed divisors let the compiler use reciprocal multiplies on
             * the embedded target instead of three variable divisions. */
            dst[origin + i * step] = radius == 4
                                         ? (((r + 4) / 9) << 16) | (((g + 4) / 9) << 8) | ((b + 4) / 9)
                                         : (((r + 5) / 11) << 16) | (((g + 5) / 11) << 8) | ((b + 5) / 11);
            uint32_t old = src[origin + graphics565_blur_clamp(i - radius, 0, len - 1) * step];
            uint32_t next = src[origin + graphics565_blur_clamp(i + radius + 1, 0, len - 1) * step];
            r += ((next >> 16) & 255) - ((old >> 16) & 255);
            g += ((next >> 8) & 255) - ((old >> 8) & 255);
            b += (next & 255) - (old & 255);
        }
    }
    return true;
}
#endif
