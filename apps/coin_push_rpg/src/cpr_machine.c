#include "cpr_draw.h"
static int screen_x(int x, int y) {
    return 240 + (x - 180) * (865 + y) / 1000;
}
static int screen_y(int y) {
    return 339 + y * 92 / 100;
}

static void marquee(void) {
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
    int x = 240 + (M.aim - 180) * 9 / 10;
    box(x - 27, 292, 54, 26, AMBER, 0x975540);
    rect(x - 19, 301, 38, 10, INK);
    for (int i = 0; i < 8; i++)
        rect(x - 8 + i, 317 + i, 17 - 2 * i, 1, AMBER);
}

static const Color bulbs[] = {0xff314e, 0xff9825, 0xffef6a, 0x66ffda, 0x59b6ff, 0xd989ff};
// The opaque amber disk is drawn after the coin layer. Test the farthest
// corner of each sprite and its shadow separately to keep the rim exact.
static int covered(int x, int y, int rx, int ry) {
    if (!M.wheel)
        return 0;
    int dx = (x < 240 ? 240 - x : x - 240) + rx;
    int dy = (y < 477 ? 477 - y : y - 477) + ry;
    return dx * dx + dy * dy <= 118 * 118;
}
static void icon(int x, int y, int r, int kind, int spin, int clip) {
    int size = r <= 10 ? 0 : cpr_limit((r - 9) / 2, 1, 7);
    int index = TOKEN_ART + kind * 8 + size;
    if (clip && covered(x, y, cpr_atlas[index].w / 2, cpr_atlas[index].h / 2))
        return;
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
            u + r + 2 < 480 - cpr_wall(v - r) && !covered(u + 1, v + 6, r, r / 2))
            oval(u + 1, v + 6, r, r / 2, 0x0f2a44);
        icon(u, y, r, a->kind, a->spin, 1);
    }
}
void cpr_coin_layer(void) {
    discs();
    payout_rain();
}
// Bake only invariant pixels. The sliding shelf overwrites the fixed bed
// above its lip. LEDs and rail lights stay separate from the cached steel.
static void wheel_geometry(void);
static void fixed_cabinet(void) {
    wheel_geometry();
    grad(0, 248, 480, 67, 0x373960, INK);
    rect(0, 248, 480, 2, AMBER);
    label(13, 265, "SPIN", AMBER);
    box(40, 296, 400, 19, STEEL, INK);
    rect(53, 304, 374, 3, 0x7c93b7);
    for (int i = 0; i < 19; i++)
        rect(58 + 20 * i, 300, 2, 4, MUTED);
    for (int y = DECK_TOP; y < DECK_END; ++y) {
        int x = cpr_wall(y), w = CPR_W - 2 * x;
        int panel = x - 17;
        Color enamel = mix(0x342052, 0x110e28, (y - DECK_TOP) * 2 / 3);
        rect(0, y, panel, 1, enamel);
        rect(CPR_W - panel, y, panel, 1, enamel);
        Color c = mix(0x153357, 0x22727d, (y - DECK_TOP) * 220 / 362);
        rect(x, y, w, 1, y % 36 ? c : mix(c, INK, 52));
        // The next opaque row always covered the second pixel of these dots.
        if (y % 3 == 0)
            for (int j = 1; j < 8; ++j)
                rect(x + j * w / 8, y, 1, 1, 0x234261);
        for (int side = 0; side < 2; ++side) {
            rect(side ? CPR_W - panel + 4 : panel - 6, y, 2, 1, 0x785279);
            if (panel > 24) {
                int a = side ? CPR_W - panel / 2 : panel / 2;
                int d = (y - DECK_TOP) % 66;
                int width = (22 - (d < 33 ? 33 - d : d - 33)) / 2;
                if (width <= 0)
                    rect(a - 1, y, 2, 1, 0x7b4e72);
                else if (width > 2)
                    rect(a - width + 2, y, width * 2 - 4, 1, INK);
            }
            int a = side ? CPR_W - x : panel;
            rect(a, y, 17, 1, INK);
            rect(a + 2, y, 13, 1, 0x556290);
            rect(a + 4, y, 9, 1, 0x201936);
        }
    }
    grad(0, 677, 480, 47, 0x41406a, INK);
    rect(15, 684, 450, 27, INK);
    rect(15, 711, 450, 2, STEEL);
}

static void cabinet(void) {
    cpr_panel(fixed_cabinet);
    int fast = M.spinning || M.wheel || U.shock;
    int t = (int)(G.frame / (fast ? 2 : 7) % 120);
    int face = (int)cpr_front(&D), fy = screen_y(face);
    for (int y = DECK_TOP; y < DECK_END; y++) {
        int x = cpr_wall(y), w = CPR_W - 2 * x;
        if (y < fy - 18) {
            int grain = ((y - fy + 220) * 17) % 29;
            Color c = mix(0x32486b, 0x95bed3, 74 + grain * 3);
            rect(x, y, w, 1, c);
            int a = (y - fy + 250) * 37 % (w - 88);
            rect(x + a, y, 56 + grain, 1, mix(c, WHITE, 28));
            rect(x + 21 + (fy - y) / 3, y, 24, 1, mix(c, WHITE, 38));
            rect(378 - (fy - y) / 3, y, 6, 1, mix(c, WHITE, 38));
        }
        int panel = x - 17;
        if (panel > 24) {
            int d = (y - DECK_TOP) % 66;
            int width = (22 - (d < 33 ? 33 - d : d - 33)) / 2;
            if (width > 0) {
                Color bevel = fast ? bulbs[(t + y / 66) % 6] : 0xb56968;
                for (int side = 0; side < 2; ++side) {
                    int a = side ? CPR_W - panel / 2 : panel / 2;
                    if (width <= 2)
                        rect(a - width, y, width * 2, 1, bevel);
                    else {
                        rect(a - width, y, 2, 1, bevel);
                        rect(a + width - 2, y, 2, 1, bevel);
                    }
                    if (width > 5)
                        rect(a - width + 5, y, width * 2 - 10, 1, fast ? WHITE : 0x9d5980);
                }
            }
        }
        int j = (y - DECK_TOP) / 14, pos = (y - DECK_TOP) % 14;
        if (pos > 1 && pos < 12) {
            Color led = fast ? bulbs[(j + t) % 6] : ((j + t) % 5 < 2 ? AMBER : 0x5e5386);
            rect(panel + 5, y, 7, 1, led);
            rect(CPR_W - x + 5, y, 7, 1, led);
            if (pos < 6) {
                Color hot = mix(led, WHITE, 129);
                rect(panel + 6, y, 5, 1, hot);
                rect(CPR_W - x + 6, y, 5, 1, hot);
            }
        }
        int bright = D.rail && (y + t * 3) % 26 < 9;
        Color rail = bright ? WHITE : D.rail ? MINT : 0xaac1de;
        rect(x - 2 - bright, y, 2 + bright, 1, rail);
        rect(CPR_W - x, y, 2 + bright, 1, rail);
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
    for (int i = 0; i < 446; i++) {
        int phase = (int)(G.frame * 4 + 446u - i) % 172;
        int t = phase < 32 ? phase * 8 : phase < 64 ? (64 - phase) * 8 : 0;
        rect(17 + i, 677, 1, 3, mix(0x86bbd4, WHITE, t));
        rect(17 + i, 680, 1, 2, mix(0x3d5379, AMBER, t));
    }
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
// The wheel has 120 integer orientations. Each wedge is a convex fan of
// five triangles. Merge their inclusive scanlines once, retaining the exact
// integer edge rounding and drawing the eight spokes in their original order.
typedef struct {
    int8_t left, right;
} Span;
typedef struct {
    int first, last;
    Span rows[213];
} Wedge;
static Wedge wedges[120];

static void wheel_geometry(void) {
    for (int angle = 0; angle < 120; ++angle) {
        Wedge *w = &wedges[angle];
        w->first = w->last = 0;
        for (int j = angle - 7; j < angle + 8; j += 3) {
            int x = wave(j) * 106 / 255, y = -wave(j + 30) * 106 / 255;
            int u = wave(j + 3) * 106 / 255, v = -wave(j + 33) * 106 / 255;
            int px[] = {0, x, u, 0}, py[] = {0, y, v, 0};
            for (int k = 0; k < 3; ++k) {
                int a = py[k], b = py[k + 1];
                if (a == b)
                    continue;
                int lo = a < b ? a : b, hi = a < b ? b : a;
                for (int r = lo; r <= hi; ++r) {
                    int col = px[k] + (r - a) * (px[k + 1] - px[k]) / (b - a);
                    Span *span = &w->rows[106 + r];
                    if (r < w->first || r > w->last)
                        span->left = span->right = col;
                    else if (col < span->left)
                        span->left = col;
                    else if (col > span->right)
                        span->right = col;
                }
                if (lo < w->first)
                    w->first = lo;
                if (hi > w->last)
                    w->last = hi;
            }
        }
    }
}

static void sector(int a, Color color) {
    const Wedge *w = &wedges[(a + 120) % 120];
    for (int y = w->first; y <= w->last; ++y) {
        Span row = w->rows[106 + y];
        rect(240 + row.left, 477 + y, row.right - row.left + 1, 1, color);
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
        sector(a, i % 2 ? 0x932554 : 0x254e93);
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
            cpr_beam(x, 0);
        }
    }
    if (M.wheel)
        wheel();
}
