#include "cpr_draw.h"

static int hx(int pos) {
    return pos < 3 ? 141 : 51;
}
static int hy(int pos) {
    return 90 + pos % 3 * 60;
}
static int pulse(unsigned phase, int period) {
    int p = (int)(phase % (unsigned)(2 * period));
    return p > period ? period * 2 - p : p;
}
static void weather(int scene) {
    int f = (int)(G.frame % 36000);
    if (scene == 7) {
        for (int i = 0; i < 27; i++) {
            int x = 92 + i * 11;
            for (int j = 0; j < 2; j++) {
                int active = (i + (j ? f / 3 : 10800 - f / 3)) % 5 < 2;
                oval(x, 76 + 131 * j, 3, 3, active ? WHITE : 0xee6a22);
            }
        }
        for (int i = 0; i < 6; i++)
            spark(22 + i / 3 * 436, 84 + i % 3 * 45, 3 + pulse(G.frame / 4 + i, 5), AMBER);
        big(240, 87, "星港大赏", AMBER);
        center(240, 125, "无限投币  /  双倍充能", WHITE);
        label(119, 160, "累计落金", MINT);
        digits(196, 153, M.paid, 2, AMBER);
        return;
    }
    if (scene == 5) {
        for (int i = 0; i < 5; i++) {
            int x = 17 + 110 * i;
            rect(x - 3, 146, 6, 50, 0x411d2e);
            rect(x - 10, 145, 20, 6, AMBER);
            for (int j = 0; j < 5; j++) {
                int h = 6 + pulse(G.frame + j * 7 + i * 3, 11);
                oval(x + (j - 2) * 3, 147 - h, 4, h, j % 2 ? 0xff5025 : 0xff952e);
            }
            oval(x, 137, 5, 9, 0xfff79d);
        }
    }
    for (int i = 0; i < 40; i++) {
        int a = i * 137 + 33, b = i * 71 + i * i * 29;
        int x = (a + f / 5) % 480, y = 212 - (b + f / 2) % 169;
        int t = pulse(G.frame / 3 + i * 7, 10);
        if (scene == 0) {
            if (i % 3 == 0)
                oval(x, y, 2, 2, 0xb6ec65);
            rect(x, y, 2, 2, 0xfffee3);
        } else if (scene == 1 || scene == 5) {
            int v = 217 - (b + f * (1 + i % 3)) % 168;
            rect(x, v, 2, 3 + i % 4, 0xff7232);
            rect(x, v, 2, 2, 0xffef80);
        } else if (scene == 2) {
            y = 43 + (b + f * (1 + i % 2)) % 176;
            x = (a + pulse(G.frame + i * 8, 31)) % 480;
            if (i % 5 == 0)
                spark(x, y, 3, WHITE);
            else
                rect(x, y, 2, 2, 0xcbf7ff);
        } else if (scene == 3) {
            if (i % 3)
                continue;
            y = 110 + (b % 80) - t * 2;
            oval(x, y, 4, 5, 0x344ed8);
            line(x, y, x + t / 3, y - 7 - t / 2, 2, 0x449fff);
            oval(x, y, 2, 3, 0x88fffc);
        } else {
            if (scene == 6)
                x = (a + f) % 480;
            if (t > 6)
                spark(x, y, t - 5, scene == 4 ? AMBER : ICE);
            else
                rect(x, y, 2, 2, LILAC);
        }
    }
}
void hero_sprite(int x, int y, int id, int s) {
    cpr_sprite(HERO_ART + 4 * id + ((G.frame / 22 + id) % 2), x + 2 * s, y, s, 0);
}
static void party(void) {
    for (int i = 0; i < PARTY; i++) {
        int x = hx(i), y = hy(i), id = P.team[i];
        if (id == HEROES) {
            if (i < cpr_limit_party())
                oval(x, y + 15, 22, 4, STEEL);
            continue;
        }
        Hero *h = P.hero + id;
        int swing = 0;
        for (int j = 0; j < 24; j++)
            if (U.fx[j].id == id && U.fx[j].life > swing)
                swing = U.fx[j].life;
        int t = pulse(G.frame + i * 9, 36);
        Color q = quality[rarity[id]];
        oval(x, y + 17, 28, 5, INK);
        oval(x, y + 16, 23, 3, q);
        if (h->shield) {
            oval(x, y - 4, 26, 23, MINT);
            oval(x, y - 4, 24, 21, 0x174566);
        }
        for (int d = -1; d <= 1; d += 2) {
            int u = x + d * 32;
            Color bright = mix(q, WHITE, t * 6);
            for (int b = 0; b < 2; b++) {
                int v = y - 23 + 37 * b;
                rect(u - (d == 1 ? 8 : 0), v - 1, 11, 4, INK);
                rect(u, v - (b ? 7 : 0), 3, 10, INK);
                rect(u - (d == 1 ? 7 : 0), v, 10, 2, bright);
                rect(u + 1, v - (b ? 6 : 0), 2, 8, bright);
            }
            rect(u + 1, y - 20 + t, 2, 5, q);
            if (rarity[id] >= 2)
                spark(u + 1, y - 19 + t, 3, bright);
        }
        if (h->hp) {
            int frame = (G.frame / 21 + i) % 2, dx = 0;
            if (swing > 15) {
                dx = swing > 27 ? -4 : swing > 21 ? 18 : (swing - 15) * 3;
                frame = swing > 27 ? 2 : 3;
            }
            cpr_sprite(HERO_ART + id * 4 + frame, x + 4 + dx - (U.hit[id] ? 4 : 0), y - 5, 2,
                       U.hit[id] > 2);
        } else
            center(x, y - 8, "休整", MUTED);
        bar(x - 28, y + 18, 57, 5, h->hp, cpr_hp(id), MINT);
        bar(x - 28, y + 23, 57, 6, h->pay, cpr_wage(id), AMBER);
        for (int j = 0; j < h->combo; j++)
            rect(x + 31, y + 21 - 6 * j, 4, 4, AMBER);
    }
}
static int enemy_x(int boss, int target) {
    return boss >= 0 ? 354 : 320 + (target % 2) * 87;
}
static int enemy_y(int boss, int target) {
    return boss >= 0 ? 154 : 91 + target * 57;
}

static void enemies(int boss) {
    if (B.rest) {
        if (!U.shock)
            big(352, 46, cpr_enemy_count() ? "休整" : "胜利", AMBER);
        return;
    }
    if (boss < 0) {
        for (int i = 0; i < MONSTERS; i++) {
            if (!B.hp[i])
                continue;
            int x = enemy_x(boss, i), y = enemy_y(boss, i), s = i == 1;
            int frame = U.flashing ? 2 : (int)((G.frame / 23 + i) % 2);
            int kind = (P.stage / 5 + i) % 5;
            cpr_sprite(BOSS_ART + kind * 3 + frame, x - (U.flashing ? 12 : 0),
                       y + pulse(G.frame / 4 + i * 4, 4), s, U.enemy_hit[i] > 0);
            bar(x - 26, y + (s ? 38 : 21), 53, 6, B.hp[i], B.max, PINK);
        }
        return;
    }
    int t = pulse(G.frame, 10), warning = B.charge > 230;
    int frame = U.flashing ? 2 : (int)(G.frame / 23 % 2);
    int x = 354 - (U.flashing ? U.flashing * 3 : 0);
    Color red = mix(0xdd1738, 0xffd79a, 20 * t);
    oval(x, 224, 80, 8, INK);
    if (warning) {
        oval(x, 224, 85 + t, 9, red);
        oval(x, 224, 80 + t, 6, 0x660d39);
        for (int i = 0; i < 12; i++) {
            int u = x - 82 + i * 15, v = 221 - (G.frame * 3 + i * 31) % 117;
            line(u, v, u, v + 11, 2, PINK);
            spark(u, v, 4, red);
        }
    }
    cpr_sprite(BOSS_ART + 3 * boss + frame, x, 156 + pulse(G.frame / 5, 3), 2,
               U.enemy_hit[0]     ? 1
               : warning && t > 6 ? 2
                                  : 0);
    box(251, 38, 219, 44, warning ? red : PINK, INK);
    label(259, 42, bosses[boss], WHITE);
    const char *mech[] = {"高甲", "狂暴", "夺金", "再生"};
    label(352, 42, B.frost ? "冰封" : boss >= 5 ? mech[boss - 5] : "首领", B.frost ? ICE : PINK);
    if (B.poison)
        number(label(405, 42, "毒", MINT), 42, B.poison, MINT);
    bar(259, 61, 202, 9, B.hp[0], B.max, PINK);
    bar(259, 71, 202, 6, B.charge, 300, warning ? red : AMBER);
    if (warning) {
        box(295, 221, 132, 26, red, 0x451436);
        center(361, 226, "! 技能预警 !", WHITE);
    }
    if (U.flashing) {
        int a = 184 + U.flashing * 7;
        line(a, 112, a - 24, 153, 6, PINK);
        line(a - 24, 153, a, 190, 6, PINK);
        spark(a - 24, 153, 8, WHITE);
    }
}

static void spell(const Effect *e, int pos, int boss) {
    int t = cpr_limit(e->life - 16, 0, 16), id = e->id;
    int x = hx(pos) + 20, y = hy(pos) - 6;
    int tx = enemy_x(boss, e->target) - 8, ty = enemy_y(boss, e->target);
    int u = tx + (x - tx) * t / 16, v = ty + (y - ty) * t / 16;
    int power = e->ultimate ? 2 : 1;
    int size = t ? 6 + power : 9 + (16 - e->life) * power;
    Color c = classes[id];
    if (!t && e->life < 8)
        return;
    if (!t && (id == 3 || id == 9 || id == 11)) {
        // Fan hot cinders and ice shards away from the impact, not the caster.
        static const int vx[] = {-8, -5, 0, 6, 9, 5, 0, -6}, vy[] = {0, -6, -9, -6, 0, 6, 9, 6};
        int age = 17 - e->life;
        for (int j = 0; j < 8; j++) {
            int a = u + vx[j] * (age + 3) / 3, b = v + vy[j] * (age + 3) / 3;
            if (id == 9) {
                line(a - vx[j], b - vy[j], a, b, 5, 0x368dde);
                line(a - vx[j], b - vy[j], a, b, 2, WHITE);
            } else {
                oval(a, b, 5, 5, 0xf23822);
                oval(a, b, 3, 3, AMBER);
            }
        }
    }
    if (id == 6) {
        int a = x, b = y;
        for (int j = 1; j <= 9; j++) {
            int m = x + (u - x) * j / 9, n = y + (v - y) * j / 9;
            if (j < 9)
                n += ((j * 13 + t * 7) % 23) - 11;
            line(a, b, m, n, 5, 0x338cff);
            line(a, b, m, n, 2, WHITE);
            a = m;
            b = n;
        }
        if (!t) {
            for (int j = 0; j < 3; j++) {
                int m = boss >= 0 ? tx + 43 : enemy_x(boss, j);
                int n = boss >= 0 ? ty + 40 * (j - 1) : enemy_y(boss, j);
                if (boss < 0 && (j == e->target || !B.hp[j]))
                    continue;
                int bx = (m + u) / 2 + e->life % 5 * 3, by = (n + v) / 2 - 8;
                line(u, v, bx, by, 4, 0x458bff);
                line(bx, by, m, n, 4, 0x458bff);
                line(u, v, bx, by, 1, WHITE);
                line(bx, by, m, n, 1, WHITE);
                spark(m, n, 4, ICE);
            }
        }
    } else if (id == 3 || id == 11) {
        for (int j = 5; j >= 0; j--) {
            int a = u - 5 * j, b = v + ((j * 7 + t) % 9) - 4;
            oval(a, b, size - j, size - j, j > 2 ? 0xeb2246 : 0xff7023);
        }
        oval(u, v, size - 2, size - 2, AMBER);
        if (id == 11) {
            line(u - 17, v + 22, u + 16, v - 24, 6, PINK);
            line(u - 18, v + 21, u + 14, v - 23, 3, WHITE);
        }
    } else if (id == 4) {
        for (int j = 0; j < 6; j++) {
            int a = u - (j * 7 + t) % 26, b = v + ((j * 13 + t * 2) % 25) - 12,
                r = 2 + (j + size) % 6;
            oval(a, b, r, r, 0x388844);
            oval(a, b, r - 1, r - 1, 0xaff645);
            rect(a - 1, b - 2, 2, 2, WHITE);
        }
    } else if (id == 2) {
        rect(u - 3, v - size - 5, 7, 2 * size + 10, AMBER);
        rect(u - size, v - 5, size * 2, 7, AMBER);
        spark(u, v - 2, size + 2, WHITE);
    } else if (id == 9) {
        for (int j = -1; j <= 1; j++) {
            int a = u + j * size, b = v + j * (t % 5);
            line(a - 4, b, a, b - size, 4, 0x51beff);
            line(a, b - size, a + 4, b, 3, ICE);
            line(a + 4, b, a, b + size, 3, 0x5996ff);
            line(a, b + size, a - 4, b, 2, WHITE);
        }
    } else if (id == 5) {
        oval(u, v, 7, 6, AMBER);
        for (int j = 0; j < 7; j++)
            rect(u - 13 + j, v - 1 + j, 27 - 2 * j, 2, j == 6 ? PEACH : AMBER);
        rect(u - 10, v, 21, 2, WHITE);
        spark(u + 8, v - 2, 4, WHITE);
    } else if (id == 8) {
        for (int j = -1; j <= 1; j++)
            for (int k = -1; k <= 1; k++)
                rect(u + j * 8 - 2, v + k * 8 - 2, 5, 5, PEACH);
        oval(u, v, 10, 10, AMBER);
        oval(u, v, 5, 5, STEEL);
    } else {
        int span = size + (id == 1 ? 14 : 7);
        for (int j = -span; j <= span; j++) {
            int a = u - j * j / span;
            rect(a - 5, v + j, power * 3 + 4, 2, c);
            rect(a, v + j, 3, 1, WHITE);
            if (id == 7)
                rect(a - 12, v - j + 6, 3, 2, LILAC);
            if (id == 10)
                rect(a + 6, v + j, 2, 1, AMBER);
        }
        if (id == 0) {
            for (int j = -1; j <= 1; j += 2) {
                line(u, v - 14, u + j * 10, v - 10, 3, ICE);
                line(u + j * 10, v - 10, u + j * 8, v + 5, 3, ICE);
                line(u + j * 8, v + 5, u, v + 14, 3, ICE);
            }
            spark(u, v, 6, WHITE);
        } else if (id == 1) {
            line(u - 14, v + 9, u + 3, v - 10, 4, PEACH);
            line(u - 11, v - 8, u + 6, v + 9, 3, WHITE);
        }
    }
    if (!t) {
        for (int i = -1; i <= 1; i += 2)
            for (int j = -1; j <= 1; j += 2)
                line(u + i * size, v + j * size, u + i * (size + 7), v + j * (size + 5), 3, c);
        spark(u, v, size, WHITE);
    }
}

// Six independent rising lanes per column. Each 69x22 cell includes the
// outline and the entire rise, so different ages can never collide.
Caption cpr_caption(int slot, int column, int life, int amount, int critical) {
    int n = critical ? 1 : 0;
    do {
        n++;
        amount /= 10;
    } while (amount);
    int s = n <= 5 ? 2 : 1, w = 6 * n * s;
    return (Caption){200 + column * 69 + (69 - w) / 2, 87 + slot * 22 + life / 4, s, w};
}
static void outlined_number(int x, int y, int amount, int s, int sign, Color c) {
    static const uint8_t glyph[12][7] = {
        {14, 17, 19, 21, 25, 17, 14}, {4, 12, 4, 4, 4, 4, 14},  {14, 17, 1, 2, 4, 8, 31},
        {30, 1, 1, 14, 1, 1, 30},     {2, 6, 10, 18, 31, 2, 2}, {31, 16, 16, 30, 1, 1, 30},
        {14, 16, 16, 30, 17, 17, 14}, {31, 1, 2, 4, 8, 8, 8},   {14, 17, 17, 14, 17, 17, 14},
        {14, 17, 17, 15, 1, 1, 14},   {4, 4, 4, 4, 4, 0, 4},    {0, 4, 4, 31, 4, 4, 0}};
    int str[12], n = 0;
    do {
        str[n++] = amount % 10;
        amount /= 10;
    } while (amount);
    if (sign)
        str[n++] = sign;
    for (int border = 1; border >= 0; border--)
        for (int i = 0; i < n; i++)
            for (int j = 0; j < 7; j++)
                for (int k = 0; k < 5; k++)
                    if (glyph[str[n - 1 - i]][j] & (16 >> k))
                        rect(x + (i * 6 + k) * s - border, y + j * s - border, s + border * 2,
                             s + border * 2, border ? 0x09071b : c);
}
static void combat(int boss) {
    box(9, 37, 180, 23, STEEL, INK);
    label(17, 40,
          P.mode == ADVENTURE   ? regions[P.stage / 5]
          : P.mode == CHALLENGE ? "竞技场"
                                : "无尽星塔",
          ICE);
    if (P.mode == ADVENTURE)
        number(label(102, 40, "波次 ", MUTED), 40, B.wave + 1, AMBER);
    else
        label(114, 40, "精英", AMBER);
    party();
    enemies(boss);
    if (B.burn && !B.rest)
        for (int i = 0; i < 12; i++)
            spark(311 + i * 9, 191 - (G.frame + i * 23) % 39, 4, PEACH);
    for (int i = 0; i < 24; i++) {
        const Effect *e = &U.fx[i];
        if (!e->life)
            continue;
        int pos = cpr_in_team(e->id);
        if (pos >= 0)
            spell(e, pos, boss);
    }
}
static void captions(void) {
    for (int i = 0; i < 24; i++) {
        const Effect *e = &U.fx[i];
        if (!e->life || e->life > 16)
            continue;
        int pos = cpr_in_team(e->id);
        if (pos < 0)
            continue;
        int cell = e->cell;
        Caption a = cpr_caption(cell % 6, cell / 6, e->life, e->amount, e->critical);
        outlined_number(a.x, a.y, e->amount, a.scale, e->critical ? 10 : 0,
                        e->critical ? AMBER : WHITE);
    }
    for (int i = 0; i < PARTY; i++) {
        int id = P.team[i];
        if (id == HEROES || !U.heal[id])
            continue;
        outlined_number(hx(i) - 46, hy(i) - 20 + U.heal[id] / 4, U.healed[id], 2, 11, MINT);
    }
}
static void flight_point(int x, int y, int start, int t, int side, int *u, int *v) {
    // Keep the Bezier control point inside the throat, including when the
    // recipient stands behind the left rail. The two sparks take different arcs.
    start = cpr_limit(start, 30, 449);
    int control = cpr_limit((start + x) / 2 + (side ? 125 : -105), side ? 235 : 170, 365);
    int d = 22 - t;
    *u = (start * d * d + 2 * control * d * t + x * t * t) / 484;
    *v = 680 + (y - 680) * t / 22 - t * (22 - t) / 2;
}
void cpr_pay_lights(void) {
    if (P.mode == ARCADE)
        return;
    for (int n = 0; n < CPR_MAX; n++) {
        int life = U.flights[n].life;
        if (!life)
            continue;
        for (int j = 0; j < 2; j++) {
            int id = U.flights[n].id[j];
            if (id == HEROES)
                continue;
            int pos = cpr_in_team(id);
            if (pos < 0)
                continue;
            int x = hx(pos), y = hy(pos) + 25;
            int origin = 240 + (U.flights[n].x - 180) * 1225 / 1000;
            if (life <= 6) {
                spark(x, y, life + 3, AMBER);
                for (int k = -1; k <= 1; k += 2)
                    spark(x + k * (20 - life * 2), y - 3, 3, WHITE);
                continue;
            }
            int t = 28 - life, u = 0, v = 0;
            int length = j ? 4 : 6;
            for (int s = 0; s <= length; s++) {
                int a, b;
                flight_point(x, y, origin, cpr_limit(t + s - length, 0, 22), j, &a, &b);
                if (s) {
                    line(u, v, a, b, s == length ? 5 : 3, 0x9a4423);
                    line(u, v, a, b, s == length ? 3 : 1, 0xffbe2e);
                    if (s == length)
                        line(u, v, a, b, 1, WHITE);
                }
                u = a;
                v = b;
            }
            oval(u, v, 6, 6, 0xbe5021);
            oval(u, v, 5, 5, 0xffbd13);
            oval(u, v, 3, 3, 0xfffbaa);
            spark(u, v, 7, WHITE);
        }
    }
    captions();
}

static void compact(int x, int n, Color c) {
    if (n > 99999)
        label(number(x, 9, n / 10000, c), 9, "万", c);
    else
        number(x, 9, n, c);
}
void cpr_stage(void) {
    int scene = P.mode == ADVENTURE ? P.stage / 5 : P.mode + 4;
    cpr_landscape(scene);
    weather(scene);
    if (U.flashing) {
        rect(0, 35, 5, 213, PINK);
        rect(475, 35, 5, 213, PINK);
    }
    if (U.shock > 32) {
        for (int i = 0; i < 6; i++) {
            int a = ((90 - U.shock) * 16 + i * 105) % 640 - 126;
            line(a, 246, a + 95, 35, 6, PEACH);
            line(a + 3, 246, a + 98, 35, 3, 0xffec87);
        }
    }
    if (P.mode != ARCADE)
        combat(cpr_boss());
    rect(0, 0, 480, 35, INK);
    rect(0, 33, 480, 2, STEEL);
    const char *names[] = {"冒险", "挑战", "无尽", "纯推币"};
    int x = label(8, 9, names[P.mode], MINT) + 5;
    if (P.mode == ADVENTURE)
        number(label(number(x, 9, 1 + P.stage / 5, WHITE), 9, "-", WHITE), 9, 1 + P.stage % 5,
               WHITE);
    if (P.mode == CHALLENGE)
        label(x, 9, bosses[P.challenge + 5], WHITE);
    if (P.mode == TOWER)
        number(x, 9, P.floor, WHITE);
    coin_icon(139, 16, 9, GOLD, 0);
    compact(152, P.gold, AMBER);
    coin_icon(218, 16, 9, RUBY, 0);
    compact(231, P.gems, PINK);
    coin_icon(299, 16, 9, TICKET, 0);
    compact(312, P.tickets, ICE);
    center(382, 9, M.muted ? "静音" : "音效", M.muted ? MUTED : WHITE);
    center(421, 9, U.paused ? "继续" : "暂停", WHITE);
    center(460, 9, "模式", MINT);
}
