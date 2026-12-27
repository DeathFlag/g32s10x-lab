#include "cpr_scene.h"

static const Color tokens[] = {0xff8746, 0xc2deff, 0xffd044};
static void coin(int x, int y, int r, Color c) {
    oval(x, y + 1, r, r, 0x4b2022);
    oval(x, y - 1, r, r, mix(c, WHITE, 118));
    oval(x, y, r - 1, r - 1, c);
    oval(x, y, r - 3, r - 3, mix(c, 0x68202c, 92));
    oval(x + 1, y + 1, r - 4, r - 4, c);
    line(x - r + 3, y - 2, x - 2, y - r + 2, 1, WHITE);
}
void portrait(int x, int y, int id) {
    Color c = classes[id], dark = mix(c, 0x231332, 145);
    int mage = id == 2 || id == 3 || id == 9;
    oval(x, y + 1, 14, 14, dark);
    oval(x, y - 2, 12, 11, c);
    oval(x + 2, y + 3, 10, 8, mage || id == 5 ? 0xffdda1 : 0x281933);
    for (int j = -1; j <= 1; j += 2) {
        int u = x + 2 + j * 4;
        line(u - j * 2, y + 3, u + j * 2, y + 1, 2, mage || id == 5 ? INK : ICE);
        line(x + 2 + j * 8, y - 2, x + j * 11, y + 9, 4, c);
        if (id == 1 || id == 11 || id == 10)
            line(x + j * 8, y - 7, x + j * 14, y - 14, 3, AMBER);
        if (id == 5) {
            oval(x + j * 6, y - 11, 4, 7, WHITE);
            oval(x + j * 6, y - 11, 2, 5, PINK);
        }
    }
    line(x - 9, y - 4, x + 9, y - 5, 3, mix(c, WHITE, 90));
    if (id == 0 || id == 6 || id == 10)
        line(x + 1, y - 12, x + 2, y + 5, 3, WHITE);
    else if (id == 3 || id == 4 || id == 7) {
        line(x - 11, y - 1, x + 1, y - 12, 4, dark);
        line(x + 1, y - 12, x + 12, y - 2, 4, dark);
    } else if (id == 8) {
        oval(x - 3, y, 4, 4, AMBER);
        oval(x + 7, y, 4, 4, ICE);
    } else
        spark(x + 1, y - 7, 3, AMBER);
}
void emblem(int x, int y, int type) {
    switch (type) {
    case 0:
        for (int j = 0; j < 12; j++) {
            int w = 6 + j / 3;
            rect(x - w, y + j - 6, w * 2, 1, j < 4 ? 0xffef8c : 0xffac23);
            rect(x + w - 4, y + j - 6, 4, 1, 0xcd5a12);
        }
        rect(x - 10, y + 6, 20, 2, 0x904016);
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
        oval(x, y + 1, 9, 10, 0x8aa9fb);
        oval(x - 1, y - 2, 7, 6, 0xe0f4ff);
        oval(x + 3, y + 2, 3, 2, ICE);
        oval(x - 3, y + 5, 2, 2, 0x748def);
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
            rect(x, y + j, w + 1, 1, 0x287ae8);
            rect(x - w, y + j, w, 1, ICE);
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
// Limit a value to four glyphs on the narrowest plates. decimal() writes
// the terminator at offset 11, leaving one extra byte for the suffix.
static const char *short_amount(char buf[13], int n) {
    int divisor = n >= 1000000 ? 1000000 : n >= 10000 ? 1000 : 1;
    const char *value = decimal(buf, n / divisor);
    if (divisor != 1) {
        buf[11] = divisor == 1000 ? 'K' : 'M';
        buf[12] = 0;
    }
    return value;
}
static void magazine(void) {
    if (P.mode == ARCADE) {
        plate(3, 3, 269, 36, 10, 0x697287, 0x26334a);
        label(14, 8, "目标", WHITE);
        label(50, 8, "1,000,000", AMBER);
        bar(13, 25, 130, 7, M.bank, 1000000, MINT);
        coin(164, 21, 11, AMBER);
        number(181, 13, M.bank, AMBER);
        return;
    }
    plate(4, 3, 271, 37, 10, 0xb36c35, 0x7e4029);
    plate(8, 6, 93, 29, 7, 0xf4b45b, 0x673526);
    if (P.mode == ADVENTURE) {
        int x = number(label(17, 13, "关卡 ", WHITE), 13, 1 + P.stage / 5, AMBER);
        number(label(x, 13, "-", AMBER), 13, 1 + P.stage % 5, AMBER);
    } else if (P.mode == TOWER) {
        char buf[13];
        int x = label(15, 13, "层", WHITE);
        label(x, 13, P.floor < 10000000 ? decimal(buf, P.floor) : short_amount(buf, P.floor), AMBER);
    } else
        center(55, 13, "首领挑战", WHITE);
    label(number(107, 13, M.loaded, AMBER), 13, "/13", WHITE);
    plate(154, 6, 115, 26, 5, 0x99563c, 0x251528);
    for (int i = 0; i < M.loaded; i++)
        coin(166 + i * 7, 19, 9, tokens[M.ammo[i]]);
    bar(156, 31, 110, 4, M.loaded == MAG ? 16 : M.reload,
        16 - 4 * P.talent[AUTO] - P.talent[NOZZLE], ICE);
}
static void left(void) {
    Color on = 0x45ffc1;
    if (P.mode == ARCADE) {
        const char *title[] = {"JP1", "JP2", "JP3", "ALL"};
        for (int i = 0; i < 4; i++) {
            if (!(cpr_paint & (HUD_CARD0 << i)))
                continue;
            int y = 53 + 57 * i, hot = (U.prize_time && i == M.lamp) || (i == 3 && U.shock);
            Color c = i == 3 ? 0xe859ff : 0xffac25;
            plate(5, y, 149, 47, 14, hot ? WHITE : 0xccc8ea, 0x403a54);
            plate(9, y + 4, 141, 38, 11, mix(c, WHITE, 110), c);
            caption(32, y + 15, title[i], i == 3 ? WHITE : 0xfff6b2, 1, 32);
            if (M.pools[i] < 100000)
                led(59, y + 12, M.pools[i], M.pools[i] < 10000 ? 4 : 5, hot ? WHITE : on);
            else {
                plate(49, y + 8, 85, 29, 6, 0x493943, 0x1a1224);
                number(55, y + 15, M.pools[i], on);
            }
            if (M.pools[i] < 10000)
                oval(136, y + 23, 4, 4, (int)(G.frame / 6 % 5) == i ? WHITE : 0x663846);
        }
        return;
    }
    for (int i = 0; i < PARTY; i++) {
        if (!(cpr_paint & (HUD_CARD0 << i)))
            continue;
        int id = P.team[i], y = PARTY_Y + i * CARD_H;
        if (id == HEROES) {
            plate(8, y + 7, 116, 32, 9, 0x935e40, 0x4a2e32);
            center(66, y + 15, i < cpr_limit_party() ? "+ 空席" : "研究扩编", WHITE);
            continue;
        }
        Hero *h = &P.hero[id];
        if (!h->hp)
            cpr_portrait_base(10, y + 6);
        Color rim = U.hit[id] ? 0xff5644 : quality[rarity[id]];
        plate(18, y + 2, 114, 43, 10, 0xb87744, 0x713e2b);
        line(48, y + 21, 125, y + 20, 1, 0xd88544);
        label(51, y + 5, hero_names[id], h->hp ? WHITE : MUTED);
        bar(42, y + 22, 91, 9, h->hp, cpr_hp(id), 0xfa3456);
        if (h->shield)
            bar(46, y + 32, 79, 5, h->shield, cpr_hp(id), ICE);
        for (int k = 0; k < 3; k++)
            rect(90 + 10 * k, y + 38, 8, 3, k < h->combo ? AMBER : 0x281727);
        oval(25, y + 21, 21, 21, 0x3a1b26);
        oval(25, y + 20, 20, 20, mix(rim, AMBER, 128));
        oval(25, y + 21, 18, 18, 0x291c33);
        portrait(25, y + 21, id);
        if (!h->hp)
            tint(10, y + 6, 31, 31, INK, 21);
        int k = U.pulse[id], x = 57, wage = cpr_wage(id);
        char pay[6];
        int m = 0;
        if (h->pay > 9)
            pay[m++] = (char)('0' + h->pay / 10);
        pay[m++] = (char)('0' + h->pay % 10);
        pay[m++] = '/';
        if (wage > 9)
            pay[m++] = (char)('0' + wage / 10);
        pay[m++] = (char)('0' + wage % 10);
        pay[m] = 0;
        int r = 4 + 9 * m / 2;
        if (k)
            oval(x, y + 39, r + 1 + k / 4, 12 + k / 8, mix(AMBER, WHITE, k * 10));
        oval(x, y + 39, r, 12, k ? WHITE : 0xffcf60);
        oval(x, y + 39, r - 2, 10, k ? 0xffcc23 : 0xb46611);
        caption(x, y + 30, pay, k ? AMBER : WHITE, 1, 32);
        if (k > 6)
            spark(x + r - 1, y + 29, 3, WHITE);
        oval(85, y + 39, 4, 4, tokens[i % 3]);
    }
}
static void ticket_dispenser(void) {
    if (P.mode == ARCADE)
        return;
    int y = TICKET_Y + 6;
    plate(2, y, 133, 70, 11, 0xbf8050, 0x643742);
    plate(6, y + 4, 125, 60, 8, 0xe6b369, 0x462332);
    caption(44, y + 6, "TICKET", AMBER, 1, 32);
    for (int i = 0; i < 10; i++)
        rect(12 + i * 7, y + 22, 5, 4, i < M.ticket ? MINT : 0x84624f);
    led(16, y + 33, M.issued, 4, 0x28ffb7);
    plate(86, y + 27, 39, 20, 5, AMBER, 0x170e1c);
    int h = U.paper ? cpr_limit(9 + (57 - U.paper) * 2, 10, 54) : 29;
    rect(94, y + 37, 23, h, 0xffe3a4);
    for (int j = 2; j < h; j += 5)
        rect(97, y + 37 + j, 17, 2, 0xc17946);
    for (int i = 0; i < 4; i++)
        rect(96 + i * 6, y + 36 + h, 3, 2, 0xffe3a4);
    stud(115, y + 14);
}
static void funds(void) {
    if (P.mode == ARCADE) {
        plate(768, 43, 81, 51, 12, 0xa3dcff, 0x2673e4);
        oval(792, 68, 12, 12, WHITE);
        oval(792, 68, 8, 8, 0x16306b);
        oval(790, 66, 4, 4, ICE);
        for (int j = 0; j < 7; j++)
            rect(801 + j, 65 - j, 1, 6 + 2 * j, WHITE);
        center(827, 60, M.camera ? "全景" : "特写", WHITE);
        return;
    }
    plate(646, 42, 203, 28, 9, 0xbf7548, 0x4a2b34);
    coin(662, 56, 8, AMBER);
    number(675, 48, P.gold, AMBER);
    for (int i = -6; i <= 6; i++) {
        int w = 7 - (i < 0 ? -i : i);
        rect(759 - w, 56 + i, w, 1, WHITE);
        rect(759, 56 + i, w, 1, LILAC);
    }
    number(770, 48, P.gems, LILAC);
}
static void monster_face(int x, int y, int r, Color c, int type) {
    oval(x, y + 2, r, r, 0x35152d);
    oval(x, y, r, r, 0xd59263);
    oval(x, y, r - 3, r - 3, 0x4b213b);
    for (int d = -1; d <= 1; d += 2) {
        line(x + d * r / 2, y - 5, x + d * r, y - r, 5, 0x8c5253);
        line(x + d * r / 2, y - 5, x + d * r, y - r - 2, 2, WHITE);
    }
    oval(x, y, r - 6, r - 6, c);
    oval(x - 2, y + 4, r - 8, r / 2, 0x321831);
    for (int d = -1; d <= 1; d += 2) {
        line(x - 2 + 3 * d, y + 3, x - 2 + d * (r / 2), y - 2, 3, 0xffe868);
        line(x + d * 5, y + r / 2 - 1, x + d * 6, y + r / 2 + 2, 2, WHITE);
    }
    if (type % 3 == 1)
        spark(x - 2, y - 9, 4, AMBER);
    else
        line(x - 6, y - r + 5, x - 2, y - 4, 4, mix(c, WHITE, 111));
}
static void right(void) {
    if (P.mode == ARCADE)
        return;
    int boss = cpr_boss();
    if (boss >= 0) {
        const char *tags[] = {"高甲", "狂暴", "夺金", "再生"};
        plate(639, 78, 209, 59, 12, 0xaf6149, 0x65202b);
        monster_face(641, 106, 32,
                     boss == 7   ? AMBER
                     : boss == 5 ? MUTED
                     : boss == 8 ? LILAC
                                 : 0xd14749,
                     boss);
        label(678, 83, bosses[boss], WHITE);
        label(798, 83,
              B.angry     ? "狂暴"
              : B.frost   ? "冰封"
              : B.poison  ? "中毒"
              : B.burn    ? "灼烧"
              : boss >= 5 ? tags[boss - 5]
                          : "首领",
              AMBER);
        bar(674, 101, 164, 18, B.hp[0], B.max, 0xcc183b);
        if (B.max < 100000000) {
            int x = number(680, 102, B.hp[0], WHITE);
            number(label(x, 102, "/", MUTED), 102, B.max, WHITE);
        } else {
            char buf[13];
            int x = label(680, 102, short_amount(buf, B.hp[0]), WHITE);
            label(label(x, 102, "/", MUTED), 102, short_amount(buf, B.max), WHITE);
        }
        bar(680, 122, 149, 6, B.charge, 300, PEACH);
    } else {
        for (int i = 0; i < MONSTERS; i++) {
            int y = 91 + i * 79;
            plate(740, y, 109, 46, 9, 0xa55246, 0x631f2c);
            monster_face(741, y + 21, 20, (Color[]){0x8a46da, 0xfa5d32, 0x51dc8f}[i], i);
            number(765, y + 4, B.hp[i], WHITE);
            bar(761, y + 22, 79, 10, B.hp[i], B.max, 0xfb3354);
            bar(765, y + 34, 68, 5, B.charge, 300, PEACH);
        }
    }
}
static void inventory(void) {
    if (P.mode == ARCADE)
        return;
    for (int i = 0; i < 2; i++)
        plate(734 + i * 59, 414, 55, 59, 12, 0xf1c36a, 0x86512f);
    oval(761, 436, 16, 16, 0xc9553b);
    oval(761, 433, 15, 14, WHITE);
    oval(756, 427, 6, 4, 0xffffff);
    label(739, 452, "x", WHITE);
    number(748, 452, cpr_limit(P.tickets, 0, 9999), AMBER);
    plate(809, 420, 23, 16, 4, AMBER, 0x4f2733);
    plate(801, 426, 39, 34, 6, 0xe29945, 0xa75329);
    rect(803, 437, 35, 5, 0x572632);
    rect(816, 435, 9, 12, AMBER);
    rect(819, 438, 3, 6, WHITE);
    if (U.new_gear)
        oval(840, 422, 5, 5, PINK);
}
static void award_screen(int y) {
    static const char *titles[] = {"COIN", "TOWER", "JP1", "JP2", "JP3", "ALL", "CHASE", "DROP"};
    cpr_rays(y);
    caption(427, y - 52, titles[M.award], 0xffea9d, 2, 32);
    char buf[12];
    caption(427, y - 16, decimal(buf, M.award_total), AMBER, 2, 32);
    coin(369, y + 34, 10, AMBER);
    caption(438, y + 25, decimal(buf, M.payout_queue), WHITE, 1, 32);
}
static void mini_screen(int y) {
    if (M.game == CHASE) {
        int lit = (M.chase_prize + M.spinning * M.spinning / 170) % 8;
        for (int i = 0; i < 8; i++) {
            int x = 427 + (int)(62 * cpr_sine(i*45));
            int v = y - (int)(36 * cpr_sine(i*45+90));
            oval(x, v, 13, 13, i == lit ? AMBER : STEEL);
            char buf[12];
            center(x, v-8, decimal(buf, chase_values[i]),
                   i == lit ? INK : WHITE);
        }
        center(427, y-8, "CHASE", MINT);
    } else {
        for (int i = 0; i < 3; i++) {
            int x = 375 + 52*i;
            plate(x - 22, y - 51, 44, 77, 8, M.ball_lane == i ? AMBER : 0x9b543a, 0x542336);
            center(x, y-45, i == 0 ? "x1" : i == 1 ? "x2" : "x3", WHITE);
            oval(x-6, y-7, 4, 4, ICE);
            oval(x+6, y-7, 4, 4, ICE);
            if (M.ball_lane == i && M.balls < 5)
                coin(x, y - 24 + M.ball_y / 9, 6, AMBER);
        }
        number(label(394, y+29, "Get ", WHITE), y+29, M.get, AMBER);
    }
}
void cpr_reels(void) {
    if (P.mode != ARCADE)
        return;
    for (int i = 0; i < 8; i++) {
        Screen p = screen_at(vec(22.5f + 45*i, 18, CPR_LANE_Z));
        cpr_overlay(p.x - 13, p.y - 12, 27, 25);
        oval(p.x, p.y, 13, 12, M.collection & (1 << i) ? AMBER : INK);
        emblem(p.x, p.y, i);
    }
    int y = screen_at(vec(180, 22, 221)).y;
    if (M.arcade_spins && y > 91) {
        char buf[12];
        cpr_overlay(380, y - 84, 94, 18);
        caption(427, y - 83, decimal(buf, M.arcade_spins), AMBER, 1, 32);
    }
    if (y + 50 < VIEW_Y)
        return;
    cpr_overlay(332, y - 56, 191, 115);
    if (!M.spinning && !M.line_time && (M.display_time || M.payout_queue)) {
        award_screen(y);
        return;
    }
    if (M.spinning && M.game != REELS) {
        mini_screen(y);
        return;
    }
    for (int j = 0; j < 9; j++) {
        int x = 427 + (j % 3 - 1) * 48, v = y + (j / 3 - 1) * 27 - 14;
        box(x - 23, v - 13, 46, 26, M.spinning > 18 ? AMBER : 0xb56832, 0x76251c);
        emblem(x, v, M.slots[j]);
    }
    for (int i = 0; i < 8; i++)
        if (M.lines & (1 << i)) {
            int x = i < 3 ? 379 : i < 6 ? 427 + (i - 4) * 48 : i == 6 ? 379 : 475;
            int v = y - 41 + (i < 3 ? i * 27 : 0);
            int u = i < 3 ? 475 : i < 6 ? x : 854 - x, w = i < 3 ? v : y + 13;
            line(x, v, u, w, 4, 0xff9d14);
            line(x, v, u, w, 1, WHITE);
        }
    for (int i = 0; i < 8; i++) {
        int x = 343 + i * 22;
        int lit = M.collection & (1 << i);
        Color c = (Color[]){AMBER, PEACH, PINK, MINT, WHITE, LILAC, 0xe88136, ICE}[i];
        oval(x + 8, y + 34, 8, 6, lit ? AMBER : 0x231328);
        oval(x + 8, y + 34, 6, 5, c);
        if (i == 1 || i == 3)
            rect(x + 6, y + 27, 5, 4, c);
        if (i == 2 || i == 4)
            for (int j = -1; j <= 1; j += 2)
                rect(x + 7 + j * 2, y + 33, 2, 3, i == 2 ? WHITE : 0x82a4ff);
        if (i == 5 || i == 7)
            spark(x + 8, y + 34, 3, WHITE);
        if (i == 0 || i == 6)
            rect(x + 2, y + 34, 13, 2, i == 6 ? AMBER : WHITE);
        char buf[12];
        caption(x + 8, y + 40, decimal(buf, M.lanes[i]), M.collection & (1 << i) ? AMBER : WHITE, 1,
                32);
    }
}
static void rewards(void) {
    if (P.mode == ARCADE)
        return;
    for (int j = 0; j < 76; j++) {
        int n = j / 5;
        rect(242 + n, 404 + j, 340 - 2 * n, 1,
             j < 4         ? 0xe5a257
             : j % 11 == 3 ? 0x7e412f
                           : 0x522535);
        rect(246 + n, 408 + j, 332 - 2 * n, 1, j % 8 == 0 ? 0x884528 : 0x693030);
    }
    plate(349, 398, 122, 29, 10, 0xc47a35, 0x532335);
    caption(410, 393, "BONUS", AMBER, 2, 32);
    for (int i = 0; i < 5; i++) {
        int x = 260 + 57 * i, lit = i == M.spin_index && (M.spinning || U.flash_gate);
        Color c = (Color[]){0x5365d9, 0xa45527, 0x218e97, 0xa33457, 0xa26321}[i];
        plate(x, 426, 56, 47, 5, lit ? WHITE : 0xe49b30, lit ? 0xef742e : c);
        int u = x + 28;
        oval(u, 440, 10, 10, mix(c, INK, 90));
        if (i == 0 || i == 3) {
            line(u + 3, 432, u - 4, 440, 3, WHITE);
            line(u - 4, 440, u + 4, 440, 3, AMBER);
            line(u + 4, 440, u - 3, 448, 3, WHITE);
        } else if (i == 1) {
            line(u - 6, 434, u + 6, 446, 3, WHITE);
            line(u - 6, 446, u + 6, 434, 3, AMBER);
        } else if (i == 2)
            spark(u, 440, 7, MINT);
        else
            coin(u, 440, 8, AMBER);
        center(u, 452, ((const char *[]){"雷击", "震台", "鼓舞", "狂暴", "币雨"})[i], WHITE);
    }
    for (int i = 0; i < 6; i++) {
        int x = i < 3 ? 276 + 25 * i : 490 + 24 * (i - 3);
        oval(x, 416, 5, 5, M.jp * 6 > 100 * i ? AMBER : 0x331724);
        oval(x - 1, 414, 2, 2, M.jp * 6 > 100 * i ? WHITE : 0xac6542);
    }
    for (int j = 0; j < 47; j++) {
        int dx = j / 7;
        rect(553 - dx, 427 + j, 51, 1, 0xffb421);
        if (j > 3 && j < 43)
            rect(557 - dx, 427 + j, 43, 1, 0x753322);
    }
    led(561, 439, cpr_limit(M.spins + !!M.spinning, 0, 99), 2, 0x45ffc1);
    stud(255, 414);
    stud(570, 414);
}
static void impacts(void) {
    // Coalesce simultaneous hits by victim and crit class. A six-person
    // volley can never generate an unreadable stack of overlapping glyphs.
    int amount[MONSTERS][2] = {{0}}, life[MONSTERS][2] = {{0}};
    for (int j = 0; j < 24; j++) {
        Effect f = U.fx[j];
        if (!f.life)
            continue;
        int k = !!f.critical;
        int *sum = &amount[f.target][k];
        *sum += cpr_limit(f.amount, 0, 999999999 - *sum);
        if (life[f.target][k] < f.life)
            life[f.target][k] = f.life;
    }
    for (int i = 0; i < MONSTERS; i++)
        for (int k = 0; k < 2; k++) {
            int n = amount[i][k], t = life[i][k];
            if (!t)
                continue;
            Screen p = cpr_target(i);
            int boss = cpr_boss() >= 0;
            int x = p.x + (k ? 22 : -31);
            int y = p.y - (32 - t) / 2 - (k ? 35 : 26);
            char buf[13];
            const char *value = short_amount(buf, n);
            if (boss) {
                x = p.x + (k ? 29 : -32);
                y = (k ? 148 : 157) - (32 - t) / 3;
            } else {
                // Four glyphs at 1x and 2x require 54 pixels between centres,
                // plus both one-pixel outlines and a gap on the middle ledge.
                int normal = cpr_limit(p.x - 31, 615, 625);
                x = k ? cpr_limit(p.x + 22, normal + 57, 683) : normal;
            }
            cpr_overlay(x - 38, y - 1, 76, 34);
            caption(x, y, value, k ? 0xff7329 : 0xfffaff, k ? 2 : 1, cpr_limit(t * 4, 1, 32));
        }
    if (M.combo_time) {
        char buf[12];
        cpr_overlay(532, 37, 94, 45);
        caption(579, 38, decimal(buf, M.combo), 0xffc335, M.combo < 1000 ? 2 : 1, 32);
        caption(579, 65, "COMBO", AMBER, 1, 32);
    }
}
void cpr_machine(void) {
    if (U.tab)
        return;
    if (P.mode != ARCADE && (M.trigger_lock || M.loaded < MAG || P.gold < multipliers[M.multi])) {
        int supply = !M.trigger_lock && M.loaded && P.gold >= multipliers[M.multi];
        // Keep reload feedback next to the magazine, clear of the hinges.
        cpr_overlay(280, 5, 46, 35);
        tint(280, 5, 46, 35, 0x36162a, 16);
        if (supply) {
            coin(303, 18, 10, AMBER);
            spark(313, 10, 4, WHITE);
        } else {
            oval(303, 14, 8, 9, WHITE);
            oval(303, 14, 5, 6, 0x633040);
            plate(291, 13, 24, 16, 3, 0xffe1ac, PEACH);
            rect(301, 17, 4, 7, 0x4b2332);
        }
        int duration = 14 - 2 * P.talent[NOZZLE] - P.cleared / 5;
        bar(287, 34, 32, 4, M.trigger_lock ? duration - M.trigger_lock : M.reload,
            M.trigger_lock ? duration : 16 - 4 * P.talent[AUTO] - P.talent[NOZZLE], ICE);
    }
    Screen g = screen_at(vec(cpr_gate(&D), 32, CPR_GATE_Z));
    cpr_overlay(g.x - 24, g.y - 17, 48, 31);
    caption(g.x, g.y - 16, "BONUS", U.flash_gate ? WHITE : AMBER, 1, 32);
    caption(g.x, g.y - 3, "SPIN", WHITE, 1, 32);
    if (P.mode != ARCADE) {
        impacts();
        if (M.wheel && (!U.banner || U.notice == prizes[WHEEL])) {
            cpr_overlay(677, 371, 158, 32);
            plate(677, 371, 158, 29, 10, AMBER, 0x541e32);
            center(756, 377, prizes[wheel_slot()], WHITE);
        }
    }
    if (U.banner && U.notice && !U.shock && U.notice != prizes[WHEEL]) {
        if (P.mode == ARCADE)
            cpr_overlay(0, 303, 203, 28);
        else
            cpr_overlay(614, 370, 240, 28);
    }
    cpr_widgets();
    if (cpr_paint & HUD_MAG)
        magazine();
    if (cpr_paint & HUD_PARTY)
        left();
    if (cpr_paint & HUD_TICKET)
        ticket_dispenser();
    if (cpr_paint & HUD_FUNDS)
        funds();
    if (cpr_paint & HUD_STATUS)
        right();
    if (cpr_paint & HUD_BAG)
        inventory();
    if (cpr_paint & HUD_REWARDS)
        rewards();
}
