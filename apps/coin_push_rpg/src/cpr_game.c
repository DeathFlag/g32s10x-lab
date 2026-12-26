#include "cpr_game.h"
Game cpr;
#define P cpr.p
#define M cpr.m
#define U cpr.ui
#define D cpr.table
#define T cpr.p.talent
const int multipliers[4] = {1, 3, 5, 10};
const char *const prizes[8] = {"金币雨",   "能量护栏", "薪资狂暴", "宝箱雨",
                               "幸运转盘", "全盘大奖", "宝石袋",   "扭蛋币"};
int cpr_roll(int n) { return (int)(cpr_rand(&cpr.rng) % (unsigned)n); }
void cpr_gain(int *v, int n) { *v = cpr_limit(*v + n, 0, 99999999); }
void cpr_note(const char *s) {
    U.notice = s;
    U.banner = 75;
}
static int skill(int id) { return P.mode != ARCADE && cpr_in_team(id) >= 0 && P.hero[id].hp > 0; }
static int team_bonus(int stat) {
    int sum = 0;
    if (P.mode != ARCADE)
        for (int i = 0; i < PARTY; i++) {
            int id = P.team[i];
            if (id == HEROES)
                continue;
            sum += cpr_stat(id, stat);
            if (stat == LUCK && P.hero[id].trait == 4)
                sum += 5;
        }
    return sum;
}
static int random_kind(void) {
    int n = cpr_roll(1000);
    if (n < 4 + T[FORTUNE] * 3 + (P.mode == ARCADE ? 12 : 0))
        return STAR;
    if (n < 25)
        return INGOT;
    if (n < 38)
        return TICKET;
    if (n < 57)
        return ORB;
    if (n < 77)
        return PRISM;
    if (n < 110)
        return RUBY;
    if (n < 130 + T[FIND] * 8 + team_bonus(LUCK) + (skill(5) ? 40 : 0))
        return CHEST;
    if (n < 200 + 10 * T[GIANTS] + (P.cleared >= 5 ? 35 : 0))
        return GIANT;
    return n < 330 ? GOLD : n < 590 ? SILVER : COPPER;
}
void cpr_game_init(uint32_t seed) {
    cpr = (Game){0};
    cpr.rng = seed ? seed : 7919;
    P.gold = 1500;
    P.gems = 24;
    P.tickets = 10;
    P.dust = 35;
    P.floor = 1;
    M.aim = 180;
    M.jp = 24;
    M.swing = 1;
    M.loaded = MAG;
    for (int i = 0; i < MAG; i++)
        M.ammo[i] = cpr_roll(10) < 6 ? COPPER : cpr_roll(4) ? SILVER : GOLD;
    for (int i = 0; i < 9; i++)
        M.slots[i] = i % 8;
    for (int i = 0; i < PARTY; i++)
        P.team[i] = HEROES;
    for (int i = 0; i < 3; i++) {
        int id = i == 1 ? 3 : i;
        P.hero[id].star = 1;
        P.hero[id].trait = i;
        P.team[i] = id;
    }
    for (int i = 0; i < 5; i++)
        cpr_drop(i < 3 ? 1 : 2);
    cpr_mode(ADVENTURE, 0);
    for (int j = 0; j < 9; j++)
        for (int i = 0; i < 12; i++) {
            int kind = random_kind();
            if (kind == GIANT || kind == CHEST || kind == STAR || kind == INGOT)
                kind = GOLD;
            float x = 17 + 28 * i + (j % 2 ? 14 : 0);
            cpr_add(&D, kind, 1, x, 100 + j * 26, 0);
        }
    cpr_add(&D, CHEST, 1, 73, 201, 6);
    cpr_add(&D, GIANT, 1, 261, 254, 6);
    cpr_add(&D, STAR, 1, 166, 225, 6);
    for (int i = 0; i < 24; i++)
        cpr_add(&D, random_kind(), 1, 20 + (i % 12) * 29, 22 + 32 * (i / 12), CPR_SHELF);
    U.rail_total = D.rail = 150;
}
static void guard(void) { U.rail_total = D.rail = 480 + 120 * T[RAIL]; }
void cpr_reward(int prize) {
    if ((unsigned)prize > CAPSULE)
        return;
    U.sound |= S_PRIZE;
    cpr_note(prizes[prize]);
    switch (prize) {
    case RAIN:
        M.rain = cpr_limit(M.rain + 14, 0, 180);
        break;
    case GUARD:
        guard();
        break;
    case RAGE:
        M.rage = 480 + T[FEVER] * 150;
        break;
    case LOOT:
        M.chests = cpr_limit(M.chests + 5, 0, 60);
        break;
    case WHEEL:
        if (!M.wheel) {
            M.wheel = 140;
            M.prize = cpr_roll(8);
        } else
            M.wheels = cpr_limit(M.wheels + 1, 0, 32);
        break;
    case JACKPOT:
        cpr_gain(&M.flood, 36 + 4 * T[STORM] + cpr_roll(13));
        guard();
        U.shock = 90;
        U.sound |= S_JP;
        if (P.mode == ARCADE) {
            cpr_gain(&P.gold, 3000);
            M.chain = 90;
            M.stack = 1;
        }
        cpr_clear_wave();
        break;
    case GEMS:
        cpr_gain(&P.gems, 8);
        break;
    case CAPSULE:
        cpr_gain(&P.tickets, 3);
        break;
    }
}
static void collect(int kind, int tier, int x, int gate, int bonus) {
    const int values[KINDS] = {1, 5, 25, 100, 0, 0, 0, 0, 0, 0, 10};
    if ((unsigned)kind >= KINDS)
        return;
    int value =
        values[kind] * tier * (100 + 10 * P.town[4] + 10 * T[MINT] + team_bonus(VALUE)) / 100;
    cpr_gain(&P.gold, value);
    cpr_gain(&M.paid, value);
    if (M.paid > M.record)
        M.record = M.paid;
    U.sound |= S_WIN | (S_COIN << (kind <= GIANT ? kind : 2));
    if ((U.sound / S_COUNT & 15) < 15)
        U.sound += S_COUNT;
    if (kind == RUBY)
        cpr_gain(&P.gems, tier + (P.cleared >= 15));
    if (kind == CHEST) {
        cpr_drop(1 + cpr_roll(3) + P.cleared / 10);
        if (P.cleared >= 10 && cpr_roll(4) == 0)
            cpr_drop(3);
    }
    if (kind == TICKET)
        cpr_gain(&P.tickets, tier + (P.cleared >= 20));
    if (kind == ORB) {
        if (P.cleared == 25)
            cpr_reward(WHEEL);
        M.quake = 0;
        cpr_reward(cpr_roll(2) ? GUARD : RAGE);
    }
    if (kind == STAR)
        cpr_reward(WHEEL);
    if (kind == PRISM) {
        M.quake = 0;
        M.cooldown = 0;
        cpr_gain(&P.dust, 8);
    }
    if (gate)
        M.spins = cpr_limit(M.spins + 1, 0, 50);
    // Prize drops must not refill their own jackpot.
    if (!bonus)
        M.jp += (kind == INGOT ? 40 : 1) + (gate ? T[POOL] + 1 : 0) + (P.mode == ARCADE);
    if (M.jp >= 100) {
        M.jp -= 100;
        cpr_reward(JACKPOT);
    }
    if (++M.ticket == 10) {
        M.ticket = 0;
        cpr_gain(&M.issued, 1);
        cpr_gain(&P.tickets, 1);
        U.paper = 56;
    }
    cpr_pay(1, x);
}
void cpr_collect(int kind, int tier, int x, int gate) { collect(kind, tier, x, gate, 0); }
int cpr_shoot(void) {
    int mult = multipliers[M.multi];
    if (P.gold < mult && P.mode != ARCADE) {
        cpr_note("金币不足  等待补给");
        return 0;
    }
    if (!M.loaded || !cpr_release(&D, M.ammo[0], mult, M.aim))
        return 0;
    if (P.mode != ARCADE)
        P.gold -= mult;
    M.loaded--;
    for (int i = 0; i < M.loaded; i++)
        M.ammo[i] = M.ammo[i + 1];
    U.sound |= S_DROP;
    return 1;
}
static void dispenser(void) {
    if (M.swing && !U.drag) {
        M.arm = (M.arm + 3) % 360;
        M.aim = 180 + (int)(145 * cpr_sine(M.arm));
    }
    if (M.loaded < MAG && ++M.reload >= 16 - 4 * T[AUTO] - T[NOZZLE]) {
        M.reload = 0;
        int roll = cpr_roll(100);
        M.ammo[M.loaded++] = roll < 62 ? COPPER : roll < 90 ? SILVER : GOLD;
    }
    if ((U.held || M.automatic) && !U.repeat && cpr_shoot())
        U.repeat = 14 - 2 * T[NOZZLE] - P.cleared / 5;
    if (U.repeat)
        U.repeat--;
    if (cpr.frame % 60 == 0 && P.gold < 50)
        cpr_gain(&P.gold, 10);
    if (D.count < 110 && cpr.frame % 13 == 0)
        cpr_add(&D, random_kind(), 1, 24 + cpr_roll(312), 52, 80);
    // Supply stacked columns, with room for the player's next drop.
    if ((M.stack || cpr.frame % (P.mode == ARCADE ? 360 : 510) == 0) && D.count < CPR_MAX - 18) {
        int layers = M.stack ? 16 : 9;
        M.stack = 0;
        int x = 70 + cpr_roll(220), y = 194 + cpr_roll(24);
        for (int i = 0; i < layers; i++) {
            cpr_add(&D, i == layers - 1 ? random_kind() : GOLD, 1, x, y, 65 + i * 7);
            D.coins[D.count - 1].bonus = 1;
        }
    }
    if (D.count < CPR_MAX - 3 && !(cpr.frame % 2)) {
        int kind;
        if (M.flood) {
            kind = M.flood % 9 == 0 ? CHEST : M.flood % 5 == 0 ? GIANT : GOLD;
            M.flood--;
        } else if (M.chests) {
            M.chests--;
            kind = CHEST;
        } else if (M.rain) {
            M.rain--;
            kind = GOLD;
        } else
            return;
        cpr_add(&D, kind, 1, 24 + cpr_roll(312), 120 + cpr_roll(192),
                (M.flood ? 250 : 115) + cpr_roll(65));
        D.coins[D.count - 1].bonus = 1;
    }
}
static void jackpot_tier(int tier) {
    static const int amounts[] = {100, 300, 800};
    cpr_gain(&P.gold, amounts[tier]);
    M.lamp = tier;
    U.prize_time = 55;
    U.sound |= S_JP1 << tier;
    if (tier == 1)
        M.stack = 1;
    if (tier == 2)
        cpr_reward(RAIN);
}
static void bingo(void) {
    if (cpr_roll(100) < 38 + 6 * T[MATCH] + 3 * P.town[5]) {
        int row = cpr_roll(3) * 3;
        M.slots[row + 2] = M.slots[row + 1] = M.slots[row];
    }
    M.lines = 0;
    int n = 0;
    for (int i = 0; i < 8; i++) {
        int a = i < 3    ? 3 * i
                : i < 6  ? i - 3
                : i == 6 ? 0
                         : 2,
            step = i < 3    ? 1
                   : i < 6  ? 3
                   : i == 6 ? 4
                            : 2;
        if (M.slots[a] == M.slots[a + step] && M.slots[a] == M.slots[a + 2 * step]) {
            M.lines |= 1 << i;
            n++;
        }
    }
    if (n) {
        if (n >= 3)
            cpr_reward(JACKPOT);
        else
            jackpot_tier(n == 2 ? 2 : cpr_roll(3));
    }
    cpr_reward(WHEEL);
}
static void lottery(void) {
    if (!M.spinning && M.spins) {
        M.spins--;
        M.spinning = P.mode == ARCADE ? 36 : 42;
        M.lines = 0;
        M.spin_index = cpr_roll(5);
    }
    if (M.spinning) {
        if (M.spinning % 3 == 0) {
            U.sound |= S_REEL;
            M.spin_index = (M.spin_index + 1) % 5;
            if (P.mode == ARCADE)
                for (int i = 0; i < 9; i++)
                    M.slots[i] = cpr_roll(8);
        }
        if (--M.spinning == 0) {
            if (P.mode == ARCADE)
                bingo();
            else {
                U.sound |= S_PRIZE;
                U.flash_gate = 18;
                switch (M.spin_index) {
                case 0:
                    U.lightning = 24;
                    cpr_clear_wave();
                    break;
                case 1:
                    for (int i = 0; i < PARTY; i++) {
                        int id = P.team[i];
                        if (id < HEROES)
                            P.hero[id].shield = cpr_hp(id);
                    }
                    cpr_reward(GUARD);
                    break;
                case 2:
                    cpr_reward(RAIN);
                    break;
                case 3:
                    cpr_reward(RAGE);
                    break;
                case 4:
                    cpr_reward(LOOT);
                    cpr_add(&D, GIANT, 1, 180, 240, 170);
                    break;
                }
                if (cpr_roll(100) < 6 * T[MATCH] + 3 * P.town[5])
                    cpr_reward(WHEEL);
            }
        }
    }
    if (M.chain) {
        if (M.chain % 30 == 0)
            jackpot_tier(3 - M.chain / 30);
        M.chain--;
    }
    int t = M.wheel - 20;
    if (t > 0 && (t * t / 225 != (t - 1) * (t - 1) / 225 || t == 1))
        U.sound |= S_TICK;
    if (M.wheel && --M.wheel == 0)
        cpr_reward(M.prize);
    if (!M.wheel && M.wheels) {
        M.wheels--;
        cpr_reward(WHEEL);
    }
}
static void tick_once(void) {
    if (U.clang)
        U.clang--;
    if (U.flash_gate)
        U.flash_gate--;
    if (U.paper)
        U.paper--;
    if (U.lightning)
        U.lightning--;
    if (U.prize_time)
        U.prize_time--;
    if (M.combo_time && !--M.combo_time)
        M.combo = 0;
    cpr.frame++;
    if (U.banner)
        U.banner--;
    if (U.shock)
        U.shock--;
    if (U.shake)
        U.shake--;
    if (U.flashing)
        U.flashing--;
    if (M.quake)
        M.quake--;
    if (M.cooldown)
        M.cooldown--;
    if (M.rage)
        M.rage--;
    for (int i = 0; i < 24; i++)
        if (U.fx[i].life)
            U.fx[i].life--;
    for (int i = 0; i < CPR_MAX; i++)
        if (U.flights[i].life)
            U.flights[i].life--;
    for (int i = 0; i < HEROES; i++) {
        if (U.hit[i])
            U.hit[i]--;
        if (U.heal[i])
            U.heal[i]--;
    }
    for (int i = 0; i < MONSTERS; i++)
        if (U.enemy_hit[i])
            U.enemy_hit[i]--;
    U.slide = cpr_limit(U.slide + (U.tab ? 42 : -42), 0, 390);
    dispenser();
    D.arcade = P.mode == ARCADE;
    cpr_step(&D, 6 + T[MOTOR] + 2 * skill(8) + (M.rage ? 2 : 0), 36 + 4 * T[GATE]);
    if (D.clang) {
        U.clang = 16;
        U.cx = D.impact_x;
        U.cz = D.impact_z;
        U.sound |= S_CLANG;
    }
    if (D.landed)
        U.sound |= S_TICK;
    if (D.gates) {
        M.spins = cpr_limit(M.spins + D.gates, 0, 50);
        U.flash_gate = 24;
        U.sound |= S_REEL;
        M.jp += D.gates * (T[POOL] + 1);
        if (M.jp >= 100) {
            M.jp %= 100;
            cpr_reward(JACKPOT);
        }
    }
    for (int i = 0; i < 8; i++) {
        for (int j = 0; j < D.lanes[i]; j++) {
            M.lanes[i] = (M.lanes[i] + 1) % 100;
            cpr_gain(&P.gold, i + 1);
            if (M.lanes[i] % 5 == 0) {
                if (i == 0 || i == 6)
                    M.stack = 1;
                else if (i == 1 || i == 4)
                    jackpot_tier(i == 1 ? 0 : 1);
                else
                    cpr_reward(i == 2 ? RAIN : i == 3 ? GUARD : i == 5 ? WHEEL : GEMS);
            }
        }
    }
    for (int i = 0; i < D.fallen; i++)
        collect(D.hits[i].kind, D.hits[i].tier, D.hits[i].x, 0, D.hits[i].bonus);
    lottery();
    cpr_battle();
}
void cpr_game_tick(void) {
    if (U.paused)
        return;
    tick_once();
    if (M.fast)
        tick_once();
}
