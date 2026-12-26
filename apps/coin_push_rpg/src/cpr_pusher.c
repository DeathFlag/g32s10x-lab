#include "cpr_pusher.h"

int cpr_add(Pusher *p, int kind, int tier, float x, float y, float z) {
    if (p->count >= CPR_MAX || (unsigned)kind >= KINDS)
        return 0;
    int big = kind == GIANT || kind == CHEST;
    Coin *a = &p->coins[p->count++];
    *a = (Coin){x,
                y,
                z,
                0,
                0,
                0,
                big ? 20 : 14,
                big ? 9 : 6,
                big ? 3.4f : 1.f,
                (uint8_t)kind,
                (uint8_t)tier,
                (uint8_t)(p->count * 73),
                0};
    return 1;
}
float cpr_front(const Pusher *p) { return 121 + 38 * cpr_sine(p->phase / 2 - 90); }
int cpr_gate(const Pusher *p) { return 180 + (int)(135 * cpr_sine(p->gate_phase)); }
void cpr_shake(Pusher *p) {
    for (int i = 0; i < p->count; i++) {
        Coin *a = p->coins + i;
        a->vx += (i % 2 ? 1 : -1) * (1.6f + i % 4 * .32f);
        a->vy += 2.3f + a->z * .015f;
        a->vz += 1.5f + (i % 5) * .38f;
    }
}

// A one-cell sentinel border allows all nine buckets to be walked in
// fixed order, including near the rails. Cell side exceeds two giant radii.
enum { GRID = 10, PITCH = GRID + 2 };
static inline int cell(float v) {
    int i = (int)v / 41;
    return i < 0 ? 0 : i >= GRID ? GRID - 1 : i;
}
static inline int bucket(const Coin *c) {
    return (cell(c->y) + 1) * PITCH + cell(c->x) + 1;
}
static inline float clamp(float x, float lo, float hi) {
    return x < lo ? lo : x > hi ? hi : x;
}
static void walls(Coin *a, int rail, float face) {
    float r = a->radius, stop = r + (a->z < CPR_SHELF - .01f ? face : 0);
    if (a->y < stop) {
        a->y = stop;
        if (a->vy < 0)
            a->vy = 0;
    }
    if (rail || a->y < 100) {
        if (a->x < r) {
            a->x = r;
            if (a->vx < 0)
                a->vx *= -.24f;
        }
        if (a->x > CPR_WIDTH - r) {
            a->x = CPR_WIDTH - r;
            if (a->vx > 0)
                a->vx *= -.24f;
        }
    }
}

static inline int contact(Coin *a, Coin *b, int pass) {
    float dx = a->x - b->x, dy = a->y - b->y, d2 = dx * dx + dy * dy, r = a->radius + b->radius;
    if (d2 >= r * r)
        return 0;
    if (a->z < b->z) {
        Coin *t = a;
        a = b;
        b = t;
        dx = -dx;
        dy = -dy;
    }
    float penetration = b->z + b->thickness - a->z;
    // A landing can rest on the lower face. An eccentric load slides off.
    if (penetration <= 2.55f) {
        if (penetration < -.08f)
            return 0;
        int changed = penetration > 0 || a->vz < b->vz;
        if (penetration > 0)
            a->z += penetration;
        if (a->vz < b->vz)
            a->vz = b->vz;
        if (pass == 0) {
            float height = clamp((a->z - 6) * .004f, 0, .19f);
            if (d2 > r * r * .16f) {
                a->vx += dx * .014f;
                a->vy += dy * .014f + .06f + height;
            } else {
                a->vx += (b->vx - a->vx) * .22f;
                a->vy += (b->vy - a->vy) * .22f;
                a->vy += height * clamp(b->vy, 0, 3);
            }
        }
        return changed;
    }
    if (d2 < .0001f) {
        dx = .01f;
        dy = 0;
        d2 = .0001f;
    }
    // Only two masses are produced by cpr_add. Constant ratios remove a
    // floating-point divide for every contact, including mixed pairs.
    float wa = a->mass == b->mass ? .5f : a->mass > b->mass ? 1.f / 4.4f : 3.4f / 4.4f;
    float wb = 1 - wa;
#if defined(__riscv) && defined(__riscv_flen) && __riscv_flen >= 32
    // RV32F has a correctly rounded square root. No libm call or allocation.
    float d;
    __asm__("fsqrt.s %0, %1" : "=f"(d) : "f"(d2));
    float inv = 1.f / d;
    dx *= inv;
    dy *= inv;
#else
    float d = cpr_root(d2);
    dx /= d;
    dy /= d;
#endif
    float sep = r - d;
    a->x += dx * sep * wa;
    a->y += dy * sep * wa;
    b->x -= dx * sep * wb;
    b->y -= dy * sep * wb;
    float closing = (b->vx - a->vx) * dx + (b->vy - a->vy) * dy;
    if (closing > 0) {
        float impulse = closing * 1.12f;
        a->vx += dx * impulse * wa;
        a->vy += dy * impulse * wa;
        b->vx -= dx * impulse * wb;
        b->vy -= dy * impulse * wb;
    }
    return 1;
}
static int solve(Pusher *p, float face, int pass) {
    int changed = 0;
    // Zero is the end of a chain. Keep only one byte per slot and leave the
    // outer rows/columns empty. No memset of the per-coin links is needed.
    _Static_assert(CPR_MAX < 256, "bucket indices must fit in a byte");
    uint8_t head[PITCH * PITCH] = {0}, next[CPR_MAX + 1];
    for (int i = 0; i < p->count; ++i) {
        Coin *a = &p->coins[i];
        int k = bucket(a);
        float x = a->x, y = a->y;
        for (int r = k - PITCH; r <= k + PITCH; r += PITCH) {
            for (int u = r - 1; u <= r + 1; ++u)
                for (int j = head[u]; j; j = next[j])
                    changed |= contact(a, &p->coins[j - 1], pass);
        }
        if (x != a->x || y != a->y)
            k = bucket(a);
        next[i + 1] = head[k];
        head[k] = (uint8_t)(i + 1);
    }
    // Integration already resolved walls. Once no position or supporting
    // velocity changes, another projection would repeat the same queries.
    if (changed)
        for (int i = 0; i < p->count; i++)
            walls(&p->coins[i], p->rail, face);
    return changed;
}

// One 60 Hz frame. The rear scraper holds coins on the return stroke.
// The ledge recedes under them, spilling the overhang onto the fixed bed.
void cpr_step(Pusher *p, int speed, int gate_radius) {
    float old = cpr_front(p);
    p->phase = (p->phase + speed) % 720;
    p->gate_phase = (p->gate_phase + 2) % 360;
    float delta = cpr_front(p) - old;
    p->fallen = p->leaked = 0;
    for (int sub = 1; sub <= 2; sub++) {
        float face = old + delta * sub * .5f;
        for (int i = 0; i < p->count; i++) {
            Coin *a = p->coins + i;
            int upper = a->y <= face && a->z >= CPR_SHELF - .01f;
            float floor = upper ? CPR_SHELF : 0;
            if (a->z <= floor + .01f) {
                a->vx *= .88f;
                a->vy = upper ? .70f * a->vy + .30f * delta : .89f * a->vy + .012f;
            } else {
                a->vx *= .982f;
                a->vy *= .982f;
            }
            if (!upper && a->y < face + a->radius && a->z < CPR_SHELF && a->vy < delta && delta > 0)
                a->vy = delta;
            a->vx = clamp(a->vx, -6, 6);
            a->vy = clamp(a->vy, -6, 6);
            a->vz = clamp(a->vz - .29f, -4, 5);
            a->x += a->vx * .5f;
            a->y += a->vy * .5f;
            a->z += a->vz * .5f;
            if (a->z <= floor) {
                a->z = floor;
                a->vz = 0;
            }
            a->spin = (uint8_t)(a->spin + (int)(a->vx * 2 + a->vy));
            walls(a, p->rail, face);
        }
        for (int pass = 0; pass < 4; pass++)
            if (!solve(p, face, pass))
                break;
        for (int i = p->count - 1; i >= 0; i--) {
            Coin *a = p->coins + i;
            if (a->x < 0 || a->x > CPR_WIDTH)
                p->leaked++;
            else if (a->y >= CPR_EDGE) {
                int n = p->fallen++, d = (int)a->x - cpr_gate(p);
                p->hits[n].x = (int)a->x;
                p->hits[n].kind = a->kind;
                p->hits[n].tier = a->tier;
                p->hits[n].bonus = a->bonus;
                p->hits[n].gate = d >= -gate_radius && d <= gate_radius;
            } else
                continue;
            *a = p->coins[--p->count];
        }
    }
    if (p->rail)
        p->rail--;
}
