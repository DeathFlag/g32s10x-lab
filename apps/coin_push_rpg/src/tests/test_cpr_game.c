#include "check.h"
#include "cpr_scene.h"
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
    CHECK(P.gold == 1501 && P.hero[0].combo == 1);
    CHECK(P.hero[3].combo == 0 && P.hero[2].combo == 0);
    cpr_collect(SILVER, 1, 180, 0);
    CHECK(P.hero[3].combo == 1 && P.hero[2].combo == 0);
    cpr_collect(GOLD, 1, 180, 0);
    CHECK(P.gold == 1537); // three metals plus the priest background steal
    CHECK(B.hp[0] < hp);
    CHECK(P.hero[0].combo == 1);
    CHECK(P.hero[2].combo == 1);
    CHECK(P.hero[3].combo == 1);
    CHECK(P.hero[0].shield > 0);
    CHECK(B.burn > 0);
    CHECK(B.hp[2] < hp);
    int victims = 0;
    for (int k = 0; k < 24; k++)
        if (U.fx[k].life)
            victims |= 1 << U.fx[k].target;
    CHECK(victims == 7);
    CHECK(!M.spinning && M.ticket == 3);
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
            CHECK(U.shake);
        if (i == 2)
            CHECK(D.rail == 480 && P.hero[0].shield);
        if (i == 3)
            CHECK(M.rage == 480);
        if (i == 4)
            CHECK(M.rain == 38 && !M.chests);
    }
    cpr_game_init(1);
    D = (Pusher){0};
    cpr_mode(ARCADE, 0);
    coin = P.gold;
    M.spinning = 1;
    for (int i = 0; i < 9; i++)
        M.slots[i] = 4;
    advance(1);
    CHECK(M.lines == 255 && !M.wheel && U.shock && !M.flood);
    CHECK(P.gold == coin && M.bank == 800 && M.payout_queue == 3000 && (U.sound & S_JP));
    advance(62);
    CHECK(M.payout_queue < 3000 && D.count > 170 && !M.rain);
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
    CHECK(P.gold == 0 && M.bank == 799);
    M.bank = 0;
    CHECK(!cpr_shoot());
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
    CHECK(VIEW_X == 0 && VIEW_Y == 0 && VIEW_W == 854 && VIEW_H == 480);
    CHECK(cpr_drop_zone(427, 0) && cpr_drop_zone(427, 395));
    CHECK(!cpr_drop_zone(427, 448) && !cpr_drop_zone(40, 198));
    CHECK(!cpr_drop_zone(820, 20) && !cpr_drop_zone(710, 280));
    int first = M.ammo[0], next = M.ammo[1], base = D.count;
    cpr_game_key('b');
    cpr_game_touch(DOWN, 300, 140);
    CHECK(!M.swing && M.aim < 40 && M.loaded == 12 && M.ammo[0] == next);
    CHECK(D.count == base + 1 && D.coins[base].kind == first && D.coins[base].state == STATE_FALLING);
    cpr_game_touch(MOVE, 560, 270);
    CHECK(M.aim > 320);
    advance(18);
    CHECK(U.held && (U.sound & S_DROP));
    cpr_game_touch(UP, 560, 270);
    CHECK(!U.held);
    advance(14);
    tap(220, 455);
    CHECK(M.multi == 1);
    int before = P.gold;
    tap(154, 451);
    CHECK(P.gold == before - 3);
    tap(590, 20);
    CHECK(M.automatic);
    tap(663, 20);
    CHECK(M.swing);
    tap(735, 20);
    CHECK(M.fast);
    unsigned f = G.frame;
    advance(2);
    CHECK(G.frame == f + 4);
    cpr_game_key('f');
    tap(630, 450);
    tap(690, 453);
    CHECK(M.quake && M.cooldown);
    tap(786, 20);
    CHECK(U.tab == 1);
    tap(684, 24);
    tap(685, 81);
    CHECK(M.muted);
    tap(834, 20);
    f = G.frame;
    advance(20);
    CHECK(G.frame == f);
    tap(834, 20);
    advance(1);
    CHECK(G.frame == f + 1);
    tap(786, 20);
    CHECK(U.tab == 1);
    tap(324, 24);
    for (int i = 0; i < 5; i++) {
        tap(236 + 88 * i, 20);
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
    tap(782, 16);
    tap(283, 131);
    CHECK(U.selected == 1);
    tap(229, 310);
    CHECK(P.hero[1].star);
    tap(184, 370);
    CHECK(P.team[0] == 1);
    tap(324, 20);
    tap(317, 372);
    CHECK(U.page == 1);
    tap(480, 372);
    CHECK(P.recycle == 1);
    tap(412, 15);
    tap(247, 179);
    CHECK(P.talent[AUTO]);
    tap(500, 18);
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
    D = (Pusher){.gate_phase = 92};
    M.aim = 170;
    M.swing = 0;
    cpr_game_key(' ');
    advance(133);
    CHECK(U.flash_gate && M.spinning && !D.fallen && M.ticket == 0);
    CHECK(cpr_shoot() && M.trigger_lock && !cpr_shoot());
    M.loaded = 0;
    CHECK(!cpr_shoot());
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
    CHECK(len == CPR_SAVE_BYTES && len < 4096 && a[4] == 3 && !a[5]);
    memcpy(b, a, len);
    b[4] = 1;
    Game saved = cpr;
    CHECK(!cpr_game_save_decode(b, len));
    b[4] = 2;
    CHECK(!cpr_game_save_decode(b, len) && P.gold == 1500);
    cpr = saved;
    CHECK(!cpr_game_save_encode(NULL, sizeof b));
    CHECK(!cpr_game_save_encode(b, len - 1));
    CHECK(cpr_game_save_encode(b, len) == len);
    CHECK(!memcmp(a, b, len));
    cpr_game_init(1);
    CHECK(cpr_game_save_decode(a, len));
    CHECK(P.mode == TOWER);
    CHECK(D.count == CPR_MAX);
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
            D.count == 170 && !M.flood)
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
        D.gate_phase = i * 37 % 360;
        D.rail = 800;
        M.swing = 0;
        M.aim = 24 + i * 8;
        M.multi = 3;
        M.ammo[0] = SILVER;
        cpr_game_key(' ');
        CHECK(M.loaded == 12 && D.coins[D.count-1].tier == 10);
        int pin = 0, gate = 0, upper = 0, lower = 0;
        for (int j = 0; j < 2800; j++) {
            U.sound = 0;
            int old = M.ticket;
            advance(1);
            if (D.clang) {
                pin = 1;
                CHECK(U.sound & S_CLANG);
            }
            if (j <= 170 && D.gates && pin) {
                gate++;
                CHECK(M.spinning && U.flash_gate);
            }
            if (j > 170 && !gate)
                break;
            if (j == 170) {
                M.multi = 0;
                M.automatic = 1;
            }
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
    D.gate_phase = 278;
    cpr_shoot();
    advance(43);
    int wall = 0;
    for (int k = 0; k < D.count; k++)
        wall += D.coins[k].crossed == 1;
    CHECK(M.spinning && wall == 1);
    size_t n = cpr_game_save_encode(a, sizeof a);
    CHECK(n == CPR_SAVE_BYTES && cpr_game_save_decode(a, n));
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
                CHECK(n == CPR_SAVE_BYTES && cpr_game_save_decode(a, n));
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
static void idle_and_economy(void) {
    for (int m = ADVENTURE; m <= ARCADE; m++) {
        cpr_game_init(50 + m);
        cpr_mode(m, 0);
        if (m == CHALLENGE || m == TOWER)
            P.talent[MOTOR] = m == CHALLENGE ? 1 : 3;
        CHECK(!M.automatic && !U.held && D.count == 170);
        advance(120);
        Pusher settled = D;
        int n = D.count, wave = B.wave, stage = P.stage, floor = P.floor;
        int locked = 0;
        for (int i = 0; i < n; i++)
            if (D.coins[i].z < CPR_SHELF) {
                CHECK(!D.coins[i].vx && !D.coins[i].vy);
                locked++;
            }
        CHECK(locked == 156);
        for (int i = 0; i < 3600; i++) {
            advance(1);
            CHECK(D.count == n && !D.fallen && !D.leaked && !D.retired && !D.landed);
            CHECK(!memcmp(settled.coins, D.coins, locked * sizeof(Coin)));
            if (D.phase == settled.phase)
                CHECK(!memcmp(settled.coins, D.coins, n * sizeof(Coin)));
            CHECK(!M.paid && !M.ticket && !M.issued && !M.combo && !M.spinning);
            CHECK(P.stage == stage && B.wave == wave && P.floor == floor && !P.cleared);
            for (int j = 0; j < HEROES; j++)
                CHECK(!P.hero[j].pay && !P.hero[j].combo);
        }
    }
    printf("idle: 4 x 3600 frames, bit-identical: 156 lower every tick, all 170 at matching phase\n");
    cpr_game_init(51);
    D.count = 0; // exercise the old low-water path too
    P.gold = M.loaded = 0;
    advance(239);
    CHECK(!D.count && !P.gold && !M.loaded);
    advance(1);
    CHECK(P.gold == 3 && !D.count);
    advance(3600);
    CHECK(P.gold == 3 && !D.count && M.loaded == 3);
    cpr_game_key('a');
    advance(1);
    CHECK(P.gold == 2 && M.loaded == 2 && D.count == 1);
    cpr_mode(ARCADE, 0);
    M.multi = 3;
    int gold = P.gold, pools[4];
    memcpy(pools, M.pools, sizeof pools);
    CHECK(M.bank == 800 && !M.automatic);
    CHECK(cpr_shoot() && !cpr_shoot() && M.bank == 799 && P.gold == gold);
    CHECK(D.coins[D.count-1].kind == GOLD && D.coins[D.count-1].tier == 1);
    for (int i = 0; i < 4; i++)
        CHECK(M.pools[i] > pools[i]);
    cpr_collect(GOLD, 1, 180, 0);
    CHECK(M.bank == 800 && !M.ticket && !M.paid && P.gold == gold);
    tap(789, 420);
    CHECK(D.rail == 480 && M.cooldown == 1200);
    M.bank = D.count = 0;
    advance(600);
    CHECK(!cpr_shoot() && !M.bank && !D.count);
}
static void arm_trials(void) {
    for (int arcade = 0; arcade <= 1; arcade++) {
        cpr_game_init(77);
        if (arcade)
            cpr_mode(ARCADE, 0);
        int limit = arcade ? 46 : 54;
        for (int i = 1; i <= 120; ++i) {
            float old = D.baffle_deg;
            advance(1);
            CHECK(D.baffle_deg == limit*cpr_sine(i*3));
            CHECK(D.baffle_omega == D.baffle_deg - old);
        }
        CHECK(M.arm == 0 && !D.baffle_deg);
        cpr_game_touch(DOWN, 290, 140);
        advance(9);
        CHECK(M.swing && U.drag && D.baffle_deg == -limit && !D.baffle_omega);
        cpr_game_touch(MOVE, 427, 140);
        advance(9);
        CHECK(!D.baffle_deg && !D.baffle_omega);
        cpr_game_touch(MOVE, 564, 140);
        advance(9);
        CHECK(D.baffle_deg == limit && !D.baffle_omega);
        cpr_game_touch(UP, 564, 140);
        cpr_game_key('b');
        advance(20);
        CHECK(!M.swing && D.baffle_deg == limit);
        cpr_game_touch(DOWN, 290, 140);
        cpr_game_touch(UP, 290, 140);
        advance(20);
        CHECK(D.baffle_deg == -limit && !D.baffle_omega);
        cpr_game_init(77);
        if (arcade)
            cpr_mode(ARCADE, 0);
        M.bank = 5000;
        int good = 0, gates = 0, blades = 0;
        for (int i = 0; i < 2400; i++) {
            M.trigger_lock = D.count = 0;
            M.loaded = MAG;
            P.gold = 100;
            M.arm = (i * 3) % 360;
            D.baffle_deg = limit * cpr_sine(M.arm);
            D.gate_phase = i * 157 % 360;
            CHECK(cpr_shoot());
            Coin *a = D.coins;
            CHECK(a->x >= 178 && a->x <= 182 && !a->vx && a->vz < 0);
            CHECK(a->y == CPR_WALL_Y && a->z == CPR_RELEASE && a->state == STATE_FALLING);
            int impacts = 0, hit = 0;
            for (int t = 0; t < 200; t++) {
                D.baffle_target = limit * cpr_sine(M.arm + (t+1)*3);
                cpr_step(&D, 6, 28);
                hit |= D.blade_hits;
                impacts += D.impacts;
                gates += D.gates;
                if (D.landed)
                    break;
            }
            CHECK(D.landed == 1);
            blades += !!hit;
            good += impacts >= 2 && impacts <= 5;
        }
        CHECK(good > 2040 && gates > 200 && gates < 900 && blades > 1200);
        printf("swing arm %d: 2400 landed, blade hits=%d, 2-5 rebounds=%d, gates=%d\n",
               arcade, blades, good, gates);
    }
}
static void backpressure(void) {
    cpr_game_init(374);
    cpr_mode(ARCADE, 0);
    M.automatic = 1;
    int stall = 0, longest = 0, shots = 0, extended = 0;
    for (int i = 0; i < 12000; ++i) {
        U.sound = 0;
        advance(1);
        if (D.count >= CPR_MAX - 2)
            stall++;
        else
            stall = 0;
        if (longest < stall)
            longest = stall;
        CHECK(D.count <= CPR_MAX && M.payout_queue >= 0 && M.payout_queue <= M.award_total);
        shots += !!(U.sound & S_DROP);
        extended += D.extension > 0;
    }
    printf("arcade soak: 12000 steps, shots=%d, longest near capacity=%d\n", shots, longest);
    CHECK(shots > 700 && longest < 360 && extended);
}
static void cabinet_awards(void) {
    static uint8_t bytes[4096];
    for (int symbol = 0; symbol < 8; symbol++) {
        cpr_game_init(211);
        cpr_mode(ARCADE, 0);
        for (int i = 0; i < 3; i++)
            M.slots[i] = symbol;
        M.spinning = 1;
        advance(1);
        int amount[] = {12, 24, 36, 60, 16, 500, 1000, 2000};
        CHECK(M.lines == 1 && M.line_time == 24 && M.payout_queue == amount[symbol]);
        CHECK(M.stack == (symbol == 4) && M.bank == 800 && !M.rain && !M.wheel && !M.flood);
        if (symbol >= 5)
            CHECK(U.sound & (S_JP1 << (symbol - 5)));
        if (symbol == 4) {
            advance(25);
            CHECK(!M.stack && D.count == 186 && !M.payout_queue);
            for (int i = 170; i < D.count; i++)
                CHECK(D.coins[i].bonus && D.coins[i].kind == GOLD &&
                      D.coins[i].x == CPR_BAY_X && D.coins[i].y > 49 &&
                      D.coins[i].z >= 26 + 6*(i-170));
        }
    }
    cpr_game_init(58);
    cpr_mode(ARCADE, 0);
    M.spinning = 1;
    for (int i = 0; i < 6; i++)
        M.slots[i] = i/3;
    advance(1);
    CHECK(M.lines == 3 && M.payout_queue == 36);
    cpr_game_init(17);
    cpr_mode(ARCADE, 0);
    D.count = 0;
    for (int i = 0; i < 6; i++)
        M.slots[i] = 4;
    M.spinning = 1;
    advance(26);
    CHECK(M.stack == 1 && D.count == 16 && M.payout_queue == 16);
    advance(8);
    CHECK(!M.stack && D.count == 32 && !M.payout_queue && M.award_total == 32);
    for (int i = 0; i < 16; ++i)
        CHECK(D.coins[i].y - D.coins[16+i].y >= 2*CPR_RADIUS);
    for (int game = REELS; game <= MULTIPLIER; game++) {
        cpr_game_init(7437);
        cpr_mode(ARCADE, 0);
        M.round = game * 2;
        M.swing = 0;
        D.gate_phase = 278;
        CHECK(cpr_shoot());
        advance(43);
        CHECK(D.gates && M.game == game && M.spinning && !M.spins && !M.arcade_spins);
        advance(19);
        size_t len = cpr_game_save_encode(bytes, sizeof bytes);
        CHECK(len == CPR_SAVE_BYTES && cpr_game_save_decode(bytes, len) && M.game == game);
        int hits = 0, sum = 0;
        while (M.spinning) {
            int lane = M.ball_lane, before = M.balls;
            U.sound = 0;
            advance(1);
            hits += !!(U.sound & S_CLANG);
            if (M.balls != before)
                sum += 10 * (lane + 1);
        }
        if (game == MULTIPLIER)
            CHECK(M.balls == 5 && M.get == sum && hits >= 4 && M.payout_queue == sum);
        if (game == CHASE)
            CHECK(M.payout_queue == chase_values[M.chase_prize] &&
                  M.payout_queue >= 18 && M.payout_queue <= 120);
    }
    cpr_game_init(43);
    cpr_reward(RAIN);
    cpr_mode(ARCADE, 0);
    cpr_reward(JACKPOT);
    CHECK(M.payout_queue == 3000 && M.award_total == 3000 && M.bank == 800);
    int seen = 0, frames = 0, total = 0, peak = 0, credited = 0;
    while (M.payout_queue && frames++ < 900) {
        int remaining = M.payout_queue, n = D.count;
        advance(1);
        int emitted = remaining - M.payout_queue;
        CHECK(emitted >= 0 && D.count <= CPR_MAX && M.award_total == 3000);
        if (frames <= 12)
            for (int k = n; k < D.count; k++) {
                Coin *a = D.coins+k;
                CHECK(a->bonus && a->kind == GOLD && a->y >= 55 && a->y < 60);
                CHECK(a->z > CPR_LANE_Z && a->vz > 0 && a->vy > 0);
                CHECK((a->x < 20 && a->vx > 0) || (a->x > 340 && a->vx < 0));
                seen |= 1 << (a->x > 180);
            }
        total += emitted;
        for (int i = 0; i < D.fallen; i++)
            credited += D.hits[i].tier;
        CHECK(M.bank == 800 + credited && !D.gates && M.rain == 14 && !M.ticket && !M.paid);
        if (D.fallen > peak)
            peak = D.fallen;
        if (frames == 140) {
            int left = M.payout_queue;
            size_t len = cpr_game_save_encode(bytes, sizeof bytes);
            CHECK(len == CPR_SAVE_BYTES && cpr_game_save_decode(bytes, len));
            CHECK(M.payout_queue == left && M.award_total == 3000 && M.bank == 800 + credited);
        }
    }
    printf("ALL: %d credits in %d frames, outlets=%02x, burst=%d\n", total, frames, seen, peak);
    CHECK(seen == 3 && total == 3000 && !M.payout_queue && frames >= 180 && peak >= 2);
    cpr_mode(ADVENTURE, 0);
    advance(28);
    CHECK(!M.rain && D.count == 184 && !M.payout_queue);
    cpr_mode(ARCADE, 0);
    M.collection = 254;
    CHECK(cpr_release(&D, GOLD, 1, 0));
    Coin *a = D.coins + D.count-1;
    a->x = 22;
    a->z = CPR_LANE_Z + 1;
    a->crossed = 1;
    advance(1);
    CHECK(!M.collection && M.arcade_spins == 1 && !M.payout_queue && M.display_time);
    CHECK(M.lanes[0] == 1 && U.flash_gate && !M.spinning);
}
static void reel_statistics(void) {
    enum { SPINS = 50000 };
    cpr_game_init(0x5741534d);
    cpr_mode(ARCADE, 0);
    D.count = 0;
    int wins = 0, count[PAY_ALL+1] = {0};
    for (int i = 0; i < SPINS; ++i) {
        // Run the full stop sequence. Isolate the next trial from the
        // waterfall, preserving the production RNG stream and reel timing.
        M.round = M.payout_queue = M.display_time = M.line_time = M.stack = 0;
        M.arcade_spins = 1;
        advance(60);
        CHECK(!M.spinning && M.game == REELS && !M.arcade_spins);
        CHECK(!!M.lines == !!M.payout_queue);
        if (!M.lines)
            continue;
        CHECK(M.award >= PAY_COINS && M.award <= PAY_ALL);
        count[M.award]++;
        wins++;
    }
    int common = count[PAY_COINS] + count[PAY_TOWER];
    printf("REELS %d: %d wins (%.3f%%), coin=%d tower=%d (combined %.3f%% of wins)",
           SPINS, wins, 100.*wins/SPINS, count[0], count[1], 100.*common/wins);
    for (int i = PAY_JP1; i <= PAY_ALL; ++i)
        printf(" %s=%d (%.3f%%)", (const char*[]){"JP1","JP2","JP3","ALL"}[i-PAY_JP1],
               count[i], 100.*count[i]/SPINS);
    puts("");
    CHECK(wins * 100 >= SPINS * 25 && wins * 100 <= SPINS * 38);
    CHECK(common * 100 >= wins * 85);
    CHECK(count[PAY_JP1] > count[PAY_JP2] && count[PAY_JP2] > count[PAY_JP3] &&
          count[PAY_JP3] > count[PAY_ALL]);
    const int lo[] = {20, 8, 3, 1}, hi[] = {45, 20, 10, 6};
    for (int i = 0; i < 4; ++i)
        CHECK(count[PAY_JP1+i]*1000 >= SPINS*lo[i] && count[PAY_JP1+i]*1000 <= SPINS*hi[i]);
}
static void lane_and_payout_guard(void) {
    const int base[] = {12, 24, 36, 60, 16, 500, 1000, 2000};
    for (int s = 0; s < 8; s++) {
        cpr_game_init(37);
        cpr_mode(ARCADE, 0);
        D.count = 0;
        for (int j = 0; j < 35; j++) {
            CHECK(cpr_release(&D, GOLD, 1, 0));
            D.coins[0].x = 22.5f + 45*s;
            D.coins[0].z = CPR_LANE_Z + 1;
            D.coins[0].crossed = 1;
            advance(1);
            CHECK(D.lanes[s] == 1 && M.collection == (1 << s));
            D.count = 0;
        }
        CHECK(M.lanes[s] == LANE_CAP);
        M.slots[0] = M.slots[1] = M.slots[2] = s;
        M.spinning = 1;
        advance(1);
        CHECK(M.lines == 1 && M.award_total == base[s] + (s == 4 ? 8 : LANE_CAP));
        CHECK(M.stack == (s == 4));
    }
    cpr_game_init(981);
    cpr_mode(ARCADE, 0);
    D.count = 0;
    cpr_reward(JACKPOT);
    for (int set = 0; set < 2; ++set) {
        D.count = 0;
        for (int i = 0; i < 8; ++i) {
            CHECK(cpr_release(&D, GOLD, 1, 0));
            D.coins[i].x = 22.5f + 45*i;
            D.coins[i].z = CPR_LANE_Z + 1;
            D.coins[i].crossed = 1;
        }
        U.sound = 0;
        advance(1);
        CHECK(M.arcade_spins == set+1 && !M.spinning && !M.collection);
        CHECK(M.payout_queue == 3000 && M.award_total == 3000 && !(U.sound & S_JP));
        CHECK(U.flash_gate && (U.sound & S_PRIZE));
    }
    M.arcade_spins = 99;
    cpr_reward(WHEEL);
    CHECK(M.arcade_spins == 99);
    cpr_game_init(981);
    cpr_mode(ARCADE, 0);
    M.automatic = 1;
    cpr_reward(JACKPOT);
    int busy = 0, displays = 0, bonus = 0, shots = 0, all = 0;
    for (int i = 0; i < 3600; ++i) {
        int queue = M.payout_queue, timer = M.display_time, total = M.award_total, award = M.award;
        int collection = M.collection, prior = M.arcade_spins;
        U.sound = 0;
        if (queue || timer) {
            CHECK(!M.spinning);
            // A forced second JP must not mutate even the progressive pool.
            int pool = M.pools[3];
            cpr_reward(JACKPOT);
            CHECK(M.pools[3] == pool && !(U.sound & S_JP));
            busy += queue > 0;
            displays += !queue;
        }
        advance(1);
        if (queue || timer) {
            CHECK(M.award == award && M.award_total == total && M.payout_queue <= queue);
            CHECK(!M.spinning);
        }
        if (collection && !M.collection) {
            CHECK(U.flash_gate && (U.sound & S_PRIZE) && !(U.sound & S_JP));
            CHECK(M.arcade_spins >= prior || M.spinning);
            bonus++;
        }
        if (U.sound & S_JP) {
            CHECK(!queue && !timer && M.award == PAY_ALL && __builtin_popcount(M.lines) >= 3);
            all++;
        }
        shots += !!(U.sound & S_DROP);
    }
    printf("arcade auto 3600: shots=%d sets=%d paying=%d display-only=%d new ALL=%d stacked=0\n",
           shots, bonus, busy, displays, all);
    CHECK(shots > 200 && bonus && busy >= 180 && displays >= 40 && all <= 1);
}
static void fountains(void) {
    static uint8_t save[CPR_SAVE_BYTES];
    int landed = 0, shortest = 60, longest = 0;
    for (int source = 0; source < 5; ++source) {
        cpr_game_init(37 + source);
        if (!source)
            cpr_mode(ARCADE, 0);
        for (int i = 0; i < 120; ++i) {
            D.count = D.rail = 0;
            D.phase = 6*i;
            G.frame = 5;
            if (!source)
                M.payout_queue = M.award_total = 1;
            else if (source == 1)
                M.rain = 1;
            else if (source == 2)
                M.chests = 1;
            else if (source == 3)
                M.flood = 1;
            if (source == 4)
                cpr_giant_prize();
            else
                advance(1);
            Coin *a = D.coins;
            CHECK(D.count == 1 && a->bonus && a->state == STATE_FALLING && a->tilt);
            CHECK(a->y >= 55 && a->y < 60 && a->z >= 64 && a->z < 76 && a->vz > 0 && a->vy > 0);
            CHECK(i & 1 ? a->x > 335 && a->vx < -2 : a->x < 25 && a->vx > 2);
            CHECK(source != 2 || a->kind == CHEST);
            CHECK(source != 4 || a->kind == GIANT);
            if (i%3 == 0) {
                CHECK(cpr_game_save_encode(save, sizeof save) == sizeof save);
                CHECK(cpr_game_save_decode(save, sizeof save));
                CHECK(a->bonus && a->state == STATE_FALLING && a->vz > 0);
            }
            int steps = 0, descended = 0, spin = a->spin;
            float high = a->z, start = a->z;
            while (a->state == STATE_FALLING && steps++ < 60) {
                float vx = a->vx, x = a->x, vz = a->vz;
                cpr_step(&D, 6, 28);
                CHECK(!D.gates && !D.fallen && !D.leaked && D.count == 1);
                CHECK(a->x >= a->radius && a->x <= CPR_WIDTH - a->radius);
                if (a->state == STATE_FALLING) {
                    CHECK(vx == a->vx && (a->x-x)*vx > 0 && a->vz < vz);
                    if (a->z > high)
                        high = a->z;
                    descended |= a->vz < 0;
                }
            }
            CHECK(descended && high > start + 2 && a->spin != spin);
            CHECK(D.landed && a->state == STATE_DECK && a->z >= CPR_SHELF && a->vz > 0);
            CHECK(a->y <= cpr_front(&D) && a->x > 45 && a->x < CPR_WIDTH - 45);
            if (steps > longest) longest = steps;
            if (steps < shortest) shortest = steps;
            landed++;
        }
    }
    printf("side arches: %d/600 bounced on upper shelf (%d..%d ticks), 0 leaks\n",
           landed, shortest, longest);
}
static void paint(void);
static void save_in_chute(void) {
    static uint8_t bytes[4096];
    cpr_game_init(88);
    cpr_mode(ARCADE, 0);
    D.count = 0;
    for (int k = 0; k < 3; k++) {
        cpr_add(&D, GOLD, 32, k == 0 ? 180 : k == 1 ? -1 : 361, k ? 290 : 361, 0);
        D.coins[k].bonus = 1;
    }
    paint();
    int edge = screen_at(vec(CPR_WIDTH, CPR_EDGE, 0)).x;
    CHECK(screen_at(vec(180, CPR_WALL_Y, CPR_RELEASE)).y <= 45);
    int shelf = screen_at(vec(180, CPR_WALL_Y, CPR_SHELF)).y;
    CHECK(shelf >= 310 && shelf <= 320);
    CHECK(cpr_drop_zone(427, 0) && cpr_drop_zone(427, 479));
    CHECK(!cpr_drop_zone(55, 192) && !cpr_drop_zone(788, 48) && !cpr_drop_zone(800, 422));
    int lip = screen_at(vec(180, CPR_EDGE, 0)).y;
    CHECK(lip >= 465 && lip < CPR_H);
    tap(788, 48);
    advance(1);
    CHECK(D.fallen == 1 && D.leaked == 2 && M.bank == 832 && (U.sound & S_WIN));
    advance(9);
    CHECK(M.camera && M.view == 10);
    paint();
    int between = screen_at(vec(CPR_WIDTH, CPR_EDGE, 0)).x;
    CHECK(between > edge);
    size_t n = cpr_game_save_encode(bytes, sizeof bytes);
    CHECK(n == CPR_SAVE_BYTES && cpr_game_save_decode(bytes, n));
    CHECK(D.count == 3 && M.camera && M.view == 10);
    for (int i = 0; i < 3; i++) {
        Coin *a = D.coins+i;
        CHECK(a->state == STATE_DROPPING && a->chute == i && a->tilt && a->z < 0);
    }
    advance(30);
    CHECK(!D.count && M.bank == 832 && M.view == 24);
    paint();
    CHECK(screen_at(vec(CPR_WIDTH, CPR_EDGE, 0)).x > between);
    CHECK(!cpr_drop_zone(151, 249) && cpr_drop_zone(192, 249));
    cpr_game_key('v');
    advance(24);
    CHECK(!M.camera && !M.view && !D.count);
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
    idle_and_economy();
    arm_trials();
    reel_statistics();
    lane_and_payout_guard();
    fountains();
    backpressure();
    cabinet_awards();
    save_in_chute();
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
        // Each instanced coin reuses at least the 12-triangle face fan.
        // Keep the original cap on newly submitted geometry per steady frame.
        CHECK(cpr_instances >= 130 && cpr_triangles + 12 * cpr_instances >= 1800 &&
              cpr_triangles <= 4500 && !cpr_errors);
        memcpy(prior, fb, sizeof fb);
        memset(fb, 0xff, sizeof fb);
        paint();
        CHECK(!changed(0, 0, CPR_W, CPR_H) && cpr_bakes == bakes);
        CHECK(cpr_die_triangles == 0);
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
    CHECK(changed(402, 340, 50, 90) > 100);
    memcpy(prior, fb, sizeof fb);
    D.coins[0].z = 51;
    paint();
    CHECK(changed(402, 300, 50, 130) > 200);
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
    tap(822, 440);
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
    CHECK(changed(614, 462, 33, 5) >= 45);
    CHECK(changed(671, 436, 33, 5) >= 45);
    CHECK(changed(671, 462, 33, 5) >= 45);
    U.sound = 0;
    for (int k = 0; k < 4; k++) {
        cpr_collect(k, 1, 180, 1);
        CHECK(U.sound & (S_COIN << k));
        CHECK(U.sound / S_COUNT == k + 1);
    }
    CHECK(U.pulse[0] == 18 && U.pulse[3] == 18 && U.pulse[2] == 18);
    CHECK(!U.pulse[4]);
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
    // With identical cabinet state every attack phase must leave the
    // central playfield untouched, including a simultaneous six-hero ult.
    for (int group = 0; group < 2; ++group) {
        if (group) {
            cpr_mode(ADVENTURE, 0);
            for (int i = 0; i < PARTY; i++) {
                CHECK(cpr_recruit(i + PARTY));
                CHECK(cpr_swap(i + PARTY, i));
            }
        }
        U.lightning = 23;
        for (int i = 0; i < 24; i++)
            U.fx[i].life = 0;
        paint();
        memcpy(prior, fb, sizeof fb);
        for (int t = 32; t >= 1; --t) {
            for (int i = 0; i < PARTY; i++)
                U.fx[i] = (Effect){P.team[i], group ? i / 2 : 0, 9876, t, i % 2, 1, i};
            paint();
            CHECK(!changed(280, 0, 266, 394));
        }
        CHECK(changed(620, 135, 189, 205) > 0);
    }
    // The highest tower encounter has a nine-digit health cap. Neither
    // digit string should escape its plate onto the cliff at the edge.
    P.floor = 99999999;
    cpr_mode(TOWER, 0);
    CHECK(B.max >= 100000000);
    paint();
    memcpy(prior, fb, sizeof fb);
    B.hp[0] = 1;
    paint();
    CHECK(!changed(839, 101, 15, 18));
    CHECK(changed(680, 101, 149, 18));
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
    CHECK(!cpr_errors && cpr_instances >= 130 && cpr_triangles + 12 * cpr_instances > 2000 &&
          cpr_triangles <= 4500);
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
