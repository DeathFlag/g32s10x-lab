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
static void formation(int mode, int index, int group) {
    cpr_game_init(718 + index);
    cpr.p.cleared = 25;
    cpr.p.gold = 24050;
    cpr.p.tickets = 120;
    cpr.p.gems = 88;
    for (int i = 0; i < 3; i++)
        cpr_study(ROSTER);
    for (int i = 0; i < HEROES; i++)
        cpr_recruit(i);
    for (int i = 0; i < PARTY; i++)
        cpr_swap(group * PARTY + i, i);
    advance(38);
    cpr_mode(mode, index);
    if (mode == ADVENTURE) {
        cpr.b.wave = 2;
        cpr_encounter();
    }
    cpr_game_key('w');
    cpr.ui.banner = 0;
}
int main(void) {
    cpr_game_init(2107);
    advance(38);
    snap("01_adventure");
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 12; j++)
            cpr_add(&cpr.table, i == 1 ? GOLD : SILVER, 1, 100 + i * 80, 308, 24 + j * 6);
    advance(10);
    cpr_game_key('s');
    advance(10);
    snap("02_stack_avalanche");
    cpr_collect(STAR, 1, 140, 1);
    cpr_reward(JACKPOT);
    advance(22);
    snap("03_wheel_jp");

    formation(CHALLENGE, 1, 0);
    advance(130);
    snap("05_challenge_boss");
    for (int i = 0; i < 7; i++)
        cpr_drop(2 + i % 4);
    cpr_best(4);
    cpr.ui.selected = 4;
    cpr.ui.item = 8;
    cpr.ui.banner = 0;
    cpr_pay(22, 85);
    advance(11);
    drawer(1, "04_drawer_heroes");
    drawer(2, "07_gear");
    drawer(3, "08_talents");
    drawer(4, "09_town");
    drawer(5, "10_modes");
    cpr_mode(ARCADE, 0);
    cpr_game_key('a');
    advance(95);
    snap("06_pure_pusher");

    const char *chapters[] = {"11_floating_forest", "12_lava_cavern", "13_aurora", "14_blood_moon",
                              "15_star_throne"};
    for (int i = 0; i < 5; i++) {
        formation(ADVENTURE, 4 + i * 5, i % 2);
        snap(chapters[i]);
    }
    formation(CHALLENGE, 0, 1);
    snap("16_stone_troll");
    formation(CHALLENGE, 2, 0);
    snap("17_gold_dragon");
    formation(CHALLENGE, 3, 1);
    snap("18_void_hydra");
    formation(TOWER, 0, 1);
    snap("19_spiral_tower");
    // A real collection at the edge followed by the payroll flight and strike.
    formation(ADVENTURE, 19, 1);
    cpr.table.count = 0;
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 11; j++)
            cpr_add(&cpr.table, (i + j) % 10, 1, 22 + 31 * j, 215 + 31 * i, 0);
    cpr_add(&cpr.table, GOLD, 1, 314, 359, 0);
    cpr.table.coins[cpr.table.count - 1].vy = 4;
    for (int i = 6; i < 12; i++)
        cpr.p.hero[i].pay = cpr_wage(i) - 1;
    advance(15);
    snap("20_payroll");
    formation(ADVENTURE, 9, 0);
    cpr.table.count = 0;
    for (int i = 0; i < 10; i++)
        cpr_add(&cpr.table, i, 1, 40 + 70 * (i % 5), 200 + 80 * (i / 5), 0);
    snap("21_treasure");
    formation(CHALLENGE, 3, 1);
    for (int i = 6; i < 12; i++)
        cpr.p.hero[i].combo = 3;
    cpr_pay(20, 215);
    advance(1);
    snap("23_hit_flash");
    advance(8);
    snap("22_ultimates");
    return 0;
}
