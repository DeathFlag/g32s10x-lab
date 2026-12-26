#include "cpr_game.h"
#include <string.h>

void *memset(void *dst, int byte, size_t len) {
    unsigned char *p = dst;
    while (len--)
        *p++ = (unsigned char)byte;
    return dst;
}
void *memcpy(void *dst, const void *src, size_t len) {
    unsigned char *out = dst;
    const unsigned char *in = src;
    while (len--)
        *out++ = *in++;
    return dst;
}
static uint16_t screen[CPR_H * CPR_W];
static uint8_t storage[4096];
uint16_t *paint(void) {
    cpr_game_render(screen, CPR_W);
    return screen;
}
uint8_t *data_ptr(void) { return storage; }
int encode(void) { return (int)cpr_game_save_encode(storage, sizeof storage); }
int decode(int n) { return cpr_game_save_decode(storage, (size_t)n); }
int sounds(void) {
    int events = cpr.ui.sound;
    cpr.ui.sound = 0;
    return cpr.m.muted ? 0 : events;
}
int state(int key) {
    switch (key) {
    case 0:
        return (int)cpr.frame;
    case 1:
        return cpr.p.mode;
    case 2:
        return cpr.ui.tab;
    case 3:
        return cpr.m.aim;
    case 4:
        return cpr.p.gold;
    case 5:
        return cpr.m.automatic;
    case 6:
        return cpr.table.rail;
    case 7:
        return cpr.m.quake;
    case 8:
        return cpr.m.jp;
    case 9:
        return cpr.table.count;
    case 10:
        return cpr.p.stage;
    case 11:
        return cpr.p.cleared;
    case 12:
        return cpr.m.flood;
    case 13:
        return cpr.m.swing;
    case 14:
        return cpr.m.fast;
    case 15:
        return cpr.m.loaded;
    case 16:
        return CPR_W;
    case 17:
        return CPR_H;
    case 18:
        return cpr.m.camera;
    case 19:
        return cpr.m.view;
    case 20:
        return cpr.m.bank;
    default:
        return -1;
    }
}
