#include "cpr_game.h"
#include <stdio.h>

static uint16_t pixels[CPR_W * CPR_H];
static void advance(int n) {
    while (n--)
        cpr_game_tick();
}
static void snap(const char *name) {
    cpr_game_render(pixels, CPR_W);
#ifdef _MSC_VER
    FILE *f = 0;
    fopen_s(&f, name, "wb");
#else
    FILE *f = fopen(name, "wb");
#endif
    if (f) {
        fwrite(pixels, sizeof pixels, 1, f);
        fclose(f);
    }
}
static void drawer(int id, const char *file) {
    cpr_game_key('0' + id);
    advance(12);
    snap(file);
}
int main(void) {
    cpr_game_init(2107);
    advance(47);
    cpr_pay(16, 135);
    advance(7);
    snap("01_adventure");
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 12; j++)
            cpr_add(&cpr.table, i == 1 ? GOLD : SILVER, 1, 100 + i * 80, 308, 24 + j * 6);
    advance(10);
    cpr_game_key('s');
    advance(3);
    snap("02_stack_avalanche");
    cpr_collect(STAR, 1, 140, 1);
    cpr_reward(JACKPOT);
    advance(22);
    snap("03_wheel_jp");
    cpr_game_init(718);
    for (int i = 0; i < 3; i++)
        cpr_study(ROSTER);
    for (int i = 0; i < 3; i++) {
        int id = 4 + i;
        cpr_recruit(id);
        cpr_swap(id, i + 3);
    }
    cpr_mode(CHALLENGE, 1);
    advance(124);
    cpr_pay(14, 85);
    advance(6);
    snap("05_challenge_boss");
    for (int i = 0; i < 7; i++)
        cpr_drop(2 + i % 4);
    cpr_best(4);
    cpr.ui.selected = 4;
    cpr.ui.item = 8;
    cpr.ui.banner = 0;
    drawer(1, "04_drawer_heroes");
    drawer(2, "07_gear");
    drawer(3, "08_talents");
    drawer(4, "09_town");
    drawer(5, "10_modes");
    cpr_mode(ARCADE, 0);
    cpr_game_key('a');
    advance(95);
    snap("06_pure_pusher");
    return 0;
}
