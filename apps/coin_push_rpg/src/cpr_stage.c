#include "cpr_scene.h"

typedef struct {
    Color sky, haze, rock, grass, trim;
} Palette;
static const Palette biomes[] = {{0x1475b4, 0xffedb2, 0x63578e, 0x8ee148, 0x2cdac3},
                                 {0x52235b, 0xff9245, 0x66334e, 0xf8542c, 0xffc045},
                                 {0x114886, 0x81fadb, 0x527ccc, 0xe2ffff, 0x61d9ff},
                                 {0x251858, 0xff767a, 0x564570, 0xa45cbb, 0xf47298},
                                 {0x100e44, 0x8653c5, 0x483772, 0x756eff, 0x3df9ff},
                                 {0x06315c, 0x47ede3, 0x126196, 0x25cece, 0x6dfff1}};
static Vec offset(Vec p, float x, float y, float z) {
    return vec(p.x + x, p.y + y, p.z + z);
}
static Vec pad(int side, int pos) {
    int row = pos / 2;
    int x = (pos % 2 ? 225 : 163) + (row == 1 ? 6 : row == 2 ? -7 : 0);
    return anchor(side ? 854 - x : x, 166 + row * 87 + pos % 2 * 15, 28 + row * 119 + pos % 2 * 21);
}
static void pine(Vec p, float s, Color color) {
    beam(p, offset(p, 0, 0, 58 * s), 6 * s, 0x864835);
    for (int i = 0; i < 4; i++) {
        Vec t = offset(p, -i * s, 0, (18 + i * 16) * s);
        float r = (29 - i * 5) * s;
        crystal(t, r, r * .91f, 6 * s, .94f, 6, mix(color, INK, 95));
        crystal(offset(t, 0, 0, 6 * s), r * .94f, r * .86f, 31 * s, i == 3 ? 0 : .25f, 6,
                mix(color, 0xcafbe9, 29 * i));
    }
}
static void tree(Vec p, float s, Color c) {
    Vec fork = offset(p, 6 * s, 0, 42 * s);
    beam(p, fork, 7 * s, 0x773b39);
    for (int i = -1; i <= 1; i++) {
        Vec q = offset(fork, i * 24 * s, i * 6 * s, (!i ? 32 : i > 0 ? 10 : 5) * s);
        beam(offset(fork, 0, 0, -12 * s), q, 4 * s, 0x9e5644);
        gem(q, 32 * s, 23 * s, (i ? 21 : 26) * s, mix(c, 0x153861, 43 * (i + 1)));
        gem(offset(q, -7 * s, -5 * s, 13 * s), 21 * s, 17 * s, 14 * s, mix(c, 0xe5ffbb, 42));
    }
}
static void deadwood(Vec p, float s) {
    Vec joint = offset(p, -12 * s, -2, 32 * s), tip = offset(joint, 21 * s, 0, 37 * s);
    beam(p, joint, s * 9, 0x633940);
    beam(joint, tip, s * 6, 0x733f40);
    beam(tip, offset(tip, -5 * s, 2, 27 * s), s * 3, 0x492d3b);
    for (int i = -1; i <= 1; i += 2) {
        Vec a = i < 0 ? joint : tip, b = offset(a, i * 26 * s, 0, 9 * s);
        beam(a, b, 4 * s, 0x562e3c);
        beam(b, offset(b, 4 * s, 0, 24 * s), s * 2.6f, 0x6e3641);
        beam(b, offset(b, 18 * i * s, 2, 13 * s), s * 1.9f, 0x483040);
        beam(p, offset(p, i * s * 17, 8, 3 * s), 4 * s, 0x9a5644);
    }
}
static void flowers(Vec p, float s) {
    for (int i = 0; i < 3; i++) {
        Vec q = offset(p, (i - 1) * s * 9, 4 * i, (i == 1 ? 22 : 13 + i) * s);
        beam(p, q, 1.15f * s, 0x71b74e);
        facet(p, offset(p, (i - 1) * 19 * s, 3, 12 * s), offset(p, 3, 6, 5 * s), 0x13a581);
        for (int j = 0; j < 4; j++) {
            float x = cpr_sine(j * 90 + 20) * 3 * s, z = cpr_sine(j * 90 + 110) * 3 * s;
            gem(offset(q, x, 0, z), 2.7f * s, 2 * s, 2.8f * s, j & 1 ? 0xffaf20 : 0xffec56);
        }
        gem(offset(q, 0, 3, 0), 2 * s, 1, 2 * s, 0x981737);
    }
}
static void shards(Vec p, float s, Color c) {
    for (int i = -1; i <= 1; i++) {
        Vec a = offset(p, i * 13 * s, i * 7, 0),
            b = offset(a, i * 7 * s, 0, (i ? 19 + 6 * i : 34) * s);
        beam(a, b, 9 * s, c);
        Vec tip = offset(b, i * s * 5, 0, 14 * s);
        facet(offset(b, -9 * s, 0, 0), offset(b, 0, 9 * s, 0), tip, mix(c, WHITE, 171));
        facet(offset(b, 9 * s, 0, 0), offset(b, 0, 9 * s, 0), tip, c);
    }
}
static void fossil(Vec p) {
    Color ivory = 0xf4d6ae;
    beam(p, offset(p, 129, -8, 15), 6, 0xd2a589);
    for (int i = 0; i < 7; i++) {
        Vec a = offset(p, 18 * i, 0, 2 * i), b = offset(a, 7, 10, 17 + i * 2),
            q = offset(b, -7, 1, 18 + i * 2);
        gem(a, 8, 9, 9, ivory);
        beam(a, b, 4.7f, ivory);
        beam(b, q, 3.6f, ivory);
        facet(offset(q, -4, 0, 0), offset(q, 4, 0, 0), offset(q, -17, -5, 15), WHITE);
    }
    Vec h = offset(p, 135, 6, 22);
    gem(h, 30, 25, 24, ivory);
    gem(offset(h, -7, 20, 5), 10, 7, 11, 0x512f3b);
    gem(offset(h, 22, 4, -8), 21, 19, 9, 0xeac7aa);
    for (int j = 0; j < 4; j++)
        crystal(offset(h, 10 + j * 8, 17, -27), 1, 2, 14, 4, 4, ivory);
    beam(offset(h, 3, 4, 14), offset(h, -26, 1, 37), 5, ivory);
}
// A fractured cap and three uneven rock strata share their boundary
// vertices. Recess the foot to leave a dark seam below each ledge.
static void ledge(Vec p, float w, float d, float h, int seed, Color stone, Color cap) {
    Vec a[10], b[10];
    for (int k = 0; k < 10; k++) {
        int t = 36 * k + seed * 7;
        float s = .87f + .035f * ((k * 13 + seed * 7) % 6);
        a[k] = offset(p, w * cpr_sine(t) * s, d * cpr_sine(t + 90) * s, 0);
    }
    for (int k = 0; k < 10; k++)
        facet(a[k], p, a[(k + 1) % 10], mix(cap, WHITE, (k * 57 + seed * 17) % 54));
    for (int row = 0; row < 3; row++) {
        for (int k = 0; k < 10; k++) {
            int j = (seed * 13 + k * 7 + row * 23) % 9;
            b[k] = offset(a[k], (j - 4) * w * .029f, (4 - j) * d * .049f,
                          row == 0   ? -9 - j * 1.4f
                          : row == 1 ? -h * (.35f + j * .033f)
                                     : -h * .68f);
        }
        for (int k = 0; k < 10; k++) {
            int j = (k + 1) % 10;
            Color c = row ? mix(stone, 0x100d32, 18 + row * 41) : mix(cap, stone, 96);
            facet(a[k], a[j], b[k], mix(c, 0x9491cf, (k * 41 + seed * 37) % 91));
            facet(b[k], a[j], b[j], mix(c, INK, (k * 29 + seed * 23) % 86));
        }
        for (int k = 0; k < 10; k++)
            a[k] = b[k];
    }
}
static void hoard(Vec p, int stacks) {
    for (int i = 0; i < stacks; i++) {
        int n = (int[]){7, 13, 4, 9, 3}[i];
        Vec a = offset(p, ((i % 3) - 1) * 27 + (i / 3) * 12, i / 3 * 27, i / 3);
        for (int k = 0; k < n; k++)
            medallion(offset(a, 1.5f * cpr_sine(k * 29), 0, 5 * k), 13, 5, 0, GOLD, 47 * k + i);
        if (i == 1 || i == 3)
            medallion(offset(a, 3, 3, 5 * n), 13, 5, 63, GOLD, 39);
    }
    medallion(offset(p, -30, 31, 0), 12, 5, 22, GOLD, 99);
}
static void canyon(int side, int scene) {
    int dir = side ? -1 : 1;
    Palette t = biomes[scene];
    int arcade = scene == 5;
    float retreat = arcade ? M.view * 5.4f : 0;
    Color rock = arcade ? 0x575f99 : t.rock;
    Color grass = arcade ? 0x55ded3 : mix(t.grass, t.rock, 83);
    for (int i = 0; i < 5; i++) {
        Vec p = anchor(side ? 863 - i * 53 : -9 + i * 53, 46 + (i * 47 + side * 71) % 156,
                       -285 + i * 12);
        ledge(p, 133, 106, 664, i + side * 7, rock, mix(grass, t.haze, 96));
        if (i % 2)
            pine(p, 1.8f, arcade ? 0x138085 : t.grass);
    }
    for (int i = 0; i < 4; i++) {
        int x = (i & 1 ? 185 : 47) + (side ? 11 : -8);
        Vec p = anchor(side ? 854 - x : x, 83 + 35 * i + (side ? 31 : 0), -146 + i * 35);
        ledge(p, i & 1 ? 110 : 173, 80, 357, i + 9, rock, grass);
        if (i == 1 || i == 2) {
            if (scene == 1 || scene == 3)
                deadwood(p, 1.32f);
            else
                pine(p, i == 1 ? 1.4f : 1, scene == 2 ? 0x9ccde6 : 0x127669);
            flowers(offset(p, -34 * dir, 21, 0), 1.1f);
        } else
            shards(p, .91f, t.trim);
    }
    if (arcade) {
        Vec spruce = anchor(side ? 705 + M.view * 3 : 183 - M.view * 3, side ? 196 : 149, 47);
        ledge(spruce, 70, 47, 145, 3 + side, rock, grass);
        pine(spruce, side ? 1.27f : 1.19f, 0x137673);
        pine(offset(spruce, dir * 34, 16, 0), .64f, 0x0e6665);
        flowers(offset(spruce, -dir * 18, 19, 2), 1);
        for (int i = 0; i < 6; i++) {
            float x = (float[]){46, 166, 74, 184, 108, 12}[i] - retreat;
            Vec p =
                anchor(side ? 854 - x : x,
                       (int[]){244, 285, 344, 382, 423, 472}[i] + (side ? (i % 2 ? 7 : -23) : 0),
                       32 + i * 62);
            float w = (float[]){153, 116, 151, 61, 113, 137}[i];
            ledge(p, w, 72, 178, i + side * 5, 0x7776ae, mix(grass, WHITE, i % 3 * 27));
            if (i == 1 || i == 3 || i == 5)
                hoard(p, i == 3 && !side ? 5 : side && i == 1 ? 4 : 2);
            else if (i == 2 || i == 0)
                tree(p, i == 0 ? 1.07f : .82f, 0x50e3ac);
            else
                deadwood(p, .63f);
            flowers(offset(p, dir * (i == 3 ? 40 : 47), 33, 1), .9f);
            flowers(offset(p, -dir * 40, 26, 0), .69f);
        }
        return;
    }
    for (int i = 0; i < 3; i++) {
        Vec a = pad(side, i * 2);
        ledge(offset(a, -dir * 56, 0, 0), 163, 87, 226, i + side * 4, rock, grass);
        ledge(pad(side, i * 2 + 1), 58, 57, 183, 2 + i, rock, grass);
        if (!i) {
            if (side)
                deadwood(offset(a, 29, -10, 0), 1.24f);
            else
                tree(offset(a, 1, -33, 0), 1.1f,
                     scene == 1   ? 0xff8624
                     : scene == 2 ? 0xb4e1ff
                                  : t.grass);
        }
        shards(offset(a, -dir * (side ? 112 : 67), 33, 0), .7f, t.trim);
        if (!side)
            flowers(offset(a, -16, 43, 0), .68f);
    }
    Vec foot = anchor(side ? 768 : 78, 451, 389);
    ledge(foot, 155, 102, 207, side + 7, rock, mix(t.rock, t.trim, 74));
    if (side) {
        fossil(offset(foot, -107, 2, 13));
        deadwood(offset(foot, 51, -20, 0), 1.21f);
    } else {
        shards(offset(foot, 81, 7, 0), 1.34f, t.trim);
        flowers(offset(foot, 115, 36, 0), .94f);
    }
}
static void pin_mesh(const Pin *pin) {
    int x = pin->x, z = pin->z, r = pin->radius;
    if (pin->type == WEDGE) {
        Vec a = vec(x-r, 23, z), b = vec(x+r, 23, z), tip = vec(x, 23, z+r);
        facet(a, b, tip, 0xfdad67);
        facet(a, b, vec(x, 32, z + 4), 0xc57142);
        facet(a, vec(x, 32, z+4), tip, 0xffdd94);
        facet(b, vec(x, 32, z+4), tip, 0xa64934);
        block(vec(x, 16, z-4), 2*r, 19, 5, 0x793641);
    } else {
        medallion(vec(x, 9, z), r, 12, 90, pin->type == GEAR ? SILVER : COPPER, 0);
        if (r > 7)
            medallion(vec(x, 21, z), r * .55f, 3, 90, GOLD, 0);
    }
}
static void panel(Vec a, Vec b, Vec c, Vec d, Color color) {
    facet(a, b, c, color);
    facet(a, c, d, color);
}
// Splay the two jambs towards the viewer. u runs along the side wall,
// v measures depth out of the tunnel towards the centre of the machine.
static Vec spout(int side, float u, float v, float z) {
    return vec(180 + side * (189 + .65f*u - .76f*v),
               CPR_SPOUT_Y + .76f*u + .65f*v, z);
}
static void payout_arch(int side, int arcade) {
    Color stone = arcade ? 0x8789b0 : 0xbc6841;
    Color trim = arcade ? 0xace6ff : 0xffcb73;
    Color edge = arcade ? 0x424060 : 0x6a352f;
    Vec center = spout(side, 0, -7, CPR_SPOUT_Z);
    Vec last[4];
    for (int i = -1; i <= 9; ++i) {
        int angle = cpr_limit(i, 0, 8) * 180 / 8;
        float u = -cpr_sine(angle + 90), h = cpr_sine(angle);
        float base = i < 0 || i > 8 ? 42 : CPR_SPOUT_Z;
        Vec ring[] = {spout(side, u*22, -7, base + h*22),
                      spout(side, u*22, 4, base + h*22),
                      spout(side, u*26, 7, base + h*26),
                      spout(side, u*33, 3, base + h*33)};
        if (i >= 0) {
            facet(center, last[0], ring[0], 0x090820);
            panel(last[0], ring[0], ring[1], last[1], i > 6 ? 0x302746 : 0x181429);
            panel(last[1], ring[1], ring[2], last[2], i & 1 ? trim : mix(trim, edge, 60));
            panel(last[2], ring[2], ring[3], last[3], i & 1 ? stone : mix(stone, edge, 81));
            panel(last[3], ring[3], offset(ring[3], side*14, -8, 0),
                  offset(last[3], side*14, -8, 0), edge);
        }
        for (int k = 0; k < 4; ++k)
            last[k] = ring[k];
    }
    facet(center, spout(side, -22, -7, 42), spout(side, 22, -7, 42), 0x090820);
    panel(spout(side, -22, -7, 42), spout(side, 22, -7, 42),
          spout(side, 25, 16, 40), spout(side, -25, 16, 40), stone);
    beam(spout(side, -30, 16, 40), spout(side, 30, 16, 40), 3, trim);
    for (int j = -1; j <= 1; j += 2)
        beam(spout(side, j*23, 3, 47), spout(side, j*25, 16, 40), 3, edge);
}
static void arcade_mouth(void) {
    // Cut stone voussoirs step down to the two hinge seats.
    block(vec(180, 0, CPR_PIVOT_Z), 2*CPR_HALF_GAP, 10, 60, 0x101127);
    for (int side = -1; side <= 1; side += 2) {
        Vec seat = vec(180 + side*CPR_HALF_GAP, 10, CPR_PIVOT_Z);
        Vec throat = vec(180 + side*16, 8, CPR_PIVOT_Z - 10);
        facet(seat, throat, vec(180, 7, CPR_PIVOT_Z + 1), 0x101127);
        facet(throat, vec(180, 7, CPR_PIVOT_Z + 1), vec(180, 8, throat.z), 0x101127);
        beam(seat, throat, 2, 0x787095);
        Vec corner = offset(seat, side*48, 0, 32);
        Vec foot = vec(180 + side*193, 10, 331);
        Vec top = offset(foot, 0, 0, 100);
        Vec joint = offset(seat, side*68, 0, -34);
        facet(seat, corner, joint, 0x383451);
        facet(corner, top, joint, 0x29243e);
        facet(joint, top, foot, 0x413c60);
        panel(seat, joint, offset(joint, 0, -5, -8), offset(seat, 0, -5, -8), 0x141126);
        panel(joint, foot, offset(foot, 0, -5, -8), offset(joint, 0, -5, -8), 0x19132e);
        beam(seat, joint, 2, 0x656382);
        beam(joint, foot, 2, 0x656382);
    }
}
static void cabinet(int arcade) {
    Color body = arcade ? 0x68618a : 0xa75141;
    block(vec(180, -17, -50), 410, 24, 530, body);
    // Irregular diagonal seams across the full height of the backing.
    for (int j = 0; j < 6; j++) {
        int z = j * 95 - 130;
        Vec a = vec(-12, -3, z), b = vec(372, -3, z + 133), c = vec(372, -3, z + 228),
            d = vec(-12, -3, z + 95);
        Color c1 = mix(body, INK, j % 2 ? 18 : 40);
        facet(a, c, b, c1);
        facet(d, c, a, mix(c1, body, 139));
        if (!arcade) {
            beam(vec(-11, 0, z + 3), vec(371, 0, z + 136), 1.6f, 0x63323a);
            beam(vec(-11, 0, z + 6), vec(371, 0, z + 139), 1, 0xb85e48);
            int x = (j * 93) % 190;
            facet(vec(x, 0, z + 26 + x * .35f), vec(x + 170, 0, z + 82 + x * .35f),
                  vec(x + 100, 0, z + 68 + x * .35f), 0x99503e);
        }
    }
    for (int dir = -1; dir <= 1; dir += 2) {
        int x = 180 + dir * 197;
        for (int j = 0; j < 5; j++) {
            int z = j * 91;
            Vec a = vec(x - dir * 14, 8, z), b = vec(x - dir * 14, 8, z + 91),
                c = vec(x + dir * 29, 35, z + 28), d = vec(x + dir * 49, 16, z + 106);
            facet(a, b, c, arcade ? 0x3a3458 : 0x653235);
            facet(b, d, c, arcade ? 0x777096 : 0xab593d);
            facet(c, d, vec(x + dir * 100, 17, z), arcade ? 0x555374 : 0x893c34);
        }
        if (!arcade) {
            beam(vec(x - dir * 13, 12, 0), vec(x - dir * 13, 12, 429), 5, 0xd58a4a);
            for (int i = 0; i < 7; i++)
                medallion(vec(x, 18, 17 + 61 * i), 6, 5, 90, COPPER, i * 29);
        }
        block(vec(x, 179, -106), 24, 364, 70, 0x17142f);
        if (!arcade)
            block(vec(x + dir * 15, 180, -95), 7, 365, 102, body);
        block(vec(x, 75, -4), 22, 150, 29, body);
        payout_arch(dir, arcade);
    }
    block(vec(180, 180, -26), 360, 360, 26, 0x241e42);
    for (int i = 0; i < 12; i++)
        block(vec(15 + 30 * i, 182, -2), 29, 355, 2.3f, i % 2 ? 0x4d4683 : 0x524a89);
    block(vec(180, 360, -71), 360, 3, 70, 0x26192f);
    block(vec(180, 360, -12), 360, 4, 9, 0x5c4070);
    block(vec(180, 360, -4), 360, 4, 4, AMBER);
    block(vec(180, 32, 0), 331, 52, 19, 0x354769);
    for (int i = 0; i < (arcade ? CPR_GUIDES : CPR_PINS); i++)
        pin_mesh(arcade ? &cpr_guides[i] : &cpr_pins[i]);
    if (!arcade)
        return;
    arcade_mouth();
    // Tower rack behind the fifth lane, with a sill at the launch height.
    block(vec(CPR_BAY_X, 2, 22), 34, 9, 101, 0x100c24);
    for (int side = -1; side <= 1; side += 2) {
        block(vec(CPR_BAY_X + side*17, 8, 23), 5, 17, 99, 0x575072);
        block(vec(CPR_BAY_X + side*15, 17, 23), 2, 2, 99, 0xb9b4d7);
    }
    block(vec(CPR_BAY_X, 10, 121), 40, 18, 5, 0x8585ae);
    block(vec(CPR_BAY_X, 26, 20), 35, 44, 7, 0x544764);
    block(vec(180, 7, 142), 254, 12, 156, 0x191432);
    block(vec(180, 14, 145), 249, 7, 153, 0xd2c5ee);
    block(vec(180, 18, 148), 242, 6, 147, 0x3b2944);
    block(vec(180, 21, 151), 227, 4, 141, 0xffad38);
    block(vec(180, 23, 155), 219, 3, 133, 0x451629);
    for (int i = 0; i < 8; i++)
        for (int j = 0; j < 2; j++) {
            gem(vec(j ? 297 : 63, 23, 155 + i * 19), 4, 4, 4, 0xffeeff);
            gem(vec(78 + 29 * i, 23, j ? 295 : 149), 3, 4, 3, 0xffedfb);
        }
    for (int i = 0; i <= 8; i++) {
        int x = 45 * i;
        beam(vec(x, 26, CPR_LANE_Z - 15), vec(x, 39, CPR_LANE_Z + 13), 4.6f, 0xbab8d4);
        medallion(vec(x, 39, CPR_LANE_Z + 11), 4, 6, 90, SILVER, 0);
    }
}
void cpr_terrain(int scene) {
    Palette t = biomes[scene];
    grad(0, 0, CPR_W, 183, t.sky, t.haze);
    grad(0, 183, CPR_W, CPR_H - 183, t.rock, 0x110e29);
    for (int i = 0; i < 38; i++) {
        Vec q = anchor(i * 24 - 12, 263, -412 + i % 3 * 57);
        crystal(q, 100, 110, 157 + i * 97 % 196, 0, 6, mix(t.rock, t.haze, 72 + 34 * (i % 4)));
    }
    canyon(0, scene);
    canyon(1, scene);
    cabinet(scene == 5);
}
static void swinging_blade(Blade b) {
    Vec root = vec(b.px, CPR_WALL_Y, b.pz);
    Vec tip = offset(root, CPR_BLADE*b.dx, 0, CPR_BLADE*b.dz);
    Vec left = offset(root, CPR_ROOT*b.dz, 0, -CPR_ROOT*b.dx);
    Vec right = offset(root, -CPR_ROOT*b.dz, 0, CPR_ROOT*b.dx);
    Vec crest = offset(root, 0, 7, 0);
    Vec edge = offset(tip, 0, 3, 0);
    facet(offset(left, -5, -18, -16), offset(right, -5, -18, -16),
          offset(tip, -5, -18, -16), P.mode == ARCADE ? 0x221b39 : 0x502034);
    cpr_bounds();
    facet(left, crest, edge, 0xffffff);
    facet(crest, right, edge, 0xa5b3d2);
    panel(right, offset(right, 0, -7, 0), tip, edge, 0x414460);
    panel(left, offset(left, 0, -7, 0), tip, edge, 0x75809c);
    Vec outer = offset(crest, 0, 0, 9), inner = offset(crest, 0, 3, 6);
    for (int i = 1; i <= 8; ++i) {
        float u = cpr_sine(i*45), v = cpr_sine(i*45 + 90);
        Vec a = offset(crest, 9*u, 0, 9*v), h = offset(crest, 6*u, 3, 6*v);
        panel(outer, a, h, inner, v > 0 ? 0xf3f9ff : 0x616d87);
        facet(inner, h, offset(crest, 0, 4, 0), 0x313954);
        outer = a;
        inner = h;
    }
    gem(offset(crest, 0, 5, 0), 3.5f, 2, 3.5f, 0xb6d2eb);
    cpr_bounds();
}
void cpr_mechanism(void) {
    float face = cpr_front(&D);
    block(vec(180, face * .5f, 0), 330, face, CPR_SHELF, 0x342649);
    for (int j = 0; j < 7; j++) {
        float x = 42 + 46 * j;
        block(vec(x, face * .5f, CPR_SHELF), 44, face - 7, .25f, 0x6551a2);
        for (int i = -1; i <= 1; i += 2)
            facet(vec(x + i * 14, face * .55f, 20), vec(x, face * .55f + 16, 20),
                  vec(x, face * .55f + 4, 20), 0x997ec9);
    }
    block(vec(180, face - 4, CPR_SHELF), 331, 8, 1, 0xffcd57);
    for (int i = 0; i < 9; i++)
        block(vec(36 + 36 * i, face + 1, 4), 21, 3, 7, 0x513668);
    cpr_bounds();
    if (D.rail)
        for (int i = 0; i < 2; i++)
            block(vec(i ? 358 : 2, 245, 4), 4, 230, 13, 0x1cf0ff);
    cpr_bounds();
    for (int side = -1; side <= 1; side += 2)
        swinging_blade(cpr_blade(D.baffle_deg, side));
    if (P.mode != ARCADE)
        for (int j = 0; j < CPR_PINS; j++) {
            const Pin *pin = &cpr_pins[j];
            if (pin->type != GEAR)
                continue;
            for (int i = 0; i < 8; i++) {
                int a = (pin->x < 180 ? 1 : -1) * (int)(G.frame % 90) * 4 + 45 * i;
                float r = pin->radius;
                facet(vec(pin->x + (r+4)*cpr_sine(a), 23, pin->z + (r+4)*cpr_sine(a+90)),
                      vec(pin->x + (r-3)*cpr_sine(a-17), 23, pin->z + (r-3)*cpr_sine(a+73)),
                      vec(pin->x + (r-3)*cpr_sine(a+17), 23, pin->z + (r-3)*cpr_sine(a+107)), ICE);
            }
            cpr_bounds();
        }
    int gate = cpr_gate(&D), r = 28 + (P.mode == ARCADE ? 0 : P.talent[GATE] * 4);
    Color rim = U.flash_gate ? WHITE : 0xffc448;
    for (int i = -1; i <= 1; i += 2) {
        beam(vec(gate + i * r, 32, 108), vec(gate + i * r, 32, 86), 4, rim);
        beam(vec(gate + i * r, 32, 86), vec(gate, 32, 72), 4, rim);
    }
    block(vec(gate, 30, 106), 2 * r, 9, 5, rim);
    cpr_bounds();
    for (int i = 0; i < D.count; i++) {
        Coin *a = &D.coins[i];
        if (a->state == STATE_DROPPING) {
            cpr_chute_coin(a);
            cpr_bounds();
            continue;
        }
        int tilt = a->tilt;
        if (a->state == STATE_DECK && tilt > 45)
            tilt = 45;
        if (!tilt && a->z > 4 && a->vy > 1 && a->z != CPR_SHELF)
            tilt = 9;
        if (a->kind == CHEST && !tilt) {
            block(vec(a->x, a->y, a->z), 32, 24, 11, 0xc55328);
            block(vec(a->x, a->y, a->z + 10), 33, 25, 4, AMBER);
            block(vec(a->x, a->y + 10, a->z + 4), 7, 7, 8, WHITE);
            cpr_bounds();
        } else {
            float z = a->z;
            if (a->state == STATE_DECK && a->y < 65 && tilt && z >= CPR_SHELF)
                z = cpr_clip(z - a->radius * cpr_sine(tilt), CPR_SHELF, z);
            cpr_disc(vec(a->x, a->y, z), a, tilt);
        }
    }
    cpr_bounds();
    if (U.clang)
        for (int i = 0; i < 7; i++) {
            int k = 18 - U.clang;
            Vec p = vec(U.cx + 2 * k * cpr_sine(i * 51), 42, U.cz + 2 * k * cpr_sine(i * 51 + 90));
            crystal(p, 2, 2, 6, 0, 4, i % 2 ? WHITE : AMBER);
        }
    cpr_bounds();
}
Vec cpr_shield_center(int slot) { return offset(pad(0, slot), 0, 0, 31); }
// The banks are well off the optical axis. Shear local coordinates
// towards the lens so small face details sit on the front of the helmet.
static Vec local(Vec p, float x, float y, float z) {
    return offset(p, x + (p.x < 180 ? .26f : -.29f) * y, y, z);
}
static void spike(Vec a, Vec b, float r, Color c) {
    Vec l = offset(a, -r, 0, 0), m = offset(a, 0, r, 0), h = offset(a, r, 0, 0);
    facet(l, m, b, mix(c, WHITE, 63));
    facet(m, h, b, mix(c, INK, 51));
    facet(h, l, b, c);
}
static void blade(Vec a, Vec b, float w, Color c) {
    float dx = b.x - a.x, dz = b.z - a.z, k = w / cpr_root(dx * dx + dz * dz + 1);
    Vec l = offset(a, -dz * k, 0, dx * k), r = offset(a, dz * k, 0, -dx * k),
        m = offset(a, 0, w, 0);
    facet(l, m, b, WHITE);
    facet(m, r, b, c);
    beam(offset(a, -dz * k * 1.6f, 0, dx * k * 1.6f), offset(a, dz * k * 1.6f, 0, -dx * k * 1.6f),
         2, AMBER);
}
static void boots(Vec p, Color c) {
    crystal(offset(p, 0, 0, 1), 24, 19, 1, .98f, 12, 0x30203d);
    for (int j = -1; j <= 1; j += 2) {
        Vec foot = offset(p, 8 * j, 3 * j, 5);
        beam(foot, offset(p, j * 5, 0, 20), 5.8f, 0x382841);
        gem(offset(foot, 2, 3, 0), 7, 9, 5, 0x53415b);
        crystal(offset(foot, 0, 0, 2), 6, 6, 7, .84f, 6, c);
        crystal(offset(foot, 0, 0, 8), 6, 6, 2, 1, 6, AMBER);
    }
}
static void helmet(Vec p, int id, Color c) {

    int open = id == 2 || id == 3 || id == 4 || id == 5 || id == 9;
    Color hair = id == 3 ? 0xce322d : id == 4 ? 0xa3f373 : id == 9 ? 0x86d7ff : 0xffdf85;
    gem(local(p, 1, -2, 46), 19, 16, 19, open ? hair : c);
    gem(local(p, 3, 8, 43), 15, 10, 13, open ? 0xffce9d : 0x211735);
    for (int d = -1; d <= 1; d += 2) {
        Vec eye = local(p, 5 + d * 6, 19, 44);
        beam(eye, offset(eye, d * 4, 0, 1.7f), 1.8f, open ? 0x361b2d : 0x56f6ff);
        if (open)
            gem(offset(eye, 1, 0, -2), 1.8f, 1.4f, 2.7f, INK);
        Vec ear = local(p, 1 + d * 15, 8, 49);
        spike(ear, offset(ear, -6, 3, -19), 5, open ? hair : c);
        if (id == 1 || id == 10 || id == 11) {
            Vec base = local(p, d * 12, 2, 55), knee = offset(base, d * 9, 0, 5);
            beam(base, knee, 4, AMBER);
            spike(knee, offset(knee, d * (id == 1 ? -4 : 6), 0, id == 10 ? 17 : 12), 4, WHITE);
        }
        if (id == 5) {
            Vec t = local(p, d * 9, 2, 67);
            gem(t, 5, 5, 16, WHITE);
            gem(offset(t, 0, 4, 0), 2.7f, 2, 12, PINK);
        }
        if (id == 8) {
            gem(local(p, 4 + d * 7, 18, 45), 7, 5, 7, 0xba6725);
            gem(local(p, 4 + d * 7, 22, 45), 5, 3, 5, d == 1 ? ICE : 0x7ae5d0);
        }
        if (id == 2 || id == 9) {
            spike(local(p, d * 10, 4, 55), local(p, d * 16, 3, 68), 6, id == 2 ? AMBER : ICE);
            gem(local(p, d * 15, -6, 36), 7, 8, 15, hair);
        }
    }
    if (id == 3) {
        gem(local(p, 0, 0, 55), 26, 22, 5, 0x713269);
        crystal(local(p, -3, 0, 56), 17, 15, 12, .59f, 6, 0xa9374a);
        spike(local(p, -3, 0, 68), local(p, -21, 0, 74), 9, 0xff7540);
    } else if (id == 4 || id == 7) {
        Vec tip = local(p, -6, 1, 68);
        spike(local(p, 0, 0, 52), tip, 18, c);
        for (int d = -1; d <= 1; d += 2)
            beam(local(p, d * 17, 13, 40), local(p, 1, 17, 58), 4, c);
        if (id == 7)
            gem(local(p, 3, 16, 38), 14, 6, 6, 0x793ab1);
    } else if (open) {
        for (int i = -1; i <= 1; i++)
            spike(local(p, 9 * i, 12, 57), local(p, 9 * i + 5, 18, 48 + i * 3), 6, hair);
        gem(local(p, 2, 14, 57), 6, 5, 6, id == 9 ? ICE : AMBER);
    } else {
        gem(local(p, 0, 1, 55), 19, 16, 10, c);
        beam(local(p, -13, 14, 51), local(p, 17, 14, 51), 2.6f, AMBER);
        if (id != 8)
            spike(local(p, 5, 20, 54), local(p, 5, 21, 37), 4, c);
        if (id == 0 || id == 6 || id == 11) {
            Color plume = id == 6 ? ICE : id == 11 ? AMBER : 0xe73d57;
            gem(local(p, -3, 1, 65), 7, 5, 7, plume);
            spike(local(p, -6, 0, 68), local(p, -26, 0, 54), 6, plume);
        }
    }
}
static void armament(Vec p, int id, int thrust, Color c) {
    Vec grip = local(p, 21, 11, 27), off = local(p, -14, 12, 25);
    Vec tip = offset(grip, 9 + thrust, 0, 31 - 2 * thrust);
    if (id == 1 || id == 4 || id == 8)
        off = local(p, 11, 17, 20);
    for (int d = -1; d <= 1; d += 2) {
        Vec arm = local(p, d * 15, 3, 30), hand = d > 0 ? grip : off;
        beam(arm, hand, 5.3f, 0x784049);
        gem(arm, 9, 10, 8, c);
        gem(offset(arm, 0, 0, 4), 9, 8, 5, mix(c, WHITE, 87));
        gem(hand, 6, 6, 6, 0xb57648);
    }
    if (id == 0 || id == 10) {
        Vec a = local(p, -14, 20, 24);
        gem(a, 16, 8, 19, AMBER);
        gem(offset(a, 0, 5, 0), 13, 6, 16, id == 10 ? 0xa22836 : 0x336bbc);
        spike(offset(a, 0, 11, 9), offset(a, 0, 12, -13), 7, AMBER);
        gem(offset(a, 2, 13, 2), 5, 3, 5, c);
    }
    if (id == 4) {
        Vec n = local(p, 15, 14, 26);
        for (int d = -1; d <= 1; d += 2) {
            Vec a = offset(grip, 5, 0, d * 14), b = offset(grip, -5, 0, d * 26);
            beam(grip, a, 2.4f, AMBER);
            beam(a, b, 2.2f, 0xc38d3f);
            beam(n, b, .84f, WHITE);
        }
        beam(n, offset(n, 25, 0, 1), 1.4f, MINT);
        blade(offset(n, 24, 0, 1), offset(n, 32, 0, 1), 2, MINT);
    } else if (id == 1 || id == 8) {
        beam(off, tip, 2.6f, AMBER);
        for (int d = -1; d <= 1; d += 2) {
            Vec a = offset(tip, 10 * d, 0, 1);
            gem(a, 8, 6, id == 8 ? 10 : 7, id == 8 ? 0xd08344 : 0x8798ba);
            if (id == 1) {
                Vec l = offset(a, 6 * d, 1, 13), r = offset(a, 2 * d, 1, -13);
                facet(tip, l, r, ICE);
                facet(offset(a, 11 * d, 0, 0), l, r, WHITE);
            } else
                gem(offset(a, 0, 6, 0), 4, 3, 5, ICE);
        }
    } else if (id == 2 || id == 3 || id == 5 || id == 9) {
        beam(offset(grip, -5, 0, -19), tip, 2.6f, AMBER);
        if (id == 2) {
            beam(offset(tip, -10, 0, 0), offset(tip, 10, 0, 0), 3.3f, WHITE);
            beam(offset(tip, 0, 0, -8), offset(tip, 0, 0, 12), 3.3f, WHITE);
        } else if (id == 5)
            medallion(tip, 10, 4, 90, GOLD, 4);
        else
            for (int j = -1; j <= 1; j++)
                spike(offset(tip, j * 4, 0, -5), offset(tip, j * 9, 0, j ? 10 : 18), 5,
                      id == 3 ? j ? 0xff5420 : AMBER : ICE);
        gem(offset(tip, 0, 4, 0), 4, 4, 5, id == 3 ? AMBER : WHITE);
    } else {
        if (id == 6) {
            beam(offset(grip, -4, 0, -23), tip, 2.2f, AMBER);
            blade(tip, offset(tip, 4, 0, 20), 6, ICE);
        } else {
            beam(grip, offset(grip, 3, 0, 7), 2.4f, AMBER);
            blade(offset(grip, 3, 0, 7), offset(tip, 4, 0, id == 11 ? 13 : 3), id == 11 ? 7 : 5,
                  id == 7 ? LILAC : ICE);
            if (id == 7)
                blade(off, offset(off, -17, 0, 23), 4, LILAC);
        }
    }
}
static void hero(Vec p, int id, int thrust) {
    Color c = U.hit[id] ? WHITE : classes[id], dark = mix(c, 0x1b102e, 117);
    boots(p, dark);
    p.x += thrust;
    p.z += 1.7f * cpr_sine(G.frame * 4 % 360 + id * 50);
    int robe = id == 2 || id == 3 || id == 9;
    Vec tail = offset(p, -29 - thrust, -7, 10 + 5 * cpr_sine(G.frame * 5 % 360 + id * 28));
    for (int j = 0; j < 3; j++)
        facet(offset(p, -10 + j * 6, -8, 36), offset(tail, 10 * j, -j * 4, j % 2 * 5),
              offset(tail, 10 * j + 13, 0, 0), j == 1 ? c : dark);
    crystal(offset(p, 0, 0, 10), robe ? 20 : 14, 13, 14, .63f, 6, dark);
    gem(offset(p, 0, 0, 26), 15, 12, 14, c);
    for (int d = -1; d <= 1; d += 2)
        beam(local(p, d * 10, 9, 31), local(p, 0, 13, 23), 2.3f, AMBER);
    crystal(offset(p, 0, 0, 15), 14, 13, 4, .98f, 6, 0x562c3b);
    gem(local(p, 1, 13, 17), 5, 3, 4, AMBER);
    helmet(p, id, c);
    armament(p, id, thrust, c);
}
static void snarl(Vec p, float r, Color c) {
    gem(p, r, r * .84f, r * .83f, c);
    Color bone = mix(c, WHITE, 171);
    Vec jaw = local(p, -r * .38f, r * .62f, -r * .31f);
    gem(jaw, .79f * r, .62f * r, .46f * r, 0x481331);
    gem(offset(jaw, -r * .22f, 0, r * .21f), .8f * r, .65f * r, .25f * r, c);
    for (int d = -1; d <= 1; d += 2) {
        Vec eye = local(p, (d * .41f - .21f) * r, r * .97f, .12f * r);
        beam(eye, offset(eye, d * r * .32f, 0, r * .22f), .11f * r, 0xffec86);
        beam(offset(eye, 0, 0, .16f * r), offset(eye, d * r * .45f, 0, r * .53f), .12f * r,
             mix(c, INK, 86));
        Vec h = local(p, d * r * .54f, 0, r * .61f);
        spike(h, offset(h, (d * .54f + .32f) * r, -r * .36f, r * .85f), r * .23f, bone);
        Vec tooth = local(jaw, d * r * .37f, r * .68f, 0);
        spike(tooth, offset(tooth, -r * .09f, 0, -r * .42f), .12f * r, WHITE);
    }
}
static void wing(Vec p, int dir, float reach, Color c) {
    float span = reach * dir;
    Vec elbow = offset(p, span * .53f, -7, 65 + 6 * cpr_sine(G.frame * 4 % 360));
    Vec outer = offset(elbow, span * .56f, -9, 29);
    beam(p, elbow, 6, c);
    spike(elbow, outer, 7, mix(c, WHITE, 163));
    Vec last = p;
    for (int j = 0; j < 4; j++) {
        Vec q = offset(p, span * (.34f + j * .23f), -4, 8 * j - 12 + (j == 3 ? 19 : 0));
        Vec notch = offset(q, -.1f * span, -3, 17);
        facet(elbow, last, notch, mix(c, 0x33123b, 139));
        facet(elbow, notch, q, mix(c, 0x9f184f, 98));
        beam(elbow, q, 2.1f, c);
        last = q;
    }
    facet(elbow, outer, last, mix(c, INK, 100));
}
static void claw(Vec p, float r, Color c) {
    gem(p, r, r * .94f, r * .72f, c);
    for (int j = -1; j <= 1; j++) {
        Vec a = local(p, j * r * .48f, r * .67f, 0);
        spike(a, offset(a, -r * .24f, r * .57f, -r * .64f), r * .21f, 0xfff0cf);
    }
}
static void beetle(Vec p, float s, Color c) {
    for (int d = -1; d <= 1; d += 2)
        for (int j = 0; j < 4; j++) {
            Vec knee = offset(p, d * (31 + j * 3) * s, (j - 2) * 12 * s, (34 - j * 3) * s);
            Vec foot = offset(knee, d * (6 + j * 3) * s, (j - 1) * 8 * s, -(34 - j * 3) * s);
            beam(offset(p, 0, 0, 19 * s), knee, 4 * s, c);
            spike(knee, foot, 4 * s, mix(c, INK, 132));
        }
    gem(offset(p, 10, -12, 35 * s), 28 * s, 24 * s, 24 * s, c);
    for (int j = -1; j <= 1; j++)
        spike(offset(p, 11 + j * 13 * s, -7, 50 * s), offset(p, 15 + j * 19 * s, -9, 68 * s), 7 * s,
              0xf18cfc);
    snarl(local(p, -9 * s, 14 * s, 24 * s), 19 * s, mix(c, INK, 64));
}
static void minion(Vec p, int i, Color c) {
    crystal(p, 36, 19, 2, .86f, 12, 0x2f223f);
    float wave = cpr_sine(G.frame * 6 % 360 + i * 57);
    if (i == 0)
        beetle(p, .86f, c);
    else if (i == 1) {
        gem(offset(p, 0, 0, 23), 19, 17, 23, 0xfd5822);
        for (int d = -1; d <= 1; d++) {
            Vec q = offset(p, d * 14, 0, 34);
            spike(q, offset(q, 9 + wave * 6, 0, d ? 22 : 38), 10, d ? 0xff7136 : AMBER);
            if (d)
                claw(offset(p, d * 25, 6, 17 + wave * 4), 10, c);
        }
        snarl(offset(p, -4, 5, 32 + wave * 3), 21, c);
        gem(local(p, -3, 22, 15), 7, 6, 10, 0xffed61);
    } else {
        for (int j = 0; j < 6; j++) {
            Vec q = offset(p, 32 - j * 10 + wave * j, 0, 9 + j * j * 1.5f);
            gem(q, 12 + j, 15, 11 + j, c);
            if (j > 1)
                spike(q, offset(q, 14, 0, 21), 6, 0x89eb54);
        }
        snarl(offset(p, -20 + wave * 5, 2, 49), 20, c);
    }
}
static void beast(Vec p, int id, Color c) {
    float sway = 4 * cpr_sine(G.frame * 3 % 360);
    Color dark = mix(c, INK, 106), armor = mix(c, WHITE, 93);
    crystal(p, 82, 53, 3, .96f, 12, 0x2a1c36);
    if (id == 2) {
        beetle(p, 1.58f, c);
        Vec base = offset(p, 35, -21, 38), arch = offset(base, 39, 0, 74);
        beam(base, arch, 14, c);
        beam(arch, offset(arch, -33, 10, 28), 11, ICE);
        spike(offset(arch, -33, 10, 28), offset(arch, -53, 12, 0), 12, WHITE);
        for (int d = -1; d <= 1; d += 2) {
            Vec a = local(p, d * 54, 38, 46 + sway);
            claw(a, 23, c);
            for (int j = -1; j <= 1; j += 2)
                spike(offset(a, 13 * j, 9, 9), offset(a, 6 * j, 11, 44), 11, ICE);
        }
        return;
    }
    if (id == 8) {
        gem(offset(p, 0, 0, 29), 68, 41, 36, dark);
        for (int j = -1; j <= 1; j += 2)
            claw(local(p, 44 * j, 34, 16), 19, c);
        for (int i = 0; i < 9; i++) {
            int row = i / 3, col = i % 3 - 1;
            Vec a = offset(p, col * 25, 0, 32),
                b = offset(p, col * 51 + (row - 1) * 25, 32 - row * 31, 65 + row * 41 + col * 6);
            Vec q = offset(b, sway * cpr_sine(i * 47) + sway, -4,
                           4 * cpr_sine(G.frame * 4 % 360 + i * 41));
            Vec joint = offset(q, 10, -5, -22);
            beam(a, joint, 11, c);
            gem(joint, 11, 10, 12, c);
            beam(joint, q, 9, armor);
            snarl(q, i & 1 ? 18 : 16, i & 1 ? armor : c);
        }
        return;
    }
    if (id == 3) {
        // Night queen: a floating mantle with two scalloped, feathered fans.
        Vec waist = offset(p, 0, 0, 64);
        for (int d = -1; d <= 1; d += 2) {
            Vec hinge = offset(waist, 33 * d, -14, 52 + sway);
            for (int j = 0; j < 6; j++) {
                Vec quill = offset(hinge, d * (76 - 8 * j), 0, 40 - j * 23);
                Vec joint = offset(hinge, d * 23, 1, 6 - j * 7);
                facet(hinge, quill, joint, mix(c, LILAC, 21 * j));
                spike(joint, quill, 8, mix(c, 0x491339, 24 * j));
            }
            beam(waist, hinge, 7, armor);
            claw(local(p, d * 44, 24, 76 + sway * d), 13, armor);
            beam(hinge, local(p, d * 44, 24, 76 + sway * d), 7, dark);
        }
        crystal(offset(p, 0, 0, 17), 48, 30, 55, .41f, 6, dark);
        for (int j = -2; j <= 2; j++)
            spike(local(waist, j * 8, 16, 4), local(p, j * 22, 31, 7 + j * j * 5), 12, c);
        gem(offset(waist, 0, 0, 21), 30, 21, 31, c);
        snarl(offset(waist, 0, 8, 56), 26, armor);
        for (int j = -2; j <= 2; j++)
            spike(local(waist, 10 * j, 9, 71), local(waist, j * 17, 0, 104 - j * j * 4), 7, AMBER);
        medallion(local(p, 0, 31, 82), 14, 5, 90, RUBY, 0);
        return;
    }
    if (id == 4) {
        // A suspended, many-armed sentinel orbiting a single luminous eye.
        Vec heart = offset(p, 0, 0, 91 + sway);
        for (int j = 0; j < 12; j++) {
            int a = j * 30 + (int)(G.frame % 360);
            Vec q = offset(heart, 70 * cpr_sine(a), -22, 70 * cpr_sine(a + 90));
            Vec b = offset(heart, 70 * cpr_sine(a + 30), -22, 70 * cpr_sine(a + 120));
            beam(q, b, 2, 0xffce87);
            gem(q, 5, 6, 7, j % 2 ? ICE : AMBER);
        }
        for (int d = -1; d <= 1; d += 2)
            for (int j = 0; j < 2; j++) {
                Vec wrist = local(heart, d * (89 - j * 19), 11, 32 - j * 80 + d * sway);
                Vec elbow = offset(wrist, 6 * d, -31, j ? 32 : -41);
                beam(heart, elbow, 10, dark);
                beam(elbow, wrist, 9, c);
                claw(wrist, 18, armor);
            }
        gem(heart, 49, 36, 57, c);
        for (int j = -2; j <= 2; j++) {
            spike(local(heart, j * 17, 15, 28), local(heart, j * 30, 0, 59 + j * j * 5), 13, armor);
            spike(local(heart, j * 13, 18, -34), local(heart, j * 19, 0, -85 + j * j * 9), 12,
                  dark);
        }
        gem(local(heart, 0, 29, 0), 42, 22, 29, 0x311742);
        gem(local(heart, 0, 47, 0), 28, 13, 23, 0xe552ec);
        gem(local(heart, 0, 59, 0), 9, 6, 22, 0xffe898);
        return;
    }
    if (id == 7 || id == 6) {
        for (int d = -1; d <= 1; d += 2)
            wing(offset(p, d * 17, -30, 77), d, id == 7 ? 91 : 78, c);
        Vec root = offset(p, 25, -5, 35), tail = offset(p, 90, -6, 42 + sway);
        beam(root, tail, 14, c);
        spike(tail, offset(tail, 20, 3, 43), 12, armor);
    }
    for (int d = -1; d <= 1; d += 2) {
        Vec foot = offset(p, d * 33, 17, 15);
        beam(foot, offset(p, d * 23, 0, 54), 19, dark);
        claw(foot, 22, c);
    }
    p.z += sway;
    gem(offset(p, 0, 0, 63), 52, 42, 54, c);
    for (int j = 0; j < 5; j++) {
        Vec t = local(p, -4, 39, 35 + j * 11);
        gem(t, 26 + j * 2, 12, 10, j % 2 ? armor : mix(c, 0xffbe64, 114));
        if (id == 5 || id == 1)
            for (int d = -1; d <= 1; d += 2)
                gem(offset(t, d * 19, 9, 0), 3, 3, 3, id == 5 ? ICE : AMBER);
    }
    for (int d = -1; d <= 1; d += 2) {
        Vec shoulder = offset(p, d * 40, 9, 84), fist = local(p, d * 60, 30, 44 + d * sway);
        beam(shoulder, fist, 18, dark);
        gem(shoulder, 24, 23, 21, armor);
        for (int j = 0; j < 3; j++)
            spike(offset(shoulder, d * j * 8, 0, 11),
                  offset(shoulder, d * (9 + j * 12), 0, 35 - j * 5), 7, c);
        claw(fist, id == 5 ? 31 : 21, c);
        if (id == 0)
            pine(offset(shoulder, 0, 0, 10), .66f, 0x26ab68);
        if (id == 1 || id == 5) {
            crystal(offset(fist, 0, 0, 11), 25, 24, 15, .96f, 6, 0x514465);
            gem(local(fist, 0, 23, 15), 6, 4, 7, id == 1 ? PEACH : ICE);
        }
    }
    Vec crown = offset(p, id == 7 ? -32 : -6, 10, id == 7 ? 126 : 112);
    beam(offset(p, 0, 0, 83), crown, 28, c);
    snarl(crown, id == 7 ? 37 : 34, c);
    if (id == 7) {
        Vec muzzle = local(crown, -34, 24, -10);
        gem(muzzle, 28, 22, 13, c);
        gem(offset(muzzle, -2, 1, -19), 24, 19, 6, 0xd76926);
        for (int j = 0; j < 4; j++)
            spike(local(muzzle, -19 + j * 10, 16, -3), local(muzzle, -22 + j * 10, 18, -16), 4,
                  WHITE);
        for (int j = 0; j < 4; j++)
            spike(offset(crown, 12 + j * 7, -3, 25 - j * 11),
                  offset(crown, 39 + j * 10, -5, 46 - j * 12), 8, AMBER);
    } else if (id == 0) {
        tree(offset(crown, 0, -12, 14), .69f, 0x92eb51);
    } else if (id == 1) {
        gem(local(p, 0, 52, 60), 20, 9, 24, 0xff7623);
        gem(local(p, 0, 61, 60), 11, 6, 15, 0xffdf4b);
    } else if (id == 6) {
        for (int d = -1; d <= 1; d += 2) {
            Vec horn = offset(crown, d * 37, -3, 31);
            beam(offset(crown, d * 21, 0, 15), horn, 8, 0x4d1936);
            spike(horn, offset(horn, -12 * d, 2, 29), 7, 0xff7848);
        }
        medallion(local(p, 0, 51, 68), 14, 7, 90, RUBY, 0);
    } else
        shards(offset(crown, 0, 0, 23), .73f, ICE);
}
static Vec enemy(int k, int boss) {
    return boss >= 0 ? anchor(703, 344, 301)
                     : anchor(k == 1 ? 640 : 663, 182 + 87 * k, 64 + 121 * k);
}
Screen cpr_target(int i) {
    int boss = cpr_boss();
    return screen_at(offset(enemy(i, boss), 0, 10, boss < 0 ? 66 : 157));
}
static void strike(Vec p, int id, int age) {
    int ranged = id == 2 || id == 3 || id == 4 || id == 5 || id == 9;
    Vec a = local(p, 27, 33, 34);
    if (ranged) {
        Vec tip = offset(a, 6, 0, 19);
        for (int j = 0; j < 5; j++) {
            int t = j * 72 + age * 9;
            spike(tip, offset(tip, 12 * cpr_sine(t), 0, 12 * cpr_sine(t + 90)), 2, classes[id]);
        }
        gem(tip, 4, 5, 5, WHITE);
    } else {
        Vec prev = offset(a, -6, 0, 30);
        for (int j = 1; j <= 7; j++) {
            int t = 21 * j + age * 3;
            Vec tip = offset(a, 15 * cpr_sine(t) - 3, 0, 30 * cpr_sine(t + 90));
            facet(prev, tip, offset(tip, -5, 0, 3), j < 5 ? WHITE : classes[id]);
            beam(prev, tip, 1.05f, WHITE);
            prev = tip;
        }
    }
}
static void hit_star(Vec p, Color c, int t) {
    for (int j = 0; j < 8; j++) {
        int angle = j * 45 + 12;
        float r = (j % 2 ? 24 : 12) - t * .38f;
        Vec tip = offset(p, r * cpr_sine(angle), 2, r * cpr_sine(angle + 90));
        facet(offset(p, -3, 0, -2), tip, offset(p, 3, 0, 2), j % 2 ? WHITE : c);
    }
}
unsigned cpr_actors(void) {
    if (P.mode == ARCADE)
        return 0;
    int boss = cpr_boss(), attack[HEROES] = {0}, hits[MONSTERS] = {0};
    unsigned shields = 0;
    for (int i = 0; i < 24; i++) {
        Effect f = U.fx[i];
        if (f.id < HEROES && f.life >= 20 && f.life > attack[f.id])
            attack[f.id] = f.life;
        if (f.life >= 16 && f.life > hits[f.target])
            hits[f.target] = f.life;
    }
    for (int i = 0; i < PARTY; i++) {
        int id = P.team[i];
        if (id >= HEROES || !P.hero[id].hp)
            continue;
        Vec p = pad(0, i);
        hero(p, id, attack[id] ? 8 - (32 - attack[id]) * 2 / 3 : 0);
        if (attack[id])
            strike(p, id, 32 - attack[id]);
        if (P.hero[id].shield)
            shields |= 1u << i;
        cpr_bounds();
    }
    for (int i = 0; i < MONSTERS; i++) {
        Vec p = enemy(i, boss);
        if (B.hp[i]) {
            static const Color hues[] = {0x88d345, 0xff5735, 0x8adfff, 0xe450af, 0xa462ff,
                                         0xaca7b8, 0xee363c, 0xffbd2c, 0x9c57e9};
            Color c = boss < 0 ? (Color[]){0xa044ef, 0xff5e2c, 0x57e99c}[i] : hues[boss];
            if (U.enemy_hit[i]) {
                c = mix(c, WHITE, U.enemy_hit[i] * 56);
                p.x += 2 * U.enemy_hit[i];
            }
            if (boss >= 0)
                beast(p, boss, c);
            else
                minion(p, i, c);
        }
        Vec point = local(p, -16, boss >= 0 ? 95 : 51, boss >= 0 ? 86 : 32);
        if (hits[i]) {
            hit_star(point, AMBER, hits[i] - 16);
            if (B.burn || B.frost)
                for (int j = -1; j <= 1; j++) {
                    Vec a = offset(point, j * 10, 0, -19);
                    spike(a, offset(a, j * 7, 0, j ? 19 : 29), 4, B.frost ? ICE : PEACH);
                }
        }
        if (U.lightning && B.hp[i]) {
            Vec q = offset(point, -9, 0, 33);
            beam(offset(point, 8, 0, 69), q, 2, ICE);
            beam(q, point, 2, WHITE);
        }
        cpr_bounds();
    }
    return shields;
}
