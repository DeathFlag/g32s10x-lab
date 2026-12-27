#include "cpr_pusher.h"
#include <stddef.h>

int cpr_add(Pusher *p, int kind, int tier, float x, float y, float z) {
    if (p->count >= CPR_MAX || (unsigned)kind >= KINDS || tier < 1 || tier > 127)
        return 0;
    int big = kind == GIANT || kind == CHEST;
    Coin *a = &p->coins[p->count++];
    *a = (Coin){.x = x,
                .y = y,
                .z = z,
                .radius = big ? 16.5f : CPR_RADIUS,
                .thickness = big ? 8 : 6,
                .mass = big ? 3.4f : 1.f,
                .kind = kind,
                .tier = tier,
                .spin = p->count * 73};
    return 1;
}
float cpr_front(const Pusher *p) {
    int angle = p->phase / 2 - 90;
    float phase = cpr_sine(angle);
    if (p->phase & 1)
        phase = (phase + cpr_sine(angle + 1)) * .5f;
    return 83 + (38 + p->extension) * (1 + phase);
}
int cpr_gate(const Pusher *p) { return 180 + (int)(124 * cpr_sine(p->gate_phase)); }
void cpr_shake(Pusher *p) {
    for (int i = 0; i < p->count; i++) {
        Coin *a = p->coins + i;
        if (a->state != STATE_DECK)
            continue;
        a->vx += (i % 2 ? 1 : -1) * (1.6f + i % 4 * .32f);
        a->vy += 4.6f + a->z * .02f;
        a->vz += 1.5f + (i % 5) * .38f;
    }
}

// A one-cell sentinel border allows all nine buckets to be walked in
// fixed order, including near the rails. Cell side exceeds two giant radii.
enum { GRID = 10, PITCH = 16 };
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
    float r = a->radius, stop = r + (a->z < CPR_SHELF - .01f ? face : 0);
    // The inlet is a short fixed ramp. Once seated, a disc cannot
    // follow the retracting plate behind the scraper.
    if (a->z >= CPR_SHELF && a->z < CPR_SHELF + .1f)
        stop = 58 + r;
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

typedef struct {
    Coin *support;
    float support_d2, load_x, load_y;
} Load;

/* 'awake' covers the previous AND current pass. A vertical velocity
 * transfer also wakes a disc, even when it needs no wall correction. */
enum { AWAKE = 1, VELOCITY = 2, MOVED = 4, SLIDE = 8 };
typedef struct Link {
    Coin *coin;
    struct Link *next;
    float x, y;
    uint16_t first, end;
    uint8_t flags, cell, query, slot;
} Link;

/* Pass zero records nearby pairs in the exact order of the grid walk.
 * Each later pass rebuilds only the links. A query may reuse its list
 * while it visits the same buckets in the same order, and every centre
 * stays within two units of its anchor. Between two visits either centre
 * can travel at most four units, hence a nine-unit skin (one for rounding).
 * On overflow or invalidation we walk the original ordered buckets. */
enum { NEIGHBORS = CPR_MAX * 6 };
static inline int escaped(const Link *l) {
    float x = l->coin->x - l->x, y = l->coin->y - l->y;
    return x * x + y * y > 4.f;
}

static inline void invalidate(uint16_t *dirty, int slot) {
    /* The one-cell border makes these three rows and columns valid. */
    int y = slot / PITCH;
    unsigned mask = 7u << ((slot % PITCH) - 1);
    dirty[y-1] |= mask;
    dirty[y] |= mask;
    dirty[y+1] |= mask;
}

static int resolve(Link *current, Link *prior, Link *base, Load *loads,
                   float dx, float dy, float d2, float r, uint16_t *dirty) {
    Coin *first = current->coin;
    Coin *a = first, *b = prior->coin;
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
        int changed = penetration > .4f || a->vz < b->vz - .4f;
        Link *link = a == first ? current : prior;
        if (penetration > 0) {
            a->z += penetration;
            link->flags |= MOVED;
        }
        if (a->vz < b->vz) {
            a->vz = b->vz;
            link->flags |= VELOCITY;
        }
        if (loads) {
            Load *load = loads + (link - base);
            // Multiple contacts can bridge a gap. Sum the support normals
            // before deciding whether the centre of mass is unsupported.
            if (!load->support)
                load->load_x = load->load_y = 0;
            if (!load->support || d2 < load->support_d2) {
                load->support = b;
                load->support_d2 = d2;
            }
            load->load_x += dx;
            load->load_y += dy;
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
    current->flags = prior->flags = SLIDE;
    a->x += dx * sep * wa;
    a->y += dy * sep * wa;
    b->x -= dx * sep * wb;
    b->y -= dy * sep * wb;
    if (current->query && escaped(current))
        current->query = 0;
    if (prior->query && escaped(prior)) {
        prior->query = 0;
        invalidate(dirty, prior->slot);
    }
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
static void solve(Pusher *p, float face) {
    static const int8_t offsets[] = {-PITCH-1, -PITCH, -PITCH+1, -1, 0, 1,
                                     PITCH-1, PITCH, PITCH+1};
    Link links[CPR_MAX];
    Load loads[CPR_MAX];
    uint16_t nearby[NEIGHBORS], dirty[PITCH] = {0};
    int n = 0, used = 0;
    for (int i = 0; i < p->count; ++i) {
        Coin *a = p->coins + i;
        if (a->state != STATE_DECK)
            continue;
        Link *l = links + n;
        l->coin = a;
        l->x = a->x;
        l->y = a->y;
        l->cell = l->query = bucket(a);
        l->flags = AWAKE;
        loads[n++].support = NULL;
    }
    for (int pass = 0; pass < 4; ++pass) {
        Link *head[PITCH * PITCH] = {0};
        int changed = 0;
        for (Link *cur = links; cur < links + n; ++cur) {
            int k = cur->cell;
            Link *resume = NULL;
            if (!pass) {
                cur->first = used;
            } else if (k == cur->query && !(dirty[k / PITCH] & (1u << (k % PITCH)))) {
                for (int j = cur->first; j < cur->end; ++j) {
                    Link *l = links + nearby[j];
                    if (!(cur->flags | l->flags))
                        continue;
                    Coin *a = cur->coin, *b = l->coin;
                    float dx = a->x - b->x, dy = a->y - b->y;
                    float d2 = dx * dx + dy * dy, r = a->radius + b->radius;
                    if (d2 >= r * r)
                        continue;
                    changed |= resolve(cur, l, links, NULL, dx, dy, d2, r, dirty);
                    if (cur->query == 0) {
                        /* Continue after this pair, never repeat the prefix. */
                        resume = l;
                        break;
                    }
                }
                if (!resume)
                    goto insert;
            }
            for (unsigned u = 0; u < sizeof offsets / sizeof offsets[0]; ++u) {
                int slot = k + offsets[u];
                if (resume && slot < resume->slot)
                    continue;
                Link *l = resume ? resume->next : head[slot];
                resume = NULL;
                for (; l; l = l->next) {
                    Coin *a = cur->coin, *b = l->coin;
                    float dx = a->x - b->x, dy = a->y - b->y;
                    float d2 = dx * dx + dy * dy, r = a->radius + b->radius;
                    if (!pass && d2 < (r + 9) * (r + 9)) {
                        if (used < NEIGHBORS)
                            nearby[used++] = (uint16_t)(l - links);
                        else
                            cur->query = 0;
                    }
                    if (d2 < r * r)
                        changed |= resolve(cur, l, links, pass ? NULL : loads, dx, dy, d2, r, dirty);
                }
            }
insert:
            if (cur->flags & SLIDE)
                k = bucket(cur->coin);
            if (!pass) {
                cur->end = used;
            } else if (k != cur->slot) {
                invalidate(dirty, cur->slot);
                invalidate(dirty, k);
            }
            if (!cur->query)
                invalidate(dirty, k);
            cur->slot = k;
            cur->next = head[k];
            head[k] = cur;
        }
        for (int i = 0; i < n; ++i) {
            Link *l = links + i;
            Coin *a = l->coin;
            Load *load = loads + i;
            Coin *b = !pass ? load->support : NULL;
            if (b) {
                float sx = load->load_x, sy = load->load_y;
                float balance = a->z > 36 ? b->radius * .45f : b->radius;
                if (load->support_d2 > balance * balance && sx*sx + sy*sy > balance * balance) {
                    a->vx += clamp(sx * .018f, -.4f, .4f);
                    a->vy += clamp(sy * .018f, -.4f, .4f);
                } else {
                    float grip = a->z > 36 ? .12f : .32f;
                    a->vx += grip * (b->vx - a->vx);
                    a->vy += grip * (b->vy - a->vy);
                    if (b->vx == 0 && b->vy == 0 && a->vx*a->vx + a->vy*a->vy < .004f)
                        a->vx = a->vy = 0;
                }
            }
            if (l->flags & (SLIDE | MOVED)) {
                float x = a->x, y = a->y;
                walls(a, p->rail, face);
                int displaced = x != a->x || y != a->y;
                if (displaced || (l->flags & SLIDE))
                    l->cell = bucket(a);
                if (displaced && l->query && escaped(l)) {
                    l->query = 0;
                    invalidate(dirty, l->slot);
                }
            }
            l->flags = (l->flags & (SLIDE | MOVED | VELOCITY)) ? AWAKE : 0;
        }
        if (!changed)
            break;
    }
}

// Shared by the collision solver and the cabinet mesh.
const Pin cpr_pins[CPR_PINS] = {
    {60, 279, WEDGE, 30}, {180, 279, WEDGE, 30}, {300, 279, WEDGE, 30},
    {45, 234, STUD, 12}, {122, 234, GEAR, 12}, {238, 234, GEAR, 12}, {315, 234, STUD, 12},
    {77, 175, WEDGE, 21}, {180, 175, WEDGE, 21}, {283, 175, WEDGE, 21},
    {9, 133, GEAR, 11}, {123, 133, STUD, 11}, {237, 133, STUD, 11}, {351, 133, GEAR, 11}
};
const Pin cpr_guides[CPR_GUIDES] = {
    {120, 301, WEDGE, 16}, {240, 301, WEDGE, 16},
    {43, 273, WEDGE, 18}, {317, 273, WEDGE, 18}, {42, 196, STUD, 7}, {318, 196, STUD, 7},
    {31, 133, STUD, 4}, {67, 127, STUD, 4}, {112, 133, STUD, 4}, {157, 127, STUD, 4},
    {202, 133, STUD, 4}, {247, 127, STUD, 4}, {292, 133, STUD, 4}, {329, 127, STUD, 4}
};

int cpr_release(Pusher *p, int kind, int tier, float jitter) {
    if (!cpr_add(p, kind, tier, CPR_WIDTH / 2 + clamp(jitter, -2, 2), CPR_WALL_Y, CPR_RELEASE))
        return 0;
    Coin *a = &p->coins[p->count - 1];
    a->state = STATE_FALLING;
    a->tilt = 90;
    a->vz = -2.8f;
    return 1;
}

Blade cpr_blade(float degrees, int side) {
    // Interpolate the same table for the artwork and the half-step contacts.
    int i = (int)(degrees + 90);
    float f = degrees + 90 - i;
    float x = cpr_sine(i - 90) * (1 - f) + cpr_sine(i - 89) * f;
    float z = cpr_sine(i) * (1 - f) + cpr_sine(i + 1) * f;
    float inv = 1 / cpr_root(x*x + z*z);
    return (Blade){CPR_WIDTH / 2 + side * CPR_HALF_GAP, CPR_PIVOT_Z, x * inv, -z * inv};
}

static void deflect(Pusher *p, Coin *a, Blade b, float omega) {
    float x = a->x - b.px, z = a->z - b.pz;
    float s = clamp(x*b.dx + z*b.dz, 0, CPR_BLADE);
    float radius = CPR_ROOT - s * ((CPR_ROOT - .7f) / CPR_BLADE);
    float dx = x - s*b.dx, dz = z - s*b.dz;
    float d2 = dx*dx + dz*dz, reach = a->radius + radius;
    if (d2 >= reach*reach)
        return;
    float d = cpr_root(d2);
    float nx = d > .001f ? dx/d : -b.dz, nz = d > .001f ? dz/d : b.dx;
    a->x += nx * (reach - d);
    a->z += nz * (reach - d);
    // Rigid surface velocity omega x r at the actual contact, including
    // the bevel. Only the closing component rebounds. Preserve the slide.
    float rx = s*b.dx + radius*nx, rz = s*b.dz + radius*nz;
    float vx = a->vx + omega*rz, vz = a->vz - omega*rx;
    float normal = vx*nx + vz*nz;
    if (normal >= 0)
        return;
    float tangent = clamp(vz*nx - vx*nz, normal * .035f, -normal * .035f);
    a->vx = clamp(a->vx - 1.64f*normal*nx + tangent*nz, -9, 9);
    a->vz = clamp(a->vz - 1.64f*normal*nz - tangent*nx, -8, 5);
    if (normal < -1) {
        p->blade_hits |= b.px < CPR_WIDTH / 2 ? 1 : 2;
        p->impact_x = (int)(b.px + rx);
        p->impact_z = (int)(b.pz + rz);
    }
}

// The vertical disc is guided by the rear glass. Resolve the two sloping
// segments of a triangular bumper or the radial normal of a round stud.
static void bumper(Pusher *p, Coin *a, int x, float z, int type, float radius) {
    float dx = a->x - x, dz = a->z - z, reach = a->radius + radius;
    if (dx < -reach || dx > reach || dz < -reach || dz > reach)
        return;
    if (type == WEDGE) {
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
    if (nx > -.16f && nx < .16f && nz > 0)
        nx = dx >= 0 ? .24f : -.24f;
    a->x += nx * (reach - d);
    a->z += nz * (reach - d);
    float v = a->vx * nx + a->vz * nz;
    if (v >= 0)
        return;
    float rebound = p->arcade ? 1.27f : 1.41f;
    a->vx = clamp(a->vx - rebound * v * nx, -6, 6);
    a->vz = clamp(a->vz - rebound * v * nz, -8, 5);
    if (v < -1) {
        p->clang |= 1 << type;
        p->impacts++;
        if (type == GEAR)
            a->vx = clamp(a->vx + (x < 180 ? 1.3f : -1.3f) * nz, -6, 6);
        p->impact_x = (int)(a->x - nx * a->radius);
        p->impact_z = (int)(a->z - nz * a->radius);
    }
}

// Bonus flight uses the existing v3 falling+bonus bits. Keep these coins
// out of the pinboard and deck broad phase until they reach the shelf.
static void fountain(Pusher *p, Coin *a) {
    a->vz -= .17f;
    a->x += .5f * a->vx;
    a->y += .5f * a->vy;
    a->z += .5f * a->vz;
    a->spin += a->vx > 0 ? 9 : -9;
    a->tilt = 8 + (int)(37 * (.5f + .5f * cpr_sine(3 * a->spin)));
    if (a->z <= CPR_SHELF) {
        a->state = STATE_DECK;
        a->z = CPR_SHELF;
        a->vz *= -.24f;
        a->vx *= .56f;
        a->vy += 1.2f;
        p->landed++;
    }
}
static void fall(Pusher *p, Coin *a, int gate_radius, int sub) {
    float prior = a->z, old_x = a->x;
    a->vz = clamp(a->vz - .19f, -8, 5);
    a->z += a->vz * .5f;
    a->x += a->vx * .5f;
    a->spin += 5;
    if (a->z >= CPR_PIVOT_Z - CPR_BLADE - a->radius - CPR_ROOT) {
        float angle = p->baffle_deg - (2 - sub) * .5f * p->baffle_omega;
        float omega = p->baffle_omega * .01745329252f;
        Blade blade = cpr_blade(angle, -1);
        deflect(p, a, blade, omega);
        blade.px += 2 * CPR_HALF_GAP;
        deflect(p, a, blade, omega);
    }
    const Pin *pins = p->arcade ? cpr_guides : cpr_pins;
    for (int i = 0; i < (p->arcade ? CPR_GUIDES : CPR_PINS); i++) {
        const Pin *pin = pins + i;
        bumper(p, a, pin->x, pin->z, pin->type, pin->radius);
    }
    if (p->arcade && a->z < CPR_GATE_Z) {
        // Project onto the vertical segment of each silver divider.
        float nearest = clamp(a->z, CPR_LANE_Z - 10, CPR_LANE_Z + 10);
        for (int i = 0; i <= 8; i++)
            bumper(p, a, i * 45, nearest, STUD, 4);
    }
    if (a->x < a->radius || a->x > CPR_WIDTH - a->radius) {
        a->x = clamp(a->x, a->radius, CPR_WIDTH - a->radius);
        a->vx *= -.71f;
    }
    // A bounce on a lane divider can carry the coin back above the gate.
    if (!a->crossed && prior > CPR_GATE_Z && a->z <= CPR_GATE_Z) {
        a->crossed = 1;
        float t = (prior - CPR_GATE_Z) / (prior - a->z);
        float delta = old_x + t * (a->x - old_x) - cpr_gate(p);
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
        a->vy = 4.3f - a->vz * .23f;
        a->vz *= .48f;
        a->tilt = 68;
        p->landed++;
    }
}

// Detached coins are excluded from every contact and sensor. The capture
// pulse occurs once, while the slot remains occupied until it clears the chute.
static void drop(Coin *a) {
    float arm = a->chute == FRONT ? a->y - CPR_EDGE
                : a->chute == LEFT_CHUTE ? -a->x : a->x - CPR_WIDTH;
    int turn = 2 + (int)clamp(arm * 5 / a->radius, 0, 6);
    a->tilt = cpr_limit(a->tilt + turn, 0, 85);
    a->vz -= .39f;
    a->z += a->vz * .5f;
    a->x += a->vx * .5f;
    a->y += a->vy * .5f;
}
static void detach(Pusher *p, Coin *a) {
    a->state = STATE_DROPPING;
    a->tilt = 0;
    a->vz = 0;
    if (a->x < 0 || a->x > CPR_WIDTH) {
        a->chute = a->x < 0 ? LEFT_CHUTE : RIGHT_CHUTE;
        a->vx = (a->x < 0 ? -1 : 1) * clamp(a->x < 0 ? -a->vx : a->vx, 1, 3);
        a->vy *= .3f;
        p->leaked++;
    } else {
        a->chute = FRONT;
        a->vy = clamp(a->vy, 1, 3);
        a->vx *= .3f;
        int n = p->fallen++;
        p->hits[n].x = (int)a->x;
        p->hits[n].kind = a->kind;
        p->hits[n].tier = a->tier;
        p->hits[n].bonus = a->bonus;
    }
}

// One 60 Hz frame. The rear scraper holds coins on the return stroke.
// The ledge recedes under them, spilling the overhang onto the fixed bed.
void cpr_step(Pusher *p, int speed, int gate_radius) {
    float limit = cpr_max_angle(p->arcade), prev = p->baffle_deg;
    float target = clamp(p->baffle_target, -limit, limit);
    p->baffle_deg = clamp(target, prev - 8, prev + 8);
    p->baffle_omega = p->baffle_deg - prev;
    p->blade_hits = 0;
    float old = cpr_front(p);
    p->phase = (p->phase + speed) % 720;
    // Engage the longer stroke only at rear dead centre. A backed-up
    // feeder moves the real plate, never the free discs directly.
    if (p->phase < speed) {
        p->extension = p->blocked ? cpr_limit(p->extension + 18, 0, 42) : 0;
        p->blocked = 0;
    }
    p->gate_phase = (p->gate_phase + 2) % 360;
    float delta = cpr_front(p) - old;
    p->retired = p->impacts = p->fallen = p->leaked = p->gates = p->clang = p->landed = 0;
    for (int i = 0; i < 8; i++)
        p->lanes[i] = 0;
    for (int sub = 1; sub <= 2; sub++) {
        float face = old + delta * sub * .5f;
        for (int i = 0; i < p->count; i++) {
            Coin *a = p->coins + i;
            if (a->state == STATE_FALLING) {
                if (a->bonus)
                    fountain(p, a);
                else
                    fall(p, a, gate_radius, sub);
                continue;
            }
            if (a->state == STATE_DROPPING) {
                drop(a);
                continue;
            }
            if (a->tilt)
                a->tilt = a->tilt > 5 ? a->tilt - 5 : 0;
            int upper = a->y <= face && a->z >= CPR_SHELF - .01f;
            float floor = upper ? CPR_SHELF : 0;
            if (upper && a->y < 58 + a->radius && a->z > CPR_SHELF + .1f) {
                floor += (58 + a->radius - a->y) * .19f;
                if (a->z <= floor + 1 && a->vy < 5)
                    a->vy += .32f;
            }
            if (a->z <= floor + .01f) {
                // Coulomb-style sticking in the rest frame of the support.
                float belt = upper ? delta : 0;
                float dv = a->vy - belt;
                if (dv * dv + a->vx * a->vx < (upper ? .36f : .0036f)) {
                    a->vx = 0;
                    a->vy = belt;
                } else {
                    float drag = upper ? .95f : .90f;
                    a->vx *= drag;
                    a->vy = belt + drag * dv;
                }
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
        solve(p, face);
        for (int i = p->count - 1; i >= 0; i--) {
            Coin *a = p->coins + i;
            if (a->state == STATE_DROPPING) {
                if (a->z <= CPR_ABYSS) {
                    *a = p->coins[--p->count];
                    p->retired++;
                }
            } else if (a->state == STATE_DECK &&
                       (a->x < 0 || a->x > CPR_WIDTH || a->y > CPR_EDGE))
                detach(p, a);
        }
    }
    if (p->rail)
        p->rail--;
}
