#ifndef GRAPHICS565_PIXELS_H
#define GRAPHICS565_PIXELS_H

#include <stddef.h>
#include "graphics565_mask.h"

/* Short RAM spans. Pixel counts, never byte counts. Source and destination
 * must be identical or disjoint. No queue, frame allocation or MMIO. */
#ifdef GRAPHICS565_PIXEL_VECTOR
static inline graphics565_u16x8_t graphics565_mix_uniform8_q5(graphics565_u16x8_t a, graphics565_u16x8_t b,
                                                              unsigned alpha)
{
    return graphics565_mix8_q5(a, b, graphics565_splat16(alpha));
}
#endif

/* Edge coverage for a non-empty half-open scanline segment in 1/256 pixel units.
 * Draw the left pixel once, then the solid interior and the right edge if
 * right > left. Keep coordinates signed until clipping to the target. */
typedef struct {
    int left, right;
    unsigned left_alpha, right_alpha;
} graphics565_coverage_t;

static inline graphics565_coverage_t graphics565_coverage_q8(int left, int right)
{
    graphics565_coverage_t span = {0, 0, 0, 0};
    if (left >= right)
        return span;
    span.left = left / 256 - (left % 256 < 0);
    span.right = right / 256 - (right % 256 < 0);
    if (span.left == span.right) {
        span.left_alpha = (unsigned)(right - left);
    } else {
        span.left_alpha = 256U - ((unsigned)left & 255U);
        span.right_alpha = (unsigned)right & 255U;
    }
    return span;
}

/* Opacity in [0,256]. NULL source selects a solid color. Input/output identity is supported. */
static inline void graphics565_blend_span_q8(uint16_t *dst, const uint16_t *src, uint16_t color,
                                             unsigned count, unsigned opacity)
{
    unsigned alpha = (opacity + 4) / 8;
    if (alpha > 32)
        alpha = 32;
    if (!alpha)
        return;
#ifdef GRAPHICS565_PIXEL_VECTOR
    while (count && ((uintptr_t)dst & 15U)) {
        *dst = graphics565_mix_q5(*dst, src ? *src++ : color, alpha);
        dst++;
        count--;
    }
    if (!src || !((uintptr_t)src & 15U)) {
        graphics565_u16x8_t solid = graphics565_splat16(color);
        while (count >= 8) {
            graphics565_u16x8_t input = src ? *(const graphics565_u16x8_t *)src : solid;
            graphics565_u16x8_t *output = (graphics565_u16x8_t *)dst;
            *output = alpha == 32 ? input : graphics565_mix_uniform8_q5(*output, input, alpha);
            if (src)
                src += 8;
            dst += 8;
            count -= 8;
        }
    }
#endif
    while (count--) {
        uint16_t input = src ? *src++ : color;
        *dst = alpha == 32 ? input : graphics565_mix_q5(*dst, input, alpha);
        dst++;
    }
}
static inline void graphics565_copy_pixels(uint16_t *dst, const uint16_t *src, uint32_t pixels)
{
    if (dst == src || !pixels)
        return;
#ifdef GRAPHICS565_PIXEL_VECTOR
    if ((((uintptr_t)dst ^ (uintptr_t)src) & 15U) == 0) {
        while (pixels && ((uintptr_t)dst & 15U)) {
            *dst++ = *src++;
            pixels--;
        }
        while (pixels >= 8) {
            *(graphics565_u16x8_t *)dst = *(const graphics565_u16x8_t *)src;
            dst += 8;
            src += 8;
            pixels -= 8;
        }
        if (!pixels)
            return;
    }
#endif
    typedef uint32_t alias_word_t __attribute__((may_alias));
    if ((((uintptr_t)dst ^ (uintptr_t)src) & 3U) == 0) {
        if ((uintptr_t)dst & 3U) {
            *dst++ = *src++;
            pixels--;
        }
        alias_word_t *d = (alias_word_t *)dst;
        const alias_word_t *s = (const alias_word_t *)src;
        while (pixels >= 16) {
            d[0] = s[0];
            d[1] = s[1];
            d[2] = s[2];
            d[3] = s[3];
            d[4] = s[4];
            d[5] = s[5];
            d[6] = s[6];
            d[7] = s[7];
            d += 8;
            s += 8;
            pixels -= 16;
        }
        while (pixels >= 2) {
            *d++ = *s++;
            pixels -= 2;
        }
        dst = (uint16_t *)d;
        src = (const uint16_t *)s;
    }
    while (pixels >= 4) {
        dst[0] = src[0];
        dst[1] = src[1];
        dst[2] = src[2];
        dst[3] = src[3];
        dst += 4;
        src += 4;
        pixels -= 4;
    }
    while (pixels--)
        *dst++ = *src++;
}

#ifdef GRAPHICS565_PIXEL_VECTOR
/* Q16 gives exact floor(channel * level / cached) for RGB565. The error
 * from rounding the ratio up is <63/65536, below the smallest possible
 * nonzero distance to the next integer (1/100). A product fits in 32 bits.
 * When a channel exceeds its limit, unsigned subtraction wraps and sets
 * all upper 16 bits. Clamp before packing so it cannot bleed into its peer. */
static inline graphics565_u32x4_t graphics565_brighten_channel(graphics565_u32x4_t color,
                                                               graphics565_u32x4_t scale, unsigned limit)
{
    graphics565_u32x4_t scaled = ((color & limit) * scale) >> 16;
    return (scaled | ((limit - scaled) >> 16)) & limit;
}
static inline graphics565_u32x4_t graphics565_brighten_pair(graphics565_u32x4_t v, graphics565_u32x4_t scale)
{
    return (graphics565_brighten_channel(v >> 11, scale, 31) << 11) |
           (graphics565_brighten_channel(v >> 5, scale, 63) << 5) |
           graphics565_brighten_channel(v, scale, 31);
}
#endif

/* Integer percentages in [0,100]. Multiply channels by brightness/cached_brightness,
 * round down and clamp. With unknown (zero) cache level only copy the pixels.
 * In-place use is allowed. Use a clean source for repeated slider updates. */
static inline void graphics565_copy_brightness(uint16_t *dst, const uint16_t *src, uint32_t pixels,
                                               unsigned brightness, unsigned cached_brightness)
{
    if (!pixels)
        return;
    if (brightness == cached_brightness || !cached_brightness) {
        graphics565_copy_pixels(dst, src, pixels);
        return;
    }
#ifdef GRAPHICS565_PIXEL_VECTOR
    if (brightness > cached_brightness && brightness <= 100 && pixels >= 8 &&
        (((uintptr_t)dst | (uintptr_t)src) & 15U) == 0) {
        unsigned factor = ((brightness << 16) + cached_brightness - 1) / cached_brightness;
        graphics565_u32x4_t scale = {factor, factor, factor, factor};
        while (pixels >= 8) {
            graphics565_u32x4_t v = *(const graphics565_u32x4_t *)src;
            *(graphics565_u32x4_t *)dst =
                graphics565_brighten_pair(v, scale) | (graphics565_brighten_pair(v >> 16, scale) << 16);
            dst += 8;
            src += 8;
            pixels -= 8;
        }
        if (!pixels)
            return;
    }
    if (brightness <= cached_brightness && cached_brightness <= 100 &&
        (((uintptr_t)dst ^ (uintptr_t)src) & 15U) == 0) {
        /* ceil(2^24/d) gives exact floor(channel*b/d) over every supported
         * channel and brightness. The largest product fits uint32_t. */
        unsigned factor = brightness * ((0x1000000U + cached_brightness - 1) / cached_brightness);
        while (pixels && ((uintptr_t)dst & 15U)) {
            unsigned v = *src++;
            *dst++ = (uint16_t)(((v >> 11) * brightness / cached_brightness << 11) |
                                ((((v >> 5) & 63) * brightness / cached_brightness) << 5) |
                                ((v & 31) * brightness / cached_brightness));
            pixels--;
        }
        graphics565_u32x4_t scale = {factor, factor, factor, factor};
        while (pixels >= 8) {
            graphics565_u32x4_t v = *(const graphics565_u32x4_t *)src;
            graphics565_u32x4_t low = ((((v >> 11) & 31) * scale) >> 24) << 11;
            low |= (((((v >> 5) & 63) * scale) >> 24) << 5) | (((v & 31) * scale) >> 24);
            graphics565_u32x4_t high = ((((v >> 27) & 31) * scale) >> 24) << 11;
            high |= (((((v >> 21) & 63) * scale) >> 24) << 5) | ((((v >> 16) & 31) * scale) >> 24);
            *(graphics565_u32x4_t *)dst = low | (high << 16);
            dst += 8;
            src += 8;
            pixels -= 8;
        }
        if (!pixels)
            return;
    }
#endif
    /* 256 bytes of tables on the renderer stack, not another image cache.
     * No divides or multiplies in the full-frame pixel loop. Always map from
     * the untouched cache, so repeated slider motion cannot accumulate loss. */
    uint16_t red[32], green[64], blue[32];
    for (unsigned i = 0; i < 64; i++) {
        unsigned v = i * brightness / cached_brightness;
        green[i] = (uint16_t)((v > 63 ? 63 : v) << 5);
        if (i < 32) {
            blue[i] = (uint16_t)(v > 31 ? 31 : v);
            red[i] = (uint16_t)(blue[i] << 11);
        }
    }
#define GRAPHICS565_MAP_PIXEL(v) (red[(v) >> 11] | green[((v) >> 5) & 63] | blue[(v) & 31])
    while (pixels >= 4) {
        uint16_t a = src[0], b = src[1], c = src[2], d = src[3];
        dst[0] = GRAPHICS565_MAP_PIXEL(a);
        dst[1] = GRAPHICS565_MAP_PIXEL(b);
        dst[2] = GRAPHICS565_MAP_PIXEL(c);
        dst[3] = GRAPHICS565_MAP_PIXEL(d);
        src += 4;
        dst += 4;
        pixels -= 4;
    }
    while (pixels--) {
        uint16_t v = *src++;
        *dst++ = GRAPHICS565_MAP_PIXEL(v);
    }
#undef GRAPHICS565_MAP_PIXEL
}

static inline unsigned graphics565_bayer4(int x, int y)
{
    static const uint8_t threshold[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
    return threshold[(y & 3) * 4 + (x & 3)];
}
static inline uint32_t graphics565_unpack_rgb888(uint16_t v)
{
    unsigned r = v >> 11, g = (v >> 5) & 63, b = v & 31;
    return (((r << 3) | (r >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((b << 3) | (b >> 2));
}
static inline uint32_t graphics565_lerp_rgb888_q3(uint32_t a, uint32_t b, unsigned t)
{
    unsigned rb = ((((a & 0xff00ff) * (8 - t) + (b & 0xff00ff) * t) >> 3) & 0xff00ff);
    unsigned g = ((((a & 0x00ff00) * (8 - t) + (b & 0x00ff00) * t) >> 3) & 0x00ff00);
    return rb | g;
}
static inline uint32_t graphics565_mix_rgb888_q8(uint32_t a, uint32_t b, unsigned alpha)
{
    unsigned rb = ((((a & 0xff00ff) * (256 - alpha) + (b & 0xff00ff) * alpha) >> 8) & 0xff00ff);
    unsigned g = ((((a & 0x00ff00) * (256 - alpha) + (b & 0x00ff00) * alpha) >> 8) & 0x00ff00);
    return rb | g;
}
static inline uint16_t graphics565_dither_rgb888(uint32_t rgb, int x, int y)
{
    /* Stationary ordered dithering prevents RGB565 contour bands; no temporal
     * noise, no bright grain on top of the foreground controls or labels. */
    unsigned d = graphics565_bayer4(x, y);
    unsigned r = (((rgb >> 16) & 255) + (d >> 1)) >> 3, g = (((rgb >> 8) & 255) + (d >> 2)) >> 2,
             b = ((rgb & 255) + (d >> 1)) >> 3;
    return (uint16_t)(((r > 31 ? 31 : r) << 11) | ((g > 63 ? 63 : g) << 5) | (b > 31 ? 31 : b));
}
#endif
