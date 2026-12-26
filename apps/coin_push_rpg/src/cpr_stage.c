#include "cpr_draw.h"

static int tick(void) { return (int)(G.frame % 360); }
static int hx(int pos) { return pos < 3 ? 150 : 58; }
static int hy(int pos) { return 81 + pos % 3 * 60; }

static void landscape(void) {
    int region = P.mode == ADVENTURE ? P.stage / 5 : P.mode == ARCADE ? 1 : 4;
    const Color top[] = {0x342b78, 0x483069, 0x831d48, 0x152c66, 0x211649};
    const Color glow[] = {0xff987b, 0xffb05c, 0xffcf7b, 0x71efff, 0xb15ddc};
    Color sky = top[region], haze = glow[region];
    grad(0, 34, 480, 166, sky, haze);
    for (int i = 0; i < 65; i++) {
        int x = (i * 179 + 45) % 480, y = 37 + i * i * 13 % 68;
        if (i % 9 == 0)
            spark(x, y, 2 + (i + tick() / 10) % 3, WHITE);
        else
            rect(x, y, 2, 2, mix(sky, WHITE, 100 + i % 4 * 35));
    }
    for (int j = -39; j <= 39; j++) {
        int r = (int)cpr_root((float)(39 * 39 - j * j));
        if (j < 8 || j % 6 > 1)
            rect(254 - r, 113 + j, 2 * r + 1, 1, mix(0xfff6cc, haze, (j + 39) * 3));
    }
    for (int i = 0; i < 22; i++) {
        int x = (i * 67 + tick() / 9) % 560 - 50, y = 80 + (i * 37) % 72;
        rect(x, y, 21 + i % 5 * 12, 2, mix(haze, WHITE, 70));
        rect(x + 9, y - 3, i % 4 * 10, 3, mix(haze, WHITE, 95));
    }
    for (int j = 0; j < 3; j++) {
        Color a = mix(haze, sky, 135 + j * 50), b = mix(a, INK, 75);
        for (int i = 0; i < 480; i += 3) {
            int y =
                150 + j * 26 + (int)(16 * cpr_sine(i * 2 + 130 * j) + 12 * cpr_sine(i * 3 + 43 * j));
            rect(i, y, 3, 235 - y, a);
            rect(i, y + 4 + (i % 23) / 3, 3, 230 - y, b);
        }
    }
    for (int i = 0; i < 17; i++) {
        int x = i * 31 - 10, y = 125 + i * i * 7 % 68;
        if (x > 168 && x < 295)
            y += 44;
        rect(x - 4, y, 13, 230 - y, 0x302753);
        for (int j = 1; j <= 5; j++) {
            rect(x - 4 * j, y + j * 8, 8 * j, 9, 0x252043);
            rect(x - 4 * j, y + j * 8, 4 * j, 3, 0x493567);
        }
    }
    for (int i = 0; i < 24; i++) {
        int x = i * 21, y = 220 + (i % 3) * 2;
        rect(x, y, 20, 28, 0x161933);
        rect(x, y, 20, 4, 0x65659c);
        rect(x, y + 4, 17, 3, 0x353967);
        if (i % 4 == 1) {
            rect(x + 6, y + 9, 7, 13, 0x6d4554);
            rect(x + 7, y + 10, 5, 7, AMBER);
        }
    }
}
static void sprite(int x, int y, int scale, const char *const rows[], int h, const Color *palette) {
    for (int j = 0; j < h; j++) {
        const char *s = rows[j];
        for (int i = 0; s[i]; i++)
            if (s[i] != '.')
                rect(x + i * scale, y + j * scale, scale, scale, palette[s[i] - '0']);
    }
}
void hero_sprite(int x, int y, int id, int s) {
    static const char *const body[] = {
        ".....000000....", "...003334430...", "..03322222430..", ".0332222222230.", ".0322111111220.",
        ".0221555555520.", ".0121550550500.", ".011565055050..", "..0105555550...", "..02201111020..",
        ".0233214412230.", "01233224423220.", "0112201110120..", "000011200210...", "...0000.0000..."};
    Color c = classes[id],
          pal[] = {INK, mix(c, INK, 141), c, mix(c, WHITE, 110), WHITE, 0xffdbab, 0xff965e};
    x -= 7 * s;
    y -= 7 * s;
    if (id == 5 || id == 11) {
        for (int i = 0; i < 2; i++) {
            rect(x + (4 + 5 * i) * s, y - 4 * s, 3 * s, 6 * s, INK);
            rect(x + (5 + 5 * i) * s, y - 3 * s, s, 5 * s, id == 5 ? WHITE : AMBER);
        }
    }
    sprite(x, y, s, body, 15, pal);
    if (id == 0 || id == 10 || id == 8) {
        rect(x + 9 * s, y + 8 * s, 7 * s, 6 * s, INK);
        rect(x + 10 * s, y + 9 * s, 5 * s, 4 * s, c);
        rect(x + 12 * s, y + 9 * s, s, 4 * s, WHITE);
        rect(x + 4 * s, y + 4 * s, 9 * s, s, AMBER);
    } else if (id == 2 || id == 3 || id == 9) {
        rect(x + 14 * s, y + 5 * s, s, 10 * s, 0xc77b42);
        oval(x + 14 * s, y + 5 * s, 2 * s, 2 * s, INK);
        spark(x + 14 * s, y + 5 * s, 2 * s, id == 2 ? MINT : AMBER);
        if (id == 3)
            for (int i = 0; i < 5; i++)
                rect(x + (5 - i) * s, y + (i - 3) * s, (3 + i * 2) * s, s, c);
        if (id == 2) {
            rect(x + 6 * s, y + s, s, 4 * s, PINK);
            rect(x + 5 * s, y + 2 * s, 3 * s, s, PINK);
        }
    } else if (id == 4) {
        line(x + 14 * s, y + 5 * s, x + 17 * s, y + 10 * s, s, AMBER);
        line(x + 17 * s, y + 10 * s, x + 14 * s, y + 14 * s, s, AMBER);
        rect(x + 12 * s, y + 10 * s, 7 * s, s, WHITE);
    } else {
        line(x + 12 * s, y + 11 * s, x + 17 * s, y + 4 * s, 3 * s, INK);
        line(x + 12 * s, y + 11 * s, x + 17 * s, y + 4 * s, s, id == 7 ? LILAC : WHITE);
        if (id == 1)
            rect(x + 14 * s, y + 3 * s, 5 * s, 4 * s, ICE);
        if (id == 6)
            line(x + 8 * s, y + 13 * s, x + 21 * s, y, 2, ICE);
    }
}
static void beast(int x, int y, int s, int kind) {
    static const char *const head[] = {
        "00...............00", "030....00000....030", "0320000222220000230", "0122223333322222210",
        ".01213344433221210.", ".01112223322211110.", "..012111221111210..", ".01210501110501210.",
        ".01210550005501210.", ".01110001110001110.", "..011266666662110..", "...0124666664210...",
        "..012446404644210..", ".01212200000221210.", ".01012233333221010.", "..001112222211100..",
        "...0111000001110...", "...0000.....0000..."};
    Color skins[] = {0x34b783, 0xe27041, 0xff5671, 0x4aa0ff, 0xcc5af5,
                     0x869cb6, 0xed4152, 0xffb730, 0x55dac9};
    Color c = skins[kind],
          pal[] = {0x140e2b, mix(c, INK, 140), c, mix(c, WHITE, 84), WHITE, AMBER, 0x340f33};
    oval(x, y + 8 * s, s * 10, s, 0x241637);
    if (s > 3) {
        for (int d = -1; d <= 1; d += 2) {
            for (int i = 0; i < 8; i++) {
                int u = x + d * (8 + i) * s, v = y - (5 - i / 3) * s;
                int h = (12 - i + i % 3) * s;
                rect(u, v, s, h, INK);
                rect(u, v + s, s, h - 2 * s, pal[1]);
                rect(u, v + s, s, s, c);
            }
            if (kind == 8)
                beast(x + d * 53, y - 35, 2, kind);
        }
        if (kind == 7 || kind == 4) {
            for (int j = 0; j < 3; j++)
                rect(x - 15 + j * 13, y - 58, 6, 20, AMBER);
            rect(x - 15, y - 47, 33, 8, AMBER);
        }
    }
    sprite(x - 9 * s, y - 9 * s, s, head, 18, pal);
    if (kind == 5)
        for (int i = -1; i <= 1; i += 2)
            box(x + i * 49 - 12, y + 13, 25, 28, INK, c);
}
static void combat(void) {
    int boss = cpr_boss();
    box(9, 38, 179, 25, STEEL, INK);
    label(17, 43,
          P.mode == ADVENTURE   ? regions[P.stage / 5]
          : P.mode == CHALLENGE ? "竞技场"
                                : "无尽之塔",
          ICE);
    if (P.mode == ADVENTURE)
        number(label(102, 43, "波次 ", MUTED), 43, B.wave + 1, AMBER);
    else
        label(114, 43, "精英", AMBER);
    for (int i = 0; i < PARTY; i++) {
        int x = hx(i), y = hy(i), id = P.team[i];
        if (id == HEROES) {
            if (i < cpr_limit_party())
                oval(x, y + 9, 19, 4, STEEL);
            continue;
        }
        Hero *h = P.hero + id;
        Color q = quality[rarity[id]];
        oval(x, y + 13, 24, 5, INK);
        if (h->shield) {
            oval(x, y, 23, 20, MINT);
            oval(x, y, 21, 18, 0x296876);
        }
        if (h->hp)
            hero_sprite(x, y + (int)(2 * cpr_sine(tick() * 4 + 50 * i)), id, 2);
        else
            center(x, y - 8, "休整", MUTED);
        for (int d = -1; d <= 1; d += 2) {
            rect(x + d * 26, y - 15, 2, 30, q);
            rect(x + (d < 0 ? -26 : 21), y - 16, 7, 2, q);
        }
        bar(x - 26, y + 16, 54, 6, h->hp, cpr_hp(id), MINT);
        bar(x - 26, y + 22, 54, 6, h->pay, cpr_wage(id), AMBER);
        for (int k = 0; k < h->combo; k++)
            rect(x + 30, y + 9 - 6 * k, 4, 4, AMBER);
    }
    if (B.rest) {
        big(352, 122, cpr_enemy_count() ? "休整" : "胜利", AMBER);
        return;
    }
    if (boss >= 0) {
        beast(359, 148 + (int)(3 * cpr_sine(tick() * 3)), 5, boss);
        box(251, 39, 216, 47, PINK, INK);
        label(261, 45, bosses[boss], WHITE);
        const char *mech[] = {"高甲", "狂暴", "夺金", "再生"};
        label(353, 45, B.frost ? "冰封" : boss >= 5 ? mech[boss - 5] : "首领", B.frost ? ICE : PINK);
        if (B.poison)
            number(label(406, 45, "毒", MINT), 45, B.poison, MINT);
        bar(260, 64, 197, 9, B.hp[0], B.max, PINK);
        bar(260, 74, 197, 6, B.charge, 300, AMBER);
        if (B.charge > 230) {
            box(293, 203, 132, 27, PINK, INK);
            center(359, 209, "! 技能预警 !", PINK);
        }
    } else
        for (int i = 0; i < 3; i++)
            if (B.hp[i]) {
                int x = 327 + (i % 2) * 82, y = 95 + 53 * i;
                beast(x, y + (int)(3 * cpr_sine(tick() * 4 + 70 * i)), i == 1 ? 3 : 2,
                      (i + P.stage) % 5);
                bar(x - 26, y + (i == 1 ? 29 : 20), 53, 6, B.hp[i], B.max, PINK);
            }
    if (B.burn)
        for (int i = 0; i < 12; i++)
            spark(311 + i * 9, 191 - (tick() + i * 23) % 39, 4, PEACH);
    for (int i = 0; i < 24; i++) {
        Effect *e = U.fx + i;
        if (!e->life)
            continue;
        int pos = cpr_in_team(e->id);
        if (pos < 0)
            continue;
        int x = hx(pos), y = hy(pos);
        if (!e->amount) {
            int t = e->life;
            if (y + (678 - y) * t / 22 < 248)
                coin_icon(x + (60 + e->x - x) * t / 22, y + (678 - y) * t / 22, 6, GOLD, t * 5);
            continue;
        }
        int tx = boss >= 0 ? 343 : 327 + (e->y % 2) * 82, ty = boss >= 0 ? 142 : 95 + 53 * e->y;
        int t = cpr_limit(e->life - 16, 0, 16), u = tx + (x - tx) * t / 16, v = ty + (y - ty) * t / 16;
        Color c = classes[e->id];
        if (t) {
            if (e->id == 2 || e->id == 0)
                spark(x - 10 + t, y - 19, 6, MINT);
            if (e->id == 4)
                for (int j = 0; j < 4; j++)
                    oval(u - j * 6, v + 5 - j * 4, 5, 4, c);
            line(u - 22, v + 3, u, v, 3, c);
            line(u - 11, v, u + 3, v, 2, WHITE);
            if (e->id == 3) {
                oval(u, v, 7, 7, PEACH);
                oval(u, v, 4, 4, AMBER);
            }
            if (e->id == 4) {
                line(u - 5, v - 4, u, v, 2, WHITE);
                line(u - 5, v + 4, u, v, 2, WHITE);
            }
        } else {
            line(tx - 24, ty + 20, tx + 29, ty - 23, e->ultimate ? 7 : 3, c);
            spark(tx, ty, 8, WHITE);
            digits(tx - 19 + (i % 3) * 9, ty - 47 + e->life, e->amount, e->critical ? 2 : 1,
                   e->critical ? AMBER : WHITE);
        }
    }
}
static void compact(int x, int n, Color c) {
    if (n > 99999)
        label(number(x, 9, n / 10000, c), 9, "万", c);
    else
        number(x, 9, n, c);
}
void cpr_stage(void) {
    landscape();
    if (P.mode == ARCADE) {
        for (int i = 0; i < 16; i++)
            coin_icon(18 + i * 30, 56 + (tick() + i * 37) % 157, 10 + (i % 3) * 3,
                      i % 2 ? GOLD : SILVER, i * 9);
        box(87, 72, 306, 123, AMBER, NAVY);
        big(240, 86, "星港大赏", AMBER);
        center(240, 132, "无限投币  /  双倍充能", WHITE);

        label(132, 164, "累计落金", MINT);
        number(233, 164, M.paid, AMBER);
    } else
        combat();
    if (U.flashing) {
        rect(0, 35, 5, 213, PINK);
        rect(475, 35, 5, 213, PINK);
    }
    if (U.shock && U.shock > 32) {
        for (int i = 0; i < 7; i++) {
            int x = ((90 - U.shock) * 15 + i * 96) % 720 - 90;
            line(x, 244, x + 98, 44, 5, AMBER);
            line(x + 3, 244, x + 101, 44, 2, WHITE);
        }
        big(240, 109, "JP FEVER", AMBER);
    }
    rect(0, 0, 480, 35, INK);
    rect(0, 33, 480, 2, STEEL);
    const char *names[] = {"冒险", "挑战", "无尽", "纯推币"};
    int x = label(8, 9, names[P.mode], MINT) + 5;
    if (P.mode == ADVENTURE)
        number(label(number(x, 9, 1 + P.stage / 5, WHITE), 9, "-", WHITE), 9, 1 + P.stage % 5, WHITE);
    if (P.mode == CHALLENGE)
        label(x, 9, bosses[P.challenge + 5], WHITE);
    if (P.mode == TOWER)
        number(x, 9, P.floor, WHITE);
    coin_icon(132, 16, 9, GOLD, 0);
    compact(145, P.gold, AMBER);
    coin_icon(218, 16, 9, RUBY, 0);
    compact(231, P.gems, PINK);
    coin_icon(299, 16, 9, TICKET, 0);
    compact(312, P.tickets, ICE);
    center(382, 9, M.muted ? "静音" : "音效", M.muted ? MUTED : WHITE);
    center(421, 9, U.paused ? "继续" : "暂停", WHITE);
    center(460, 9, "模式", MINT);
}
