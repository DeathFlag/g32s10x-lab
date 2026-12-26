#include "cpr_draw.h"
#include "cpr_font.h"
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
#include <riscv_aie.h>
typedef aie_vuint16_t Pixel8 __attribute__((aligned(16), may_alias));
#define CPR_AIE 1
#endif
static uint16_t *fb;
static int pitch;
const Color quality[5] = {0x61ef95, 0x59c3ff, 0xcf8eff, 0xffd556, 0xff5966};
const Color classes[HEROES] = {0x59b8ff, 0xea543b, 0xffe4ae, 0xff683c, 0x83e25e, 0xff9aca,
                               0x7be9ff, 0xc074fc, 0xfac552, 0x98eafb, 0xffc630, 0xff3850};

static uint16_t rgb(Color c) {
    return ((c >> 8) & 0xf800) | ((c >> 5) & 0x7e0) | ((c >> 3) & 31);
}
Color mix(Color a, Color b, int t) {
    return ((((a & 0xff00ff) * (256 - t) + (b & 0xff00ff) * t) >> 8) & 0xff00ff) |
           ((((a & 0xff00) * (256 - t) + (b & 0xff00) * t) >> 8) & 0xff00);
}
// All widths and strides count pixels. Peel odd halfwords before word stores.
// Fixed-size builtins work under -fno-builtin and avoid uint16_t/uint32_t aliasing.
static inline void fill(uint16_t *p, int n, uint16_t c) {
#ifdef CPR_AIE
    if (n >= 32) {
        while ((uintptr_t)p & 15u) {
            *p++ = c;
            --n;
        }
        const Pixel8 v = {c, c, c, c, c, c, c, c};
        for (; n >= 8; n -= 8, p += 8)
            *(Pixel8 *)p = v;
    }
#endif
#if defined(__GNUC__) || defined(__clang__)
    if (n && ((uintptr_t)p & 2u)) {
        *p++ = c;
        --n;
    }
    const uint32_t pair = c * 0x10001u;
    for (; n >= 2; n -= 2, p += 2)
        __builtin_memcpy(__builtin_assume_aligned(p, 4), &pair, 4);
#endif
    while (n-- > 0)
        *p++ = c;
}

static inline void copy_pixels(uint16_t *dst, const uint16_t *src, int n) {
#ifdef CPR_AIE
    if (!(((uintptr_t)dst | (uintptr_t)src) & 15u)) {
        for (; n >= 32; n -= 32, dst += 32, src += 32) {
            Pixel8 *d = (Pixel8 *)dst;
            const Pixel8 *s = (const Pixel8 *)src;
            Pixel8 a = s[0], b = s[1], c = s[2], e = s[3];
            d[0] = a;
            d[1] = b;
            d[2] = c;
            d[3] = e;
        }
    }
#endif
#if defined(__GNUC__) || defined(__clang__)
    if (!(((uintptr_t)dst | (uintptr_t)src) & 3u))
        for (; n >= 8; n -= 8, dst += 8, src += 8)
            __builtin_memcpy(__builtin_assume_aligned(dst, 4),
                             __builtin_assume_aligned(src, 4), 16);
#endif
    while (n-- > 0)
        *dst++ = *src++;
}

// The fixed artwork covers every pixel between the battlefield and controls.
// Bake on the first real target, then restore it without touching row padding.
void cpr_panel(void (*paint)(void)) {
    enum { TOP = 248, ROWS = 724 - TOP };
    _Alignas(16) static uint16_t panel[ROWS * CPR_W];
    static int ready;
    uint16_t *base = fb + TOP * pitch;
    if (!ready) {
        paint();
        for (int i = 0; i < ROWS; ++i)
            copy_pixels(panel + i * CPR_W, base + i * pitch, CPR_W);
        ready = 1;
    } else if (pitch == CPR_W)
        copy_pixels(base, panel, ROWS * CPR_W);
    else
        for (int i = 0; i < ROWS; ++i)
            copy_pixels(base + i * pitch, panel + i * CPR_W, CPR_W);
}

// A steep Bresenham stroke advances one row per step. Adjacent square
// stamps overlap, so their union on each output row is one solid interval.
static void streak(int x, int y, int width, int height, const uint8_t *offset, uint16_t c) {
    int first = x - width / 2;
    if (first >= CPR_W || first + width + offset[height] <= 0)
        return;
    uint16_t *dst = fb + (y + width - 1 - width / 2) * pitch;
    for (int i = 0; i < height + width; ++i, dst -= pitch) {
        int a = first + offset[i < width ? 0 : i - width + 1];
        int b = first + offset[i < height ? i : height] + width;
        if (a < 0)
            a = 0;
        if (b > CPR_W)
            b = CPR_W;
        if (a < b)
            fill(dst + a, b - a, c);
    }
}

void cpr_beam(int x, int upper) {
    static uint8_t sky[212], deck[360];
    if (!sky[211]) {
        for (int i = 0; i <= 211; ++i)
            sky[i] = (i * 95 + 105) / 211;
        for (int i = 0; i <= 359; ++i)
            deck[i] = (i * 145 + 179) / 359;
    }
    if (upper) {
        streak(x, 246, 6, 211, sky, rgb(PEACH));
        streak(x + 3, 246, 3, 211, sky, rgb(0xffec87));
    } else {
        streak(x, 676, 5, 359, deck, rgb(0xff9b22));
        streak(x + 2, 676, 2, 359, deck, rgb(WHITE));
    }
}

void rect(int x, int y, int w, int h, Color c) {
    int end = x + w, bottom = y + h;
    if (end > CPR_W)
        end = CPR_W;
    if (bottom > CPR_H)
        bottom = CPR_H;
    if (x < 0)
        x = 0;
    if (y < 0)
        y = 0;
    if (end <= x || bottom <= y)
        return;
    uint16_t color = rgb(c);
    uint16_t *row = fb + y * pitch + x;
    for (;;) {
        fill(row, end - x, color);
        if (++y == bottom)
            break;
        row += pitch;
    }
}
void shade(int y, int h) {
    const uint16_t tint = rgb(0x0b1024);
    for (int j = y; j < y + h; j++) {
        uint16_t *p = fb + j * pitch;
        int n = CPR_W;
#ifdef CPR_AIE
        if (!((uintptr_t)p & 15u)) {
            const Pixel8 bias = {tint, tint, tint, tint, tint, tint, tint, tint};
            for (; n >= 8; n -= 8, p += 8) {
                Pixel8 *v = (Pixel8 *)p;
                *v = ((*v >> 3) & 0x18e3) + bias;
            }
        }
#endif
#if defined(__GNUC__) || defined(__clang__)
        if (n && ((uintptr_t)p & 2u)) {
            *p = ((*p >> 3) & 0x18e3) + tint;
            ++p;
            --n;
        }
        for (; n >= 2; n -= 2, p += 2) {
            uint32_t v;
            __builtin_memcpy(&v, __builtin_assume_aligned(p, 4), 4);
            v = ((v >> 3) & 0x18e318e3u) + tint * 0x10001u;
            __builtin_memcpy(__builtin_assume_aligned(p, 4), &v, 4);
        }
#endif
        for (int i = 0; i < n; ++i)
            p[i] = ((p[i] >> 3) & 0x18e3) + tint;
    }
}
void grad(int x, int y, int w, int h, Color a, Color b) {
    for (int i = 0; i < h; i++)
        rect(x, y + i, w, 1, mix(a, b, i * 256 / h));
}
void line(int x, int y, int u, int v, int w, Color c) {
    int dx = u > x ? u - x : x - u, dy = v > y ? y - v : v - y;
    int sx = x < u ? 1 : -1, sy = y < v ? 1 : -1, err = dx + dy;
    int half = w / 2;
    if (!dy || !dx) {
        rect((x < u ? x : u) - half, (y < v ? y : v) - half, dx + w, w - dy, c);
        return;
    }
    // Each step moves the square brush by one pixel. Only its leading
    // row and column can be new. Clip once for an entirely visible stroke.
    if (x >= half && u >= half && y >= half && v >= half &&
        x + w - half <= CPR_W && u + w - half <= CPR_W &&
        y + w - half <= CPR_H && v + w - half <= CPR_H) {
        uint16_t color = rgb(c);
        uint16_t *p = fb + (y - half) * pitch + (x - half);
        for (int j = 0; j < w; ++j)
            fill(p + j * pitch, w, color);
        int step = sy * pitch;
        int col = sx == 1 ? w - 1 : 0;
        int row = sy == 1 ? (w - 1) * pitch : 0;
        while (x != u || y != v) {
            int twice = 2 * err;
            if (twice >= dy) {
                err += dy;
                x += sx;
                p += sx;
            }
            if (twice <= dx) {
                err += dx;
                y += sy;
                p += step;
            }
            if (w == 1) {
                *p = color;
                continue;
            }
            if (twice <= dx)
                fill(p + row, w, color);
            if (twice >= dy)
                for (int j = 0; j < w; ++j)
                    p[j * pitch + col] = color;
        }
        return;
    }
    for (;;) {
        rect(x - half, y - half, w, w, c);
        if (x == u && y == v)
            break;
        int twice = 2 * err;
        if (twice >= dy) {
            err += dy;
            x += sx;
        }
        if (twice <= dx) {
            err += dx;
            y += sy;
        }
    }
}
void oval(int x, int y, int w, int h, Color c) {
    if (!h) {
        rect(x - w, y, w * 2 + 1, 1, c);
        return;
    }
    int r = 0;
    for (int i = h; i >= 0; i--) {
        while ((r + 1) * (r + 1) * h * h <= w * w * (h * h - i * i))
            r++;
        rect(x - r, y - i, r * 2 + 1, 1, c);
        if (i)
            rect(x - r, y + i, r * 2 + 1, 1, c);
    }
}
void box(int x, int y, int w, int h, Color edge, Color face) {
    rect(x + 4, y, w - 8, h, edge);
    rect(x, y + 4, w, h - 8, edge);
    rect(x + 2, y + 2, w - 4, h - 4, face);
}
void bar(int x, int y, int w, int h, int v, int max, Color c) {
    rect(x, y, w, h, INK);
    if (max <= 0 || v <= 0)
        return;
    int n = (int)((int64_t)(w - 2) * cpr_limit(v, 0, max) / max);
    rect(x + 1, y + 1, n, h - 2, c);
    if (h >= 5)
        rect(x + 1, y + 1, n, 1, mix(c, WHITE, 125));
}
void spark(int x, int y, int s, Color c) {
    rect(x - 1, y - s, 2, 2 * s + 1, c);
    rect(x - s, y - 1, 2 * s + 1, 2, c);
    if (s >= 4)
        rect(x - 2, y - 2, 4, 4, WHITE);
}
static int text(int x, int y, const char *s, Color c, int size, int draw) {
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        unsigned cp = *p++;
        if (cp >= 128) {
            int extra = cp >= 224 ? 2 : 1;
            cp &= extra == 2 ? 15 : 31;
            while (extra-- && *p)
                cp = cp * 64 + (*p++ & 63);
        }
        if (draw) {
            int lo = 0, hi = (int)(sizeof(cpr_font) / sizeof(Glyph)) - 1;
            while (lo <= hi) {
                int m = (lo + hi) / 2;
                const Glyph *glyph = cpr_font + m;
                if (glyph->cp < cp)
                    lo = m + 1;
                else if (glyph->cp > cp)
                    hi = m - 1;
                else {
                    int width = cp >= 128 ? 16 : 9;
                    if (size == 1 && x >= 0 && x + width <= CPR_W && y >= 0 && y + 16 <= CPR_H) {
                        uint16_t color = rgb(c);
                        for (int j = 0; j < 16; j++) {
                            unsigned bits = glyph->rows[j];
                            if (!bits)
                                continue;
                            uint16_t *dst = fb + (y + j) * pitch + x;
                            for (int k = 0; k < width; k++)
                                if (bits & (0x8000 >> k))
                                    dst[k] = color;
                        }
                    } else if (size == 2 && x >= 0 && x + 2 * width <= CPR_W &&
                               y >= 0 && y + 32 <= CPR_H) {
                        uint16_t color = rgb(c);
                        for (int j = 0; j < 16; j++) {
                            unsigned bits = glyph->rows[j];
                            if (!bits)
                                continue;
                            uint16_t *dst = fb + (y + j * 2) * pitch + x;
                            for (int k = 0; k < width; ++k)
                                if (bits & (0x8000 >> k)) {
                                    uint16_t *pair = dst + k * 2;
                                    pair[0] = pair[1] = pair[pitch] = pair[pitch + 1] = color;
                                }
                        }
                    } else {
                        for (int j = 0; j < 16; j++) {
                            unsigned bits = glyph->rows[j];
                            for (int k = 0; k < width; k++)
                                if (bits & (0x8000 >> k))
                                    rect(x + k * size, y + j * size, size, size, c);
                        }
                    }
                    break;
                }
            }
        }
        x += (cp >= 128 ? 16 : 9) * size;
    }
    return x;
}
int label(int x, int y, const char *s, Color c) {
    return text(x, y, s, c, 1, 1);
}
void center(int x, int y, const char *s, Color c) {
    label(x - text(0, 0, s, c, 1, 0) / 2, y, s, c);
}
void big(int x, int y, const char *s, Color c) {
    x -= text(0, 0, s, c, 1, 0);
    text(x + 2, y + 3, s, INK, 2, 1);
    text(x, y, s, c, 2, 1);
}
static const char *decimal(char buf[12], int n) {
    int i = 11;
    buf[i] = 0;
    do {
        buf[--i] = (char)('0' + n % 10);
        n /= 10;
    } while (n);
    return buf + i;
}
int number(int x, int y, int n, Color c) {
    char s[12];
    return label(x, y, decimal(s, n), c);
}
void digits(int x, int y, int n, int scale, Color c) {
    char s[12];
    const char *p = decimal(s, n);
    text(x + 2, y + 2, p, INK, scale, 1);
    text(x, y, p, c, scale, 1);
}
void cpr_game_render(uint16_t *pixels, int stride) {
    if (!pixels || stride < CPR_W)
        return;
    fb = pixels;
    pitch = stride;
    cpr_stage();
    cpr_machine();
    cpr_pay_lights();
    cpr_controls();
    if (U.shock && !U.paused) {
        Color c = (U.shock / 5) % 2 ? AMBER : 0xff3543;
        rect(0, 0, 480, 3, c);
        rect(0, 851, 480, 3, c);
        rect(0, 3, 4, 848, c);
        rect(476, 3, 4, 848, c);
    }
}

// Only the current scene occupies RAM. Expand the packed 240x107 art once,
// then restore the viewport in one copy unless the framebuffer is padded.
void cpr_landscape(int scene) {
    _Alignas(16) static uint16_t cache[214 * CPR_W];
    static int previous = -1;
    if (previous != scene) {
        const Art *art = cpr_atlas + scene;
        const uint8_t *src = cpr_indices + art->offset;
        const uint16_t *pal = cpr_palette + art->palette;
        int repeat = 0, count = 0;
        for (int y = 0; y < 214; y += 2) {
            for (int x = 0; x < CPR_W; x += 2) {
                if (!count) {
                    count = (*src & 127) + 1;
                    repeat = *src++ & 128;
                }
                uint16_t color = pal[*src];
                if (!--count || !repeat)
                    src++;
                uint16_t *pair = cache + y * CPR_W + x;
                pair[0] = pair[1] = pair[CPR_W] = pair[CPR_W + 1] = color;
            }
        }
        previous = scene;
    }
    if (pitch == CPR_W)
        copy_pixels(fb + 34 * pitch, cache, 214 * CPR_W);
    else
        for (int y = 0; y < 214; y++)
            copy_pixels(fb + (34 + y) * pitch, cache + y * CPR_W, CPR_W);
}

// Scale 0 is the half-size monster variant. Flash is a tint, preserving ink.
void cpr_sprite(int index, int x, int y, int scale, int flash) {
    const Art *art = cpr_atlas + index;
    const uint16_t *pal = cpr_palette + art->palette;
    const uint8_t *src = cpr_indices + art->offset;
    int s = scale ? scale : 1, step = scale ? 1 : 2;
    int w = art->w * s / step, h = art->h * s / step;
    x -= w / 2;
    y -= h / 2;
    if (x < 0 || x + w > CPR_W || y < 0 || y + h > CPR_H)
        return;
    for (int j = 0; j < h; j += s, src += step * art->w) {
        uint16_t *row = fb + (y + j) * pitch + x;
        for (int i = 0; i < w; i += s) {
            int idx = src[scale == 2 ? i >> 1 : i * step];
            if (!idx)
                continue;
            uint16_t c = pal[idx];
            if (flash && c != rgb(INK))
                c = flash == 1 ? (uint16_t)(((c >> 2) & 0x39e7) + 0xbdf7)
                               : (uint16_t)(((c >> 1) & 0x7bef) + 0x7800);
            row[i] = c;
            if (s == 2)
                row[i + 1] = row[pitch + i] = row[pitch + i + 1] = c;
        }
    }
}

int cpr_wall(int y) {
    // First drawable pixel inside the sloping steel rail, mirrored on the right.
    return 85 - (y - DECK_TOP) * 63 / (DECK_END - DECK_TOP);
}
// Static coin art has a single opaque span per row. Expand once in PSRAM.
// Animated ORBs, larger art and rows with internal holes use the indexed path.
enum { TOKEN_MAX = 49, TOKEN_PITCH = 50 };
typedef struct {
    uint16_t pixels[TOKEN_MAX][TOKEN_PITCH];
    uint8_t start[TOKEN_MAX], end[TOKEN_MAX], ready;
} TokenCache;
static const TokenCache *token_cache(int index) {
    static TokenCache tokens[KINDS * 8];
    const Art *art = cpr_atlas + index;
    if (art->w > TOKEN_MAX || art->h > TOKEN_MAX || (index - TOKEN_ART) / 8 == ORB)
        return NULL;
    TokenCache *t = &tokens[index - TOKEN_ART];
    if (!t->ready) {
        const uint8_t *src = cpr_indices + art->offset;
        for (int j = 0; j < art->h; ++j, src += art->w) {
            int a = 0, b = art->w;
            while (a < b && !src[a])
                ++a;
            while (b > a && !src[b - 1])
                --b;
            t->start[j] = a;
            t->end[j] = b;
            for (int i = a; i < b; ++i) {
                if (!src[i])
                    t->ready = 2;
                t->pixels[j][i] = cpr_palette[art->palette + src[i]];
            }
        }
        if (!t->ready)
            t->ready = 1;
    }
    return t->ready == 1 ? t : NULL;
}

void cpr_token(int index, int x, int y, int sweep, int clip) {
    const Art *art = cpr_atlas + index;
    const uint16_t *pal = cpr_palette + art->palette;
    const uint8_t *src = cpr_indices + art->offset;
    const TokenCache *token = token_cache(index);
    // Substituting just the cyan rune entry keeps the glass rim unchanged.
    uint16_t lit[32];
    if ((index - TOKEN_ART) / 8 == ORB) {
        int p = (int)(G.frame % 48);
        Color core = mix(0x1575ef, WHITE, (p > 24 ? 48 - p : p) * 10);
        int count = art[1].palette - art->palette;
        if (count <= 32) {
            for (int k = 0; k < count; k++)
                lit[k] = pal[k] == rgb(0x54fbff) ? rgb(core) : pal[k];
            pal = lit;
        }
    }
    x -= art->w / 2;
    y -= art->h / 2;
    for (int j = 0; j < art->h; j++, src += art->w) {
        int v = y + j;
        if ((unsigned)v >= CPR_H || (clip && (v < DECK_TOP || v >= DECK_END)))
            continue;
        int left = clip ? cpr_wall(v) : 0;
        int start = x < left ? left - x : 0;
        int end = x + art->w > CPR_W - left ? CPR_W - left - x : art->w;
        int glint = sweep - j / 2;
        uint16_t *row = fb + v * pitch;
        if (token) {
            if (start < token->start[j])
                start = token->start[j];
            if (end > token->end[j])
                end = token->end[j];
            if (start >= end)
                continue;
            copy_pixels(row + (x + start), token->pixels[j] + start, end - start);
            for (int i = glint > start ? glint : start; i < glint + 3 && i < end; ++i) {
                uint16_t c = token->pixels[j][i];
                if (c != rgb(INK))
                    row[x + i] = (uint16_t)(((c >> 1) & 0x7bef) + 0x7bef);
            }
            continue;
        }
        for (int i = start; i < end; i++) {
            unsigned idx = src[i];
            if (!idx)
                continue;
            uint16_t c = pal[idx];
            if ((unsigned)(i - glint) < 3 && c != rgb(INK))
                c = (uint16_t)(((c >> 1) & 0x7bef) + 0x7bef);
            row[x + i] = c;
        }
    }
}
