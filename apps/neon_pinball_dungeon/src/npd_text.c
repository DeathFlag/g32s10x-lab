/* Neon Pinball Dungeon — text drawing on the 1-bit baked bitmap font.
 * Pure C11. Uses npd_font_bits_get() (absolute bit index into the font pool).
 */
#include "npd_ui.h"
#include "npd_render.h"
#include "npd_font.h"
#include "npd_pixels.h"
#include "npd_math.h"

static inline uint16_t mix565(uint16_t dst, uint16_t src, int alpha)
{
    if (alpha <= 0) return dst;
    if (alpha >= 32) return src;
    return npd_over(dst, npd_expand(src), (unsigned)alpha);
}

static void text_draw_impl(uint16_t *fb, uint32_t stride, int tier, int x, int y, const char *utf8,
                           uint16_t color, int alpha, int shadow, uint16_t shadow_color)
{
    if (!utf8 || alpha <= 0) return;
    if (tier < 0) tier = 0;
    if (tier >= NPD_FONT_TIERS) tier = NPD_FONT_TIERS - 1;
    const npd_font_tier_t *ft = &npd_font_tiers[tier];
    const int passes = shadow ? 2 : 1;
    for (int pass = 0; pass < passes; ++pass) {
        const int dx = (pass == 0 && shadow) ? 2 : 0;
        const uint16_t col = (pass == 0 && shadow) ? shadow_color : color;
        const int a = (pass == 0 && shadow) ? ((alpha * 24) / 32) : alpha;
        int pos = 0;
        int pen_x = x + dx;
        for (;;) {
            const uint32_t cp = npd_utf8_next(utf8, &pos);
            if (cp == 0 || cp == '\n') break;
            const npd_glyph_t *g = npd_font_find(tier, cp);
            if (!g) { pen_x += ft->ascent / 2; continue; }
            const int gx0 = pen_x + g->xoff;
            const int gy0 = y + ((ft->ascent - ft->line_h) / 2) + g->yoff;
            for (int gy = 0; gy < (int)g->h; ++gy) {
                const int py = gy0 + gy + ((pass == 0 && shadow) ? 2 : 0);
                if ((unsigned)py >= (unsigned)NPD_H) continue;
                uint16_t *row = fb + (uint32_t)py * stride;
                for (int gx = 0; gx < (int)g->w; ++gx) {
                    const uint32_t bit = g->data_off + (uint32_t)gy * (uint32_t)g->w + (uint32_t)gx;
                    if (!npd_font_bits_get(bit)) continue;
                    const int px = gx0 + gx;
                    if ((unsigned)px >= (unsigned)NPD_W) continue;
                    row[px] = mix565(row[px], col, a);
                }
            }
            pen_x += g->adv;
            if (pen_x > NPD_W + 64) break;
        }
    }
}

int npd_text_draw(uint16_t *fb, uint32_t stride, int tier, int x, int y, const char *utf8, uint16_t color, int alpha)
{
    text_draw_impl(fb, stride, tier, x, y, utf8, color, alpha, 0, 0);
    return (int)npd_font_measure(tier, utf8);
}

int npd_text_draw_shadow(uint16_t *fb, uint32_t stride, int tier, int x, int y, const char *utf8,
                         uint16_t color, int alpha, uint16_t shadow_color)
{
    text_draw_impl(fb, stride, tier, x, y, utf8, color, alpha, 1, shadow_color);
    return (int)npd_font_measure(tier, utf8);
}

int npd_text_draw_centered(uint16_t *fb, uint32_t stride, int tier, int cx, int y, const char *utf8,
                           uint16_t color, int alpha)
{
    const int w = (int)npd_font_measure(tier, utf8);
    text_draw_impl(fb, stride, tier, cx - w / 2, y, utf8, color, alpha, 0, 0);
    return w;
}

int npd_text_draw_centered_shadow(uint16_t *fb, uint32_t stride, int tier, int cx, int y, const char *utf8,
                                  uint16_t color, int alpha, uint16_t shadow_color)
{
    const int w = (int)npd_font_measure(tier, utf8);
    text_draw_impl(fb, stride, tier, cx - w / 2, y, utf8, color, alpha, 1, shadow_color);
    return w;
}

int npd_text_draw_right(uint16_t *fb, uint32_t stride, int tier, int xright, int y, const char *utf8,
                        uint16_t color, int alpha)
{
    const int w = (int)npd_font_measure(tier, utf8);
    text_draw_impl(fb, stride, tier, xright - w, y, utf8, color, alpha, 0, 0);
    return w;
}

uint16_t npd_ui_text_width(int tier, const char *utf8)
{
    return npd_font_measure(tier, utf8);
}

/* Standard thousands grouping: digits are collected least-significant-first in
 * tmp[], then emitted most-significant-first. A comma goes AFTER a digit when
 * `i` (the index of the next digit to emit, which equals the number of digits
 * still to the right) is a non-zero multiple of 3. */
int npd_fmt_u32_commas(uint32_t v, char *out)
{
    char tmp[12];
    int n = 0;
    int o = 0;
    if (!out) return 0;
    if (v == 0) tmp[n++] = '0';
    while (v > 0 && n < 10) {
        tmp[n++] = (char)('0' + (int)(v % 10u));
        v /= 10u;
    }
    for (int i = n - 1; i >= 0; --i) {
        out[o++] = tmp[i];
        if (i > 0 && (i % 3) == 0) out[o++] = ',';
    }
    out[o] = '\0';
    return o;
}
