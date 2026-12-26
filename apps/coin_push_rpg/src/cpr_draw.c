#include "cpr_draw.h"
#include "cpr_font.h"
#include <stdbool.h>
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

static uint16_t rgb(Color c) { return ((c >> 8) & 0xf800) | ((c >> 5) & 0x7e0) | ((c >> 3) & 31); }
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
    if (n >= 8 && !(((uintptr_t)dst ^ (uintptr_t)src) & 15u))
        while ((uintptr_t)dst & 15u) {
            *dst++ = *src++;
            --n;
        }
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
        for (; n >= 8; n -= 8, dst += 8, src += 8)
            *(Pixel8 *)dst = *(const Pixel8 *)src;
    }
#endif
#if defined(__GNUC__) || defined(__clang__)
    if (!(((uintptr_t)dst | (uintptr_t)src) & 3u))
        for (; n >= 8; n -= 8, dst += 8, src += 8)
            __builtin_memcpy(__builtin_assume_aligned(dst, 4), __builtin_assume_aligned(src, 4),
                             16);
#endif
    while (n-- > 0)
        *dst++ = *src++;
}

/* The two halves of the jackpot sunburst are mirror images. Pad the
 * source to match x=339 on the aligned landscape surface. */
void cpr_rays(int y) {
    _Alignas(16) static uint16_t rows[55][184];
    if (!rows[0][3]) {
        for (int v = 0; v <= 54; ++v)
            for (int x = 0; x <= 88; ++x) {
                int t = x > v ? 8 * v / (x + 1) : 8 * x / (v + 1);
                rows[v][91-x] = rows[v][91+x] = rgb(t & 1 ? 0x8e1632 : 0x541525);
            }
    }
    for (int j = -54; j <= 54; ++j)
        if ((unsigned)(y + j) < CPR_H)
            copy_pixels(fb + (y + j) * pitch + 339, rows[j < 0 ? -j : j] + 3, 177);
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
                *v = ((*v >> 1) & 0x7bef) + bias;
            }
        }
#endif
#if defined(__GNUC__) || defined(__clang__)
        if (n && ((uintptr_t)p & 2u)) {
            *p = ((*p >> 1) & 0x7bef) + tint;
            ++p;
            --n;
        }
        for (; n >= 2; n -= 2, p += 2) {
            uint32_t v;
            __builtin_memcpy(&v, __builtin_assume_aligned(p, 4), 4);
            v = ((v >> 1) & 0x7bef7befu) + tint * 0x10001u;
            __builtin_memcpy(__builtin_assume_aligned(p, 4), &v, 4);
        }
#endif
        for (int i = 0; i < n; ++i)
            p[i] = ((p[i] >> 1) & 0x7bef) + tint;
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
    if (x >= half && u >= half && y >= half && v >= half && x + w - half <= CPR_W &&
        u + w - half <= CPR_W && y + w - half <= CPR_H && v + w - half <= CPR_H) {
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
// A brushed bevel with a cast bottom edge and clipped corners.
void plate(int x, int y, int w, int h, int cut, Color edge, Color face) {
    for (int j = 0; j < h; j++) {
        int d = j < h / 2 ? j : h - 1 - j;
        int n = d < cut ? cut - d : 0;
        Color c = j == 0 ? mix(edge, WHITE, 145) : j < h / 2 ? edge : mix(edge, 0x260f1a, 85);
        rect(x + n, y + j + 3, w - 2 * n, 1, 0x21152b);
        rect(x + n, y + j, w - 2 * n, 1, c);
        if (d < 3)
            continue;
        int u = n + (n ? 2 : 3);
        Color f = j == 3 ? mix(face, WHITE, 126) : mix(face, 0x180d23, 100 * j / h);
        rect(x + u, y + j, w - 2 * u, 1, f);
        if (j == h - 4)
            rect(x + u, y + j, w - 2 * u, 1, mix(face, INK, 151));
    }
}
void stud(int x, int y) {
    oval(x, y + 1, 3, 3, 0x401523);
    oval(x, y, 3, 3, 0xd99140);
    rect(x - 2, y - 2, 3, 2, 0xffefad);
}
void tint(int x, int y, int w, int h, Color c, int opacity) {
    int end = cpr_limit(x + w, 0, CPR_W), bottom = cpr_limit(y + h, 0, CPR_H);
    if (x < 0)
        x = 0;
    if (y < 0)
        y = 0;
    uint32_t v = rgb(c);
    v = (v | (v << 16)) & 0x07e0f81fu;
    for (int j = y; j < bottom; j++)
        for (int i = x; i < end; i++) {
            uint16_t *px = fb + j * pitch + i;
            uint32_t a = *px;
            a = (a | (a << 16)) & 0x07e0f81fu;
            uint32_t val = (a + (((v - a) * opacity) >> 5)) & 0x07e0f81fu;
            *px = (uint16_t)(val | val >> 16);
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
                    } else if (size == 2 && x >= 0 && x + 2 * width <= CPR_W && y >= 0 &&
                               y + 32 <= CPR_H) {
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
int label(int x, int y, const char *s, Color c) { return text(x, y, s, c, 1, 1); }
void center(int x, int y, const char *s, Color c) {
    label(x - text(0, 0, s, c, 1, 0) / 2, y, s, c);
}
void big(int x, int y, const char *s, Color c) {
    x -= text(0, 0, s, c, 1, 0);
    text(x + 2, y + 3, s, INK, 2, 1);
    text(x, y, s, c, 2, 1);
}
const char *decimal(char buf[12], int n) {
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
// ASCII combat captions. Dilate each row by one pixel before painting
// the face so adjacent strokes don't knock out each other's outlines.
void caption(int x, int y, const char *s, Color color, int scale, int alpha) {
    int width = 0;
    for (const char *p = s; *p; p++)
        width += 9 * scale;
    x -= width / 2;
    for (int pass = 0; pass < 2; pass++) {
        int border = 1 - pass;
        for (int i = 0; s[i]; i++) {
            const Glyph *g = &cpr_font[(unsigned char)s[i] - 32];
            for (int j = 0; j < 16; j++) {
                unsigned bits = g->rows[j];
                while (bits) {
                    int k = 0;
                    while (!(bits & (0x8000u >> k)))
                        k++;
                    int end = k;
                    while (bits & (0x8000u >> end))
                        bits &= ~(0x8000u >> end++);
                    int u = x + (9 * i + k) * scale - border, v = y + j * scale - border;
                    int w = (end - k) * scale + 2 * border, h = scale + 2 * border;
                    Color c = pass ? color : 0x220f25;
                    if (alpha >= 32)
                        rect(u, v, w, h, c);
                    else
                        tint(u, v, w, h, c, alpha);
                }
            }
        }
    }
}
void cpr_surface(uint16_t *pixels, int stride) {
    fb = pixels;
    pitch = stride;
}
void cpr_capture_terrain(uint16_t *out, const uint16_t *in, int stride) {
    for (int y = 0; y < VIEW_H; ++y)
        copy_pixels(out + y * CPR_SCENE_PITCH, in + y * stride, VIEW_W);
}

#ifdef CPR_BOARD_G32S107
unsigned cpr_hud = HUD_ALL, cpr_paint = HUD_ALL;
static const uint16_t *retained;
CprTiles cpr_tiles;
static CprTiles meshes, overlays;

static inline uint64_t columns(int left, int right) {
    return ((1ULL << ((right + 15) >> 4)) - 1) & (~0ULL << (left >> 4));
}

static void mark(CprTiles *tiles, int x, int y, int w, int h) {
    int r = x + w, b = y + h;
    if (r <= 0 || b <= 0 || x >= CPR_W || y >= CPR_H)
        return;
    uint64_t mask = columns(x > 0 ? x : 0, r < CPR_W ? r : CPR_W);
    for (int j = (y > 0 ? y : 0) >> 4; j < CPR_BANDS && j * 16 < b; ++j)
        tiles->row[j] |= mask;
}

void cpr_mesh_bounds(int x, int y, int w, int h) { mark(&meshes, x, y, w, h); }
void cpr_overlay(int x, int y, int w, int h) { mark(&overlays, x, y, w, h); }

/* The same coverage serves two purposes. Before drawing, erase a changed
 * widget (including its previous silhouette). After drawing, repaint any
 * unchanged widget that a restored tile or a new object touched. */
static void widget(int erase, unsigned bit, int x, int y, int r, int b) {
    if (erase) {
        if (cpr_hud & bit)
            mark(&cpr_tiles, x, y, r - x, b - y);
    } else {
        uint64_t mask = columns(x, r);
        for (int j = y >> 4; j * 16 < b; ++j)
            if (cpr_tiles.row[j] & mask) {
                cpr_paint |= bit;
                break;
            }
    }
}
static void widgets(int erase) {
    widget(erase, HUD_MAG, 3, 3, 275, 43);
    widget(erase, HUD_TOP, 552, 2, 852, 37);
    if (P.mode == ARCADE) {
        for (int i = 0; i < 4; ++i)
            widget(erase, HUD_CARD0 << i, 5, 53 + 57*i, 154, 103 + 57*i);
        widget(erase, HUD_FUNDS, 768, 43, 849, 97);
        widget(erase, HUD_BAG, 777, 398, 826, 450);
    } else {
        for (int i = 0; i < PARTY; ++i) {
            int y = PARTY_Y + i * CARD_H;
            widget(erase, HUD_CARD0 << i, 4, y, 133, y + CARD_H);
        }
        widget(erase, HUD_TICKET, 2, TICKET_Y + 6, 135, CPR_H);
        widget(erase, HUD_FUNDS, 646, 42, CPR_W, 73);
        widget(erase, HUD_STATUS, 606, 71, CPR_W, 140);
        widget(erase, HUD_STATUS, 718, 140, CPR_W, 298);
        widget(erase, HUD_BAG, 734, 414, 848, 476);
        widget(erase, HUD_REWARDS, 242, 392, 604, CPR_H);
        widget(erase, HUD_BOTTOM, 140, 427, 243, 479);
        widget(erase, HUD_BOTTOM, 606, 427, 712, 479);
    }
}

void cpr_widgets(void) {
    cpr_paint = cpr_hud;
    if (cpr_hud != HUD_ALL) {
        for (int i = 0; i < CPR_BANDS; ++i) {
            if (meshes.row[i] & ~columns(MACHINE_LEFT, MACHINE_RIGHT))
                cpr_hud |= HUD_SIDES;
            cpr_tiles.row[i] |= meshes.row[i] | overlays.row[i];
        }
        widgets(0);
    }
}

/* Only last frame's geometry dirtied Z. Everywhere else it still equals
 * the baked terrain, including tiles entered for the very first time. */
static void restore_band(uint16_t *out, const uint16_t *in, int stride, uint64_t bits) {
    while (bits) {
        int first = __builtin_ctzll(bits);
        int last = first + __builtin_ctzll(~(bits >> first));
        int x = first * 16, right = last * 16;
        int n = (right < VIEW_W ? right : VIEW_W) - x;
        for (int j = 0; j < 16; ++j)
            copy_pixels(out + j * stride + x, in + j * CPR_SCENE_PITCH + x, n);
        bits &= ~0ULL << last;
    }
}

void cpr_damage_begin(void) {
    meshes = overlays = (CprTiles){0};
}
#endif

void cpr_restore(uint16_t *out, const uint16_t *in, int stride, uint16_t *z, const uint16_t *saved_z) {
#ifdef CPR_BOARD_G32S107
    if (cpr_hud != HUD_ALL) {
        cpr_tiles = overlays;
        widgets(1);
        for (int j = 0; j < CPR_BANDS; ++j) {
            int y = j * CPR_TILE, i = y * CPR_SCENE_PITCH;
            if (meshes.row[j] & ~columns(MACHINE_LEFT, MACHINE_RIGHT))
                cpr_hud |= HUD_SIDES;
            cpr_tiles.row[j] |= meshes.row[j];
            restore_band(out + y * stride, in + i, stride, cpr_tiles.row[j]);
            restore_band(z + i, saved_z + i, CPR_SCENE_PITCH, meshes.row[j]);
        }
        cpr_damage_begin();
        return;
    }
    cpr_damage_begin();
#endif
    for (int y = 0; y < VIEW_H; ++y)
        copy_pixels(out + y * stride, in + y * CPR_SCENE_PITCH, VIEW_W);
    copy_pixels(z, saved_z, CPR_SCENE_PITCH * VIEW_H);
}
#ifdef CPR_BOARD_G32S107
/* Cache the displayed width of the three 33-pixel control bars. Timers
 * advance every tick, but their 31 interior pixels change much less often. */
static int control_pixels(int value, int total) {
    return 31 * cpr_limit(value, 0, total) / total;
}

/* Compare exact display inputs, keeping independently animated regions separate. */
static unsigned hud_changes(void) {
    static int old_mag[8 + MAG], old_cards[PARTY][9], old_status[14], old_funds[6];
    static int old_lamps[4][3], old_ticket[5];
    static int old_bag[6], old_top[6], old_bottom[6], old_rewards[4];
    int mag[8 + MAG] = {P.mode, P.stage, P.floor, cpr_boss(), P.mode == ARCADE ? M.bank : 0,
                        M.loaded, M.reload, 16 - 4 * P.talent[AUTO] - P.talent[NOZZLE]};
    for (int i = 0; i < M.loaded; ++i)
        mag[8+i] = M.ammo[i];
    unsigned dirty = 0;
    // Switching cabinets changes ownership of the entire bottom band.
    if ((old_mag[0] == ARCADE) != (P.mode == ARCADE))
        dirty = HUD_ALL;
    int ticket[5] = {M.issued, M.ticket, U.paper, P.mode, M.arcade_spins};
    if (P.mode == ARCADE) {
        int blink = (int)(G.frame / 6 % 5);
        for (int i = 0; i < 4; ++i) {
            int lamp[3] = {M.pools[i], (U.prize_time && i == M.lamp) || (i == 3 && U.shock),
                           M.pools[i] < 10000 && blink == i};
            if (__builtin_memcmp(lamp, old_lamps[i], sizeof lamp)) {
                __builtin_memcpy(old_lamps[i], lamp, sizeof lamp);
                dirty |= HUD_CARD0 << i;
            }
        }
    } else {
        int limit = cpr_limit_party();
        for (int i = 0; i < PARTY; ++i) {
            int id = P.team[i];
            int card[9] = {id, i < limit};
            if (id != HEROES) {
                Hero *h = &P.hero[id];
                card[1] = h->hp;
                card[2] = h->shield;
                card[3] = h->pay;
                card[4] = h->combo;
                card[5] = !!U.hit[id];
                card[6] = cpr_hp(id);
                card[7] = cpr_wage(id);
                card[8] = U.pulse[id];
            }
            if (__builtin_memcmp(old_cards[i], card, sizeof card)) {
                __builtin_memcpy(old_cards[i], card, sizeof card);
                dirty |= HUD_CARD0 << i;
            }
        }
    }
    int funds[6] = {P.mode, P.mode == ARCADE ? M.camera : P.gold, P.mode == ARCADE ? 0 : P.gems};
    int status[14] = {P.mode};
    if (P.mode == ARCADE) {
        status[1] = M.collection;
        for (int i = 0; i < 8; ++i)
            status[2+i] = M.lanes[i];
    } else {
        int battle[] = {cpr_boss(), B.hp[0], B.hp[1], B.hp[2], B.max, B.angry,
                        !!B.frost, !!B.poison, !!B.burn,
                        cpr_limit(B.charge, 0, 300) * (cpr_boss() >= 0 ? 147 : 66) / 300};
        __builtin_memcpy(status + 1, battle, sizeof battle);
    }
    int bag[6] = {P.mode, P.tickets, U.new_gear};
    int top[6] = {M.automatic, M.swing, M.fast, P.mode != ARCADE && cpr_hints(), U.new_gear};
    int quake = 540 - 90 * P.talent[QUAKE];
    int rail = U.rail_total ? U.rail_total : 480 + 120 * P.talent[RAIL];
    int bottom[6] = {M.multi, !!U.shake, !!D.rail, control_pixels(quake - M.quake, quake),
                     control_pixels(1200 - M.cooldown, 1200), control_pixels(D.rail, rail)};
    int rewards[4] = {P.mode};
    if (P.mode == ARCADE) {
        bag[1] = !!D.rail;
        bag[2] = bottom[4];
        bag[3] = bottom[5];
    } else {
        rewards[3] = (M.jp * 6 + 99) / 100;
        rewards[1] = M.spins + !!M.spinning;
        rewards[2] = M.spinning || U.flash_gate ? M.spin_index + 1 : 0;
    }
#define TRACK(key, flag) do {                                               \
    if (__builtin_memcmp(old_##key, key, sizeof key)) {                     \
        __builtin_memcpy(old_##key, key, sizeof key);                       \
        dirty |= flag;                                                     \
    }                                                                      \
} while (0)
    TRACK(mag, HUD_MAG);
    TRACK(ticket, HUD_TICKET);
    TRACK(funds, HUD_FUNDS);
    TRACK(status, HUD_STATUS);
    TRACK(bag, HUD_BAG);
    TRACK(top, HUD_TOP);
    if (P.mode != ARCADE)
        TRACK(bottom, HUD_BOTTOM);
    TRACK(rewards, HUD_REWARDS);
#undef TRACK
    return dirty;
}

unsigned cpr_render_cached(uint16_t *pixels) {
    unsigned changes = hud_changes();
    bool overlay = U.paused || U.tab;
    cpr_hud = retained == pixels && !overlay ? changes : HUD_ALL;
    bool moving = P.mode == ARCADE && M.view > 0 && M.view < 24;
    retained = overlay || moving ? NULL : pixels;
    cpr_scene(pixels, CPR_LAND_STRIDE);
    cpr_machine();
    cpr_controls();
    return cpr_hud;
}
#endif

void cpr_game_render(uint16_t *pixels, int stride) {
    if (!pixels || stride < CPR_W)
        return;
#ifdef CPR_BOARD_G32S107
    retained = NULL;
    cpr_paint = cpr_hud = HUD_ALL;
#endif
    cpr_scene(pixels, stride);
    cpr_machine();
    cpr_controls();
}
