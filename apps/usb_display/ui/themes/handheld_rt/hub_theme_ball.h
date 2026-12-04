#ifndef HUB_THEME_BALL_H
#define HUB_THEME_BALL_H
#include <stdint.h>
static inline uint32_t hub_theme_ball_color(int x, int y, int r)
{
    int d2 = x * x + y * y;
    int r2 = r * r;
    if (d2 > (r - 2) * (r - 2)) {
        return 0x62C4E8U;
    }
    int hx = x + r / 3;
    int hy = y + r / 3;
    if (hx * hx + hy * hy < (r * r) / 10) {
        return 0xF8FCFFU;
    }
    int shade = 48 + (255 - 48) * (r2 - d2) / (r2 + 1);
    uint32_t cr = (uint32_t)(shade * 55 / 255);
    uint32_t cg = (uint32_t)(shade * 110 / 255);
    uint32_t cb = (uint32_t)(shade * 165 / 255);
    return (cr << 16) | (cg << 8) | cb;
}
#endif
