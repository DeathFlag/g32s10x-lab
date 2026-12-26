#include "cpr_draw.h"
static const Color coins[KINDS] = {0xf69351, 0xcfedff, 0xffd243, 0xffbf28, 0xff3963, 0xff9855,
                                   0x87e9ff, 0x51fdd6, 0xffeb93, 0xffc429, 0xc494ff};
static int screen_x(int x, int y) { return 240 + (x - 180) * (865 + y) / 1000; }
static int screen_y(int y) { return 339 + y * 92 / 100; }

static void jewel(int x, int y, int r, Color c) {
    for (int i = -r; i <= r; i++) {
        int w = r - (i < 0 ? -i : i);
        rect(x - w, y + i, 2 * w + 1, 1, INK);
        if (w > 1) {
            rect(x - w + 1, y + i, w, 1, i < 0 ? mix(c, WHITE, 125) : c);
            rect(x + 1, y + i, w - 1, 1, i < 0 ? c : mix(c, INK, 92));
        }
    }
    rect(x - r / 3, y - r / 3, 3, 3, WHITE);
}
void coin_icon(int x, int y, int r, int kind, int spin) {
    Color c = coins[kind], rim = mix(c, INK, 145), dark = mix(c, INK, 90), shine = mix(c, WHITE, 140);
    int h = r * 7 / 10;
    if (kind == RUBY || kind == PRISM) {
        jewel(x, y, r, c);
        return;
    }
    if (kind == CHEST || kind == INGOT) {
        int w = kind == INGOT ? r : r - 1, a = kind == INGOT ? h / 2 : h;
        box(x - w, y - a, w * 2, a * 2 + 3, INK, c);
        rect(x - w + 2, y - a + 2, w * 2 - 4, 3, shine);
        rect(x - w + 2, y + 1, w * 2 - 4, a, dark);
        if (kind == CHEST) {
            rect(x - w + 1, y - 1, w * 2 - 2, 3, INK);
            for (int i = -1; i <= 1; i += 2)
                rect(x + i * w / 2 - 1, y - a + 2, 3, 2 * a - 1, AMBER);
            rect(x - 3, y - 3, 7, 8, AMBER);
            rect(x - 1, y, 3, 4, INK);
        }
        return;
    }
    if (kind == ORB || kind == STAR) {
        oval(x, y, r, r, INK);
        oval(x, y, r - 1, r - 1, c);
        oval(x, y + 1, r - 3, r - 3, kind == STAR ? 0xc44d96 : 0x186ab5);
        spark(x, y, r - 3, c);
        rect(x - r / 2, y - r / 2, 3, 3, WHITE);
        return;
    }
    oval(x, y + 3, r, h + 1, INK);
    oval(x, y + 2, r - 1, h + 1, rim);
    oval(x, y, r, h + 1, INK);
    oval(x, y, r - 1, h, shine);
    oval(x, y + 1, r - 1, h - 1, c);
    if (r > 7) {
        oval(x, y, r - 3, h - 2, dark);
        oval(x, y + 1, r - 4, h - 3, c);
        int a = (spin % 9) - 4;
        rect(x + a - 2, y - h, 5, 2, WHITE);
        rect(x - r + 2, y - 2, 2, 4, shine);
        if (kind == TICKET) {
            rect(x - 4, y - 2, 9, 5, 0x4267c7);
            rect(x - 1, y - 2, 2, 5, WHITE);
        } else if (kind == GIANT) {
            spark(x, y, 7, WHITE);
            jewel(x, y, 5, PEACH);
        } else {
            int b = h / 2;
            rect(x - 1, y - b + 1, 3, b * 2, rim);
            if (kind != COPPER)
                rect(x - 3, y - b + 2, 3, 2, dark);
            rect(x - b + 1, y + b - 1, b * 2 - 1, 2, dark);
            if (kind == GOLD)
                rect(x - 3, y - b, 6, 2, WHITE);
        }
    }
}
static void table(void) {
    grad(0, 248, 480, 476, 0x202145, 0x0c1027);
    int face = (int)cpr_front(&D), fy = screen_y(face);
    for (int y = 315; y < 675; y++) {
        int i = (y - 339) * 100 / 92, x = screen_x(0, i);
        int raised = y < fy - 17;
        Color c = raised ? mix(0x395670, 0x739099, (y - 314) * 2)
                         : mix(0x184568, 0x207577, (y - 315) * 256 / 360);
        if (y % 32 == 0)
            c = mix(c, INK, 58);
        rect(x, y, 480 - x * 2, 1, c);
        for (int k = 1; k < 8; k++)
            rect(screen_x(k * 45, i), y, 1, 1, mix(c, INK, 47));
    }
    for (int i = 0; i < 2; i++) {
        int x = i ? 436 : 44;
        for (int j = 0; j < 16; j++) {
            int u = x + (i ? 1 : -1) * j * 2, v = 326 + j * 22;
            line(u, v, u + (i ? 1 : -1) * 2, v + 20, 12, STEEL);
            line(u, v, u + (i ? 1 : -1) * 2, v + 12, 6, (j + G.frame / 6) % 4 ? 0x5c71a0 : AMBER);
        }
    }
    int x = screen_x(0, face);
    rect(x, fy - 20, 480 - x * 2, 24, INK);
    grad(x, fy - 18, 480 - x * 2, 18, 0xa9e2ef, 0x354b79);
    rect(x, fy - 17, 480 - x * 2, 2, WHITE);
    for (int j = x + 9; j < 470 - x; j += 20)
        line(j, fy - 5, j + 6, fy - 12, 4, 0x213153);

    // Painter order: front rows occlude rear rows, upper coins cover supports.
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
        int depth = (int)a->y, u = screen_x((int)a->x, depth);
        int v = screen_y(depth), r = (int)(a->radius * (865 + depth) / 1000);
        int top = cpr_limit(v - (int)(a->z * .9f), 306, 677);
        if (U.shake)
            u += U.shake % 2 ? 3 : -3;
        if (a->z < 1)
            oval(u + 2, v + 5, r, r * 7 / 10, 0x10283c);
        coin_icon(u, top, r, a->kind, a->spin);
        if (a->kind >= GIANT && (G.frame / 5 + i) % 17 < 2)
            spark(u + r / 2, top - r / 2, 5, WHITE);
    }
    for (int side = -1; side <= 1; side += 2) {
        int a = 240 + side * 162, b = 240 + side * 225;
        line(a, 312, b, 678, 12, INK);
        line(a, 312, b, 678, 8, STEEL);
        line(a, 312, b, 678, 4, D.rail ? MINT : 0x91a1bd);
        if (D.rail) {
            line(a - side * 5, 312, b - side * 5, 678, 2, WHITE);
            for (int i = 0; i < 16; i++)
                rect(a + side * 4 * i - 4, 315 + i * 23, 9, 4, MINT);
        }
    }
    int gate = screen_x(cpr_gate(&D), 360),
        w = (28 + 6 * P.talent[GATE] + (P.mode == ARCADE ? 18 : 0)) * 1225 / 1000;
    grad(0, 677, 480, 47, 0x394164, INK);
    rect(15, 684, 450, 27, INK);
    rect(15, 711, 450, 2, STEEL);
    for (int i = 0; i < 26; i++)
        rect(25 + i * 17, 694, 6, 6, (i + G.frame / 6) % 5 == 0 ? AMBER : STEEL);
    box(gate - w, 680, w * 2, 34, AMBER, 0x9a3d33);
    center(gate, 689, "SPIN", WHITE);
    for (int i = -1; i <= 1; i += 2) {
        int u = gate + i * (w + 9);
        line(u, 696, u + i * 7, 689, 3, AMBER);
        line(u, 696, u + i * 7, 703, 3, AMBER);
    }
}
static void marquee(void) {
    grad(0, 248, 480, 53, 0x373960, INK);
    rect(0, 248, 480, 2, AMBER);
    label(13, 265, "SPIN", AMBER);
    for (int i = 0; i < 3; i++) {
        int x = 58 + i * 42;
        box(x, 256, 39, 36, M.spinning ? WHITE : 0x937251, INK);
        const int symbols[] = {GOLD, ORB, RUBY, CHEST, STAR, INGOT};
        coin_icon(x + 19, 273, 12, symbols[M.slots[i]], 0);
    }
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
static void wheel(void) {
    int x = 240, y = 477;
    oval(x, y + 6, 119, 119, INK);
    oval(x, y, 117, 117, AMBER);
    oval(x, y, 112, 112, NAVY);
    int t = cpr_limit(M.wheel - 20, 0, 120), angle = t * t / 5 - M.prize * 45;
    const int icons[] = {GOLD, ORB, RUBY, CHEST, STAR, INGOT, PRISM, TICKET};
    for (int i = 0; i < 8; i++) {
        int a = angle + 45 * i;
        float dx = cpr_sine(a), dy = -cpr_sine(a + 90);
        for (int j = -21; j <= 21; j++) {
            int u = (int)(104 * cpr_sine(a + j)), v = -(int)(104 * cpr_sine(a + j + 90));
            line(x, y, x + u, y + v, 3, i % 2 ? 0x713764 : 0x255587);
        }
        coin_icon(x + (int)(dx * 73), y + (int)(dy * 73), 17, icons[i], i);
        spark(x + (int)(dx * 110), y + (int)(dy * 110), 5, WHITE);
    }
    oval(x, y, 43, 43, AMBER);
    oval(x, y, 40, 40, INK);
    center(x, y - 9, M.wheel > 20 ? "幸运转盘" : prizes[M.prize], AMBER);
    for (int i = 0; i < 17; i++)
        rect(x - 16 + i, y - 121 + i, 33 - 2 * i, 2, PINK);
}
void cpr_machine(void) {
    table();
    marquee();
    if (M.wheel)
        wheel();
    if (U.shock)
        for (int j = 0; j < 28; j++) {
            int x = (j * 179) % 450 + 15, y = 310 + (int)((G.frame * 7 + j * 47) % 355);
            if (!M.wheel || x < 115 || x > 365)
                coin_icon(x, y, 10 + j % 9, j % 3 ? GOLD : GIANT, j);
        }
}
