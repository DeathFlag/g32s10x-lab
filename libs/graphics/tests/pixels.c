/* Independent pixel reference. Run with and without GRAPHICS565_MASK_VECTOR_TEST. */
#include "graphics565_blur.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint16_t mix(uint16_t a, uint16_t b, unsigned t)
{
    unsigned r = ((a >> 11) * (32 - t) + (b >> 11) * t) / 32;
    unsigned g = (((a >> 5) & 63) * (32 - t) + ((b >> 5) & 63) * t) / 32;
    unsigned bl = ((a & 31) * (32 - t) + (b & 31) * t) / 32;
    return (uint16_t)((r << 11) | (g << 5) | bl);
}

static void test_masks(void)
{
    uint16_t src[180], bg[180], mask[180], dst[180];
    for (unsigned i = 0; i < 180; ++i) {
        src[i] = (uint16_t)(i * 6317 + 11);
        bg[i] = (uint16_t)(65535 - i * 277);
        mask[i] = i / 8 % 3 == 0 ? i % 4 : i / 8 % 3 == 1 ? 252 + i % 5 : i * 71 % 257;
    }
    _Alignas(16) uint16_t pixels[256], tint[256];
    uint8_t alpha[256];
    for (unsigned op = 0; op <= 32; op++) {
        for (unsigned i = 0; i < 256; i++) {
            pixels[i] = 0x651a;
            tint[i] = 0xfaa1;
            alpha[i] = (uint8_t)i;
        }
        graphics565_mask_blend_a8(pixels, tint, alpha, 256, op);
        for (unsigned i = 0; i < 256; i++)
            assert(pixels[i] == mix(0x651a, 0xfaa1, (op * i + 127) / 255));
    }
    for (unsigned n = 0; n <= 161; ++n)
        for (unsigned off = 0; off < 8; ++off) {
            const unsigned pos = 1 + off;
            const uint16_t *s = src + 7 - off, *a = mask + off;
            for (unsigned step = 0; step < 5; ++step) {
                const unsigned levels[] = {0, 1, 127, 255, 256};
                unsigned op = levels[step];
                memcpy(dst, bg, sizeof(dst));
                graphics565_mask_blend_q8(dst + pos, s, a, n, op);
                for (unsigned k = 0; k < 180; ++k) {
                    uint16_t expected = bg[k];
                    if (k >= pos && k < pos + n) {
                        unsigned i = k - pos;
                        expected = mix(bg[k], s[i], (a[i] * op / 256 + 4) / 8);
                    }
                    assert(dst[k] == expected);
                }
            }
            graphics565_mask_blend_q8(dst + pos, dst + pos, a, n, 256);
            for (unsigned k = 0; k < n; ++k)
                assert(dst[pos + k] == mix(bg[pos + k], s[k], (a[k] + 4) / 8));
        }
    for (unsigned a = 0; a <= 256; ++a)
        for (unsigned op = 0; op <= 256; ++op) {
            for (unsigned i = 0; i < 17; ++i)
                mask[i] = (uint16_t)a;
            memcpy(dst, bg, sizeof(dst));
            graphics565_mask_blend_q8(dst, src, mask, 17, op);
            for (unsigned i = 0; i < 17; ++i)
                assert(dst[i] == mix(bg[i], src[i], (a * op / 256 + 4) / 8));
        }
}

static void test_blur(void)
{
    uint32_t src[13 * 9], out[13 * 9];
    for (unsigned i = 0; i < 13 * 9; ++i)
        src[i] = (i * 0x914539U) & 0xffffff;
    assert(!graphics565_blur_axis_rgb888(src, src, 1, 1, 0, 4));
    assert(!graphics565_blur_axis_rgb888(src, out, 1, 1, 0, 3));
    assert(!graphics565_blur_axis_rgb888(src, out, 0, 1, 1, 4));
    for (int w = 1; w <= 13; ++w)
        for (int h = 1; h <= 9; ++h)
            for (int axis = 0; axis < 2; ++axis)
                for (int r = 4; r <= 5; ++r) {
                    assert(graphics565_blur_axis_rgb888(src, out, w, h, axis, r));
                    for (int i = 0; i < w * h; ++i) {
                        unsigned expected = 0;
                        for (unsigned sh = 0; sh <= 16; sh += 8) {
                            int sum = r;
                            for (int d = -r; d <= r; ++d) {
                                int x = i % w + (axis ? 0 : d), y = i / w + (axis ? d : 0);
                                x = x < 0 ? 0 : x >= w ? w - 1 : x;
                                y = y < 0 ? 0 : y >= h ? h - 1 : y;
                                sum += (src[y * w + x] >> sh) & 255;
                            }
                            expected |= (unsigned)(sum / (2 * r + 1)) << sh;
                        }
                        assert(out[i] == expected);
                    }
                }
}

static void test_pixels(void)
{
    uint16_t a[32], b[32], c[32];
    for (unsigned i = 0; i < 32; ++i) {
        a[i] = (uint16_t)(i * 1697);
        b[i] = (uint16_t)(i * 2837);
    }
    for (unsigned level = 0; level <= 100; ++level)
        for (unsigned old = 1; old <= 100; ++old) {
            graphics565_copy_brightness(c, a, 32, level, old);
            for (unsigned i = 0; i < 32; ++i) {
                unsigned r = (a[i] >> 11) * level / old, g = ((a[i] >> 5) & 63) * level / old,
                         bl = (a[i] & 31) * level / old;
                assert(c[i] == (((r > 31 ? 31 : r) << 11) | ((g > 63 ? 63 : g) << 5) | (bl > 31 ? 31 : bl)));
            }
        }
    for (unsigned op = 0; op <= 256; ++op) {
        graphics565_copy_pixels(c, a, 32);
        graphics565_blend_span_q8(c, b, 0, 32, op);
        for (unsigned i = 0; i < 32; i++)
            assert(c[i] == mix(a[i], b[i], (op + 4) / 8));
    }
    for (int left = -515; left <= 515; left++)
        for (int len = 1; len <= 533; ++len) {
            graphics565_coverage_t s = graphics565_coverage_q8(left, left + len);
            assert(s.left * 256 <= left && (s.left + 1) * 256 > left);
            assert(s.left_alpha <= 256 && s.right_alpha < 256);
            assert(s.left_alpha + s.right_alpha + (s.left == s.right ? 0 : (s.right - s.left - 1) * 256) ==
                   (unsigned)len);
        }
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) {
            assert(graphics565_dither_rgb888(0xffffff, x, y) == 0xffff);
            assert(graphics565_dither_rgb888(0, x, y) == 0);
        }
}

int main(void)
{
    test_masks();
    test_pixels();
    test_blur();
    puts("PASS: RGB565 mask, coverage, copy, brightness, blend, RGB888 blur and quantization");
    return 0;
}
