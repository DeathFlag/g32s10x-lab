#include "check.h"
#include "cpr_pusher.h"
#include <limits.h>
static Pusher p;
static void sine_table(void) {
    const int base[] = {INT_MIN, -720, 0, 720, INT_MAX - 359};
    for (unsigned i = 0; i < sizeof base / sizeof base[0]; ++i)
        for (int j = 0; j < 360; ++j) {
            int angle = base[i] + j;
            int d = (angle % 360 + 360) % 360;
            float u = (float)(d % 180) * (180 - d % 180);
            CHECK(cpr_sine(angle) == (d >= 180 ? -4.f : 4.f) * u / (40500 - u));
        }
}
static void step(int n) {
    while (n--)
        cpr_step(&p, 6, 28);
}
static void disc(void) {
    CHECK(cpr_root(0) == 0);
    CHECK(cpr_root(2) > 1.414f && cpr_root(2) < 1.415f);
    CHECK(cpr_sine(-90) == -1);
    CHECK(cpr_sine(450) == 1);
    for (int i = 0; i < KINDS; i++)
        CHECK(cpr_add(&p, i, 1, 180, 200, 0));
    CHECK(p.coins[GIANT].mass > p.coins[GOLD].mass);
    CHECK(p.coins[CHEST].radius > p.coins[SILVER].radius);
    CHECK(!cpr_add(&p, KINDS, 1, 0, 0, 0));
    p = (Pusher){0};
    for (int i = 0; i < 5; i++)
        cpr_add(&p, GOLD, 1, 100 + i * 22, 210, 0);
    p.coins[0].vx = 5;
    step(1);
    CHECK(p.coins[4].vx > 0);
    CHECK(p.coins[4].x > 188);
    step(30);
    for (int i = 1; i < 5; i++)
        CHECK(p.coins[i].x - p.coins[i - 1].x > 21.9f);
    p = (Pusher){0};
    cpr_add(&p, GIANT, 1, 90, 220, 0);
    cpr_add(&p, COPPER, 1, 117.5f, 220, 0);
    p.coins[0].vx = 6;
    step(1);
    CHECK(p.coins[0].vx > 2);
    CHECK(p.coins[1].vx > p.coins[0].vx);
    CHECK(p.coins[1].x - p.coins[0].x >= 27.49f);
}
static void mechanics(void) {
    p = (Pusher){0};
    CHECK(cpr_front(&p) == 83);
    step(60);
    CHECK(cpr_front(&p) == 159);
    int g = cpr_gate(&p);
    step(60);
    CHECK(cpr_gate(&p) != g);
    CHECK(cpr_front(&p) == 83);
    p = (Pusher){0};
    for (int i = 0; i < 12; i++)
        cpr_add(&p, GOLD, 1, 180, 100 + 22 * i, 0);
    int pushed = 0;
    for (int i = 0; i < 60; i++) {
        step(1);
        pushed += p.fallen;
    }
    CHECK(pushed >= 2);
    CHECK(p.coins[0].y >= cpr_front(&p) + CPR_RADIUS);
    p = (Pusher){0};
    cpr_add(&p, GOLD, 1, 180, 70, CPR_SHELF);
    p.coins[0].vy = 4;
    step(40);
    CHECK(p.coins[0].y > 90);
    p.coins[0].vy = 5; // slide beyond moving lip
    p.coins[0].y = cpr_front(&p) - 1;
    step(16);
    CHECK(p.coins[0].z < 1);
    CHECK(p.coins[0].y >= cpr_front(&p) + CPR_RADIUS);
    for (int side = 0; side < 2; side++) {
        for (int raised = 0; raised < 2; raised++) {
            p = (Pusher){.rail = raised * 90};
            cpr_add(&p, SILVER, 1, side ? 346 : 14, 258, 0);
            p.coins[0].vx = side ? 6 : -6;
            int leaks = 0;
            for (int j = 0; j < 40; j++) {
                step(1);
                leaks += p.leaked;
            }
            CHECK(p.count == raised);
            CHECK(leaks == 1 - raised);
            if (raised)
                CHECK(p.coins[0].x >= CPR_RADIUS && p.coins[0].x <= 360 - CPR_RADIUS);
        }
    }
    p = (Pusher){0};
    cpr_add(&p, GOLD, 1, 180, 359, 0);
    cpr_add(&p, TICKET, 3, 33, 359, 0);
    p.coins[0].vy = p.coins[1].vy = 5;
    step(1);
    CHECK(p.fallen == 2);
    CHECK(!p.gates && p.hits[0].tier == 3 && p.hits[0].kind == TICKET);
    CHECK(!p.gates && p.hits[1].kind == GOLD);
    step(1);
    CHECK(!p.fallen);
}
static void stack(void) {
    p = (Pusher){0};
    for (int i = 0; i < 8; i++) {
        cpr_add(&p, GOLD, 1, 180, 318, 32 + i * 7);
    }
    step(35);
    CHECK(p.count == 8);
    CHECK(p.coins[0].z < .1f);
    for (int i = 1; i < 8; i++)
        CHECK(p.coins[i].z - p.coins[i - 1].z >= 5.95f);
    float before = p.coins[0].x;
    cpr_shake(&p);
    step(1);
    CHECK(p.coins[0].x != before);
    CHECK(p.coins[0].z > 0);
    int cascade = 0;
    for (int i = 0; i < 75; i++) {
        step(1);
        cascade += p.fallen;
    }
    printf("stack: 8 layers, cascade=%d\n", cascade);
    CHECK(cascade >= 5);
    p = (Pusher){0};
    cpr_add(&p, GOLD, 1, 180, 250, 0);
    cpr_add(&p, GOLD, 1, 198, 250, 6);
    step(40);
    CHECK(p.coins[1].z < .1f); // unsupported lip slid off
}
static void avalanche(void) {
    p = (Pusher){.rail = 200};
    for (int i = 0; i < 16; i++) {
        cpr_add(&p, GOLD, 1, 180, 112, 6 * i);
        p.coins[i].bonus = 1;
    }
    step(5);
    CHECK(p.count == 16 && p.coins[15].z >= 89);
    step(100);
    int scattered = 16 - p.count;
    for (int i = 0; i < p.count; i++)
        scattered += p.coins[i].y > 193 || p.coins[i].y < 149 || p.coins[i].x < 157 || p.coins[i].x > 203;
    printf("tower: 16 layers, scattered %d on forward stroke\n", scattered);
    CHECK(scattered >= 5);
}
static void soak(void) {
    uint32_t seed = 2911;
    p = (Pusher){0};
    int leaks = 0, hits = 0, paid = 0, loaded = 0, max = 0;
    for (int i = 0; i < CPR_MAX; i++)
        cpr_add(&p, SILVER, 1, 20 + 29 * (i % 12), 110 + (i / 12 % 9) * 26, i / 108 * 10);
    CHECK(!cpr_add(&p, COPPER, 1, 90, 220, 0));
    int valid = 1;
    for (int frame = 0; frame < 12001; frame++) {
        if (frame % 183 == 0)
            p.rail = 111;
        if (frame % 233 == 100)
            cpr_shake(&p);
        if (p.count < 265 && frame % 3 == 0) {
            p.arcade = (frame / 600) % 2;
            float jitter = ((int)(cpr_rand(&seed) % 101) - 50) * .04f;
            cpr_release(&p, cpr_rand(&seed) % 3, 1, jitter);
        } else if (p.count < 265)
            cpr_add(&p, cpr_rand(&seed) % KINDS, 1, 24 + cpr_rand(&seed) % 312,
                    46 + cpr_rand(&seed) % 210, 87);
        if (p.count >= 160)
            loaded++;
        if (p.count > max)
            max = p.count;
        int n = p.count;
        p.baffle_target = cpr_max_angle(p.arcade) * cpr_sine(3 * frame);
        cpr_step(&p, 7, 31);
        if (p.count + p.retired != n || (p.rail && p.leaked))
            valid = 0;
        for (int j = 0; j < p.count; j++) {
            Coin *a = p.coins + j;
            if (a->state == STATE_DROPPING) {
                if (a->z <= CPR_ABYSS || a->tilt > 85 || a->chute > RIGHT_CHUTE)
                    valid = 0;
                continue;
            }
            if (!(a->x >= 0 && a->x <= 360 && a->y >= a->radius && a->y <= 360 && a->z >= 0 &&
                  a->z < 600 && a->vz >= (a->state == STATE_FALLING ? -8 : -5) && a->vz < 10 &&
                  a->vx >= -16 && a->vx < 16 && a->vy >= -16 && a->vy < 16))
                valid = 0;
            if (p.rail && (a->x < a->radius || a->x > 360 - a->radius))
                valid = 0;
            if (a->z < CPR_SHELF - .01f && a->y < cpr_front(&p) + a->radius - .01f)
                valid = 0;
        }
        leaks += p.leaked;
        paid += p.fallen;
        hits += p.gates;
    }
    printf("soak: 12001 frames, peak=%d, loaded=%d, exits=%d, gate=%d, leaks=%d\n", max, loaded,
           paid, hits, leaks);
    CHECK(valid);
    CHECK(max == CPR_MAX);
    CHECK(loaded > 1000);
    CHECK(paid > 1000);
    CHECK(hits > 100);
    CHECK(leaks > 10);
}
static void overhang(void) {
    for (int side = FRONT; side <= RIGHT_CHUTE; side++) {
        p = (Pusher){0};
        float x = side == FRONT ? 180 : side == LEFT_CHUTE ? .25f : CPR_WIDTH - .25f;
        cpr_add(&p, GOLD, 3, x, side == FRONT ? CPR_EDGE - .25f : 270, 0);
        Coin *a = p.coins;
        step(3600);
        CHECK(a->x == x && a->y == (side == FRONT ? CPR_EDGE - .25f : 270));
        CHECK(!a->vx && !a->vy && !p.fallen && !p.leaked);
        if (side == FRONT)
            a->vy = 3;
        else
            a->vx = side == LEFT_CHUTE ? -3 : 3;
        step(1);
        CHECK(p.count == 1 && a->state == STATE_DROPPING && a->chute == side && a->tilt < 10);
        CHECK(p.fallen == (side == FRONT) && p.leaked == (side != FRONT));
        cpr_shake(&p);
        p.rail = 60;
        int frames = 0, max_tilt = 0;
        while (p.count && frames++ < 60) {
            float z = a->z, v = a->vz;
            step(1);
            CHECK(!p.fallen && !p.leaked);
            if (p.count) {
                CHECK(!p.retired && a->z < z && a->vz < v && a->tilt >= max_tilt);
                max_tilt = a->tilt;
            }
        }
        CHECK(frames > 12 && max_tilt == 85 && !p.count && p.retired == 1 && a->z <= CPR_ABYSS);
    }
}
static void baffles(void) {
    for (int arcade = 0; arcade <= 1; arcade++) {
        int limit = cpr_max_angle(arcade), left = 0, center = 0, right = 0;
        int blades = 0, wedges = 0, longest = 0;
        for (int i = 0; i < 2400; i++) {
            float angle = limit * (i%480 - 240) / 240.f;
            p = (Pusher){.arcade = arcade, .baffle_deg = angle, .baffle_target = angle};
            Blade l = cpr_blade(angle, -1), r = cpr_blade(angle, 1);
            CHECK(l.px == 141 && r.px == 219 && l.pz == 395 && r.pz == l.pz);
            CHECK(l.dx == r.dx && l.dz == r.dz && l.dz < 0);
            CHECK(l.dx*l.dx + l.dz*l.dz > .9999f && l.dx*l.dx + l.dz*l.dz < 1.0001f);
            CHECK(l.pz + CPR_BLADE*l.dz > 317 && -l.dz * (r.px-l.px) > 4*CPR_RADIUS);
            CHECK(cpr_release(&p, GOLD, 1, (i*47%101-50)*.04f));
            Coin *a = p.coins;
            int t = 0, first = 0, touched = 0;
            for (; t < 200 && !p.landed; ++t) {
                step(1);
                touched |= p.clang;
                if (p.blade_hits && !first && !p.clang && a->z > 340) {
                    first = p.blade_hits;
                    CHECK(angle * a->vx > 0 && first == (angle > 0 ? 1 : 2));
                }
                if (!angle && !touched)
                    CHECK(!a->vx && !p.blade_hits);
                if (!arcade && p.clang && p.impact_z >= 279 && p.impact_z <= 309)
                    wedges |= 1 << (p.impact_x / 120);
            }
            if (angle > 40 || angle < -40)
                CHECK(first);
            blades |= first;
            CHECK(p.landed && a->state == STATE_DECK);
            left += a->x < 110;
            center += a->x >= 140 && a->x <= 220;
            right += a->x > 250;
            if (t > longest)
                longest = t;
        }
        CHECK(blades == 3 && (arcade || wedges == 7));
        CHECK(left > 100 && center > 100 && right > 100);
        printf("manual %d: 2400 landed, <110=%d center=%d >250=%d, longest=%d ticks\n",
               arcade, left, center, right, longest);
    }
    // Identical end pose and incoming disc. A moving contact must impart
    // more momentum than the same blade held still.
    float vx[2];
    for (int i = 0; i < 2; i++) {
        p = (Pusher){.baffle_deg = 45 - 3*i, .baffle_target = 45};
        CHECK(cpr_release(&p, GOLD, 1, 0));
        p.coins[0].z = 378;
        step(1);
        CHECK(p.baffle_omega == 3*i && p.blade_hits == 1);
        vx[i] = p.coins[0].vx;
    }
    CHECK(vx[1] > vx[0] + 1);
}
static void vertical(void) {
    for (int m = 0; m < 3; m++) {
        int lanes = 0, pins = 0, complete = 0, bounced = 0, gates = 0;
        for (int i = 0; i < 2400; i++) {
            p = (Pusher){.arcade = m == 2, .gate_phase = i*29%360, .phase = i*13%720};
            CHECK(cpr_release(&p, SILVER, 3, (i*47%101-50)*.04f));
            Coin *a = p.coins;
            CHECK(a->state == STATE_FALLING && a->tilt == 90 && a->z == CPR_RELEASE);
            CHECK(a->x >= 178 && a->x <= 182 && a->y == CPR_WALL_Y && !a->vx && a->vz < 0);
            if (!m) {
                // Exercise every pin approach independently of the mouth,
                // as for a mid-flight save already at the wedge row.
                a->x = 25 + i%311;
                a->z = 323;
                a->vz = -7;
            } else
                p.baffle_deg = cpr_max_angle(p.arcade) * cpr_sine(i*3);
            int hits = 0, gate = 0, lane = 0;
            for (int t = 0; t < 200 && !p.landed; t++) {
                if (m)
                    p.baffle_target = cpr_max_angle(p.arcade) * cpr_sine(3*(i+t+1));
                step(1);
                hits += p.impacts;
                pins |= p.clang;
                gate += p.gates;
                for (int j = 0; j < 8; j++)
                    if (p.lanes[j]) {
                        lanes |= 1 << j;
                        lane += p.lanes[j];
                    }
            }
            CHECK(p.landed == 1 && gate <= 1 && lane == p.arcade);
            CHECK(a->state == STATE_DECK && a->vz <= 0 && a->tilt > 0 && a->z >= CPR_SHELF);
            CHECK(a->tier == 3 && a->kind == SILVER);
            bounced += hits >= 2 && hits <= 5;
            gates += gate;
            complete += gate && hits;
        }
        printf("wall %d: 2-5 rebounds %d/2400, gates=%d lanes=%02x pins=%x\n",
               m, bounced, gates, lanes, pins);
        CHECK(bounced > 2040 && gates > 100 && gates < 1000 && complete > 0);
        CHECK(p.arcade ? lanes == 255 : pins == 7);
    }
    // A single coin cannot travel across an empty lower table by itself.
    p = (Pusher){0};
    cpr_release(&p, GOLD, 1, 0);
    step(400);
    CHECK(p.count == 1 && p.coins[0].y < CPR_EDGE);
}
int main(void) {
    sine_table();
    disc();
    mechanics();
    overhang();
    stack();
    avalanche();
    baffles();
    vertical();
    soak();
    printf("cpr_physics PASS: %u assertions\n", checks);
    return 0;
}
