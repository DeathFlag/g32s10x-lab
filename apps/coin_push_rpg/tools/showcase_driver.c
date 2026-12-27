#include "cpr_scene.h"
#include <assert.h>
#include <stdio.h>

#ifdef CPR_BOARD_G32S107
_Alignas(64) static uint16_t pixels[CPR_LAND_STRIDE * CPR_H];
#else
static uint16_t pixels[CPR_W * CPR_H];
#endif
static void advance(int n) {
    while (n--)
        cpr_game_tick();
}
static void snap(const char *name) {
#ifdef CPR_BOARD_G32S107
    cpr_render_cached(pixels);
#else
    cpr_game_render(pixels, CPR_W);
#endif
#ifdef _MSC_VER
    FILE *f = 0;
    fopen_s(&f, name, "wb");
#else
    FILE *f = fopen(name, "wb");
#endif
    assert(f && !cpr_errors);
    printf("%s: %d live tris, %d bake tris, %d instances, %d coins\n", name, cpr_triangles,
           cpr_die_triangles, cpr_instances, D.count);
    if (f) {
        for (int y = 0; y < CPR_H; ++y)
            fwrite(pixels + y * CPR_SCENE_PITCH, sizeof(uint16_t), CPR_W, f);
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
#ifdef CPR_BOARD_G32S107
    cpr_prepare_scenes(pixels);
    assert(cpr_bakes == 1 && !cpr_errors);
#endif
    formation(ADVENTURE, 11, 0);
    cpr.m.swing = 0;
    cpr.m.aim = 25;
    advance(10);
    cpr_shoot();
    advance(5);
    cpr_pay(6, 137);
    advance(4);
    assert(U.clang && U.cz > 340 && D.coins[D.count-1].vx < 0);
    snap("01_adventure");
    formation(ARCADE, 0, 0);
    for (int i = 0; i < 3; i++)
        M.slots[i] = 4;
    M.spinning = 1;
    advance(34);
    snap("02_stack_avalanche");
    advance(36);
    cpr_reward(JACKPOT);
    advance(103);
    assert(M.award == PAY_ALL && M.payout_queue);
    int sides = 0;
    for (int i = 0; i < D.count; ++i)
        if (D.coins[i].bonus && D.coins[i].state == STATE_FALLING && D.coins[i].vz > 0)
            sides |= D.coins[i].vx < 0 ? 1 : 2;
    assert(sides == 3);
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
    formation(ARCADE, 0, 0);
    cpr_game_key('a');
    advance(104);
    assert(D.baffle_deg > 40 && D.blade_hits == 1 && D.coins[D.count-1].vx > 0);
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
    cpr_pay(8, 137);
    advance(12);
    snap("17_gold_dragon");
    formation(CHALLENGE, 3, 1);
    snap("18_void_hydra");
    formation(TOWER, 0, 1);
    snap("19_spiral_tower");
    formation(ADVENTURE, 7, 0);
    M.wheel = M.wheels = 0;
    M.swing = 0;
    M.aim = 180;
    advance(10);
    cpr_shoot();
    D.gate_phase = 160;
    for (int i = 0; i < 165 && !M.spinning; i++)
        advance(1);
    assert(M.spinning);
    M.ticket = 9;
    cpr_add(&D, GOLD, 1, 312, 359, 0);
    D.coins[D.count - 1].vy = 4;
    advance(4);
    assert(U.paper && M.spinning);
    snap("20_payroll");
    formation(ADVENTURE, 9, 0);
    for (int i = 0; i < KINDS; i++)
        cpr_add(&D, i, 1, 30 + 30 * i, 290, 46);
    snap("21_treasure");
    formation(CHALLENGE, 3, 1);
    for (int i = 6; i < 12; i++)
        P.hero[i].combo = 3;
    cpr_pay(10, 215);
    advance(1);
    snap("23_hit_flash");
    advance(13);
    snap("22_ultimates");
    formation(ARCADE, 0, 0);
    for (int i = 0; i < 3; i++)
        M.slots[i] = 6;
    M.spinning = 1;
    advance(2);
    assert(M.lines);
    snap("24_bingo");
    formation(ADVENTURE, 1, 0);
    cpr_reward(GUARD);
    M.spinning = 1;
    M.spin_index = 2;
    advance(5);
    snap("25_barrier");
    formation(ARCADE, 0, 0);
    M.round = 2;
    M.arcade_spins = 1;
    advance(40);
    snap("26_chase");
    formation(ARCADE, 0, 0);
    M.round = 4;
    M.arcade_spins = 1;
    advance(70);
    snap("27_multiplier");
    formation(ARCADE, 0, 0);
    cpr_reward(JACKPOT);
    advance(130);
    cpr_game_key('v');
    advance(24);
    assert(M.view == 24);
    snap("28_close");
    for (int t = 0; t < 300 && !D.fallen; ++t)
        advance(1);
    assert(D.fallen);
    advance(2);
    int index = 0;
    while (index < D.count &&
           (D.coins[index].state != STATE_DROPPING || D.coins[index].chute != FRONT))
        ++index;
    assert(index < D.count);
    Coin *falling = &D.coins[index];
    Screen overhang = screen_at(vec(falling->x, falling->y, falling->z));
    assert(overhang.y > screen_at(vec(180, CPR_EDGE, 0)).y && overhang.y < CPR_H);
    int angle = falling->tilt;
    snap("29_overhang");
    advance(3);
    Screen drop = screen_at(vec(falling->x, falling->y, falling->z));
    assert(falling->state == STATE_DROPPING && falling->tilt > angle);
    assert(drop.y > overhang.y && drop.y < CPR_H);
    snap("30_abyss");
    return 0;
}
