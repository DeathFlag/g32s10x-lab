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
        cpr_add(&p, GOLD, 1, 100 + i * 28, 210, 0);
    p.coins[0].vx = 5;
    step(1);
    CHECK(p.coins[4].vx > 0);
    CHECK(p.coins[4].x > 212);
    step(30);
    for (int i = 1; i < 5; i++)
        CHECK(p.coins[i].x - p.coins[i - 1].x > 27.9f);
    p = (Pusher){0};
    cpr_add(&p, GIANT, 1, 90, 220, 0);
    cpr_add(&p, COPPER, 1, 124, 220, 0);
    p.coins[0].vx = 6;
    step(1);
    CHECK(p.coins[0].vx > 2);
    CHECK(p.coins[1].vx > p.coins[0].vx);
    CHECK(p.coins[1].x - p.coins[0].x >= 33.99f);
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
    for (int i = 0; i < 9; i++)
        cpr_add(&p, GOLD, 1, 180, 100 + 28 * i, 0);
    int pushed = 0;
    for (int i = 0; i < 60; i++) {
        step(1);
        pushed += p.fallen;
    }
    CHECK(pushed >= 2);
    CHECK(p.coins[0].y >= cpr_front(&p) + 14);
    p = (Pusher){0};
    cpr_add(&p, GOLD, 1, 180, 70, CPR_SHELF);
    p.coins[0].vy = 4;
    step(40);
    CHECK(p.coins[0].y > 90);
    p.coins[0].vy = 5; // slide beyond moving lip
    p.coins[0].y = cpr_front(&p) - 1;
    step(16);
    CHECK(p.coins[0].z < 1);
    CHECK(p.coins[0].y >= cpr_front(&p) + 14);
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
                CHECK(p.coins[0].x >= 14 && p.coins[0].x <= 346);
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
        cpr_add(&p, GOLD, 1, 180, 200, 6 * i);
        p.coins[i].bonus = 1;
    }
    step(5);
    CHECK(p.count == 16 && p.coins[15].z >= 89);
    step(100);
    int scattered = 16 - p.count;
    for (int i = 0; i < p.count; i++)
        scattered += p.coins[i].y > 245 || p.coins[i].x < 157 || p.coins[i].x > 203;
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
        if (p.count < 190 && frame % 3 == 0) {
            p.arcade = (frame / 600) % 2;
            cpr_release(&p, cpr_rand(&seed) % 3, 1, 30 + cpr_rand(&seed) % 300);
        } else if (p.count < 190)
            cpr_add(&p, cpr_rand(&seed) % KINDS, 1, 24 + cpr_rand(&seed) % 312,
                    46 + cpr_rand(&seed) % 210, 87);
        if (p.count >= 160)
            loaded++;
        if (p.count > max)
            max = p.count;
        int n = p.count;
        cpr_step(&p, 7, 31);
        if (p.count + p.fallen + p.leaked != n || (p.rail && p.leaked))
            valid = 0;
        for (int j = 0; j < p.count; j++) {
            Coin *a = p.coins + j;
            if (!(a->x >= 0 && a->x <= 360 && a->y >= a->radius && a->y < 360 && a->z >= 0 &&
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
    CHECK(max == 220);
    CHECK(loaded > 1000);
    CHECK(paid > 1000);
    CHECK(hits > 100);
    CHECK(leaks > 10);
}
static void vertical(void) {
    int all = 0, pins = 0, lanes = 0, caught = 0;
    for (int i = 0; i < 80; i++) {
        p = (Pusher){.gate_phase = i * 37 % 360, .arcade = i >= 40};
        CHECK(cpr_release(&p, SILVER, 3, 24 + i % 40 * 8));
        CHECK(p.coins[0].state == STATE_FALLING && p.coins[0].tilt == 90);
        int hits = 0, gate = 0, lane = 0, land = 0, upper = 0, lower = 0;
        for (int t = 0; t < 2800 && p.count; t++) {
            step(1);
            if (p.clang) {
                hits |= p.clang;
                CHECK(!land);
            }
            if (p.gates) {
                CHECK(!land);
                gate += p.gates;
            }
            for (int k = 0; k < 8; k++)
                if (p.lanes[k]) {
                    lanes |= 1 << k;
                    lane += p.lanes[k];
                }
            if (p.landed) {
                CHECK(p.coins[0].vz < 0 && p.coins[0].tilt > 0);
                land += p.landed;
            }
            if (p.count && land && p.coins[0].state == STATE_DECK) {
                if (p.coins[0].z == CPR_SHELF)
                    upper++;
                if (p.coins[0].z == 0 && upper)
                    lower++;
            }
        }
        CHECK(land == 1 && gate <= 1 && lane == p.arcade);
        if (!upper || !lower || !p.fallen)
            printf("failed i=%d x=%f y=%f z=%f upper=%d lower=%d leaked=%d\n", i, p.coins[0].x,
                   p.coins[0].y, p.coins[0].z, upper, lower, p.leaked);
        CHECK(upper && lower && p.fallen == 1 && !p.leaked);
        CHECK(p.hits[0].tier == 3 && p.hits[0].kind == SILVER);
        if (!p.arcade)
            pins |= hits;
        if (hits && gate && !p.arcade)
            all++;
        caught += gate;
    }
    printf("vertical: 80 releases, both pins=%d, wall gates=%d, lanes=0x%x, complete "
           "pin-gate-shelf-edge paths=%d\n",
           pins, caught, lanes, all);
    CHECK(all > 0 && pins == 3 && lanes == 255);
    p = (Pusher){.arcade = 1, .gate_phase = 310};
    CHECK(cpr_release(&p, GOLD, 1, 180));
    int gates = 0, dividers = 0, total = 0;
    for (int t = 0; t < 110; t++) {
        cpr_step(&p, 6, 48);
        gates += p.gates;
        dividers += !!p.clang;
        for (int i = 0; i < 8; i++)
            total += p.lanes[i];
    }
    CHECK(gates == 1 && dividers && total == 1);
}
int main(void) {
    sine_table();
    disc();
    mechanics();
    stack();
    avalanche();
    vertical();
    soak();
    printf("cpr_physics PASS: %u assertions\n", checks);
    return 0;
}
