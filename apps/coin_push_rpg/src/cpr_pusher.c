#include "cpr_pusher.h"

int cpr_add(Pusher *p, int kind, int tier, float x, float y, float z) {
    if (p->count >= CPR_MAX || (unsigned)kind >= KINDS)
        return 0;
    int big = kind == GIANT || kind == CHEST;
    Coin *a = &p->coins[p->count++];
    *a = (Coin){.x = x,
                .y = y,
                .z = z,
                .radius = big ? 20 : 14,
                .thickness = big ? 9 : 6,
                .mass = big ? 3.4f : 1.f,
                .kind = kind,
                .tier = tier,
                .spin = p->count * 73};
    return 1;
}
float cpr_front(const Pusher *p) { return 121 + 38 * cpr_sine(p->phase / 2 - 90); }
int cpr_gate(const Pusher *p) { return 180 + (int)(124 * cpr_sine(p->gate_phase)); }
void cpr_shake(Pusher *p) {
    for (int i = 0; i < p->count; i++) {
        Coin *a = p->coins + i;
        if (a->state == STATE_FALLING)
            continue;
        a->vx += (i % 2 ? 1 : -1) * (1.6f + i % 4 * .32f);
        a->vy += 2.3f + a->z * .015f;
        a->vz += 1.5f + (i % 5) * .38f;
    }
}

// A one-cell sentinel border allows all nine buckets to be walked in
// fixed order, including near the rails. Cell side exceeds two giant radii.
enum { GRID = 10, PITCH = GRID + 2 };
static inline int cell(float v) {
    int n = (int)v;
    if ((unsigned)n >= 41u * (GRID - 1))
        return n < 0 ? 0 : GRID - 1;
    /* 41 * 25 = 1025. For 0 <= n < 1024 the excess n/(41*1024)
     * is below 1/41, so the floor is exact even at a cell boundary. */
    return (n * 25) >> 10;
}
static inline int bucket(const Coin *c) { return (cell(c->y) + 1) * PITCH + cell(c->x) + 1; }
static inline float clamp(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }
static void walls(Coin *a, int rail, float face) {
    if (a->state == STATE_FALLING)
        return;
    float r = a->radius, stop = r + (a->z < CPR_SHELF - .01f ? face : 0);
    if (a->y < stop) {
        a->y = stop;
        if (a->vy < 0)
            a->vy = 0;
    }
    float inset = a->y <= face && a->z >= CPR_SHELF ? 15 : 0;
    r += inset;
    if (rail || a->y < face + 60) {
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

typedef struct Link {
    Coin *coin;
    struct Link *next;
    unsigned moved;
} Link;

static inline int contact(Link *restrict current, Link *restrict prior, int pass) {
    Coin *restrict first = current->coin, *restrict second = prior->coin;
    Coin *a = first, *b = second;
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
        /* Still seat the upper disc exactly. Sub-pixel settling alone
         * doesn't warrant rebuilding the grid for another solver pass. */
        int changed = penetration > .05f || a->vz < b->vz;
        if (penetration > 0) {
            a->z += penetration;
            (a == first ? current : prior)->moved = 1;
        }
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
    current->moved = prior->moved = 1;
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
    /* Direct links avoid multiplying an index by sizeof(Coin) per candidate.
     * The sentinel border keeps the original row-major collision order. */
    Link *head[PITCH * PITCH] = {0}, links[CPR_MAX];
    static const int8_t offsets[] = {-PITCH-1, -PITCH, -PITCH+1, -1, 0, 1,
                                     PITCH-1, PITCH, PITCH+1};
    for (int i = 0; i < p->count; ++i) {
        Coin *a = &p->coins[i];
        Link *current = &links[i];
        current->moved = 0;
        if (a->state == STATE_FALLING)
            continue;
        current->coin = a;
        int k = bucket(a);
        float x = a->x, y = a->y;
        for (unsigned u = 0; u < sizeof offsets / sizeof offsets[0]; ++u)
            for (Link *l = head[k + offsets[u]]; l; l = l->next)
                changed |= contact(current, l, pass);
        if (x != a->x || y != a->y)
            k = bucket(a);
        current->next = head[k];
        head[k] = current;
    }
    /* Walls were resolved during integration. Check both participants
     * after all contacts, including a last tiny correction at shelf height. */
    for (int i = 0; i < p->count; ++i)
        if (links[i].moved)
            walls(&p->coins[i], p->rail, face);
    return changed;
}

const Pin cpr_pins[4] = {{94, 181, 1}, {266, 181, 1}, {143, 135, 0}, {217, 135, 0}};

int cpr_release(Pusher *p, int kind, int tier, int x) {
    if (!cpr_add(p, kind, tier, x, CPR_WALL_Y, CPR_RELEASE))
        return 0;
    Coin *a = &p->coins[p->count - 1];
    a->state = STATE_FALLING;
    a->tilt = 90;
    a->vz = -1.3f;
    return 1;
}

// The vertical disc is guided by the rear glass. Resolve the two sloping
// segments of a triangular bumper or the radial normal of a round stud.
static void bumper(Pusher *p, Coin *a, int x, int z, int triangle, float radius) {
    float dx = a->x - x, dz = a->z - z, reach = a->radius + radius;
    if (dx < -reach || dx > reach || dz < -reach || dz > reach)
        return;
    if (triangle) {
        float side = dx < 0 ? -1 : 1;
        float along = clamp((side * dx + radius - dz) * .5f, 0, radius);
        dx -= side * along;
        dz -= radius - along;
        reach = a->radius;
    }
    float d2 = dx * dx + dz * dz;
    if (d2 >= reach * reach || d2 < .00001f)
        return;
    float d = cpr_root(d2), nx = dx / d, nz = dz / d;
    if (nx > -.07f && nx < .07f && nz > 0)
        nx = dx >= 0 ? .13f : -.13f;
    a->x += nx * (reach - d);
    a->z += nz * (reach - d);
    float v = a->vx * nx + a->vz * nz;
    if (v >= 0)
        return;
    a->vx = clamp(a->vx - 1.52f * v * nx, -6, 6);
    a->vz = clamp(a->vz - 1.52f * v * nz, -8, 5);
    if (v < -1) {
        p->clang |= triangle ? 1 : 2;
        p->impact_x = (int)(a->x - nx * a->radius);
        p->impact_z = (int)(a->z - nz * a->radius);
    }
}

static void fall(Pusher *p, Coin *a, int gate_radius) {
    float prior = a->z;
    a->vz = clamp(a->vz - .19f, -8, 5);
    a->z += a->vz * .5f;
    a->x += a->vx * .5f;
    a->spin += 5;
    if (p->arcade) {
        for (int i = 1; i < 8; i++)
            bumper(p, a, i * 45, CPR_LANE_Z, 0, 2);
    } else {
        for (int i = 0; i < 4; i++) {
            const Pin *pin = cpr_pins + i;
            bumper(p, a, pin->x, pin->z, pin->triangle, pin->triangle ? 18 : 10);
        }
    }
    if (a->x < a->radius || a->x > CPR_WIDTH - a->radius) {
        a->x = clamp(a->x, a->radius, CPR_WIDTH - a->radius);
        a->vx *= -.71f;
    }
    // A bounce on a lane divider can carry the coin back above the gate.
    if (!a->crossed && prior > CPR_GATE_Z && a->z <= CPR_GATE_Z) {
        a->crossed = 1;
        int delta = (int)a->x - cpr_gate(p);
        if (delta >= -gate_radius && delta <= gate_radius)
            p->gates++;
    }
    if (a->crossed < 2 && prior > CPR_LANE_Z && a->z <= CPR_LANE_Z && p->arcade) {
        p->lanes[cpr_limit((int)a->x / 45, 0, 7)]++;
        a->crossed = 2;
    }
    if (a->z <= CPR_SHELF + a->radius) {
        a->state = STATE_DECK;
        a->crossed = 0;
        a->vx *= .32f;
        a->vy = 1.6f - a->vz * .23f;
        a->vz *= .48f;
        a->tilt = 68;
        p->landed++;
    }
}

// One 60 Hz frame. The rear scraper holds coins on the return stroke.
// The ledge recedes under them, spilling the overhang onto the fixed bed.
void cpr_step(Pusher *p, int speed, int gate_radius) {
    float old = cpr_front(p);
    p->phase = (p->phase + speed) % 720;
    p->gate_phase = (p->gate_phase + 2) % 360;
    float delta = cpr_front(p) - old;
    p->fallen = p->leaked = p->gates = p->clang = p->landed = 0;
    for (int i = 0; i < 8; i++)
        p->lanes[i] = 0;
    for (int sub = 1; sub <= 2; sub++) {
        float face = old + delta * sub * .5f;
        for (int i = 0; i < p->count; i++) {
            Coin *a = p->coins + i;
            if (a->state == STATE_FALLING) {
                fall(p, a, gate_radius);
                continue;
            }
            if (a->tilt)
                a->tilt = a->tilt > 5 ? a->tilt - 5 : 0;
            int upper = a->y <= face && a->z >= CPR_SHELF - .01f;
            float floor = upper ? CPR_SHELF : 0;
            // A moving base unseats tall prize columns. Higher pieces carry
            // more lateral momentum, then resolve against the bed normally.
            if (sub == 1 && a->bonus && a->kind == GOLD && a->z > 36 && a->z < 150 && a->y > face &&
                a->y < face + 95 && delta > 1 && a->vz > -.5f) {
                float lever = (a->z - 36) * .012f;
                a->vx += lever * (a->spin & 1 ? -.75f : .75f);
                a->vy += lever * delta;
                a->tilt = 21;
            }
            if (a->z <= floor + .01f) {
                a->vx *= .88f;
                a->vy = upper ? .78f * a->vy + .22f * (delta > 0 ? delta * 1.18f : delta * .18f)
                              : .89f * a->vy + .012f;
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
            if (!upper && a->z > 2 && a->vz < -1 && a->y < face + 32)
                a->tilt = 28;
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
                int n = p->fallen++;
                p->hits[n].x = (int)a->x;
                p->hits[n].kind = a->kind;
                p->hits[n].tier = a->tier;
                p->hits[n].bonus = a->bonus;
            } else
                continue;
            *a = p->coins[--p->count];
        }
    }
    if (p->rail)
        p->rail--;
}
