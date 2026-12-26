#include "cpr_scene.h"

static const Color tokens[] = {0xff8746, 0xc2deff, 0xffd044};
static void coin(int x, int y, int r, Color c) {
    oval(x, y + 1, r, r, mix(c, INK, 128));
    oval(x, y - 1, r, r, c);
    oval(x, y - 1, r - 2, r - 2, mix(c, INK, 84));
    rect(x - 1, y + 1 - r, 2, r * 2 - 3, WHITE);
}
void portrait(int x, int y, int id) {
    Color c = classes[id];
    oval(x, y, 13, 13, mix(c, INK, 100));
    rect(x - 12, y - 7, 24, 11, c);
    rect(x - 9, y, 20, 8, INK);
    rect(x - 5, y + 1, 3, 4, ICE);
    rect(x + 4, y + 1, 3, 4, ICE);
    rect(x - 3, y - 13, 6, 12, WHITE);
    if (id % 3 == 0)
        rect(x - 9, y - 12, 18, 3, c);
    else if (id % 3 == 1) {
        line(x - 11, y - 4, x - 15, y - 12, 3, AMBER);
        line(x + 11, y - 4, x + 15, y - 12, 3, AMBER);
    } else
        spark(x, y - 8, 5, AMBER);
}
void emblem(int x, int y, int type) {
    switch (type) {
    case 0:
        oval(x, y, 11, 7, 0xf68b25);
        oval(x, y - 3, 10, 4, AMBER);
        oval(x, y - 5, 5, 4, WHITE);
        break;
    case 1:
        oval(x, y + 2, 9, 8, 0xd3772e);
        rect(x - 5, y - 9, 10, 4, AMBER);
        rect(x - 4, y - 6, 8, 3, PINK);
        center(x, y - 6, "$", AMBER);
        break;
    case 2:
        oval(x, y + 2, 10, 7, 0xf24055);
        oval(x, y - 2, 8, 6, 0xff5060);
        rect(x - 5, y, 3, 4, WHITE);
        rect(x + 2, y, 3, 4, WHITE);
        break;
    case 3:
        oval(x, y + 2, 8, 8, MINT);
        rect(x - 3, y - 8, 6, 9, ICE);
        rect(x - 4, y - 10, 8, 3, PEACH);
        rect(x - 5, y, 10, 5, 0x21bd5e);
        spark(x - 3, y, 2, WHITE);
        break;
    case 4:
        oval(x, y, 9, 9, 0x8aa9fb);
        oval(x - 1, y - 2, 7, 6, 0xe0f4ff);
        spark(x - 3, y - 3, 3, WHITE);
        break;
    case 5:
        rect(x - 8, y - 9, 17, 19, LILAC);
        rect(x - 5, y - 8, 13, 15, 0x8034cc);
        spark(x + 1, y - 1, 5, WHITE);
        break;
    case 6:
        box(x - 11, y - 8, 22, 17, AMBER, 0xaa4130);
        rect(x - 10, y - 1, 20, 3, AMBER);
        rect(x - 2, y - 3, 4, 7, WHITE);
        break;
    default:
        for (int j = -10; j <= 10; j++) {
            int w = 10 - (j < 0 ? -j : j);
            rect(x - w, y + j, w + 1, 1, LILAC);
            rect(x, y + j, w + 1, 1, 0x984cfa);
        }
        spark(x - 3, y - 2, 3, WHITE);
    }
}
static void led(int x, int y, int n, int places, Color c) {
    static const int segments[] = {63, 6, 91, 79, 102, 109, 125, 7, 127, 111};
    box(x - 5, y - 4, places * 16 + 7, 31, 0x226060, 0x03181d);
    for (int i = places - 1; i >= 0; i--, n /= 10) {
        int mask = segments[n % 10], u = x + 16 * i;
        for (int j = 0; j < 7; j++) {
            int h = j == 0 || j == 3 || j == 6;
            int v = j == 0 ? 0 : j == 6 ? 10 : j == 3 ? 20 : j == 1 || j == 5 ? 2 : 12;
            int a = h ? 2 : j < 3 ? 10 : 0;
            rect(u + a, y + v, h ? 9 : 3, h ? 3 : 9, mask & (1 << j) ? c : 0x07382f);
        }
    }
}
static void magazine(void) {
    int height = P.mode == ARCADE ? 116 : 97;
    rect(0, 0, 132, height, 0x101931);
    rect(129, 0, 3, height, 0x4b5b88);
    if (P.mode == ARCADE) {
        center(65, 9, "目标 1,000,000", AMBER);
        bar(8, 32, 114, 8, M.bank, 1000000, MINT);
        label(11, 47, "币库", MUTED);
        number(49, 47, M.bank, WHITE);
        center(65, 81, M.bank >= 1000000 ? "目标达成" : "1 IN / 1 OUT", MINT);
        return;
    } else {
        center(64, 6,
               P.mode == ADVENTURE ? regions[P.stage / 5]
               : P.mode == TOWER   ? "无尽星塔"
                                   : "首领挑战",
               MINT);
        if (P.mode == ADVENTURE) {
            int x = number(label(28, 27, "关卡 ", WHITE), 27, 1 + P.stage / 5, AMBER);
            number(label(x, 27, "-", AMBER), 27, 1 + P.stage % 5, AMBER);
        } else if (P.mode == TOWER)
            number(label(12, 27, "层数 ", WHITE), 27, P.floor, AMBER);
        else
            center(64, 27, bosses[cpr_boss()], AMBER);
        rect(10, 50, 110, 1, STEEL);
    }
    int y = P.mode == ARCADE ? 70 : 54;
    label(9, y, "弹匣", ICE);
    label(number(70, y, M.loaded, AMBER), y, "/13", WHITE);
    for (int i = 0; i < MAG; i++) {
        oval(10 + i * 9, y + 25, 4, 5, STEEL);
        if (i < M.loaded)
            coin(10 + i * 9, y + 25, 4, tokens[M.ammo[i]]);
    }
    bar(7, y + 33, 115, 5, M.loaded == MAG ? 16 : M.reload,
        16 - 4 * P.talent[AUTO] - P.talent[NOZZLE], ICE);
}
static void left_background(int top, int bottom) {
    rect(0, top, 132, bottom - top, 0x101931);
    rect(129, top, 3, bottom - top, 0x4b5b88);
}
static void left(void) {
    Color on = 0x4dff9c;
    if (P.mode == ARCADE) {
        left_background(116, TICKET_Y);
        const char *title[] = {"JP1", "JP2", "JP3", "ALL"};

        for (int i = 0; i < 4; i++) {
            int base = 146 + 65 * i;
            int hot = (U.prize_time && i == M.lamp) || (i == 3 && U.shock);
            Color c = i == 3 ? PINK : i == 2 ? AMBER : i == 1 ? LILAC : ICE;
            for (int j = -28; j <= 28; j++) {
                int w = 58 - (j < 0 ? -j : j) / 2;
                rect(65 - w, base + j, w * 2, 1, hot ? WHITE : c);
                if (j > -26 && j < 26)
                    rect(68 - w, base + j, w * 2 - 6, 1, mix(INK, c, hot ? 157 : 38));
            }
            big(65, base - 25, title[i], hot ? WHITE : c);
            if (M.pools[i] < 100000)
                led(M.pools[i] < 10000 ? 35 : 27, base + 6, M.pools[i],
                    M.pools[i] < 10000 ? 4 : 5, hot ? WHITE : on);
            else
                number(29, base + 6, M.pools[i], on);
            for (int j = 0; j < 5; j++)
                for (int d = -1; d <= 1; d += 2)
                    oval(65 + d * (52 - (j > 2 ? j - 2 : 2 - j) * 5), base + (j - 2) * 10, 2, 2,
                         j == (int)(G.frame / 6 % 5) ? WHITE : c);
        }
    } else
        for (int i = 0; i < PARTY; i++) {
            if (!(cpr_hud & (HUD_CARD0 << i)))
                continue;
            int id = P.team[i], a = PARTY_Y + CARD_H * i;
            left_background(a, i == PARTY - 1 ? TICKET_Y : a + CARD_H);
            rect(5, a, 119, 43, 0x1c2947);
            if (id == HEROES) {
                center(65, a + 14, i < cpr_limit_party() ? "空余站位" : "研究扩编", MUTED);
                continue;
            }
            Hero *h = &P.hero[id];
            rect(5, a, 3, 43, classes[id]);
            portrait(25, a + 22, id);
            coin(35, a + 35, 5, tokens[i % 3]);
            label(44, a + 2, hero_names[id], WHITE);
            bar(43, a + 20, 75, 6, h->hp, cpr_hp(id), U.hit[id] ? PINK : on);
            if (h->shield)
                bar(43, a + 18, 75, 3, h->shield, cpr_hp(id), ICE);
            int k = number(45, a + 27, h->pay, AMBER);
            number(label(k, a + 27, "/", MUTED), a + 27, cpr_wage(id), WHITE);
            for (int j = 0; j < 3; j++)
                rect(97 + 7 * j, a + 32, 5, 6, j < h->combo ? AMBER : STEEL);
            if (h->shield)
                spark(114, a + 10, 4, ICE);
        }
}
static void ticket_dispenser(void) {
    Color on = 0x4dff9c;
    left_background(TICKET_Y, CPR_H);
    if (P.mode == ARCADE) {
        center(64, 399, "BONUS SPIN", AMBER);
        if (M.arcade_spins < 10000)
            led(34, 425, M.arcade_spins, 4, on);
        else
            number(30, 425, M.arcade_spins, on);
        return;
    }
    box(6, TICKET_Y, 117, 95, 0x366172, 0x102931);
    center(65, 384, "TICKET", on);
    led(34, 405, M.issued, 4, on);
    for (int i = 0; i < 10; i++)
        rect(11 + 11 * i, 436, 9, 7, i < M.ticket ? on : 0x21524a);
    rect(20, 450, 90, 6, 0x030716);
    if (U.paper) {
        int h = cpr_limit(2 * (57 - U.paper), 2, 27);
        int y = 451 + (U.paper < 14 ? 2 * (14 - U.paper) : 0);
        rect(28, y, 74, h, WHITE);
        for (int j = 0; j < 9; j++)
            rect(30 + 8 * j, y + h - 2, 4, 1, PEACH);
        if (h >= 16)
            center(65, y + 1, "TICKET", 0x21524a);
    }
}
static void funds(void) {
    rect(722, 0, 132, 108, 0x101931);
    rect(722, 0, 3, 108, 0x4b5b88);
    if (P.mode == ARCADE) {
        box(734, 9, 109, 86, ICE, M.camera ? 0x254693 : 0x2865b0);
        rect(763, 26, 36, 25, WHITE);
        oval(781, 38, 9, 9, 0x126496);
        oval(781, 38, 4, 4, ICE);
        for (int i = 0; i < 12; i++)
            rect(801 + i, 36 - i, 1, 6 + 2*i, WHITE);
        center(788, 66, M.camera ? "V 全景" : "V 特写", WHITE);
        return;
    }
    const int v[] = {P.gold, P.gems, P.tickets, P.dust};
    const char *name[] = {"金币", "宝石", "扭蛋", "星尘"};
    for (int i = 0; i < 4; i++) {
        int y = 10 + i * 23;
        label(732, y, name[i], MUTED);
        number(772, y, v[i], i == 0 ? AMBER : i == 1 ? LILAC : i == 2 ? MINT : ICE);
    }
}
static void right(void) {
    rect(722, 108, 132, 200, 0x101931);
    rect(722, 108, 3, 200, 0x4b5b88);
    if (P.mode != ARCADE) {
        int boss = cpr_boss();
        const char *tags[] = {"高甲", "狂暴", "夺金", "再生"};
        for (int i = 0; i < MONSTERS; i++) {
            if (i && boss >= 0)
                break;
            int y = 108 + i * 44;
            rect(731, y, 116, 40, 0x31213a);
            label(732, y + 3,
                  boss >= 0 ? bosses[boss]
                  : i == 0  ? "尖角兽"
                  : i == 1  ? "炎魔"
                            : "守卫",
                  PINK);
            if (boss >= 5)
                label(814, y + 3, tags[boss - 5], AMBER);
            if (boss < 0)
                number(802, y + 3, B.hp[i], WHITE);
            bar(736, y + 25, 106, 9, B.hp[i], B.max, PINK);
            if (boss >= 0) {
                number(737, 155, B.hp[0], WHITE);
                number(label(737, 176, "/", MUTED), 176, B.max, MUTED);
                center(789, 202,
                       B.angry    ? "狂暴"
                       : B.frost  ? "冰封"
                       : B.poison ? "中毒"
                       : B.burn   ? "灼烧"
                                  : "首领",
                       AMBER);
            }
        }
        center(789, 247, B.rest ? "休整中" : "敌方蓄力", MUTED);
        bar(734, 268, 110, 6, B.charge, 300, PEACH);
        if (M.combo_time) {
            int x = number(745, 288, M.combo, AMBER);
            label(x + 3, 288, "COMBO", AMBER);
        }
    } else {
        center(788, 116, "八路收集", ICE);
        for (int i = 0; i < 8; i++) {
            int x = 746 + (i % 2) * 57, y = 153 + i / 2 * 31;
            oval(x, y, 13, 13, M.collection & (1 << i) ? AMBER : STEEL);
            emblem(x, y, i);
            number(x + 15, y - 8, M.lanes[i], WHITE);
        }
        center(788, 275, "集齐赢 ALL", MINT);
    }
}
static void inventory(void) {
    rect(722, 308, 132, CPR_H - 308, 0x101931);
    rect(722, 308, 3, CPR_H - 308, 0x4b5b88);
    if (P.mode == ARCADE) {
        center(788, 318, "点击台面投币", AMBER);
        box(731, 356, 116, 30, STEEL, NAVY);
        center(789, 363, M.muted ? "声音  关" : "声音  开", WHITE);
        box(731, 398, 116, 56, STEEL, D.rail ? 0x188dbc : NAVY);
        center(789, 417, "护栏 W", ICE);
        bar(740, 442, 96, 5, 1200 - M.cooldown, 1200, ICE);
        return;
    }
    center(789, 315, "大奖蓄能", AMBER);
    bar(734, 336, 110, 10, M.jp, 100, AMBER);
    box(731, 356, 116, 30, STEEL, NAVY);
    center(789, 363, M.muted ? "声音  关" : "声音  开", WHITE);
    oval(760, 419, 23, 23, WHITE);
    for (int i = 0; i < 22; i++) {
        int a = (int)cpr_root(484 - i * i);
        rect(760 - a, 419 - i, 2 * a + 1, 1, PINK);
    }
    rect(737, 417, 46, 5, INK);
    oval(760, 419, 9, 9, INK);
    oval(760, 419, 5, 5, WHITE);
    box(796, 401, 44, 39, PEACH, 0x924031);
    rect(807, 397, 22, 6, AMBER);
    rect(799, 413, 38, 5, AMBER);
    rect(813, 413, 10, 12, WHITE);
    label(736, 451, "x", WHITE);
    number(746, 451, cpr_limit(P.tickets, 0, 9999), AMBER);
    center(819, 451, "背包", WHITE);
}
static void award_screen(int y) {
    static const char *titles[] = {"COIN", "TOWER", "JP1", "JP2", "JP3", "ALL", "CHASE", "DROP"};
    rect(343, y - 48, 168, 97, 0x590e33);
    for (int i = 0; i < 24; i++) {
        int a = i * 15 + (int)(G.frame % 360);
        line(427, y, 427 + (int)(80 * cpr_sine(a)), y + (int)(44 * cpr_sine(a + 90)), 4, 0xb52b39);
    }
    label(360, y - 38, "Award", WHITE);
    center(472, y - 38, titles[M.award], AMBER);
    number(label(365, y - 13, "Get  ", WHITE), y - 13, M.award_total, AMBER);
    coin(377, y + 21, 9, AMBER);
    digits(398, y + 5, M.payout_queue, M.payout_queue < 1000000 ? 2 : 1, WHITE);
}
static void mini_screen(int y) {
    if (M.game == CHASE) {
        int lit = (M.chase_prize + M.spinning * M.spinning / 170) % 8;
        for (int i = 0; i < 8; i++) {
            int x = 427 + (int)(62 * cpr_sine(i*45));
            int v = y - (int)(36 * cpr_sine(i*45+90));
            oval(x, v, 13, 13, i == lit ? AMBER : STEEL);
            center(x, v-8, (const char *[]){"12","24","36","48","60","72","84","96"}[i],
                   i == lit ? INK : WHITE);
        }
        center(427, y-8, "CHASE", MINT);
    } else {
        for (int i = 0; i < 3; i++) {
            int x = 375 + 52*i;
            box(x-22, y-46, 44, 73, M.ball_lane == i ? AMBER : STEEL, NAVY);
            center(x, y-45, i == 0 ? "x1" : i == 1 ? "x2" : "x3", WHITE);
            oval(x-6, y-7, 4, 4, ICE);
            oval(x+6, y-7, 4, 4, ICE);
            if (M.ball_lane == i && M.balls < 5)
                coin(x, y-27 + M.ball_y / 8, 6, AMBER);
        }
        number(label(394, y+29, "Get ", WHITE), y+29, M.get, AMBER);
    }
}
void cpr_reels(void) {
    if (P.mode != ARCADE)
        return;
    for (int i = 0; i < 8; i++) {
        Screen p = screen_at(vec(22.5f + 45*i, 18, CPR_LANE_Z));
        oval(p.x, p.y, 13, 12, M.collection & (1 << i) ? AMBER : INK);
        emblem(p.x, p.y, i);
    }
    int y = screen_at(vec(180, 14, 223)).y;
    if (y + 50 < VIEW_Y)
        return;
    if (!M.spinning && !M.line_time && (M.display_time || M.payout_queue)) {
        award_screen(y);
        return;
    }
    if (M.spinning && M.game != REELS) {
        mini_screen(y);
        return;
    }
    for (int j = 0; j < 9; j++) {
        int x = 427 + (j % 3 - 1) * 48, v = y + (j / 3 - 1) * 27 - 7;
        box(x - 23, v - 13, 46, 26, M.spinning > 18 ? AMBER : 0x6e4266, 0x461d3b);
        emblem(x, v, M.slots[j]);
    }
    for (int i = 0; i < 8; i++)
        if (M.lines & (1 << i)) {
            int x = i < 3 ? 379 : i < 6 ? 427 + (i - 4) * 48 : i == 6 ? 379 : 475;
            int v = y - 34 + (i < 3 ? i * 27 : 0);
            int u = i < 3 ? 475 : i < 6 ? x : 854 - x, w = i < 3 ? v : y + 20;
            line(x, v, u, w, 4, 0xff9d14);
            line(x, v, u, w, 1, WHITE);
        }
    for (int i = 0; i < 8; i++) {
        int x = 353 + i*20;
        number(x, y+32, M.lanes[i], M.collection & (1 << i) ? AMBER : MUTED);
    }
}
static void rewards(void) {
    if (P.mode == ARCADE)
        return;
    rect(254, 430, 346, 50, 0x603627);
    rect(254, 430, 346, 3, 0xd58845);
    const char *labels[] = {"雷击", "震台", "鼓舞", "狂暴", "币雨"};
    for (int i = 0; i < 5; i++) {
        int x = 259 + i * 55, lit = i == M.spin_index && (M.spinning || U.flash_gate);
        box(x, 434, 52, 44, lit ? WHITE : 0xd0894a, lit ? 0xae4929 : 0x412335);
        char s[] = "B";
        s[0] = "BONUS"[i];
        center(x + 26, 436, s, lit ? WHITE : AMBER);
        center(x + 26, 455, labels[i], WHITE);
    }
    led(547, 443, cpr_limit(M.spins + !!M.spinning, 0, 99), 2, 0x56ffac);
}
void cpr_machine(void) {
    if (P.mode != ARCADE && (M.trigger_lock || !M.loaded)) {
        Screen lock = screen_at(vec(M.aim, 36, CPR_RELEASE - 55));
        oval(lock.x, lock.y-4, 6, 7, PEACH);
        oval(lock.x, lock.y-4, 3, 4, INK);
        rect(lock.x-9, lock.y-3, 18, 13, PEACH);
        rect(lock.x-1, lock.y, 3, 6, INK);
        bar(lock.x-14, lock.y+12, 28, 4, 14-M.trigger_lock, 14, ICE);
    }
    Screen g = screen_at(vec(cpr_gate(&D), 32, CPR_GATE_Z));
    Color gate = U.flash_gate ? WHITE : AMBER;
    center(g.x + 1, g.y - 15, "BONUS", INK);
    center(g.x, g.y - 16, "BONUS", gate);
    center(g.x + 1, g.y - 2, "SPIN", INK);
    center(g.x, g.y - 3, "SPIN", MINT);
    if (U.clang) {
        Screen q = screen_at(vec(U.cx, 42, U.cz));
        int x = cpr_limit(q.x + 24, 309, 546), y = q.y - 38 + U.clang;
        y = cpr_limit(y, VIEW_Y, 380);
        center(x + 1, y + 2, "Clang!", INK);
        center(x, y, "Clang!", WHITE);
    }
    if (P.mode != ARCADE) {
        int displayed = 0;
        for (int j = 0; j < 24 && displayed < 4; j++) {
            Effect f = U.fx[(U.next + 24 - j) % 24];
            if (!f.life || f.life > 19)
                continue;
            int x = 564 + (displayed % 2) * 75, y = 53 + displayed / 2 * 22;
            rect(x - 2, y - 1, 72, 18, 0x21203d);
            if (f.critical)
                x = label(x, y, f.amount < 1000000 ? "暴击" : "!", PINK);
            else if (f.ultimate)
                x = label(x, y, f.amount < 1000000 ? "绝技" : "*", ICE);
            if (f.amount >= 1000) {
                x = number(x, y, f.amount / 1000, AMBER);
                if (f.amount < 10000)
                    x = number(label(x, y, ".", AMBER), y, f.amount / 100 % 10, AMBER);
                label(x, y, "K", AMBER);
            } else
                number(x, y, f.amount, WHITE);
            displayed++;
        }
        for (int i = 0; i < CPR_MAX; i++)
            if (U.flights[i].life) {
                int j = U.flights[i].life, slot = cpr_in_team(U.flights[i].id[0]);
                if (slot >= 0) {
                    int x = 126 + (96 + U.flights[i].x) * j / 28;
                    int y = 117 + slot * CARD_H;
                    y += (413 - y) * j / 28 - (28 - j) * j / 4;
#ifdef CPR_BOARD_G32S107
                    /* Repaint only the opaque cards intersected by this spark. */
                    if (x - 4 < 132)
                        cpr_hud |= cpr_card_at(y - 4) | cpr_card_at(y + 4);
#endif
                    spark(x, y, 4, AMBER);
                }
            }
        if (M.wheel) {
            box(365, 222, 124, 24, AMBER, INK);
            center(427, 226, prizes[wheel_slot()], AMBER);
        }
    }
    if (cpr_hud & HUD_MAG)
        magazine();
    if (cpr_hud & HUD_PARTY)
        left();
    if (cpr_hud & HUD_TICKET)
        ticket_dispenser();
    if (cpr_hud & HUD_FUNDS)
        funds();
    if (cpr_hud & HUD_STATUS)
        right();
    if (cpr_hud & HUD_BAG)
        inventory();
    if (cpr_hud & HUD_REWARDS)
        rewards();
}
