#include "cpr_draw.h"
static int screen_x(int x, int y) {
    return 240 + (x - 180) * (865 + y) / 1000;
}
static int screen_y(int y) {
    return 339 + y * 92 / 100;
}

static void marquee(void) {
    grad(0, 248, 480, 67, 0x373960, INK);
    rect(0, 248, 480, 2, AMBER);
    label(13, 265, "SPIN", AMBER);
    for (int i = 0; i < 3; i++) {
        int x = 58 + i * 42;
        box(x, 256, 39, 36, M.spinning ? WHITE : 0x937251, INK);
        const int symbols[] = {GOLD, ORB, RUBY, CHEST, STAR, INGOT};
        coin_icon(x + 19, 273, 12, symbols[M.slots[i]], 0);
    }
    if (U.shock > 32) {
        box(195, 252, 270, 41, AMBER, 0x721735);
        big(330, 257, "JP FEVER", AMBER);
        spark(217, 272, 7, WHITE);
        spark(441, 272, 7, WHITE);
    } else {
        label(198, 264, "JP", AMBER);
        bar(225, 265, 155, 16, M.jp, 100, AMBER);
        for (int i = 1; i < 10; i++)
            rect(225 + i * 155 / 10, 266, 2, 14, NAVY);
        if (M.rage)
            label(399, 264, "狂暴", PINK);
        else if (M.automatic)
            label(399, 264, "巡航", MINT);
        else
            label(399, 264, "手动", ICE);
    }
    box(40, 296, 400, 19, STEEL, INK);
    rect(53, 304, 374, 3, 0x7c93b7);
    for (int i = 0; i < 19; i++)
        rect(58 + 20 * i, 300, 2, 4, MUTED);
    int x = 240 + (M.aim - 180) * 9 / 10;
    box(x - 27, 292, 54, 26, AMBER, 0x975540);
    rect(x - 19, 301, 38, 10, INK);
    for (int i = 0; i < 8; i++)
        rect(x - 8 + i, 317 + i, 17 - 2 * i, 1, AMBER);
}

static const Color bulbs[] = {0xff314e, 0xff9825, 0xffef6a, 0x66ffda, 0x59b6ff, 0xd989ff};
static void icon(int x, int y, int r, int kind, int spin, int clip) {
    int size = r <= 10 ? 0 : cpr_limit((r - 9) / 2, 1, 7);
    int index = TOKEN_ART + kind * 8 + size;
    int phase = (G.frame * 2 + (unsigned)spin) % 116;
    if (kind == ORB)
        phase = 8 + (int)((G.frame + spin) % 32);
    cpr_token(index, x, y, phase - 7, clip);
}
void coin_icon(int x, int y, int r, int kind, int spin) {
    icon(x, y, r, kind, spin, 0);
}
static void payout_rain(void) {
    if (!U.shock)
        return;
    for (int j = 0; j < 52; j++) {
        int r = 11 + j % 9,
            v = DECK_TOP + (G.frame * (6 + j % 5) + j * 71u) % (DECK_END - DECK_TOP);
        int left = cpr_wall(v) + r + 4;
        int u = (j * 149 + 37) % 262;
        // Spread the fall with depth without discontinuous jumps between rows.
        u = left + u * (480 - 2 * left) / 262;
        icon(u, v, r, j % 5 ? GOLD : GIANT, j * 29, 1);
    }
}
static void discs(void) {
    // Preserve back-to-front order, including towers above the shelf.
    int order[CPR_MAX], key[CPR_MAX];
    for (int i = 0; i < D.count; i++) {
        Coin *a = D.coins + i;
        int k = (int)(a->y * 4 + a->z * 2), j = i;
        while (j && key[j - 1] > k) {
            key[j] = key[j - 1];
            order[j] = order[j - 1];
            j--;
        }
        key[j] = k;
        order[j] = i;
    }
    for (int i = 0; i < D.count; i++) {
        Coin *a = D.coins + order[i];
        int depth = (int)a->y, v = screen_y(depth);
        int r = (int)(a->radius * (865 + depth) / 1000);
        int y = cpr_limit(v - (int)(a->z * .9f), DECK_TOP + 3, DECK_END - 1);
        int u = screen_x((int)a->x, depth) + (U.shake ? (U.shake % 2 ? 3 : -3) : 0);
        if (a->z > CPR_SHELF)
            u = cpr_limit(u, cpr_wall(y) + r, 479 - cpr_wall(y) - r);
        if (a->z < 1 && v + r / 2 + 7 < DECK_END && u - r >= cpr_wall(v - r) &&
            u + r + 2 < 480 - cpr_wall(v - r))
            oval(u + 1, v + 6, r, r / 2, 0x0f2a44);
        icon(u, y, r, a->kind, a->spin, 1);
    }
}
void cpr_coin_layer(void) {
    discs();
    payout_rain();
}
static void cabinet(void) {
    int fast = M.spinning || M.wheel || U.shock;
    int t = (int)(G.frame / (fast ? 2 : 7) % 120);
    int face = (int)cpr_front(&D), fy = screen_y(face);
    for (int y = DECK_TOP; y < DECK_END; y++) {
        int x = cpr_wall(y), raised = y < fy - 18;
        int w = 480 - 2 * x;
        int grain = ((y - fy + 220) * 17) % 29;
        Color c = raised ? mix(0x32486b, 0x95bed3, 74 + grain * 3)
                         : mix(0x153357, 0x22727d, (y - 315) * 220 / 362);
        // Enamel side panels taper to the payout lip.
        int panel = x - 17;
        Color enamel = mix(0x342052, 0x110e28, (y - DECK_TOP) * 2 / 3);
        rect(0, y, panel, 1, enamel);
        rect(480 - panel, y, panel, 1, enamel);
        for (int side = 0; side < 2; side++) {
            int u = side ? 480 - panel + 4 : panel - 6;
            rect(u, y, 2, 1, 0x785279);
            if (panel > 24) {
                int a = side ? 480 - panel / 2 : panel / 2;
                int d = (y - DECK_TOP) % 66;
                int distance = d < 33 ? 33 - d : d - 33;
                int width = (22 - distance) / 2;
                if (width > 0) {
                    Color bevel = fast ? bulbs[(t + y / 66) % 6] : 0xb56968;
                    rect(a - width, y, width * 2, 1, bevel);
                    if (width > 2)
                        rect(a - width + 2, y, width * 2 - 4, 1, INK);
                    if (width > 5)
                        rect(a - width + 5, y, width * 2 - 10, 1, fast ? WHITE : 0x9d5980);
                } else
                    rect(a - 1, y, 2, 1, 0x7b4e72);
            }
        }
        rect(x, y, w, 1, !raised && y % 36 == 0 ? mix(c, INK, 52) : c);
        if (raised) {
            int a = (y - fy + 250) * 37 % (w - 88);
            rect(x + a, y, 56 + grain, 1, mix(c, WHITE, 28));
            rect(x + 21 + (fy - y) / 3, y, 24, 1, mix(c, WHITE, 38));
            rect(378 - (fy - y) / 3, y, 6, 1, mix(c, WHITE, 38));
        } else if (y % 3 == 0)
            for (int j = 1; j < 8; j++)
                rect(x + j * w / 8, y, 1, 2, 0x234261);
        for (int side = 0; side < 2; side++) {
            int a = side ? 480 - x : x - 17;
            rect(a, y, 17, 1, INK);
            rect(a + 2, y, 13, 1, 0x556290);
            rect(a + 4, y, 9, 1, 0x201936);
            int j = (y - 315) / 14, pos = (y - 315) % 14;
            Color led = fast ? bulbs[(j + t) % 6] : ((j + t) % 5 < 2 ? AMBER : 0x5e5386);
            if (pos > 1 && pos < 12) {
                rect(a + 5, y, 7, 1, led);
                if (pos < 6)
                    rect(a + 6, y, 5, 1, mix(led, WHITE, 129));
            }
            rect(side ? a : a + 15, y, 2, 1, D.rail ? MINT : 0xaac1de);
            if (D.rail && (y + t * 3) % 26 < 9)
                rect(side ? a : a + 14, y, 3, 1, WHITE);
        }
    }
    int x = cpr_wall(fy - 20);
    grad(x, fy - 20, 480 - 2 * x, 23, 0xf6fbff, 0x27335c);
    rect(x, fy - 19, 480 - 2 * x, 2, WHITE);
    rect(x, fy - 4, 480 - 2 * x, 4, INK);
    rect(x, fy - 4, 480 - 2 * x, 1, ICE);
    for (int j = x + 8; j < 460 - x; j += 22) {
        line(j, fy - 7, j + 6, fy - 14, 4, 0x293757);
        line(j + 4, fy - 7, j + 10, fy - 14, 2, ICE);
    }
    cpr_coin_layer();
    grad(0, 677, 480, 47, 0x41406a, INK);
    for (int i = 0; i < 446; i++) {
        int phase = (int)(G.frame * 4 + 446u - i) % 172;
        int t = phase < 32 ? phase * 8 : phase < 64 ? (64 - phase) * 8 : 0;
        rect(17 + i, 677, 1, 3, mix(0x86bbd4, WHITE, t));
        rect(17 + i, 680, 1, 2, mix(0x3d5379, AMBER, t));
    }
    rect(15, 684, 450, 27, INK);
    rect(15, 711, 450, 2, STEEL);
    for (int i = 0; i < 26; i++)
        rect(25 + i * 17, 694, 6, 6, (i + t) % 5 == 0 ? AMBER : STEEL);
    int gate = screen_x(cpr_gate(&D), 360);
    int w = (28 + 6 * P.talent[GATE] + (P.mode == ARCADE ? 18 : 0)) * 1225 / 1000;
    box(gate - w, 680, w * 2, 34, AMBER, 0x9a3d33);
    center(gate, 689, "SPIN", WHITE);
    for (int i = -1; i <= 1; i += 2) {
        int u = gate + i * (w + 9);
        line(u, 696, u + i * 7, 689, 3, AMBER);
        line(u, 696, u + i * 7, 703, 3, AMBER);
    }
}

// One quarter wave for wheel vertices and expanding shock rings.
static int wave(int a) {
    static const uint8_t quarter[] = {0,   13,  27,  40,  53,  66,  79,  91,  104, 116, 128,
                                      139, 150, 160, 171, 180, 190, 198, 206, 214, 221, 227,
                                      233, 238, 243, 246, 249, 252, 254, 255, 255};
    a = (a % 120 + 120) % 120;
    int t = a % 60;
    return (a >= 60 ? -1 : 1) * quarter[t <= 30 ? t : 60 - t];
}
static void sector(int x, int y, int a, int b, Color color) {
    // Scan between the two radial edges and the chord, in wheel-local pixels.
    int px[] = {0, x, a, 0}, py[] = {0, y, b, 0};
    int top = y < b ? y : b, bottom = y > b ? y : b;
    if (top > 0)
        top = 0;
    if (bottom < 0)
        bottom = 0;
    for (int j = top; j <= bottom; j++) {
        int l = 108, r = -108;
        for (int k = 0; k < 3; k++) {
            int v = py[k], w = py[k + 1];
            if ((j - v) * (j - w) > 0 || v == w)
                continue;
            int u = px[k] + (j - v) * (px[k + 1] - px[k]) / (w - v);
            if (u < l)
                l = u;
            if (u > r)
                r = u;
        }
        if (r >= l)
            rect(240 + l, 477 + j, r - l + 1, 1, color);
    }
}
static void wheel(void) {
    const int icons[] = {GOLD, ORB, RUBY, CHEST, STAR, INGOT, PRISM, TICKET};
    int t = cpr_limit(M.wheel - 20, 0, 120), angle = t * t / 15 - M.prize * 15;
    oval(240, 483, 119, 119, INK);
    oval(240, 477, 118, 118, AMBER);
    oval(240, 477, 114, 114, 0x401d4b);
    for (int i = 0; i < 8; i++) {
        int a = angle + i * 15;
        for (int j = a - 7; j < a + 8; j += 3)
            sector(wave(j) * 106 / 255, -wave(j + 30) * 106 / 255, wave(j + 3) * 106 / 255,
                   -wave(j + 33) * 106 / 255, i % 2 ? 0x932554 : 0x254e93);
        line(240, 477, 240 + wave(a - 7) * 106 / 255, 477 - wave(a + 23) * 106 / 255, 2, AMBER);
    }
    for (int i = 0; i < 8; i++) {
        int a = angle + i * 15;
        coin_icon(240 + wave(a) * 74 / 255, 477 - wave(a + 30) * 74 / 255, 18, icons[i], i * 13);
        for (int j = 0; j < 15; j += 5)
            oval(240 + wave(a + j) * 110 / 255, 477 - wave(a + j + 30) * 110 / 255, 3, 3,
                 j ? PEACH : WHITE);
    }
    oval(240, 477, 44, 44, AMBER);
    oval(240, 477, 41, 41, INK);
    center(240, 469, M.wheel > 20 ? "幸运转盘" : prizes[M.prize], AMBER);
    for (int i = 0; i < 17; i++)
        rect(224 + i, 355 + i, 33 - 2 * i, 2, PINK);
}
void cpr_machine(void) {
    cabinet();
    marquee();
    if (U.shake) {
        int r = (19 - U.shake) * 10;
        for (int j = 0; j < 2; j++, r -= 16) {
            if (r < 5)
                break;
            int x = 240, y = 536 - r * 2 / 3;
            for (int a = 3; a <= 120; a += 3) {
                int u = 240 + wave(a) * r / 255, v = 536 - wave(a + 30) * r / 383;
                line(x, y, u, v, j ? 2 : 4, j ? WHITE : ICE);
                x = u;
                y = v;
            }
        }
    }
    if (U.shock) {
        for (int j = 0; j < 4; j++) {
            int x = ((90 - U.shock) * 16 + j * 128) % 640 - 138;
            line(x, 676, x + 145, 317, 5, 0xff9b22);
            line(x + 2, 676, x + 147, 317, 2, WHITE);
        }
    }
    if (M.wheel)
        wheel();
}
