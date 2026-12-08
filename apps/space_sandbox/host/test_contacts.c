#include "sandbox_sim.h"
#include "sandbox_sparks.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>

static sb_surface_grid_t memory[2];
static uint8_t water[SB_SURFACE_HEIGHT][SB_SURFACE_WIDTH];

typedef struct {
    double mass, linear[3], angular[3], moment[3];
} ledger_t;

static ledger_t ledger(const sb_world_t *w)
{
    ledger_t out = {0};
    for (unsigned i = 0; i < w->count; ++i) {
        const sb_body_t *b = &w->bodies[i];
        const sb_vec3_t l = sb_body_spin_momentum(b);
        const double m = b->mass, x = b->pos.x, y = b->pos.y, z = b->pos.z;
        const double vx = b->vel.x, vy = b->vel.y, vz = b->vel.z;
        out.mass += m;
        out.linear[0] += m * vx;
        out.linear[1] += m * vy;
        out.linear[2] += m * vz;
        out.angular[0] += l.x + m * (y * vz - z * vy);
        out.angular[1] += l.y + m * (z * vx - x * vz);
        out.angular[2] += l.z + m * (x * vy - y * vx);
        out.moment[0] += m * x;
        out.moment[1] += m * y;
        out.moment[2] += m * z;
    }
    return out;
}

static void check(ledger_t a, ledger_t b, double tolerance)
{
    assert(fabs(b.mass - a.mass) < tolerance);
    for (unsigned i = 0; i < 3; ++i) {
        assert(fabs(a.linear[i] - b.linear[i]) < tolerance);
        if (fabs(a.angular[i] - b.angular[i]) >= tolerance)
            fprintf(stderr, "Angular axis %u: %.9f -> %.9f (tolerance %.3g)\n", i, a.angular[i], b.angular[i], tolerance);
        assert(fabs(a.angular[i] - b.angular[i]) < tolerance);
        assert(fabs(a.moment[i] - b.moment[i]) < tolerance);
    }
}

static void motion(ledger_t *a, double seconds)
{
    for (unsigned i = 0; i < 3; ++i)
        a->moment[i] += seconds * a->linear[i];
}

static unsigned step(sb_world_t *w)
{
    ledger_t before = ledger(w);
    motion(&before, (double)SB_PLAY_DT);
    sb_step(w, SB_PLAY_DT, .01f);
    const unsigned merged = sb_resolve_collisions(w);
    check(before, ledger(w), 6e-6);
    return merged;
}

static void setup(sb_world_t *w, sb_body_type_t planet, sb_vec3_t p, sb_vec3_t v, float m, float r)
{
    sb_world_clear(w);
    sb_surface_attach(&w->surfaces, memory, 2u, water);
    const float primary = sb_type_is_gas_giant(planet) ? 4.8f : 1.0f;
    assert(sb_world_add_typed(w, (sb_vec3_t){0}, (sb_vec3_t){0}, primary, 1.0f, planet) == 0);
    assert(sb_world_add_typed(w, p, v, m, r, SB_TYPE_MARS) == 1);
}

static void test_plunge(void)
{
    sb_world_t w;
    setup(&w, SB_TYPE_EARTH, (sb_vec3_t){-.52f, .09f, 1.22f}, (sb_vec3_t){1.60f, -.14f, -3.7f}, .075f, .285f);
    const uint32_t earth = w.bodies[0].id, core = w.bodies[1].id;
    sb_sparks_t sparks;
    sb_sparks_clear(&sparks);
    sb_rng_t rng = {8918u};
    ledger_t initial = ledger(&w);
    unsigned frames = 0, batches = 0, vapor = 0, elapsed = 0;
    float depth = 0.0f;
    while (elapsed++ < 128u) {
        const unsigned absorbed = step(&w);
        for (unsigned j = 0; j < w.contact_event_count; ++j) {
            const sb_impact_event_t *e = &w.contact_events[j];
            if (e->impactor_id != core)
                continue;
            ++frames;
            assert(e->survivor_id == earth && e->continuous && e->fragments <= 3);
            if (frames == 1u)
                assert(sb_find_body(&w, core) >= 0 && e->contact_started);
            depth = fmaxf(depth, e->depth);
            batches += e->fragments > 0;
            vapor += e->vapor;
            sb_sparks_impact(&sparks, &rng, e);
        }
        if (absorbed && sb_find_body(&w, core) < 0)
            break;
    }
    assert(elapsed < 128u && frames >= 8u && frames <= 35u && batches >= 2u);
    assert(w.bodies[sb_find_body(&w, earth)].mass > 1.0f && depth > .17f);
    assert(vapor > 400u && sparks.steam > 0);
    const sb_surface_grid_t *g = sb_surface_get(&w.surfaces, earth);
    assert(g && g->cell[15][28].water < 60u && g->cell[15][4].water == 255u);
    motion(&initial, elapsed * (double)SB_PLAY_DT);
    check(initial, ledger(&w), 9e-6);
    unsigned water_puffs = 0;
    for (unsigned i = 0; i < SANDBOX_MAX_SPARKS; ++i)
        water_puffs += sparks.spark[i].steam && sparks.spark[i].life > 0.0f;
    assert(water_puffs == sparks.steam);
    sb_sparks_step(&sparks, &w, 0, .65f);
    assert(sparks.steam == 0u);
    printf("PASS Plunge ablates for %u steps, deposits water vapor and sheds %u conserved batches\n", frames, batches);
}

static void test_graze(void)
{
    sb_world_t w;
    setup(&w, SB_TYPE_EARTH, (sb_vec3_t){-1.40f, .17f, 1.03f}, (sb_vec3_t){10.6f, .08f, -.26f}, .025f, .23f);
    const uint32_t earth = w.bodies[0].id, core = w.bodies[1].id;
    const float initial_spin = sb_body_spin_momentum(&w.bodies[0]).y;
    ledger_t initial = ledger(&w);
    unsigned elapsed = 0, steps = 0, batches = 0;
    int left = 0;
    while (elapsed++ < 120u && !left) {
        step(&w);
        for (unsigned j = 0; j < w.contact_event_count; ++j) {
            const sb_impact_event_t *e = &w.contact_events[j];
            if (e->impactor_id != core)
                continue;
            left |= e->kind == SB_IMPACT_GRAZE;
            steps += e->kind != SB_IMPACT_GRAZE;
            batches += e->fragments > 0u;
        }
    }
    const int target = sb_find_body(&w, earth), survivor = sb_find_body(&w, core);
    assert(left && steps >= 8u && steps <= 40u && batches >= 2u && survivor >= 0 && target >= 0);
    const sb_body_t *b = &w.bodies[survivor], *a = &w.bodies[target];
    assert(b->mass > .002f && b->mass < .021f && b->vel.x - a->vel.x > 3.0f);
    assert(a->shatter.duration == 0.0f && fabsf(sb_body_spin_momentum(a).y - initial_spin) > .003f);
    const sb_surface_grid_t *g = sb_surface_get(&w.surfaces, earth);
    assert(g);
    unsigned streak = 0, longest = 0;
    for (unsigned x = 0; x < 2u * SB_SURFACE_WIDTH; ++x) {
        int furrow = 0;
        for (unsigned y = 0; y < SB_SURFACE_HEIGHT; ++y)
            furrow |= g->cell[y][x & (SB_SURFACE_WIDTH - 1u)].elev < -6;
        streak = furrow ? streak + 1u : 0u;
        if (streak > longest) longest = streak;
    }
    assert(longest >= 9u && longest < 20u);
    motion(&initial, (elapsed - 1u) * (double)SB_PLAY_DT);
    check(initial, ledger(&w), 1.1e-5);
    printf("PASS Grazing core escapes after %u steps with a connected %u-cell trench and spin transfer\n", steps, longest);
}

static void test_catastrophe(void)
{
    sb_world_t w;
    setup(&w, SB_TYPE_EARTH, (sb_vec3_t){-.52f, .09f, 1.22f}, (sb_vec3_t){2.8f, -.35f, -8.0f}, .31f, .285f);
    const uint32_t earth = w.bodies[0].id;
    unsigned progressive = 0, releases = 0, peeled = 0;
    for (unsigned i = 0; i < 170u && sb_find_body(&w, earth) >= 0; ++i) {
        sb_body_t before = w.bodies[sb_find_body(&w, earth)];
        step(&w);
        const int at = sb_find_body(&w, earth);
        if (at >= 0 && w.bodies[at].shatter.progressive) {
            ++progressive;
            peeled += before.shatter.progressive && w.bodies[at].mass < before.mass;
        }
        releases += w.shatter_count;
    }
    assert(progressive >= 20u && peeled >= 3u && releases == 1u && sb_find_body(&w, earth) < 0);
    assert(!sb_surface_get(&w.surfaces, earth));
    puts("PASS Work above binding energy peels a disintegrating target over multiple steps");
}

static void test_atmosphere(void)
{
    for (unsigned i = 0; i < 2u; ++i) {
        sb_world_t w;
        const sb_body_type_t type = i ? SB_TYPE_RINGED : SB_TYPE_GAS_GIANT;
        setup(&w, type, (sb_vec3_t){-.52f, .09f, 1.22f}, (sb_vec3_t){1.60f, -.14f, -3.7f}, .075f, .285f);
        const uint32_t planet = w.bodies[0].id, core = w.bodies[1].id;
        unsigned contacts = 0;
        for (unsigned j = 0; j < 100u && sb_find_body(&w, core) >= 0; ++j) {
            step(&w);
            if (w.impact.atmospheric) {
                ++contacts;
                assert(!w.impact.fragments && !w.impact.vapor);
            }
        }
        assert(contacts >= 8u && w.count == 1u);
        const sb_surface_grid_t *g = sb_surface_get(&w.surfaces, planet);
        assert(g && g->atmospheric);
        unsigned smoke = 0;
        for (unsigned y = 0; y < SB_SURFACE_HEIGHT; ++y)
            for (unsigned x = 0; x < SB_SURFACE_WIDTH; ++x) {
                assert(g->cell[y][x].elev == 0);
                smoke += g->cell[y][x].scorch;
            }
        assert(smoke > 200u);
        for (unsigned j = 0; j < 5600u; ++j)
            sb_step(&w, SB_PLAY_DT, .01f);
        assert(!sb_surface_get(&w.surfaces, planet));
    }
    puts("PASS Jupiter and Saturn receive atmospheric trails without rocky fragments or relief");
}

static void test_sweep(void)
{
    sb_world_t w;
    setup(&w, SB_TYPE_EARTH, (sb_vec3_t){-1.65f, 0, .98f}, (sb_vec3_t){960.0f, 0, 0},
          .00005f, .075f);
    sb_step(&w, SB_PLAY_DT, .01f);
    assert(w.bodies[1].pos.x > w.bodies[0].radius + w.bodies[1].radius);
    const ledger_t before = ledger(&w);
    sb_resolve_collisions(&w);
    assert(w.contact_event_count == 1u && w.impact.depth > .02f && w.impact.contact_age < SB_PLAY_DT);
    check(before, ledger(&w), 5e-6);
    puts("PASS Swept collision detects penetration when both drift endpoints miss");
}

int main(void)
{
    for (unsigned y = 0; y < SB_SURFACE_HEIGHT; ++y)
        for (unsigned x = 0; x < SB_SURFACE_WIDTH; ++x)
            water[y][x] = 255u;
    test_plunge();
    test_graze();
    test_catastrophe();
    test_atmosphere();
    test_sweep();
    return 0;
}
