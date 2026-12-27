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
static const int pool_base[4] = {500, 1000, 2000, 3000};
const int chase_values[8] = {18, 24, 36, 48, 60, 72, 96, 120};
static void bonus_spins(int count) {
    if (M.arcade_spins < 99)
        M.arcade_spins = cpr_limit(M.arcade_spins + count, 0, 99);
}
// Keep the v3 aim word as a normalized input, never a spawn coordinate.
static float aim_angle(void) {
    return cpr_max_angle(D.arcade) * cpr_clip((M.aim - 180) / (float)AIM_RANGE, -1, 1);
}
void cpr_restore_baffle(void) {
    D.baffle_deg = D.baffle_target = aim_angle();
    D.baffle_omega = 0;
}
static int metal(void) {
    int roll = cpr_roll(100);
    return roll < 45 ? COPPER : roll < 75 ? SILVER : GOLD;
}
void cpr_setup_table(int arcade) {
    // Pause the other cabinet's pending credits. Never transfer physical
    // prizes, auto-fire or a partly played spin across the mode boundary.
    if (M.spinning) {
        if (arcade)
            M.spins = cpr_limit(M.spins + 1, 0, 99);
        else {
            bonus_spins(1);
            M.round = (M.round + 4) % 5;
        }
    }
    M.spinning = M.automatic = M.trigger_lock = M.lines = M.line_time = 0;
    U.shock = U.prize_time = U.clang = U.flash_gate = U.paper = U.lightning = 0;
    U.shake = 0;
    D = (Pusher){.arcade = arcade};
    cpr_restore_baffle();
    // Alternate full and half-pitch rows. Seat each second-layer
    // centre inside its support radius so the opening bed is stress free.
    for (int j = 0; j < 9; j++)
        for (int i = 0; i < 16 - (j & 1); i++)
            cpr_add(&D, arcade ? GOLD : metal(), 1, 12 + (2*i + (j & 1)) * 11.2f,
                    171 + j * 22.5f + ((i*7 + j*3) % 5 - 2) * .4f, 0);
    for (int i = 0; i < 16; i++) {
        const Coin *base = &D.coins[(i * 53 + 11) % 140];
        cpr_add(&D, arcade ? GOLD : metal(), 1, base->x + (i % 3 - 1) * 5,
                base->y + (i % 2 ? 6 : -6), 6);
    }
    for (int i = 0; i < 14; i++)
        cpr_add(&D, arcade ? GOLD : metal(), 1, 30 + i * 23, 74, CPR_SHELF);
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
    M.bank = 800;
    for (int i = 0; i < 4; i++)
        M.pools[i] = pool_base[i];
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
    cpr_setup_table(0);
    U.rail_total = D.rail = 150;
}

static int paying(void) { return M.payout_queue || M.display_time; }
static int queue_prize(int award, int value) {
    if (paying())
        return 0;
    M.award = award;
    M.award_total = M.payout_queue = cpr_limit(value, 0, 99999999);
    M.display_time = 40;
    U.sound |= S_PRIZE;
    return 1;
}
static void jackpot_tier(int tier, int extra) {
    if (!queue_prize(PAY_JP1 + tier, M.pools[tier] + extra))
        return;
    M.pools[tier] = pool_base[tier];
    M.lamp = tier;
    U.prize_time = 55;
    if (tier == 3) {
        U.shock = 90;
        U.sound |= S_JP;
    } else
        U.sound |= S_JP1 << tier;
}
static void guard(void) { U.rail_total = D.rail = 480 + 120 * T[RAIL]; }
void cpr_reward(int prize) {
    if ((unsigned)prize > CAPSULE)
        return;
    if (P.mode == ARCADE) {
        if (prize == GUARD)
            U.rail_total = D.rail = 480;
        else if (prize == JACKPOT && !M.spinning)
            jackpot_tier(3, 0);
        else if (prize == WHEEL)
            bonus_spins(1);
        return;
    }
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
    if (P.mode == ARCADE) {
        cpr_gain(&M.bank, tier);
        U.sound |= S_WIN | (S_COIN << GOLD);
        if ((U.sound / S_COUNT & 15) < 15)
            U.sound += S_COUNT;
        return;
    }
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
        M.spins = cpr_limit(M.spins + 1, 0, 99);
    // Prize drops must not refill their own jackpot.
    if (!bonus)
        M.jp += (kind == INGOT ? 40 : 1) + (gate ? T[POOL] + 1 : 0);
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
    cpr_pay_material(kind, tier, x);
}
void cpr_collect(int kind, int tier, int x, int gate) { collect(kind, tier, x, gate, 0); }
int cpr_shoot(void) {
    int arcade = P.mode == ARCADE;
    if (M.trigger_lock || (!arcade && !M.loaded))
        return 0;
    int cost = arcade ? 1 : multipliers[M.multi];
    if ((arcade ? M.bank : P.gold) < cost) {
        cpr_note(arcade ? "币库不足" : "金币不足  等待补给");
        return 0;
    }
    if (D.count >= CPR_MAX - (arcade && M.stack ? 16 : 0)) {
        D.blocked = 1;
        return 0;
    }
    float jitter = (cpr_roll(101) - 50) * .04f;
    if (!cpr_release(&D, arcade ? GOLD : M.ammo[0], cost, jitter))
        return 0;
    if (arcade) {
        M.bank--;
        for (int i = 0; i < 4; i++)
            cpr_gain(&M.pools[i], 1 + (cpr_roll(12) == i));
        M.trigger_lock = 8;
    } else {
        P.gold -= cost;
        M.loaded--;
        for (int i = 0; i < M.loaded; i++)
            M.ammo[i] = M.ammo[i + 1];
        M.trigger_lock = 14 - 2 * T[NOZZLE] - P.cleared / 5;
        if (P.gold < cost)
            M.multi = 0;
        if (M.loaded > P.gold)
            M.loaded = P.gold;
    }
    U.sound |= S_DROP;
    return 1;
}

// Bonus discs fly in front of the sensor glass. A tower leaves the rear
// bay as one rigid column, so its sixteen slots must be available together.
static int emit(int kind, int tier, int layers) {
    if (D.count + layers > CPR_MAX) {
        D.blocked = 1;
        return 0;
    }
    if (layers == 1) {
        int right = M.outlet & 1;
        float y = CPR_SPOUT_Y - 7 + cpr_roll(2);
        if (!cpr_add(&D, kind, tier, 0, y, CPR_SPOUT_Z - 4 + cpr_roll(9)))
            return 0;
        Coin *a = &D.coins[D.count - 1];
        a->x = right ? CPR_WIDTH - a->radius - 2 : a->radius + 2;
        a->vx = (right ? -1 : 1) * (2.2f + .1f * cpr_roll(25));
        // Leave a unit for v3 velocity rounding. Even on the shortest
        // stroke (83), the longest arcs still land on the shelf.
        a->vz = 1.8f + .1f * cpr_roll(15);
        a->vy = .8f + .01f * cpr_roll(7) + (3.2f - a->vz) * .12f;
        a->state = STATE_FALLING;
        a->tilt = 15 + cpr_roll(31);
        a->bonus = 1;
        M.outlet ^= 1;
    } else {
        for (int i = 0; i < layers; i++) {
            cpr_add(&D, kind, tier, CPR_BAY_X, 49, 27 + 6 * i);
            Coin *a = &D.coins[D.count - 1];
            a->bonus = 1;
            a->vy = 4;
        }
    }
    return 1;
}
void cpr_giant_prize(void) {
    if (P.mode != ARCADE)
        emit(GIANT, 1, 1);
}
// Adventure loot rolls belong to earned jackpots, never to idle ticks.
static int treasure(void) {
    int roll = cpr_roll(1000);
    if (roll < 4 + 3 * T[FORTUNE])
        return STAR;
    if (roll < 25)
        return INGOT;
    if (roll < 38)
        return TICKET;
    if (roll < 57)
        return ORB;
    if (roll < 77)
        return PRISM;
    if (roll < 110)
        return RUBY;
    if (roll < 180 + 8 * T[FIND] + team_bonus(LUCK) + (skill(5) ? 40 : 0))
        return CHEST;
    if (roll > 850 - 10 * T[GIANTS] - (P.cleared >= 5 ? 35 : 0))
        return GIANT;
    return GOLD;
}
static void waterfall(void) {
    if (M.line_time) {
        M.line_time--;
        return;
    }
    if (!M.payout_queue)
        return;
    if (M.stack && M.payout_queue >= 16 && emit(GOLD, 1, 16)) {
        M.stack--;
        M.payout_queue -= 16;
        // On a double line, let the first column clear the bay before
        // releasing the second. The winning lines stay lit meanwhile.
        if (M.stack)
            M.line_time = 7;
    }
    if (cpr.frame % 3)
        return;
    // Keep room for manual shots and any remaining tower.
    if (M.stack)
        return;
    int burst = 2;
    for (int i = 0; i < burst && M.payout_queue > 0; i++) {
        int room = CPR_MAX - D.count;
        if (room <= 2) {
            D.blocked = 1;
            break;
        }
        int tier = room < 24 ? 32 : room < 56 ? 16 : M.award_total >= 500 ? 10 : 1;
        tier = cpr_limit(tier, 1, M.payout_queue);
        if (!emit(GOLD, tier, 1))
            return;
        M.payout_queue -= tier;
    }
}
static void dispenser(void) {
    if (M.swing && !U.drag) {
        M.arm = (M.arm + 3) % 360;
        float swing = cpr_sine(M.arm);
        M.aim = 180 + (int)(AIM_RANGE * swing);
        D.baffle_target = cpr_max_angle(D.arcade) * swing;
    } else
        D.baffle_target = aim_angle();
    if (M.trigger_lock)
        M.trigger_lock--;
    if (P.mode != ARCADE) {
        if (M.loaded > P.gold)
            M.loaded = P.gold;
        if (P.gold < multipliers[M.multi])
            M.multi = 0;
        if (P.gold == 0 && !M.loaded) {
            if (++M.rescue >= 240) {
                M.rescue = M.multi = 0;
                cpr_gain(&P.gold, 3);
            }
        } else
            M.rescue = 0;
        if (M.loaded < MAG && M.loaded < P.gold &&
            ++M.reload >= 16 - 4 * T[AUTO] - T[NOZZLE]) {
            M.reload = 0;
            M.ammo[M.loaded++] = metal();
        }
    }
    if (U.held || M.automatic)
        cpr_shoot();
    if (P.mode == ARCADE)
        waterfall();
    else if (!(cpr.frame % 2)) {
        if (M.flood) {
            if (D.count == CPR_MAX)
                D.blocked = 1;
            else
                M.flood -= emit(treasure(), 1, 1);
        } else if (M.chests)
            M.chests -= emit(CHEST, 1, 1);
        else if (M.rain)
            M.rain -= emit(GOLD, 1, 1);
    }
}
static const int first[] = {0, 3, 6, 0, 1, 2, 0, 2};
static const int step[] = {1, 1, 1, 3, 3, 3, 4, 2};
static int winning_lines(void) {
    int lines = 0;
    for (int i = 0; i < 8; i++) {
        int a = first[i], d = step[i];
        if (M.slots[a] == M.slots[a+d] && M.slots[a] == M.slots[a+2*d])
            lines |= 1 << i;
    }
    return lines;
}
static int weighted(const int cumulative[8]) {
    int r = cpr_roll(1000), i = 0;
    while (i < 8 && r >= cumulative[i])
        i++;
    return i;
}
static void roll_reels(int settle) {
    // Independent cells alone cube the rare-symbol weights. Give a blank
    // final grid one weighted chance at a linked line before the stop tick.
    static const int cell[] = {180, 350, 510, 650, 770, 870, 950, 1000};
    static const int link[] = {51, 95, 131, 160, 181, 200, 209, 215};
    for (int j = 0; j < 9; j++)
        M.slots[j] = weighted(cell);
    if (settle && !winning_lines()) {
        int symbol = weighted(link);
        if (symbol < 8) {
            int i = cpr_roll(8);
            for (int j = 0; j < 3; j++)
                M.slots[first[i] + j*step[i]] = symbol;
        }
    }
}
static void bingo(void) {
    static const int base[] = {12, 24, 36, 60, 16};
    int n = 0, coins = 0, towers = 0, jp = -1;
    M.lines = winning_lines();
    // Settle all lines in one transaction. Only the highest matching
    // progressive pool pays out, even on a double jackpot line.
    for (int i = 0; i < 8; i++) {
        if (!(M.lines & (1 << i)))
            continue;
        if (++n == 3) {
            jackpot_tier(3, 0);
            return;
        }
        int s = M.slots[first[i]];
        int boost = cpr_limit(M.lanes[s], 0, LANE_CAP);
        coins += s == 4 ? (boost + 3) / 4 : boost;
        if (s < 5) {
            coins += base[s];
            towers += s == 4;
        } else if (s - 5 > jp)
            jp = s - 5;
    }
    if (!n || paying())
        return;
    if (jp >= 0)
        jackpot_tier(jp, coins);
    else
        queue_prize(towers ? PAY_TOWER : PAY_COINS, coins);
    M.stack = towers;
}
static void arcade_game(void) {
    if (M.payout_queue)
        return;
    if (M.display_time) {
        --M.display_time;
        return;
    }
    if (!M.spinning) {
        if (!M.arcade_spins)
            return;
        M.arcade_spins--;
        M.game = M.round == 2 ? CHASE : M.round == 4 ? MULTIPLIER : REELS;
        M.round = (M.round + 1) % 5;
        M.spinning = M.game == REELS ? 60 : M.game == CHASE ? 100 : 150;
        M.lines = M.get = M.ball_y = M.ball_v = M.balls = 0;
        M.ball_lane = cpr_roll(3);
        M.chase_prize = cpr_roll(8);
    }
    int t = M.spinning;
    if (M.game == REELS) {
        if (t > 18 && !(t % 3)) {
            U.sound |= S_REEL;
            roll_reels(t == 21);
        }
        if (t == 18)
            U.sound |= S_TICK;
        if (t == 1) {
            bingo();
            if (M.lines)
                M.line_time = 24;
        }
    } else if (M.game == CHASE) {
        if (t * t / 170 != (t - 1) * (t - 1) / 170)
            U.sound |= S_TICK;
        if (t == 1)
            queue_prize(PAY_CHASE, chase_values[M.chase_prize]);
    } else if (M.balls < 5) {
        // Fixed-point vertical travel. Each bumper kicks the disc upwards
        // once, then it accelerates down the same multiplier chute.
        int old_y = M.ball_y;
        M.ball_v += 2;
        M.ball_y += M.ball_v;
        if (old_y < 150 && M.ball_y >= 150 && M.ball_v > 12) {
            M.ball_y = 150;
            M.ball_v = -6;
            U.sound |= S_CLANG;
        }
        if (M.ball_y >= 384) {
            M.get += (M.ball_lane + 1) * 10;
            M.balls++;
            M.ball_y = M.ball_v = 0;
            M.ball_lane = cpr_roll(3);
            U.sound |= S_TICK;
        }
    }
    if (!--M.spinning && M.game == MULTIPLIER)
        queue_prize(PAY_MULTI, M.get);
}
static void lottery(void) {
    if (P.mode == ARCADE) {
        arcade_game();
        return;
    }
    if (!M.spinning && M.spins) {
        M.spins--;
        M.spinning = 42;
        M.spin_index = cpr_roll(5);
    }
    if (M.spinning) {
        if (M.spinning % 3 == 0) {
            U.sound |= S_REEL;
            M.spin_index = (M.spin_index + 1) % 5;
        }
        if (!--M.spinning) {
            U.sound |= S_PRIZE;
            U.flash_gate = 18;
            switch (M.spin_index) {
            case 0:
                U.lightning = 24;
                cpr_clear_wave();
                break;
            case 1:
                cpr_shake(&D);
                U.shake = 18;
                break;
            case 2:
                for (int i = 0; i < PARTY; i++) {
                    int id = P.team[i];
                    if (id < HEROES) {
                        P.hero[id].shield = cpr_hp(id);
                        P.hero[id].hp = cpr_limit(P.hero[id].hp + cpr_hp(id) / 3, 0, cpr_hp(id));
                        U.heal[id] = 32;
                    }
                }
                cpr_reward(GUARD);
                break;
            case 3:
                cpr_reward(RAGE);
                break;
            case 4:
                cpr_reward(RAIN);
                M.rain = cpr_limit(M.rain + 24, 0, 180);
                break;
            }
            if (cpr_roll(100) < 6 * T[MATCH] + 3 * P.town[5])
                cpr_reward(WHEEL);
        }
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
    if (P.mode != ARCADE && M.rage)
        M.rage--;
    if (P.mode == ARCADE)
        M.view = cpr_limit(M.view + (M.camera ? 1 : -1), 0, 24);
    for (int i = 0; i < 24; i++)
        if (U.fx[i].life)
            U.fx[i].life--;
    for (int i = 0; i < HEROES; i++) {
        if (U.pulse[i])
            --U.pulse[i];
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
    cpr_step(&D, D.arcade ? 6 : 6 + T[MOTOR] + 2 * skill(8) + (M.rage ? 2 : 0),
             D.arcade ? 28 : 28 + 4 * T[GATE]);
    if (D.clang || D.blade_hits) {
        U.clang = 16;
        U.cx = D.impact_x;
        U.cz = D.impact_z;
        U.sound |= S_CLANG;
    }
    if (D.landed)
        U.sound |= S_TICK;
    if (D.gates) {
        U.flash_gate = 24;
        U.sound |= S_REEL;
        if (D.arcade)
            bonus_spins(D.gates);
        else {
            M.spins = cpr_limit(M.spins + D.gates, 0, 99);
            M.jp += D.gates * (T[POOL] + 1);
            if (M.jp >= 100) {
                M.jp %= 100;
                cpr_reward(JACKPOT);
            }
        }
    }
    if (D.arcade)
        for (int i = 0; i < 8; i++)
            for (int j = 0; j < D.lanes[i]; j++) {
                M.lanes[i] = cpr_limit(M.lanes[i] + 1, 0, LANE_CAP);
                M.collection |= 1 << i;
                if (M.collection == 255) {
                    M.collection = 0;
                    bonus_spins(1);
                    U.sound |= S_PRIZE | S_REEL;
                    U.flash_gate = 24;
                    cpr_note("+1 BONUS SPIN");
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
