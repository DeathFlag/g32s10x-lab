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

// Cell diameter >= largest contact distance. Rebuild between projection passes.
enum { GRID = 10 };
static int cell(float v) { return cpr_limit((int)(v / 41), 0, GRID - 1); }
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

static void contact(Coin *a, Coin *b, int pass) {
    float dx = a->x - b->x, dy = a->y - b->y, d2 = dx * dx + dy * dy, r = a->radius + b->radius;
    if (d2 >= r * r)
        return;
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
            return;
        if (penetration > 0)
            a->z += penetration;
        if (a->vz < b->vz)
            a->vz = b->vz;
        if (pass == 0) {
            float height = cpr_clip((a->z - 6) * .004f, 0, .19f);
            if (d2 > r * r * .16f) {
                a->vx += dx * .014f;
                a->vy += dy * .014f + .06f + height;
            } else {
                a->vx += (b->vx - a->vx) * .22f;
                a->vy += (b->vy - a->vy) * .22f;
                a->vy += height * cpr_clip(b->vy, 0, 3);
            }
        }
        return;
    }
    if (d2 < .0001f) {
        dx = .01f;
        dy = 0;
        d2 = .0001f;
    }
    float d = cpr_root(d2), wa = b->mass / (a->mass + b->mass), wb = 1 - wa;
    dx /= d;
    dy /= d;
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
}
static void solve(Pusher *p, float face, int pass) {
    int head[GRID * GRID], next[CPR_MAX];
    for (int i = 0; i < GRID * GRID; i++)
        head[i] = -1;
    for (int i = 0; i < p->count; i++) {
        Coin *a = p->coins + i;
        int cx = cell(a->x), cy = cell(a->y);
        for (int y = cy ? cy - 1 : 0; y <= cy + 1 && y < GRID; y++)
            for (int x = cx ? cx - 1 : 0; x <= cx + 1 && x < GRID; x++)
                for (int j = head[y * GRID + x]; j >= 0; j = next[j])
                    contact(a, p->coins + j, pass);
        int k = cell(a->y) * GRID + cell(a->x);
        next[i] = head[k];
        head[k] = i;
    }
    for (int i = 0; i < p->count; i++)
        walls(&p->coins[i], p->rail, face);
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
            a->vx = cpr_clip(a->vx, -6, 6);
            a->vy = cpr_clip(a->vy, -6, 6);
            a->vz = cpr_clip(a->vz - .29f, -4, 5);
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
            solve(p, face, pass);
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
