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
static Vec pad(int side, int pos) {
    int row = pos / 2;
    int x = (pos % 2 ? 240 : 180) + (row == 1 ? 0 : row == 2 ? -8 : 4);
    return anchor(side ? 854 - x : x, 169 + row * 98 + (pos % 2) * 18,
                  18 + row * 129 + (pos % 2) * 22);
}
static void pine(Vec p, float s, Color color) {
    block(p, 8, 8, s * 28, 0x904432);
    for (int i = 0; i < 3; i++)
        crystal(vec(p.x, p.y, p.z + s * (15 + i * 17)), s * (26 - i * 5), s * (24 - i * 4), s * 42,
                0, 6, mix(color, 0xeeffc8, 41 * i));
}
static void terrace(int side, int pos, int scene) {
    Palette t = biomes[scene];
    Vec p = pad(side, pos);
    int dir = side ? 1 : -1;
    float r = pos % 2 ? 47 : 58;
    for (int i = 0; i < 5; i++) {
        float x = p.x + (i - 2) * r * .46f;
        crystal(vec(x, p.y + 18 + (i % 3) * 7, p.z - 191), r * .39f, 39, 174, .68f + .11f * (i % 4),
                6, mix(t.rock, 0x191549, 37 * (i % 4)));
    }
    crystal(vec(p.x, p.y, p.z - 32), r * .85f, 56, 23, 1.19f, 6, mix(t.rock, WHITE, 37));
    crystal(vec(p.x, p.y, p.z - 11), r, 62, 11, .95f, 6, t.grass);
    crystal(vec(p.x, p.y, p.z + .15f), 24, 19, 1, .94f, 6, mix(t.grass, 0x092047, 124));
    if (!(pos % 2)) {
        Vec tree = vec(p.x + dir * 34, p.y - 47, p.z - 3);
        if (scene == 0 || scene == 2)
            pine(tree, 1.05f, scene ? 0x8cdbff : 0x19986a);
        else if (scene == 3) {
            block(tree, 32, 34, 73, t.rock);
            crystal(vec(tree.x, tree.y, tree.z + 73), 29, 26, 51, 0, 6, 0x713060);
            block(vec(tree.x, tree.y + 18, tree.z + 43), 6, 3, 18, AMBER);
        } else {
            for (int i = 0; i < 3; i++) {
                Vec q = vec(tree.x + 12 * i, tree.y + 9 * i, tree.z);
                crystal(q, 12, 13, 32 + i * 18, .67f, 6, t.trim);
                crystal(vec(q.x, q.y, q.z + 32 + i * 18), 8, 9, 23, 0, 6, WHITE);
            }
        }
    }
    for (int k = 0; k < 4; k++) {
        Vec q = vec(p.x + dir * (k * 9 - 13), p.y + 32 + k % 2 * 10, p.z);
        crystal(q, 6, 6, 4 + k % 3 * 4, .3f, 6, k % 2 ? t.trim : mix(t.grass, INK, 81));
    }
}
static void cabinet(Palette t, int arcade) {
    Color body = arcade ? 0x116690 : 0x443585;
    block(vec(180, -12, 0), 394, 22, 310, 0x181735);
    for (int j = 0; j < 12; j++)
        for (int i = 0; i < 9; i++) {
            int x = 3 + i * 44 - (j % 2) * 22;
            if (x < 0)
                continue;
            block(vec(x + 18, 0, j * 25 + 1), 43, 7, 24,
                  mix(0x20284a, body, (i * 71 + j * 37) % 78));
            block(vec(x + 7, 4, j * 25 + 7), 2, 2, 2, 0x545881);
        }
    for (int i = 0; i < 2; i++) {
        int dir = i ? 1 : -1, x = 180 + dir * 192;
        block(vec(x, 2, 0), 26, 44, 300, body);
        for (int k = 0; k < 6; k++) {
            block(vec(x, 20, k * 50 + 4), 26, 19, 46, mix(body, WHITE, 46));
            block(vec(x, 31, k * 50 + 12), 5, 4, 26, t.trim);
        }
        block(vec(x - dir * 13, 19, 12), 4, 18, 282, AMBER);
        block(vec(x, 179, -50), 22, 364, 72, body);
        block(vec(x, 180, 21), 20, 365, 6, mix(body, WHITE, 67));
        block(vec(x - dir * 8, 180, 26), 3, 364, 4, AMBER);
        for (int j = 0; j < 13; j++)
            block(vec(x + dir * 3, 12 + 28 * j, 27), 6, 13, 2, t.trim);
        // Braziers on the front pylons.
        crystal(vec(x, 346, 22), 15, 15, 21, .7f, 6, 0x45245c);
        crystal(vec(x, 346, 43), 11, 11, 8, 1.45f, 6, AMBER);
        crystal(vec(x, 346, 51), 10, 10, 28, 0, 6, arcade ? 0x00eeff : 0xff5823);
        crystal(vec(x, 353, 51), 6, 6, 17, 0, 6, 0xfff7a3);
    }
    block(vec(180, 180, -26), 360, 360, 26, 0x3b364e);
    for (int i = 0; i < 12; i++)
        block(vec(15 + 30 * i, 182, -2), 29, 355, 2.3f, i % 2 ? 0x495776 : 0x485070);
    block(vec(180, 361, -18), 367, 5, 18, 0x16142d);
    block(vec(180, 362, -5), 365, 5, 6, AMBER);
    if (!arcade) {
        // Brass inlay around the astral dial, behind the pin plane.
        for (int i = 0; i < 24; i++) {
            int a = i * 15;
            Vec p = vec(180 + 69 * cpr_sine(a), 8, 181 + 69 * cpr_sine(a + 90));
            Vec q = vec(180 + 69 * cpr_sine(a + 14), 8, 181 + 69 * cpr_sine(a + 104));
            beam(p, q, 1.2f, 0x635181);
            if (!(i % 3))
                medallion(p, 3, 3, 90, GOLD, 0);
        }
        for (int i = -1; i <= 1; i += 2) {
            for (int j = -1; j <= 1; j += 2) {
                facet(vec(180, 9, 181 + 37 * i), vec(180 + 10 * j, 9, 181 + 8 * i),
                      vec(180, 9, 181), 0x665482);
                facet(vec(180 + 35 * j, 9, 181), vec(180 + 9 * j, 9, 181 + 8 * i), vec(180, 9, 181),
                      0x443e70);
            }
            block(vec(180 + 148 * i, 9, 90), 4, 4, 128, 0x675f88);
            for (int j = 0; j < 5; j++)
                medallion(vec(180 + 148 * i, 12, 90 + 32 * j), 4, 2, 90, j % 2 ? ORB : GOLD, 0);
        }
        for (int i = 0; i < 4; i++) {
            int x = cpr_pins[i].x, z = cpr_pins[i].z;
            if (i < 2) {
                for (int j = 0; j < 2; j++) {
                    float r = j ? 12 : 19;
                    float y = j ? 33 : 31;
                    facet(vec(x - r, y, z), vec(x + r, y, z), vec(x, y, z + r),
                          j ? 0xe94149 : AMBER);
                }
                beam(vec(x - 18, 17, z), vec(x, 17, z + 18), 6, 0xfe6928);
                beam(vec(x + 18, 17, z), vec(x, 17, z + 18), 6, 0xfe6928);
                block(vec(x, 17, z - 7), 36, 28, 8, 0xd14435);
            } else {
                medallion(vec(x, 15, z), 12, 12, 90, GOLD, 0);
                medallion(vec(x, 27, z), 8, 5, 90, ORB, 0);
            }
        }
    } else {
        for (int i = 1; i < 8; i++)
            medallion(vec(i * 45, 19, CPR_LANE_Z), 4, 11, 90, SILVER, 0);
        block(vec(180, 7, 108), 134, 9, 129, AMBER);
        block(vec(180, 12, 112), 126, 4, 121, 0x122048);
        for (int i = 0; i < 8; i++)
            for (int j = 0; j < 2; j++)
                medallion(vec(j ? 243 : 117, 15, 115 + i * 16), 3, 3, 90, SILVER, 0);
    }
}
void cpr_terrain(int scene) {
    Palette t = biomes[scene];
    /* Preserve the original gradient phase while omitting the opaque HUD. */
    for (int y = VIEW_Y; y < 258; ++y)
        rect(132, y, 590, 1, mix(t.sky, t.haze, y * 256 / 258));
    for (int y = 258; y < VIEW_Y + VIEW_H; ++y)
        rect(132, y, 590, 1, mix(t.haze, t.sky, (y - 258) * 256 / 222));
    for (int j = 0; j < 100; j++)
        spark((j * 149) % 854, (j * 31) % 221, 1 + j % 3, mix(t.haze, WHITE, 120));
    oval(651, 85, 34, 34, scene == 3 ? 0xff3d5e : 0xfff2bb);
    for (int i = 0; i < 32; i++) {
        Vec q = anchor(78 + i * 23, 275, -412 + i % 3 * 57);
        crystal(q, 100, 110, 157 + i * 97 % 196, 0, 6, mix(t.rock, t.haze, 84 + 37 * (i % 4)));
    }
    for (int side = 0; side < 2; side++) {
        for (int i = 0; i < 6; i++)
            terrace(side, i, scene);
        if (scene == 5) {
            for (int col = 0; col < 3; col++) {
                Vec p = anchor(side ? 854 - (168 + col * 37) : 168 + col * 37, 331 + 23 * col,
                               226 + 43 * col);
                crystal(vec(p.x, p.y, p.z - 89), 37, 44, 89, 1, 6, 0x1f88a4);
                int layers = col == 1 ? 36 : col ? 20 : 28;
                for (int j = 0; j < layers; j++)
                    medallion(vec(p.x + 2 * cpr_sine(j * 20), p.y, p.z + j * 8), 29, 8, 0,
                              j % 6 ? GOLD : GIANT, 39 * j);
            }
        }
    }
    cabinet(t, scene == 5);
}
void cpr_mechanism(void) {
    float face = cpr_front(&D);
    block(vec(180, face * .5f, 0), 330, face, CPR_SHELF, 0x60678c);
    for (int j = 0; j < 7; j++) {
        float x = 42 + 46 * j;
        block(vec(x, face * .5f, CPR_SHELF), 44, face - 7, .25f, 0x828fb3);
        for (int i = -1; i <= 1; i += 2)
            facet(vec(x + i * 14, face * .55f, 20), vec(x, face * .55f + 16, 20),
                  vec(x, face * .55f + 4, 20), 0xabc6e9);
    }
    block(vec(180, face - 4, CPR_SHELF), 331, 8, 1, 0xffcd57);
    for (int i = 0; i < 9; i++)
        block(vec(36 + 36 * i, face + 1, 4), 21, 3, 7, 0x513668);
    if (D.rail)
        for (int i = 0; i < 2; i++)
            block(vec(i ? 358 : 2, 245, 4), 4, 230, 13, 0x1cf0ff);
    int x = M.aim;
    for (int i = -1; i <= 1; i += 2) {
        Vec a = vec(180 + (x - 180) * .76f + i * 49, 30, 285),
            b = vec(x + i * 9, 30, CPR_RELEASE + 9);
        beam(a, b, 8, 0xeafaff);
        beam(vec(a.x, 38, a.z), vec(b.x, 38, b.z), 2, 0x729bff);
        medallion(a, 12, 11, 90, GOLD, 0);
    }
    block(vec(x, 29, CPR_RELEASE + 3), 31, 18, 12, 0xb4dcff);
    block(vec(x, 39, CPR_RELEASE + 5), 21, 3, 6, INK);
    int gate = cpr_gate(&D), r = 36 + P.talent[GATE] * 4;
    Color rim = U.flash_gate ? WHITE : 0xffc448;
    for (int i = -1; i <= 1; i += 2) {
        beam(vec(gate + i * r, 32, 108), vec(gate + i * r, 32, 86), 4, rim);
        beam(vec(gate + i * r, 32, 86), vec(gate, 32, 72), 4, rim);
    }
    block(vec(gate, 30, 106), 2 * r, 9, 5, rim);
    for (int i = 0; i < D.count; i++) {
        Coin *a = &D.coins[i];
        int tilt = a->tilt;
        if (a->state == STATE_DECK && tilt > 45)
            tilt = 45;
        if (!tilt && a->z > 4 && a->vy > 1 && a->z != CPR_SHELF)
            tilt = 9;
        if (a->kind == CHEST && !tilt) {
            block(vec(a->x, a->y, a->z), 32, 24, 11, 0xc55328);
            block(vec(a->x, a->y, a->z + 10), 33, 25, 4, AMBER);
            block(vec(a->x, a->y + 10, a->z + 4), 7, 7, 8, WHITE);
        } else {
            float z = a->z;
            if (a->state == STATE_DECK && a->y < 65 && tilt && z >= CPR_SHELF)
                z = cpr_clip(z - a->radius * cpr_sine(tilt), CPR_SHELF, z);
            medallion(vec(a->x, a->y, z), a->radius, a->thickness, tilt, a->kind, a->spin);
        }
    }
    if (U.clang)
        for (int i = 0; i < 7; i++) {
            int k = 18 - U.clang;
            Vec p = vec(U.cx + 2 * k * cpr_sine(i * 51), 42, U.cz + 2 * k * cpr_sine(i * 51 + 90));
            crystal(p, 2, 2, 6, 0, 4, i % 2 ? WHITE : AMBER);
        }
}
static Vec offset(Vec p, float x, float y, float z) { return vec(p.x + x, p.y + y, p.z + z); }
Vec cpr_shield_center(int slot) { return offset(pad(0, slot), 0, 0, 31); }
static void hero(Vec p, int id, int thrust) {
    Color c = U.hit[id] ? WHITE : classes[id], dark = mix(c, INK, 128);
    int robe = id == 2 || id == 3 || id == 9;
    for (int j = -1; j <= 1; j += 2)
        block(offset(p, 8 * j, 0, 0), 12, 15, 14, 0x302845);
    p.x += thrust;
    p.z += 1.6f * cpr_sine(G.frame * 4 % 360 + id * 50);
    crystal(offset(p, 0, 0, 9), robe ? 21 : 15, 13, 23, robe ? .52f : 1.1f, 6, c);
    block(offset(p, 0, 0, 16), 29, 23, 5, dark);
    block(offset(p, 4, 13, 16), 7, 3, 5, AMBER);
    block(offset(p, -14, 1, 19), 11, 17, 11, dark);
    block(offset(p, 15, 1, 20), 11, 17, 12, c);
    crystal(offset(p, 1, 0, 31), 19, 17, 22, .97f, 6, dark);
    block(offset(p, 6, 14, 34), 23, 5, 13, 0x211c39);
    for (int j = 0; j < 2; j++)
        block(offset(p, j ? 13 : 3, 17, 38), 4, 3, 6, 0x9dffff);
    crystal(offset(p, 0, 0, 46), 22, 21, 7, .92f, 6, c);
    if (robe || id == 4)
        crystal(offset(p, 0, 0, 51), 17, 16, 27, 0, 6, id == 3 ? 0x793568 : c);
    else {
        crystal(offset(p, 0, 0, 51), 18, 16, 9, .53f, 6, c);
        if (id == 5)
            for (int j = -1; j <= 1; j += 2)
                beam(offset(p, j * 6, 1, 54), offset(p, j * 12, 0, 83), 6, WHITE);
        else
            beam(offset(p, -10, 0, 54), offset(p, -16, 0, 69), 6, id == 8 ? ICE : AMBER);
    }
    if (id == 0 || id == 10) {
        block(offset(p, -9, 18, 9), 24, 7, 27, AMBER);
        block(offset(p, -9, 22, 12), 19, 3, 22, c);
        medallion(offset(p, -9, 24, 24), 8, 3, 90, id ? GOLD : ORB, 0);
    }
    Vec grip = offset(p, 17, 9, 25),
        tip = offset(p, 24 + thrust, 10, (id == 6 ? 71 : 51) - thrust * 2);
    beam(offset(grip, -4, 0, -9), tip, 3, AMBER);
    if (robe || id == 5) {
        crystal(tip, 8, 8, 13, .33f, 6, id == 3 ? PEACH : ICE);
        if (id == 2)
            block(offset(tip, 0, 1, 4), 21, 6, 5, WHITE);
    } else if (id == 1 || id == 8) {
        block(tip, 21, 12, 14, id == 8 ? AMBER : ICE);
        if (id == 1)
            facet(offset(tip, 8, 1, -6), offset(tip, 17, 1, 9), offset(tip, 8, 1, 19), WHITE);
    } else if (id == 4) {
        beam(tip, offset(grip, -7, 1, 1), 2, MINT);
        beam(offset(grip, -7, 1, 1), offset(grip, 5, 0, -13), 2, MINT);
    } else {
        beam(offset(grip, 0, 0, 6), tip, id == 11 ? 7 : 4, id == 7 ? LILAC : WHITE);
        block(offset(grip, 0, 0, 6), 16, 5, 4, AMBER);
        crystal(tip, 5, 4, 9, 0, 4, ICE);
    }
}
static void head(Vec p, Color c, float r) {
    crystal(p, r, r * .84f, r * 1.34f, .81f, 6, c);
    block(offset(p, -.36f * r, .62f * r, .25f * r), r * 1.45f, r * .7f, r * .56f, mix(c, INK, 131));
    for (int j = 0; j < 2; j++) {
        float u = (j ? .11f : -.69f) * r;
        block(offset(p, u, r, .36f * r), .27f * r, .1f * r, .31f * r, 0xfff9a5);
        if (r >= 25) {
            block(offset(p, u - .04f * r, 1.07f * r, .39f * r), .09f * r, .05f * r, .24f * r,
                  0x3e1430);
            float dir = j ? 1.f : -1.f;
            beam(offset(p, u - dir * .2f * r, 1.08f * r, .63f * r),
                 offset(p, u + dir * .24f * r, 1.08f * r, .83f * r), r * .07f, INK);
        }
    }
    for (int j = -1; j <= 1; j += 2)
        crystal(offset(p, j * .5f * r, 0, r), .32f * r, .36f * r, .93f * r, 0, 4, AMBER);
}
static void wing(Vec p, int dir, float reach, Color c) {
    Vec tip = offset(p, reach * dir, -9, 75 + 7 * cpr_sine(G.frame * 4 % 360));
    Vec root = offset(p, 0, 0, 8);
    beam(root, tip, 4, AMBER);
    for (int j = 0; j < 3; j++) {
        Vec q = offset(p, dir * (reach + 6 - j * 16), 2, 23 - j * 18);
        facet(root, tip, q, mix(c, j == 1 ? INK : PEACH, 88));
        beam(tip, q, 2, AMBER);
        tip = q;
    }
}
static void beast(Vec p, int id, Color c) {
    float sway = 4 * cpr_sine(G.frame * 3 % 360);
    p.z += sway;
    if (id == 8) {
        crystal(p, 45, 31, 39, .62f, 6, c);
        for (int i = 0; i < 9; i++) {
            Vec q = offset(p, (i % 3 - 1) * 34 + sway + (i / 3 - 1) * 8, 18 - 21 * (i / 3),
                           42 + 43 * (i / 3) + i % 2 * 8);
            beam(offset(p, 0, -20, 19), q, 8, c);
            head(q, i % 2 ? 0x7e6bec : c, 15);
        }
        return;
    }
    for (int d = -1; d <= 1; d += 2) {
        block(offset(p, d * 22, 6, 0), 28, 36, 24, mix(c, INK, 111));
        if (id == 6 || id == 3 || id == 4 || id == 7)
            wing(offset(p, 0, -22, 65), d, 61, c);
        if (id == 2)
            for (int i = 0; i < 3; i++)
                beam(offset(p, 0, i * 12, 33), offset(p, 57 * d, 12 * i + 17, 5), 6, c);
    }
    crystal(offset(p, 0, 0, 18), 47, 40, 53, .74f, 6, c);
    crystal(offset(p, -6, 19, 23), 32, 27, 42, .66f, 6, mix(c, WHITE, 116));
    if (id == 7) {
        for (int j = 0; j < 4; j++)
            block(offset(p, -6, 46, 24 + j * 9), 37, 4, 3, 0xf99722);
        beam(offset(p, 0, -10, 38), offset(p, 49, -27, 55), 13, AMBER);
        beam(offset(p, 49, -27, 55), offset(p, 59, -23, 91), 7, AMBER);
        beam(offset(p, 0, -2, 57), offset(p, -19, 7, 103), 22, c);
        head(offset(p, -18, 9, 88), c, 32);
        block(offset(p, -43, 34, 78), 44, 34, 21, 0xffae23);
        for (int j = 0; j < 3; j++)
            crystal(offset(p, -57 + j * 13, 52, 70), 4, 4, 11, .04f, 4, WHITE);
        block(offset(p, -45, 26, 67), 41, 32, 8, 0x951c36);
    } else {
        head(offset(p, 0, 1, 67), c, 38);
        for (int d = -1; d <= 1; d += 2)
            crystal(offset(p, 43 * d, 8, 33), 19, 22, 46, 1.07f, 6, mix(c, WHITE, 40));
        if (id == 0)
            for (int j = -1; j <= 1; j++)
                pine(offset(p, j * 26, -7, 101), .71f, 0x20bd63);
        if (id == 1) {
            for (int i = -1; i <= 1; i += 2) {
                beam(offset(p, 37 * i, 29, 43), offset(p, 43 * i, 30, 71), 4, PEACH);
                block(offset(p, 12 * i, 43, 28), 6, 9, 23, 0xffb438);
            }
        }
        if (id == 5) {
            for (int j = 0; j < 3; j++)
                block(offset(p, -3, 43, 27 + 12 * j), 53, 8, 7, 0xc4c7df);
        }
        if (id == 3) {
            for (int j = -1; j <= 1; j += 2)
                crystal(offset(p, 27 * j, 18, 71), 12, 11, 54, .2f, 6, 0xff72bb);
            medallion(offset(p, -4, 49, 58), 14, 5, 90, RUBY, 0);
        }
        if (id == 1 || id == 5)
            for (int j = -1; j <= 1; j++)
                block(offset(p, j * 16, 0, 107), 13, 24, 18, c);
        if (id == 2) {
            for (int j = -1; j <= 1; j += 2) {
                crystal(offset(p, 44 * j, 31, 25), 16, 16, 24, .8f, 6, 0x61c6fd);
                for (int k = -1; k <= 1; k += 2)
                    crystal(offset(p, 44 * j + k * 9, 31, 48), 8, 8, 21, 0, 6, WHITE);
            }
            beam(offset(p, 0, -21, 50), offset(p, 47, -26, 137), 10, c);
            crystal(offset(p, 46, -26, 135), 14, 14, 24, 0, 6, ICE);
        }
        if (id == 4)
            medallion(offset(p, 0, 47, 50), 22, 5, 90, PRISM, 0);
    }
}
static Vec enemy(int k, int boss) {
    return boss >= 0 ? anchor(655, 291, 166)
                     : anchor(k == 1 ? 632 : 663, 177 + k * 98, 51 + 126 * k);
}
void cpr_actors(void) {
    if (P.mode == ARCADE)
        return;
    int boss = cpr_boss(), attack[HEROES] = {0};
    for (int i = 0; i < 24; i++)
        if (U.fx[i].life >= 20)
            attack[U.fx[i].id] = (U.fx[i].life - 19) * 9 / 13;
    for (int i = 0; i < PARTY; i++) {
        int id = P.team[i];
        if (id < HEROES && P.hero[id].hp)
            hero(pad(0, i), id, attack[id]);
    }
    for (int i = 0; i < MONSTERS; i++)
        if (B.hp[i]) {
            Vec p = enemy(i, boss);
            Color hues[] = {0x88d345, 0xff5735, 0x8adfff, 0xc73a9d, 0xa462ff,
                            0xaca7b8, 0xee363c, 0xffbb21, 0x9c57e9};
            Color c = U.enemy_hit[i] ? WHITE : hues[boss < 0 ? (i * 2 + P.stage) % 7 : boss];
            if (boss >= 0)
                beast(p, boss, c);
            else {
                p.z += 3 * cpr_sine(G.frame * 6 % 360 + i * 57);
                crystal(p, 32, 25, 26, .69f, 6, mix(c, INK, 84));
                head(offset(p, 0, 0, 16), c, 25);
                for (int j = -1; j <= 1; j += 2)
                    crystal(offset(p, j * 28, 8, 6), 11, 9, 19, .85f, 6, c);
            }
        }
    int count = 0;
    for (int i = 0; i < 24 && count < 6; i++) {
        Effect f = U.fx[i];
        int pos = cpr_in_team(f.id);
        if (!f.life || pos < 0)
            continue;
        count++;
        Vec a = offset(pad(0, pos), 19, 6, 31),
            b = offset(enemy(f.target, boss), -20, 20, boss < 0 ? 33 : 70);
        Color c = classes[f.id];
        if (f.life > 11) {
            float t = (32 - f.life) / 21.f;
            Vec q = vec(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t + 300 * t * (1 - t),
                        a.z + (b.z - a.z) * t + 490 * t * (1 - t));
            beam(offset(q, -34, -12, -6), q, f.ultimate ? 6 : 3, c);
            crystal(q, f.ultimate ? 13 : 8, 8, 13, .28f, 6, c);
            crystal(offset(q, 1, 7, 1), 5, 5, 9, .25f, 4, 0xfffbb5);
            if (f.id == 3 || f.id == 1) {
                facet(offset(q, -49, 4, 13), offset(q, 3, 5, -6), offset(q, 7, 5, 14), 0xff7229);
                facet(offset(q, -31, 7, 2), offset(q, 3, 8, -4), offset(q, 6, 8, 11), AMBER);
            }
            if (f.id == 6 || f.ultimate)
                beam(offset(q, -56, 0, 11), offset(q, -31, 0, -6), 2, ICE);
        } else {
            for (int j = 0; j < 5; j++) {
                float r = 4 * (12 - f.life);
                Vec q = offset(b, r * cpr_sine(j * 72), 32, r * cpr_sine(j * 72 + 90));
                crystal(q, 6, 5, 14, 0, 4, j & 1 ? WHITE : c);
            }
        }
    }
    if (U.flashing) {
        Vec q = anchor(180 + U.flashing * 38, 140, 243);
        beam(q, offset(q, 83, -30, 4), 7, PINK);
        crystal(q, 10, 9, 17, 0, 6, PEACH);
    }
    if (U.lightning)
        for (int j = 0; j < 3; j++) {
            Vec p = enemy(j, boss), q = offset(p, -22, 24, 110);
            beam(offset(p, 7, 24, 227), q, 6, ICE);
            beam(q, offset(p, 4, 19, 17), 5, WHITE);
        }
    unsigned shields = 0;
    for (int i = 0; i < PARTY; i++) {
        int id = P.team[i];
        if (id < HEROES && P.hero[id].hp && P.hero[id].shield)
            shields |= 1u << i;
    }
    if (shields)
        cpr_shields(shields);
}
