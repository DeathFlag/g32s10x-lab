#include "cpr_draw.h"
#include "cpr_font.h"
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
void rect(int x, int y, int w, int h, Color c) {
    int end = cpr_limit(x + w, 0, CPR_W), bottom = cpr_limit(y + h, 0, CPR_H);
    if (x < 0)
        x = 0;
    if (y < 0)
        y = 0;
    uint16_t color = rgb(c);
    for (; y < bottom; y++) {
        uint16_t *row = fb + y * pitch;
        for (int i = x; i < end; i++)
            row[i] = color;
    }
}
void shade(int y, int h) {
    for (int j = y; j < y + h; j++)
        for (int i = 0; i < 480; i++) {
            uint16_t *p = fb + j * pitch + i;
            *p = ((*p >> 3) & 0x18e3) + rgb(0x0b1024);
        }
}
void grad(int x, int y, int w, int h, Color a, Color b) {
    for (int i = 0; i < h; i++)
        rect(x, y + i, w, 1, mix(a, b, i * 256 / h));
}
void line(int x, int y, int u, int v, int w, Color c) {
    int dx = u - x, dy = v - y, n = dx < 0 ? -dx : dx, m = dy < 0 ? -dy : dy;
    if (m > n)
        n = m;
    if (!n)
        n = 1;
    for (int i = 0; i <= n; i++)
        rect(x + i * dx / n - w / 2, y + i * dy / n - w / 2, w, w, c);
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
                    for (int j = 0; j < 16; j++) {
                        unsigned bits = glyph->rows[j];
                        for (int k = 0; k < 16; k++)
                            if (bits & (0x8000 >> k))
                                rect(x + k * size, y + j * size, size, size, c);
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
void center(int x, int y, const char *s, Color c) { label(x - text(0, 0, s, c, 1, 0) / 2, y, s, c); }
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
    cpr_controls();
}
