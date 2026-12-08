/**
 * @file sandbox_draw.c
 * @brief 自绘 UI 层实现。见 sandbox_draw.h 的取舍说明。
 */
#include "sandbox_draw.h"
#include "sandbox_raster.h"

#include <stddef.h>
#include <string.h>

/* 5x7 uppercase bitmap font. Each glyph is 7 rows of 5 bits, MSB-left.
 *
 * Written out as a switch rather than a table so the linker drops nothing and
 * the compiler can keep the whole thing in immediate constants; the same
 * approach mountain_render.c uses. Only capitals, digits and the punctuation
 * the UI actually prints. */
static const uint8_t *glyph_5x7(char c)
{
    if (c >= 'a' && c <= 'z')
        c = (char)(c - 'a' + 'A');
    switch (c) {
    case 'A': { static const uint8_t g[7] = {0x0e,0x11,0x11,0x1f,0x11,0x11,0x11}; return g; }
    case 'B': { static const uint8_t g[7] = {0x1e,0x11,0x11,0x1e,0x11,0x11,0x1e}; return g; }
    case 'C': { static const uint8_t g[7] = {0x0e,0x11,0x10,0x10,0x10,0x11,0x0e}; return g; }
    case 'D': { static const uint8_t g[7] = {0x1c,0x12,0x11,0x11,0x11,0x12,0x1c}; return g; }
    case 'E': { static const uint8_t g[7] = {0x1f,0x10,0x10,0x1e,0x10,0x10,0x1f}; return g; }
    case 'F': { static const uint8_t g[7] = {0x1f,0x10,0x10,0x1e,0x10,0x10,0x10}; return g; }
    case 'G': { static const uint8_t g[7] = {0x0e,0x11,0x10,0x17,0x11,0x11,0x0f}; return g; }
    case 'H': { static const uint8_t g[7] = {0x11,0x11,0x11,0x1f,0x11,0x11,0x11}; return g; }
    case 'I': { static const uint8_t g[7] = {0x0e,0x04,0x04,0x04,0x04,0x04,0x0e}; return g; }
    case 'J': { static const uint8_t g[7] = {0x07,0x02,0x02,0x02,0x12,0x12,0x0c}; return g; }
    case 'K': { static const uint8_t g[7] = {0x11,0x12,0x14,0x18,0x14,0x12,0x11}; return g; }
    case 'L': { static const uint8_t g[7] = {0x10,0x10,0x10,0x10,0x10,0x10,0x1f}; return g; }
    case 'M': { static const uint8_t g[7] = {0x11,0x1b,0x15,0x15,0x11,0x11,0x11}; return g; }
    case 'N': { static const uint8_t g[7] = {0x11,0x19,0x15,0x13,0x11,0x11,0x11}; return g; }
    case 'O': { static const uint8_t g[7] = {0x0e,0x11,0x11,0x11,0x11,0x11,0x0e}; return g; }
    case 'P': { static const uint8_t g[7] = {0x1e,0x11,0x11,0x1e,0x10,0x10,0x10}; return g; }
    case 'Q': { static const uint8_t g[7] = {0x0e,0x11,0x11,0x11,0x15,0x12,0x0d}; return g; }
    case 'R': { static const uint8_t g[7] = {0x1e,0x11,0x11,0x1e,0x14,0x12,0x11}; return g; }
    case 'S': { static const uint8_t g[7] = {0x0f,0x10,0x10,0x0e,0x01,0x01,0x1e}; return g; }
    case 'T': { static const uint8_t g[7] = {0x1f,0x04,0x04,0x04,0x04,0x04,0x04}; return g; }
    case 'U': { static const uint8_t g[7] = {0x11,0x11,0x11,0x11,0x11,0x11,0x0e}; return g; }
    case 'V': { static const uint8_t g[7] = {0x11,0x11,0x11,0x11,0x11,0x0a,0x04}; return g; }
    case 'W': { static const uint8_t g[7] = {0x11,0x11,0x11,0x15,0x15,0x1b,0x11}; return g; }
    case 'X': { static const uint8_t g[7] = {0x11,0x11,0x0a,0x04,0x0a,0x11,0x11}; return g; }
    case 'Y': { static const uint8_t g[7] = {0x11,0x11,0x0a,0x04,0x04,0x04,0x04}; return g; }
    case 'Z': { static const uint8_t g[7] = {0x1f,0x01,0x02,0x04,0x08,0x10,0x1f}; return g; }
    case '0': { static const uint8_t g[7] = {0x0e,0x11,0x13,0x15,0x19,0x11,0x0e}; return g; }
    case '1': { static const uint8_t g[7] = {0x04,0x0c,0x04,0x04,0x04,0x04,0x0e}; return g; }
    case '2': { static const uint8_t g[7] = {0x0e,0x11,0x01,0x02,0x04,0x08,0x1f}; return g; }
    case '3': { static const uint8_t g[7] = {0x1f,0x02,0x04,0x02,0x01,0x11,0x0e}; return g; }
    case '4': { static const uint8_t g[7] = {0x02,0x06,0x0a,0x12,0x1f,0x02,0x02}; return g; }
    case '5': { static const uint8_t g[7] = {0x1f,0x10,0x1e,0x01,0x01,0x11,0x0e}; return g; }
    case '6': { static const uint8_t g[7] = {0x06,0x08,0x10,0x1e,0x11,0x11,0x0e}; return g; }
    case '7': { static const uint8_t g[7] = {0x1f,0x01,0x02,0x04,0x08,0x08,0x08}; return g; }
    case '8': { static const uint8_t g[7] = {0x0e,0x11,0x11,0x0e,0x11,0x11,0x0e}; return g; }
    case '9': { static const uint8_t g[7] = {0x0e,0x11,0x11,0x0f,0x01,0x02,0x0c}; return g; }
    case '.': { static const uint8_t g[7] = {0x00,0x00,0x00,0x00,0x00,0x0c,0x0c}; return g; }
    case ',': { static const uint8_t g[7] = {0x00,0x00,0x00,0x00,0x0c,0x0c,0x08}; return g; }
    case ':': { static const uint8_t g[7] = {0x00,0x0c,0x0c,0x00,0x0c,0x0c,0x00}; return g; }
    case '-': { static const uint8_t g[7] = {0x00,0x00,0x00,0x1f,0x00,0x00,0x00}; return g; }
    case '+': { static const uint8_t g[7] = {0x00,0x04,0x04,0x1f,0x04,0x04,0x00}; return g; }
    case '/': { static const uint8_t g[7] = {0x01,0x02,0x02,0x04,0x08,0x08,0x10}; return g; }
    case '%': { static const uint8_t g[7] = {0x19,0x1a,0x02,0x04,0x08,0x0b,0x13}; return g; }
    case '=': { static const uint8_t g[7] = {0x00,0x00,0x1f,0x00,0x1f,0x00,0x00}; return g; }
    case '#': { static const uint8_t g[7] = {0x0a,0x0a,0x1f,0x0a,0x1f,0x0a,0x0a}; return g; }
    case 'x': case '*': { static const uint8_t g[7] = {0x00,0x11,0x0a,0x04,0x0a,0x11,0x00}; return g; }
    case ' ': { static const uint8_t g[7] = {0,0,0,0,0,0,0}; return g; }
    default: return NULL;
    }
}

/* --- primitives --------------------------------------------------------- */

static inline void put(sb_canvas_t *c, int x, int y, uint16_t colour)
{
    if (x < 0 || y < 0 || (unsigned)x >= c->width || (unsigned)y >= c->height)
        return;
    c->pixels[(size_t)y * c->stride + (unsigned)x] = colour;
}

/* Blend a colour over the existing pixel. alpha256 is 0 (keep) .. 256 (replace).
 * Channel-wise on the unpacked values so a half-transparent edge does not snap
 * to the nearest representable colour. */
void sb_fill(sb_canvas_t *c, uint16_t colour)
{
    if (!c || !c->pixels)
        return;
    for (unsigned y = 0; y < c->height; ++y) {
        uint16_t *row = c->pixels + (size_t)y * c->stride;
        for (unsigned x = 0; x < c->width; ++x)
            row[x] = colour;
    }
}

void sb_rect(sb_canvas_t *c, int x, int y, int w, int h, uint16_t colour)
{
    if (!c || !c->pixels || w <= 0 || h <= 0)
        return;
    int x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int)c->width) x1 = (int)c->width;
    if (y1 > (int)c->height) y1 = (int)c->height;
    for (int py = y0; py < y1; ++py) {
        uint16_t *row = c->pixels + (size_t)py * c->stride;
        for (int px = x0; px < x1; ++px)
            row[px] = colour;
    }
}

#if SB_HAVE_AIE
static inline aie_vuint16_t blend_channel(aie_vuint16_t dst, aie_vuint16_t mask,
                                          aie_vint16_t inv, aie_vint16_t src)
{
    const aie_vint16_t target = (aie_vint16_t)_aie_andh(dst, mask);
    return _aie_srlih((aie_vuint16_t)_aie_addh(_aie_mulh(target, inv), src), 8);
}
#endif

void sb_rect_alpha(sb_canvas_t *c, int x, int y, int w, int h, uint16_t colour,
                   unsigned alpha256)
{
    if (!c || !c->pixels || w <= 0 || h <= 0 || alpha256 == 0u)
        return;
    if (alpha256 >= 256u) {
        sb_rect(c, x, y, w, h, colour);
        return;
    }
    const int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    const int x1 = x + w > (int)c->width ? (int)c->width : x + w;
    const int y1 = y + h > (int)c->height ? (int)c->height : y + h;
    if (x0 >= x1 || y0 >= y1)
        return;
    const unsigned inv = 256u - alpha256;
    const unsigned r = (colour >> 11) * alpha256;
    const unsigned g = ((colour >> 5) & 63u) * alpha256;
    const unsigned b = (colour & 31u) * alpha256;
#if SB_HAVE_AIE
    const aie_vint16_t vi = _aie_mfcpuh((int16_t)inv);
    const aie_vint16_t vr = _aie_mfcpuh((int16_t)r);
    const aie_vint16_t vg = _aie_mfcpuh((int16_t)g);
    const aie_vint16_t vb = _aie_mfcpuh((int16_t)b);
#endif
    for (int py = y0; py < y1; ++py) {
        uint16_t *row = c->pixels + (size_t)py * c->stride;
        int px = x0;
#if SB_HAVE_AIE
        for (; px < x1 && ((uintptr_t)(row + px) & 15u); ++px) {
            const uint16_t p = row[px];
            row[px] = (uint16_t)((((p >> 11) * inv + r) >> 8) << 11 |
                ((((p >> 5) & 63u) * inv + g) >> 8) << 5 | (((p & 31u) * inv + b) >> 8));
        }
        for (; px + 8 <= x1; px += 8) {
            const sb_rgb8_t d = *(const sb_rgb8_t *)(row + px);
            const aie_vuint16_t red = blend_channel(_aie_srlih(d, 11), (aie_vuint16_t)_aie_lih(31), vi, vr);
            const aie_vuint16_t green = blend_channel(_aie_srlih(d, 5), (aie_vuint16_t)_aie_lih(63), vi, vg);
            const aie_vuint16_t blue = blend_channel(d, (aie_vuint16_t)_aie_lih(31), vi, vb);
            *(sb_rgb8_t *)(row + px) = _aie_orh(blue, _aie_orh(
                (aie_vuint16_t)_aie_sllih((aie_vint16_t)red, 11),
                (aie_vuint16_t)_aie_sllih((aie_vint16_t)green, 5)));
        }
#endif
        for (; px < x1; ++px) {
            const uint16_t p = row[px];
            row[px] = (uint16_t)((((p >> 11) * inv + r) >> 8) << 11 |
                ((((p >> 5) & 63u) * inv + g) >> 8) << 5 | (((p & 31u) * inv + b) >> 8));
        }
    }
}

void sb_round_rect(sb_canvas_t *c, int x, int y, int w, int h, int radius,
                   uint16_t colour)
{
    if (!c || !c->pixels || w <= 0 || h <= 0)
        return;
    if (radius <= 0) {
        sb_rect(c, x, y, w, h, colour);
        return;
    }
    if (radius * 2 > w) radius = w / 2;
    if (radius * 2 > h) radius = h / 2;

    sb_rect(c, x + radius, y, w - radius * 2, h, colour);
    sb_rect(c, x, y + radius, radius, h - radius * 2, colour);
    sb_rect(c, x + w - radius, y + radius, radius, h - radius * 2, colour);

    /* Corner quarter-discs. */
    for (int dy = 0; dy < radius; ++dy) {
        for (int dx = 0; dx < radius; ++dx) {
            const int ddx = radius - 1 - dx;
            const int ddy = radius - 1 - dy;
            if (ddx * ddx + ddy * ddy > radius * radius)
                continue;
            put(c, x + dx, y + dy, colour);
            put(c, x + w - 1 - dx, y + dy, colour);
            put(c, x + dx, y + h - 1 - dy, colour);
            put(c, x + w - 1 - dx, y + h - 1 - dy, colour);
        }
    }
}

static int corner_cut(int y, int height, int radius)
{
    const int edge = y < height - 1 - y ? y : height - 1 - y;
    if (edge >= radius)
        return 0;
    const int dy = radius - edge - 1;
    const int limit = radius * radius - dy * dy;
    int dx = radius;
    while (dx * dx > limit)
        --dx;
    return radius - dx;
}

void sb_round_outline_alpha(sb_canvas_t *c, int x, int y, int w, int h, int radius,
                            uint16_t fill, unsigned opacity, uint16_t outline,
                            unsigned edge_opacity)
{
    if (w <= 0 || h <= 0)
        return;
    if (radius > w / 2) radius = w / 2;
    if (radius > h / 2) radius = h / 2;
    const int inner_radius = radius > 0 ? radius - 1 : 0;
    for (int r = 0; r < h; ++r) {
        const int outer = corner_cut(r, h, radius);
        if (r == 0 || r == h - 1 || w <= 2) {
            sb_rect_alpha(c, x + outer, y + r, w - 2 * outer, 1, outline, edge_opacity);
        } else {
            int inside = 1 + corner_cut(r - 1, h - 2, inner_radius);
            if (inside <= outer) inside = outer + 1;
            sb_rect_alpha(c, x + outer, y + r, inside - outer, 1, outline, edge_opacity);
            sb_rect_alpha(c, x + inside, y + r, w - 2 * inside, 1, fill, opacity);
            sb_rect_alpha(c, x + w - inside, y + r, inside - outer, 1, outline, edge_opacity);
        }
    }
}

void sb_hline(sb_canvas_t *c, int x, int y, int w, uint16_t colour)
{
    sb_rect(c, x, y, w, 1, colour);
}

void sb_vline(sb_canvas_t *c, int x, int y, int h, uint16_t colour)
{
    sb_rect(c, x, y, 1, h, colour);
}

void sb_frame(sb_canvas_t *c, int x, int y, int w, int h, uint16_t colour)
{
    if (w <= 0 || h <= 0)
        return;
    sb_hline(c, x, y, w, colour);
    sb_hline(c, x, y + h - 1, w, colour);
    sb_vline(c, x, y, h, colour);
    sb_vline(c, x + w - 1, y, h, colour);
}

/* --- text --------------------------------------------------------------- */

int sb_text_width(const char *text, int scale)
{
    if (!text || scale <= 0)
        return 0;
    const int len = (int)strlen(text);
    if (len == 0)
        return 0;
    /* 5 px cell + 1 px tracking. */
    return len * 6 * scale - scale;
}

/* Draw one 5x7 cell at a pixel offset, optionally with a 1 px outline drawn
 * first so the body covers it. */
static void draw_cell(sb_canvas_t *c, int x, int y, const uint8_t *g, int scale,
                      uint16_t colour)
{
    for (int row = 0; row < 7; ++row) {
        const uint8_t bits = g[row];
        if (!bits)
            continue;
        for (int col = 0; col < 5; ++col) {
            if (!(bits & (1U << (4 - col))))
                continue;
            const int px = x + col * scale;
            const int py = y + row * scale;
            if (scale == 1)
                put(c, px, py, colour);
            else
                sb_rect(c, px, py, scale, scale, colour);
        }
    }
}

int sb_text(sb_canvas_t *c, int x, int y, const char *text, int scale,
            uint16_t colour)
{
    if (!c || !c->pixels || !text || scale <= 0)
        return 0;
    const int start = x;
    int drawn = 0;
    for (const char *p = text; *p; ++p) {
        const uint8_t *g = glyph_5x7(*p);
        if (g) {
            draw_cell(c, x, y, g, scale, colour);
            ++drawn;
        }
        x += 6 * scale;
    }
    if (drawn == 0)
        return 0;
    /* Match sb_text_width: the last cell contributes its 5 px body but not the
     * 1 px tracking after it, so callers can chain runs and centre text without
     * the trailing gap throwing the alignment off. */
    return (x - start) - scale;
}

int sb_text_outlined(sb_canvas_t *c, int x, int y, const char *text, int scale,
                     uint16_t colour, uint16_t outline)
{
    if (!c || !c->pixels || !text || scale <= 0)
        return 0;

    /* Four-way offset, then the light glyph on top. Drawing the outline as a
     * full second pass costs one more glyph traversal and removes the need for
     * a mask; at UI text sizes that is cheaper than allocating one. */
    sb_text(c, x - 1, y, text, scale, outline);
    sb_text(c, x + 1, y, text, scale, outline);
    sb_text(c, x, y - 1, text, scale, outline);
    sb_text(c, x, y + 1, text, scale, outline);
    return sb_text(c, x, y, text, scale, colour);
}

int sb_text_right(sb_canvas_t *c, int x_end, int y, const char *text, int scale,
                  uint16_t colour, uint16_t outline)
{
    const int w = sb_text_width(text, scale);
    const int x = x_end - w;
    if (outline)
        return sb_text_outlined(c, x, y, text, scale, colour, outline);
    return sb_text(c, x, y, text, scale, colour);
}

/* Small unsigned-to-decimal helper; returns the cursor after the digits. */
static char *u32_to_str(char *end, uint32_t value)
{
    char *p = end;
    *p = '\0';
    if (value == 0u) {
        *--p = '0';
        return p;
    }
    while (value > 0u && p > end - 12) {
        *--p = (char)('0' + (value % 10u));
        value /= 10u;
    }
    return p;
}

int sb_text_u32(sb_canvas_t *c, int x, int y, uint32_t value, int scale,
                uint16_t colour)
{
    char buf[16];
    char *text = u32_to_str(buf + sizeof(buf) - 1, value);
    return sb_text(c, x, y, text, scale, colour);
}

int sb_text_fixed1(sb_canvas_t *c, int x, int y, uint32_t value_x10, int scale,
                   uint16_t colour)
{
    char buf[16];
    char *end = buf + sizeof(buf) - 1;
    char *p = end;
    *p = '\0';
    *--p = (char)('0' + (value_x10 % 10u));
    *--p = '.';
    p = u32_to_str(p, value_x10 / 10u);
    return sb_text(c, x, y, p, scale, colour);
}

/* --- Chinese glyphs ----------------------------------------------------- */

/* A deliberately tiny table: only the characters this UI prints.
 *
 * Each glyph is a 12x12 bitmap in 2 bytes per row (12 bits, MSB-left). Adding a
 * character means adding 24 bytes here; a full CJK font would be megabytes and
 * this screen never shows more than a dozen labels. */
typedef struct {
    uint16_t code;      /* UTF-8 code point */
    uint8_t rows[12][2]; /* 12 rows of 12 bits */
} cn_glyph_t;

#define CN_ROW(a, b) { (uint8_t)(a), (uint8_t)(b) }

/* 质 mass */
static const cn_glyph_t cn_zhi = {0x8D28, {
    CN_ROW(0x00,0x00), CN_ROW(0xFF,0xF0), CN_ROW(0x82,0x10), CN_ROW(0x82,0x10),
    CN_ROW(0x82,0x10), CN_ROW(0xFF,0xF0), CN_ROW(0x82,0x10), CN_ROW(0x82,0x10),
    CN_ROW(0x82,0x10), CN_ROW(0xFF,0xF0), CN_ROW(0x00,0x00), CN_ROW(0x00,0x00),
}};
/* 量 quantity */
static const cn_glyph_t cn_liang = {0x91CF, {
    CN_ROW(0xFF,0xF0), CN_ROW(0x00,0x00), CN_ROW(0x3F,0xC0), CN_ROW(0x20,0x40),
    CN_ROW(0x3F,0xC0), CN_ROW(0x00,0x00), CN_ROW(0xFF,0xF0), CN_ROW(0x20,0x40),
    CN_ROW(0x3F,0xC0), CN_ROW(0x20,0x40), CN_ROW(0x3F,0xC0), CN_ROW(0x00,0x00),
}};
/* 速 speed */
static const cn_glyph_t cn_su = {0x901F, {
    CN_ROW(0x8F,0xE0), CN_ROW(0x41,0x00), CN_ROW(0x4F,0xE0), CN_ROW(0x41,0x00),
    CN_ROW(0xE7,0xC0), CN_ROW(0x24,0x40), CN_ROW(0x27,0xC0), CN_ROW(0x22,0x80),
    CN_ROW(0x24,0x40), CN_ROW(0x00,0x00), CN_ROW(0x00,0x00), CN_ROW(0x00,0x00),
}};
/* 度 degree */
static const cn_glyph_t cn_du = {0x5EA6, {
    CN_ROW(0x20,0x00), CN_ROW(0x3F,0xF0), CN_ROW(0x40,0x00), CN_ROW(0x5F,0xE0),
    CN_ROW(0x50,0x20), CN_ROW(0x50,0x20), CN_ROW(0x5F,0xE0), CN_ROW(0x50,0x00),
    CN_ROW(0x50,0x00), CN_ROW(0x80,0x00), CN_ROW(0x00,0x00), CN_ROW(0x00,0x00),
}};
/* 时 time */
static const cn_glyph_t cn_shi = {0x65F6, {
    CN_ROW(0x7C,0x40), CN_ROW(0x44,0x40), CN_ROW(0x44,0x40), CN_ROW(0x7C,0x40),
    CN_ROW(0x45,0xF0), CN_ROW(0x44,0x40), CN_ROW(0x7C,0x40), CN_ROW(0x44,0x40),
    CN_ROW(0x44,0x40), CN_ROW(0x00,0x00), CN_ROW(0x00,0x00), CN_ROW(0x00,0x00),
}};
/* 间 interval */
static const cn_glyph_t cn_jian = {0x95F4, {
    CN_ROW(0xFF,0xF0), CN_ROW(0x84,0x10), CN_ROW(0xBF,0xD0), CN_ROW(0x84,0x10),
    CN_ROW(0x8E,0x10), CN_ROW(0x95,0x10), CN_ROW(0xA4,0x90), CN_ROW(0x84,0x10),
    CN_ROW(0x84,0x10), CN_ROW(0xFF,0xF0), CN_ROW(0x00,0x00), CN_ROW(0x00,0x00),
}};
/* 倍 multiplier */
static const cn_glyph_t cn_bei = {0x500D, {
    CN_ROW(0x11,0x00), CN_ROW(0x22,0x80), CN_ROW(0x4C,0x60), CN_ROW(0xB0,0x00),
    CN_ROW(0x1F,0xE0), CN_ROW(0x20,0x00), CN_ROW(0x5F,0xE0), CN_ROW(0x10,0x20),
    CN_ROW(0x10,0x20), CN_ROW(0x1F,0xE0), CN_ROW(0x00,0x00), CN_ROW(0x00,0x00),
}};
/* 重 reset */
static const cn_glyph_t cn_chong = {0x91CD, {
    CN_ROW(0x0F,0x00), CN_ROW(0x04,0x00), CN_ROW(0xFF,0xF0), CN_ROW(0x24,0x80),
    CN_ROW(0x3F,0x80), CN_ROW(0x24,0x80), CN_ROW(0x3F,0x80), CN_ROW(0x04,0x00),
    CN_ROW(0x24,0x80), CN_ROW(0xFF,0xF0), CN_ROW(0x00,0x00), CN_ROW(0x00,0x00),
}};
/* 置 place */
static const cn_glyph_t cn_zhi2 = {0x7F6E, {
    CN_ROW(0xFF,0xF0), CN_ROW(0x24,0x80), CN_ROW(0x3F,0x80), CN_ROW(0x00,0x00),
    CN_ROW(0xFF,0xF0), CN_ROW(0x00,0x00), CN_ROW(0x3F,0x80), CN_ROW(0x20,0x80),
    CN_ROW(0x3F,0x80), CN_ROW(0x20,0x80), CN_ROW(0x3F,0x80), CN_ROW(0x00,0x00),
}};
/* 收 collapse */
static const cn_glyph_t cn_shou = {0x6536, {
    CN_ROW(0x44,0x00), CN_ROW(0x44,0x00), CN_ROW(0x7D,0xF0), CN_ROW(0x45,0x20),
    CN_ROW(0x45,0x20), CN_ROW(0x7D,0x20), CN_ROW(0x45,0x20), CN_ROW(0x44,0xA0),
    CN_ROW(0x5C,0x40), CN_ROW(0x00,0x00), CN_ROW(0x00,0x00), CN_ROW(0x00,0x00),
}};
/* 起 rise */
static const cn_glyph_t cn_qi = {0x8D77, {
    CN_ROW(0x41,0x00), CN_ROW(0x7D,0xF0), CN_ROW(0x41,0x10), CN_ROW(0x41,0x10),
    CN_ROW(0x7D,0x10), CN_ROW(0x41,0x10), CN_ROW(0x41,0xD0), CN_ROW(0x5D,0x10),
    CN_ROW(0x01,0x10), CN_ROW(0x00,0x00), CN_ROW(0x00,0x00), CN_ROW(0x00,0x00),
}};
/* 丢 throw */
static const cn_glyph_t cn_diu = {0x4E22, {
    CN_ROW(0x1F,0x00), CN_ROW(0x04,0x00), CN_ROW(0xFF,0xF0), CN_ROW(0x04,0x00),
    CN_ROW(0x0A,0x00), CN_ROW(0x11,0x00), CN_ROW(0x24,0x80), CN_ROW(0x44,0x40),
    CN_ROW(0x84,0x30), CN_ROW(0x04,0x00), CN_ROW(0x00,0x00), CN_ROW(0x00,0x00),
}};
/* 天 sky */
static const cn_glyph_t cn_tian = {0x5929, {
    CN_ROW(0x00,0x00), CN_ROW(0x7F,0xE0), CN_ROW(0x04,0x00), CN_ROW(0x04,0x00),
    CN_ROW(0xFF,0xF0), CN_ROW(0x0A,0x00), CN_ROW(0x11,0x00), CN_ROW(0x20,0x80),
    CN_ROW(0x40,0x40), CN_ROW(0x80,0x30), CN_ROW(0x00,0x00), CN_ROW(0x00,0x00),
}};
/* 体 body */
static const cn_glyph_t cn_ti = {0x4F53, {
    CN_ROW(0x11,0x00), CN_ROW(0x21,0x00), CN_ROW(0x4F,0xE0), CN_ROW(0x81,0x00),
    CN_ROW(0x2B,0x40), CN_ROW(0x2D,0x40), CN_ROW(0x35,0x40), CN_ROW(0x29,0x20),
    CN_ROW(0x21,0x00), CN_ROW(0x00,0x00), CN_ROW(0x00,0x00), CN_ROW(0x00,0x00),
}};
/* 天 体 = body; the UI uses these two together. */

static const cn_glyph_t *cn_lookup(uint16_t code)
{
    switch (code) {
    case 0x8D28: return &cn_zhi;
    case 0x91CF: return &cn_liang;
    case 0x901F: return &cn_su;
    case 0x5EA6: return &cn_du;
    case 0x65F6: return &cn_shi;
    case 0x95F4: return &cn_jian;
    case 0x500D: return &cn_bei;
    case 0x91CD: return &cn_chong;
    case 0x7F6E: return &cn_zhi2;
    case 0x6536: return &cn_shou;
    case 0x8D77: return &cn_qi;
    case 0x4E22: return &cn_diu;
    case 0x5929: return &cn_tian;
    case 0x4F53: return &cn_ti;
    default: return NULL;
    }
}

int sb_text_cn(sb_canvas_t *c, int x, int y, const char *utf8, int scale,
               uint16_t colour)
{
    if (!c || !c->pixels || !utf8 || scale <= 0)
        return 0;

    const unsigned char *p = (const unsigned char *)utf8;
    int advance = 0;

    while (*p) {
        /* ASCII is not this font's job; step over it so mixed strings keep
         * their spacing. */
        if (p[0] < 0x80) {
            x += 3 * scale;
            advance += 3 * scale;
            ++p;
            continue;
        }
        if ((p[0] & 0xF0) != 0xE0 || !p[1] || !p[2])
            break;
        const uint16_t code =
            (uint16_t)(((uint16_t)(p[0] & 0x0F) << 12) |
                       ((uint16_t)(p[1] & 0x3F) << 6) |
                       (uint16_t)(p[2] & 0x3F));
        p += 3;

        const cn_glyph_t *g = cn_lookup(code);
        if (g) {
            for (int row = 0; row < 12; ++row) {
                const unsigned bits = ((unsigned)g->rows[row][0] << 8) |
                                      g->rows[row][1];
                for (int col = 0; col < 12; ++col) {
                    if (!(bits & (1u << (15 - col))))
                        continue;
                    const int px = x + col * scale;
                    const int py = y + row * scale;
                    if (scale == 1)
                        put(c, px, py, colour);
                    else
                        sb_rect(c, px, py, scale, scale, colour);
                }
            }
        }
        x += 13 * scale;
        advance += 13 * scale;
    }
    return advance;
}
