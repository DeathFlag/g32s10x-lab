#include "check.h"
#include "cpr_draw.h"
#include <time.h>
#include <string.h>
static void advance(int n) {
    while (n--)
        cpr_game_tick();
}
static void tap(int x, int y) {
    cpr_game_touch(DOWN, x, y);
    cpr_game_touch(UP, x, y);
}
static void funded(void) {
    cpr_game_init(7437);
    P.gold = 1000000;
    P.tickets = P.dust = P.gems = 5000;
}
static void party(void) {
    funded();
    CHECK(cpr_limit_party() == 3);
    CHECK(!cpr_swap(7, 0));
    CHECK(!cpr_swap(1, 6));
    CHECK(!cpr_recruit(12));
    CHECK(!cpr_origin(-1));
    CHECK(!cpr_recruit(-1));
    for (int i = 0; i < HEROES; i++) {
        int prev = P.hero[i].star, gold = P.gold, ticket = P.tickets;
        CHECK(cpr_recruit(i));
        CHECK(P.hero[i].star == prev + 1);
        CHECK(P.gold == gold - 100 * (1 + prev));
        CHECK(P.tickets == ticket - 1 - rarity[i]);
        int trait = P.hero[i].trait;
        CHECK(cpr_origin(i));
        CHECK(P.hero[i].trait != trait);
        CHECK(P.hero[i].hp == cpr_hp(i));
    }
    for (int i = 0; i < 3; i++)
        CHECK(cpr_study(ROSTER));
    CHECK(!cpr_study(ROSTER));
    CHECK(cpr_limit_party() == 6);
    for (int i = 0; i < 6; i++)
        CHECK(cpr_swap(6 + i, i));
    for (int i = 0; i < 6; i++)
        CHECK(cpr_in_team(6 + i) == i);
    CHECK(cpr_swap(11, 0));
    CHECK(P.team[5] == 6);
    CHECK(P.team[0] == 11);
    CHECK(cpr_swap(0, 4));
    CHECK(cpr_in_team(10) < 0);
    for (int i = 0; i < 3; i++)
        CHECK(cpr_recruit(0));
    CHECK(!cpr_recruit(0));
    CHECK(P.hero[0].star == 5);
    P.gold = 0;
    CHECK(!cpr_recruit(4));
    CHECK(!cpr_build(2));
    CHECK(!cpr_study(AUTO));
    P.gems = 0;
    CHECK(!cpr_origin(2));
}
static void payroll(void) {
    cpr_game_init(6);
    D = (Pusher){0};
    M.jp = 0;
    for (int i = 0; i < 3; i++)
        P.hero[P.team[i]].pay = cpr_wage(P.team[i]) - 1;
    cpr_add(&D, COPPER, 1, 180, 359, 0);
    D.coins[0].vy = 4;
    int hp = B.hp[0];
    advance(1);
    CHECK(P.gold == 1507); // one copper plus the priest background steal
    CHECK(B.hp[0] < hp);
    CHECK(P.hero[0].combo == 1);
    CHECK(P.hero[2].combo == 1);
    CHECK(P.hero[3].combo == 1);
    CHECK(P.hero[0].shield > 0);
    CHECK(B.burn > 0);
    CHECK(B.hp[2] < hp);
    CHECK(!M.spinning && M.ticket == 1);
    for (int id = 0; id < HEROES; id++) {
        funded();
        cpr_recruit(id);
        for (int i = 0; i < PARTY; i++)
            P.team[i] = HEROES;
        P.team[0] = id;
        cpr_mode(CHALLENGE, 2);
        Hero *h = P.hero + id;
        h->trait = 1;
        h->combo = 3;
        int before = B.hp[0], coins = D.count;
        if (id == 7)
            before = B.hp[0] = 1000;
        if (id == 2)
            h->hp -= 20;
        if (id == 11) {
            h->trait = 3;
            for (int i = 0; i < 4; i++)
                P.bag[i] = (Gear){i, 5, 10, 12, {CRIT + 1, CRIT + 1, CRIT + 1}};
        }
        cpr_pay(cpr_wage(id), 180);
        CHECK(B.hp[0] < before);
        CHECK(h->combo == 0);
        CHECK(U.fx[1].ultimate);
        if (id == 0)
            CHECK(h->shield >= 26);
        if (id == 1)
            CHECK(U.fx[1].amount >= 100);
        if (id == 2) {
            CHECK(h->hp == cpr_hp(id));
            CHECK(h->shield > 0);
        }
        if (id == 3)
            CHECK(B.burn == 240);
        if (id == 4)
            CHECK(B.poison >= 4);
        if (id == 5)
            CHECK(P.gold > 1000000 - 100);
        if (id == 6)
            CHECK(cpr_wage(id) < cpr_wage(3));
        if (id == 7)
            CHECK(U.fx[1].critical);
        if (id == 8) {
            CHECK(D.count == coins + 1);
            CHECK(D.coins[coins].kind == GIANT);
        }
        if (id == 9)
            CHECK(B.frost > 0);
        if (id == 10)
            CHECK(h->shield > 0);
        if (id == 11) {
            CHECK(U.fx[1].critical);
            CHECK(h->pay > 0);
        }
    }
}
static void workshop(void) {
    funded();
    memset(P.bag, 0, sizeof P.bag);
    for (int i = 0; i < 5; i++) {
        int k = cpr_drop(i + 1);
        CHECK(k == i);
        Gear *g = P.bag + i;
        CHECK(g->grade == i + 1);
        for (int j = 0; j < 3; j++)
            CHECK((g->affix[j] != 0) == (j < 1 + g->grade / 2));
    }
    CHECK(!cpr_equip(1, 0));
    CHECK(!cpr_equip(2, 12));
    CHECK(!cpr_forge(0, 2));
    CHECK(!cpr_forge(4, 2));
    CHECK(cpr_drop(1) == 5);
    CHECK(cpr_drop(1) == 6);
    CHECK(cpr_equip(0, 5));
    CHECK(!cpr_forge(0, 2)); // cannot consume worn gear
    CHECK(cpr_equip(0, 5));
    CHECK(cpr_forge(0, 2));
    CHECK(P.bag[0].grade == 2);
    CHECK(!P.bag[5].grade && !P.bag[6].grade);
    int a = P.bag[0].affix[0];
    CHECK(cpr_forge(0, 1));
    CHECK(P.bag[0].affix[0] != a);
    CHECK(P.gems == 4998);
    CHECK(cpr_forge(0, 0));
    CHECK(P.bag[0].level == 1);
    CHECK(P.dust == 4995);
    for (int i = 0; i < 4; i++)
        P.bag[i].slot = i;
    P.bag[4].slot = 0;
    CHECK(cpr_best(0));
    CHECK(P.bag[4].owner == 1);
    CHECK(!P.bag[0].owner);
    for (int i = 1; i < 4; i++)
        CHECK(P.bag[i].owner == 1);
    CHECK(cpr_stat(0, ATK) >= 10);
    CHECK(cpr_stat(0, BARRIER) > 0);
    CHECK(cpr_stat(0, CRIT) > 0);
    CHECK(cpr_stat(0, VALUE) > 0);
    CHECK(!cpr_forge(4, 3));
    CHECK(cpr_forge(0, 3));
    CHECK(!P.bag[0].grade);
    P.recycle = 2;
    a = P.dust;
    CHECK(cpr_drop(2) == -1);
    CHECK(P.dust == a + 8);
    CHECK(cpr_drop(3) == 0);
    for (int i = 0; i < 100; i++)
        cpr_drop(3);
    CHECK(P.bag[4].owner == 1 && P.bag[4].grade == 5);
    CHECK(cpr_drop(5) >= 0);
    for (int stat = 0; stat < AFFIXES; stat++) {
        int old = cpr_stat(0, stat);
        P.bag[4].affix[0] = stat + 1;
        CHECK(cpr_stat(0, stat) >= old);
    }
}
static void upgrades(void) {
    funded();
    int wage = cpr_wage(3), hp = cpr_hp(0);
    for (int i = 0; i < NODES; i++) {
        for (int j = 0; j < (i == AUTO ? 1 : 3); j++)
            CHECK(cpr_study(i));
        CHECK(!cpr_study(i));
    }
    CHECK(cpr_limit_party() == 6);
    CHECK(cpr_wage(3) < wage);
    CHECK(cpr_hp(0) > hp);
    hp = cpr_hp(0);
    for (int i = 0; i < BUILDINGS; i++) {
        for (int j = 0; j < 10; j++)
            CHECK(cpr_build(i));
        CHECK(!cpr_build(i));
    }
    CHECK(cpr_hp(0) > hp);
    cpr_game_key('w');
    CHECK(D.rail == 840);
    cpr_game_key('s');
    CHECK(M.quake == 270);
    int before = P.gold;
    cpr_collect(GOLD, 1, 160, 0);
    CHECK(P.gold >= before + 57);
    CHECK(cpr_study(-1) == 0);
    CHECK(!cpr_build(6));
}
static void lottery(void) {
    cpr_game_init(922);
    cpr_mode(ARCADE, 0);
    D = (Pusher){0};
    M.jp = 0;
    int coin = P.gold;
    cpr_collect(COPPER, 1, 10, 0);
    CHECK(P.gold == coin + 1);
    cpr_collect(SILVER, 1, 10, 0);
    CHECK(P.gold == coin + 6);
    cpr_collect(GOLD, 1, 10, 0);
    CHECK(P.gold == coin + 31);
    cpr_collect(GIANT, 1, 10, 0);
    CHECK(P.gold == coin + 131);
    int gems = P.gems, tickets = P.tickets;
    cpr_collect(RUBY, 1, 10, 0);
    CHECK(P.gems == gems + 1);
    cpr_collect(TICKET, 1, 10, 0);
    CHECK(P.tickets == tickets + 1);
    cpr_collect(CHEST, 1, 10, 0);
    CHECK(P.bag[5].grade > 0);
    cpr_collect(ORB, 1, 10, 0);
    CHECK(M.rage || D.rail);
    cpr_collect(PRISM, 1, 10, 0);
    CHECK(P.dust == 43);
    cpr_collect(STAR, 1, 10, 1);
    CHECK(M.wheel > 0);
    CHECK(M.spins == 1);
    M.prize = GEMS;
    advance(140);
    CHECK(P.gems >= gems + 9);
    for (int i = 0; i < 5; i++) {
        cpr_game_init(82);
        D = (Pusher){0};
        M.spinning = 1;
        M.spin_index = i;
        advance(1);
        CHECK(U.sound & S_PRIZE);
        if (i == 0)
            CHECK(!cpr_enemy_count() && U.lightning);
        if (i == 1)
            CHECK(D.rail == 480 && P.hero[0].shield);
        if (i == 2)
            CHECK(M.rain == 14);
        if (i == 3)
            CHECK(M.rage == 480);
        if (i == 4)
            CHECK(M.chests == 5 && D.coins[0].kind == GIANT);
    }
    cpr_game_init(1);
    D = (Pusher){0};
    cpr_mode(ARCADE, 0);
    coin = P.gold;
    M.spinning = 1;
    for (int i = 0; i < 9; i++)
        M.slots[i] = 4;
    advance(1);
    CHECK(M.lines == 255 && M.wheel && U.shock && M.flood);
    CHECK(P.gold >= coin + 3000 && (U.sound & S_JP1));
    advance(62);
    CHECK((U.sound & S_JP2) && (U.sound & S_JP3));
    CHECK(D.count > 50 && M.rain);
    cpr_game_init(1);
    tickets = P.tickets;
    for (int i = 0; i < 10; i++)
        cpr_collect(COPPER, 1, 125, 0);
    CHECK(U.paper && !M.ticket && M.issued == 1 && P.tickets == tickets + 1);
    cpr_game_init(2);
    M.jp = 60;
    cpr_collect(INGOT, 1, 0, 0);
    CHECK(M.jp == 0);
    CHECK(U.shock == 90);
    CHECK(D.rail >= 480);
    CHECK(!cpr_enemy_count());
    int total = M.flood;
    advance(2);
    CHECK(M.flood == total - 1);
    int found = 0;
    for (int i = 0; i < D.count; i++)
        found += D.coins[i].bonus;
    CHECK(found == 1);
    cpr_mode(CHALLENGE, 1);
    int health = B.hp[0];
    cpr_reward(JACKPOT);
    CHECK(B.hp[0] > 0 && B.hp[0] < health);
    D.count = 0;
    cpr_add(&D, GOLD, 1, 22, 359, 0);
    D.coins[0].bonus = 1;
    D.coins[0].vy = 4;
    M.jp = 0;
    advance(1);
    CHECK(M.jp == 0);
}
static void modes(void) {
    funded();
    for (int stage = 0; stage < 25; stage++) {
        CHECK(P.stage == stage);
        for (int w = 0; w < 3; w++) {
            CHECK(B.wave == w);
            CHECK(cpr_boss() == (w == 2 && stage % 5 == 4 ? stage / 5 : -1));
            int limit = 1000;
            while (cpr_enemy_count() && limit--)
                cpr_pay(40, 135);
            CHECK(!cpr_enemy_count());
            cpr_battle();
            CHECK(B.rest == 55);
            while (B.rest)
                cpr_battle();
        }
        CHECK(P.cleared == stage + 1);
    }
    CHECK(P.stage == 24);
    for (int i = 0; i < 4; i++) {
        cpr_mode(CHALLENGE, i);
        CHECK(cpr_boss() == i + 5);
        CHECK(cpr_enemy_count() == 1);
        if (i == 0) {
            for (int h = 0; h < HEROES; h++) {
                P.hero[h].pay = 0;
                P.hero[h].combo = 0;
            }
            int old = B.hp[0];
            cpr_pay(cpr_wage(0), 0);
            CHECK(old - B.hp[0] < 20);
        }
        if (i == 1) {
            B.hp[0] = B.max / 3;
            B.frost = 10;
            cpr_battle();
            CHECK(!B.angry);
            B.frost = 0;
            cpr_battle();
            CHECK(B.angry);
        }
        if (i == 2) {
            B.charge = 299;
            B.hp[0] -= 500;
            int old = P.gold;
            cpr_battle();
            CHECK(P.gold == old - 250);
            CHECK(B.hp[0] == B.max - 250);
        }
        if (i == 3) {
            B.charge = 299;
            B.hp[0] = 100;
            cpr_battle();
            CHECK(B.hp[0] > 100);
            B.charge = 299;
            B.hp[0] = 100;
            B.poison = 1;
            cpr_battle();
            CHECK(B.hp[0] <= 100);
        }
        for (int j = 0; j < 2000 && cpr_enemy_count(); j++)
            cpr_pay(45, 20);
        cpr_battle();
        CHECK(P.trophies & (1 << i));
    }
    CHECK(P.trophies == 15);
    cpr_mode(TOWER, 0);
    int tickets = P.tickets;
    for (int i = 1; i <= 12; i++) {
        CHECK(P.floor == i);
        for (int n = 0; n < 600 && cpr_enemy_count(); n++)
            cpr_pay(50, 180);
        cpr_battle();
        CHECK(P.best == i);
        while (B.rest)
            cpr_battle();
    }
    CHECK(P.tickets == tickets + 24);
    CHECK(P.floor == 13);
    int health = P.hero[0].hp;
    cpr_mode(ARCADE, 0);
    CHECK(cpr_enemy_count() == 0);
    P.gold = 0;
    CHECK(cpr_shoot());
    CHECK(P.gold == 0);
    cpr_game_key('a');
    CHECK(M.automatic);
    cpr_pay(100, 180);
    advance(240);
    CHECK(P.hero[0].hp == health);
    CHECK(!B.charge);
    CHECK(!B.rest);
    cpr_mode(ADVENTURE, 24);
    CHECK(P.stage == 24);
    CHECK(!M.automatic);
    for (int i = 0; i < 40; i++) {
        cpr_game_key('m');
        advance(2);
        CHECK(P.mode == (i + 1) % 4);
    }
    CHECK(P.best == 12);
    cpr_mode(CHALLENGE, 3);
    for (int j = 0; j < 3; j++)
        P.hero[P.team[j]].hp = 1;
    B.charge = 299;
    cpr_battle();
    CHECK(B.rest == 100);
    while (B.rest)
        cpr_battle();
    CHECK(P.hero[0].hp == cpr_hp(0));
}
static uint16_t fb[CPR_H][CPR_W + 2];
static void controls(void) {
    cpr_game_init(24);
    int first = M.ammo[0], next = M.ammo[1];
    cpr_game_key('b');
    cpr_game_touch(DOWN, 300, 140);
    CHECK(!M.swing && M.aim < 40 && M.loaded == 12 && M.ammo[0] == next);
    CHECK(D.count == 136 && D.coins[135].kind == first && D.coins[135].state == STATE_FALLING);
    cpr_game_touch(MOVE, 560, 270);
    CHECK(M.aim > 320);
    advance(18);
    CHECK(U.held && (U.sound & S_DROP));
    cpr_game_touch(UP, 560, 270);
    CHECK(!U.held);
    tap(220, 455);
    CHECK(M.multi == 1);
    int before = P.gold;
    tap(154, 451);
    CHECK(P.gold == before - 3);
    tap(170, 20);
    CHECK(M.automatic);
    tap(265, 20);
    CHECK(M.swing);
    tap(354, 20);
    CHECK(M.fast);
    unsigned f = G.frame;
    advance(2);
    CHECK(G.frame == f + 4);
    cpr_game_key('f');
    tap(630, 450);
    tap(690, 453);
    CHECK(M.quake && M.cooldown);
    tap(783, 369);
    CHECK(M.muted);
    tap(704, 20);
    f = G.frame;
    advance(20);
    CHECK(G.frame == f);
    tap(704, 20);
    advance(1);
    CHECK(G.frame == f + 1);
    for (int i = 0; i < 5; i++) {
        tap(412 + 58 * i, 20);
        int phase = D.phase, charge = B.charge;
        advance(10);
        CHECK(U.tab == i + 1 && D.phase != phase && B.charge != charge);
        cpr_game_render(&fb[0][0], CPR_W + 2);
        CHECK(fb[0][0] && fb[CPR_H - 1][CPR_W - 1]);
        for (int y = 0; y < CPR_H; y++)
            CHECK(!fb[y][CPR_W] && !fb[y][CPR_W + 1]);
    }
    tap(620, 260);
    CHECK(U.target == 3);
    tap(550, 120);
    CHECK(P.mode == CHALLENGE && P.challenge == 3);
    tap(410, 16);
    tap(283, 131);
    CHECK(U.selected == 1);
    tap(229, 310);
    CHECK(P.hero[1].star);
    tap(184, 370);
    CHECK(P.team[0] == 1);
    tap(470, 20);
    tap(317, 372);
    CHECK(U.page == 1);
    tap(480, 372);
    CHECK(P.recycle == 1);
    tap(524, 15);
    tap(247, 179);
    CHECK(P.talent[AUTO]);
    tap(585, 18);
    tap(247, 169);
    CHECK(P.town[0]);
    tap(688, 80);
    CHECK(!U.tab);
    int tickets = P.tickets;
    tap(760, 420);
    CHECK(P.tickets == tickets - 1);
    tap(821, 420);
    CHECK(U.tab == 2);
    cpr_game_init(121);
    D = (Pusher){.gate_phase = 310};
    M.swing = 0;
    cpr_game_key(' ');
    advance(27);
    CHECK(U.flash_gate && M.spinning && !D.fallen && M.ticket == 0);
    for (int i = 0; i < MAG; i++)
        cpr_shoot();
    CHECK(!M.loaded && !cpr_shoot());
    advance(17);
    CHECK(M.loaded && cpr_shoot());
}
static void save(void) {
    static uint8_t a[4096], b[4096];
    funded();
    cpr_study(AUTO);
    cpr_study(ROSTER);
    cpr_build(1);
    cpr_game_key('a');
    cpr_mode(TOWER, 0);
    cpr_reward(WHEEL);
    cpr_reward(JACKPOT);
    advance(41);
    cpr_best(0);
    while (D.count < CPR_MAX)
        cpr_add(&D, STAR, 10, 130, 210, 65);
    size_t len = cpr_game_save_encode(a, sizeof a);
    printf("save: %zu bytes, %d active discs\n", len, D.count);
    CHECK(len == 3228 && len < 4096 && a[4] == 2 && !a[5]);
    memcpy(b, a, len);
    b[4] = 1;
    Game saved = cpr;
    CHECK(!cpr_game_save_decode(b, len));
    cpr = saved;
    CHECK(!cpr_game_save_encode(NULL, sizeof b));
    CHECK(!cpr_game_save_encode(b, len - 1));
    CHECK(cpr_game_save_encode(b, len) == len);
    CHECK(!memcmp(a, b, len));
    cpr_game_init(1);
    CHECK(cpr_game_save_decode(a, len));
    CHECK(P.mode == TOWER);
    CHECK(D.count == 220);
    CHECK(P.talent[ROSTER] == 1);
    CHECK(P.town[1]);
    CHECK(M.automatic);
    CHECK(M.wheel > 0);
    CHECK(M.flood > 0);
    CHECK(cpr_game_save_encode(b, sizeof b) == len);
    CHECK(!memcmp(a, b, len));
    CHECK(!cpr_game_save_decode(NULL, 0));
    CHECK(!cpr_game_save_decode(a, 4096));
    CHECK(!cpr_game_save_decode(a, len - 1));
    CHECK(!cpr_game_save_decode(a, len + 1));
    int rejected = 0;
    for (size_t i = 0; i < len; i++) {
        a[i] ^= 1u << (i % 8);
        if (!cpr_game_save_decode(a, len) && P.mode == ADVENTURE && P.gold == 1500 &&
            D.count == 135 && !M.flood)
            rejected++;
        a[i] ^= 1u << (i % 8);
    }
    printf("rejected altered bytes: %d/%zu\n", rejected, len);
    CHECK(rejected == (int)len);
    CHECK(cpr_game_save_decode(a, len));
}
static void sustained(void) {
    // Follow one physical magazine round through a pin rebound, the gate and
    // both decks. Mark it with a unique tier, keeping other dispenser drops live.
    int traced = 0;
    for (int i = 0; i < 40 && !traced; i++) {
        funded();
        D = (Pusher){.gate_phase = i * 37 % 360, .rail = 800};
        M.swing = 0;
        M.aim = 24 + i * 8;
        M.multi = 3;
        M.ammo[0] = SILVER;
        cpr_game_key(' ');
        CHECK(M.loaded == 12 && D.coins[0].tier == 10);
        int pin = 0, gate = 0, upper = 0, lower = 0;
        for (int j = 0; j < 2800; j++) {
            U.sound = 0;
            int old = M.ticket;
            advance(1);
            if (D.clang) {
                pin = 1;
                CHECK(U.sound & S_CLANG);
            }
            if (D.gates && pin) {
                gate++;
                CHECK(M.spinning && U.flash_gate);
            }
            if (j > 100 && !gate)
                break;
            for (int k = 0; k < D.count; k++) {
                Coin *a = D.coins + k;
                if (a->tier != 10)
                    continue;
                if (gate && a->z == CPR_SHELF)
                    upper++;
                if (upper && a->z < 1)
                    lower++;
            }
            for (int k = 0; k < D.fallen; k++)
                if (D.hits[k].tier == 10) {
                    CHECK(D.hits[k].kind == SILVER && M.ticket == (old + D.fallen) % 10);
                    traced = gate == 1 && upper && lower;
                }
            if (traced)
                break;
        }
    }
    CHECK(traced);
    static uint8_t a[4096], b[4096];
    funded();
    cpr_mode(ARCADE, 0);
    M.swing = 0;
    M.aim = 180;
    D.gate_phase = 310;
    cpr_shoot();
    advance(26);
    int wall = 0;
    for (int k = 0; k < D.count; k++)
        wall += D.coins[k].crossed == 1;
    CHECK(M.spinning && wall == 1);
    size_t n = cpr_game_save_encode(a, sizeof a);
    CHECK(n == 3228 && cpr_game_save_decode(a, n));
    wall = 0;
    for (int k = 0; k < D.count; k++)
        wall += D.coins[k].crossed == 1 && D.coins[k].state == STATE_FALLING;
    CHECK(wall == 1);
    advance(90);
    CHECK(!M.spins && !M.spinning);
    int lanes = 0;
    for (int j = 0; j < 8; j++)
        lanes += M.lanes[j];
    CHECK(lanes == 1);
    M.swing = 1;
    int peak = 0, saved = 0, total = 0;
    for (int mode = 0; mode < 4; mode++) {
        cpr_mode(mode, 2);
        M.automatic = 1;
        for (int j = 0; j < 1500; j++) {
            advance(1);
            total += D.fallen;
            if (D.count > peak)
                peak = D.count;
            if (j % 79 == 0) {
                n = cpr_game_save_encode(a, sizeof a);
                CHECK(n == 3228 && cpr_game_save_decode(a, n));
                CHECK(cpr_game_save_encode(b, sizeof b) == n && !memcmp(a, b, n));
                saved++;
            }
        }
    }
    CHECK(total > 350 && !cpr_errors);
    printf(
        "magazine-pin-gate-upper-lower-ticket PASS, live 4 modes: %d exits, peak=%d, %d reloads\n",
        total, peak, saved);
}
static void rendering(void);
int main(void) {
    party();
    payroll();
    workshop();
    upgrades();
    lottery();
    modes();
    controls();
    save();
    sustained();
    rendering();
    printf("cpr_game PASS: %u assertions\n", checks);
    return 0;
}

static uint16_t prior[CPR_H][CPR_W + 2];
static void paint(void) { cpr_game_render(&fb[0][0], CPR_W + 2); }
static int changed(int x, int y, int w, int h) {
    int n = 0;
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++)
            n += fb[j][i] != prior[j][i];
    return n;
}
static void frames(void) {
    funded();
    P.cleared = 25;
    CHECK(CPR_W == 854 && CPR_H == 480);
    for (int i = 0; i < 8; i++) {
        cpr_mode(i < 5 ? ADVENTURE : i - 4, i < 5 ? 5 * i : 1);
        G.frame = 7;
        memset(fb, 0, sizeof fb);
        paint();
        int bakes = cpr_bakes;
        CHECK(cpr_triangles >= 1800 && cpr_triangles <= 4500 && !cpr_errors);
        memcpy(prior, fb, sizeof fb);
        memset(fb, 0xff, sizeof fb);
        paint();
        CHECK(!changed(0, 0, CPR_W, CPR_H) && cpr_bakes == bakes);
        CHECK(fb[479][854] == 0xffff);
        advance(10);
        paint();
        CHECK(changed(245, 37, 360, 393) > 1500 && cpr_bakes == bakes);
        if (i < 7)
            CHECK(changed(135, 40, 113, 350) > 100);
    }
    D = (Pusher){0};
    M.wheel = 0;
    paint();
    memcpy(prior, fb, sizeof fb);
    cpr_add(&D, GOLD, 1, 180, 289, 0);
    paint();
    CHECK(changed(402, 340, 50, 66) > 100);
    memcpy(prior, fb, sizeof fb);
    D.coins[0].z = 51;
    paint();
    CHECK(changed(402, 300, 50, 106) > 200);
    // Changing submission order must not change occlusion for separated depths.
    cpr_add(&D, RUBY, 1, 180, 289, 68);
    paint();
    memcpy(prior, fb, sizeof fb);
    Coin a = D.coins[0];
    D.coins[0] = D.coins[1];
    D.coins[1] = a;
    paint();
    CHECK(!changed(0, 0, CPR_W, CPR_H));
    for (int i = 0; i < 9; i++) {
        cpr_mode(i < 5 ? ADVENTURE : CHALLENGE, i < 5 ? 5 * i + 4 : i - 5);
        B.wave = 2;
        cpr_encounter();
        CHECK(cpr_boss() == i);
        paint();
        memcpy(prior, fb, sizeof fb);
        U.enemy_hit[0] = 3;
        paint();
        CHECK(changed(600, 75, 122, 300) > 250);
    }
    for (int i = 0; i < HEROES; i++) {
        cpr_recruit(i);
        cpr_swap(i, 0);
        paint();
        memcpy(prior, fb, sizeof fb);
        U.hit[i] = 3;
        paint();
        CHECK(changed(140, 80, 80, 110) > 40);
    }
    CHECK(!cpr_errors);
}
static void feedback(void) {
    funded();
    memset(P.bag, 0, sizeof P.bag);
    CHECK(cpr_hints() == 13);
    P.gold = P.tickets = P.dust = P.gems = 0;
    CHECK(cpr_hints() == 0);
    P.gold = 100;
    P.tickets = 1;
    CHECK(!cpr_hints()); // Both common heroes are already recruited.
    P.tickets = 2;
    CHECK(cpr_hints() == 1);
    P.tickets = 0;
    P.gold = 150;
    CHECK(cpr_hints() == 4);
    P.gold = 250;
    P.gems = 1;
    CHECK(cpr_hints() == 12);
    P.gold = 0;
    cpr_drop(4);
    CHECK(U.new_gear && cpr_hints() == 2);
    tap(472, 19);
    CHECK(!U.new_gear);
    CHECK(cpr_equip(0, 0));
    CHECK(!cpr_hints());
    P.gold = 50;
    P.dust = 5;
    CHECK(cpr_hints() == 2);
    P.gold = 0;
    for (int i = 0; i < 3; i++)
        P.bag[i] = (Gear){.grade = 2, .owner = P.team[i] + 1};
    P.bag[3] = (Gear){.grade = 2};
    CHECK(!cpr_hints());
    P.bag[4] = (Gear){.grade = 2};
    CHECK(cpr_hints() == 2);
    cpr_game_init(321);
    cpr_game_key('s');
    cpr_game_key('w');
    paint();
    memcpy(prior, fb, sizeof fb);
    M.quake /= 2;
    M.cooldown /= 2;
    D.rail /= 2;
    paint();
    CHECK(changed(607, 468, 47, 5) > 50);
    CHECK(changed(668, 437, 47, 5) > 50);
    CHECK(changed(668, 468, 47, 5) > 50);
    U.sound = 0;
    for (int k = 0; k < 4; k++) {
        cpr_collect(k, 1, 180, 1);
        CHECK(U.sound & (S_COIN << k));
        CHECK(U.sound / S_COUNT == k + 1);
    }
    CHECK(U.flights[0].life == 28 && U.flights[0].x == 180);
    CHECK(U.flights[0].id[0] == 0 && U.flights[0].id[1] == 3);
    advance(1);
    CHECK(U.sound & S_REEL);
    cpr_game_init(212);
    D = (Pusher){0};
    cpr_reward(WHEEL);
    M.prize = GEMS;
    int clicks[2] = {0};
    for (int i = 0; i < 120; i++) {
        U.sound = 0;
        advance(1);
        clicks[i / 60] += !!(U.sound & S_TICK);
    }
    CHECK(clicks[0] > clicks[1] && clicks[1] > 0);
    cpr_reward(JACKPOT);
    CHECK(U.sound & S_JP);
}
static void labels_and_hits(void) {
    funded();
    for (int i = 0; i < 3; i++)
        cpr_study(ROSTER);
    for (int i = 0; i < 6; i++) {
        cpr_recruit(i);
        cpr_swap(i, i);
    }
    cpr_mode(CHALLENGE, 2);
    B.charge = 299;
    cpr_battle();
    CHECK(U.hit[0] && !U.hit[1] && U.flashing);
    cpr_pay(19, 100);
    CHECK(U.heal[0] && U.healed[0] > 0);
    CHECK(U.enemy_hit[0]);
    for (int k = 0; k < 6; k++) {
        cpr_pay(36, 360);
        unsigned occupied = 0;
        for (int i = 0; i < 24; i++) {
            if (!U.fx[i].life)
                continue;
            unsigned bit = 1u << U.fx[i].cell;
            CHECK(!(occupied & bit));
            occupied |= bit;
        }
    }
    paint();
    CHECK(!cpr_errors && cpr_triangles < 4500);
}
static void benchmark(int crowded) {
    funded();
    if (crowded == 2) {
        cpr_mode(ARCADE, 0);
        M.automatic = 1;
        cpr_reward(JACKPOT);
        advance(47);
    } else if (crowded) {
        for (int i = 0; i < 3; i++) {
            cpr_study(ROSTER);
            cpr_recruit(i + 6);
            cpr_swap(i + 6, i + 3);
        }
        cpr_mode(CHALLENGE, 3);
        while (D.count < CPR_MAX)
            cpr_add(&D, GOLD, 1, D.count % 300 + 30, 200, D.count % 80);
        cpr_reward(WHEEL);
        cpr_reward(JACKPOT);
        cpr_pay(24, 240);
    }
    paint();
    printf("854x480 dynamic triangles=%d, batches=%d\n", cpr_triangles, cpr_batches);
    CHECK(!cpr_errors && cpr_triangles > 2000 && cpr_triangles <= 4500);
    enum { BATCH = 100, SAMPLES = 10 };
    double sum = 0, worst = 0;
    for (int k = 0; k < SAMPLES; k++) {
        clock_t start = clock();
        for (int i = 0; i < BATCH; i++) {
            G.frame++;
            if (crowded == 1)
                M.wheel = 140 - i;
            paint();
        }
        double ms = (double)(clock() - start) * 1000 / CLOCKS_PER_SEC / BATCH;
        sum += ms;
        if (ms > worst)
            worst = ms;
    }
    printf("render %s (%d discs, %d frames): mean %.3f ms/frame, worst batch %.3f ms/frame\n",
           crowded == 2 ? "arcade ALL"
           : crowded    ? "boss+wheel+JP"
                        : "adventure",
           D.count, BATCH * SAMPLES, sum / SAMPLES, worst);
#ifdef CPR_TIMED_HOST
    CHECK(sum / SAMPLES < 2.0);
#endif
}
static void rendering(void) {
    frames();
    feedback();
    labels_and_hits();
    benchmark(0);
    benchmark(1);
    benchmark(2);
}
