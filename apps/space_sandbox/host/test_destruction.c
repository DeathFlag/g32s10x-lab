#include "sandbox_sim.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>

typedef struct {
    double mass, momentum[3], moment[3];
} totals_t;

static totals_t totals(const sb_world_t *w)
{
    totals_t t = {0};
    for (unsigned i = 0; i < w->count; ++i) {
        const sb_body_t *b = &w->bodies[i];
        const double m = b->mass;
        t.mass += m;
        t.momentum[0] += m * b->vel.x;
        t.momentum[1] += m * b->vel.y;
        t.momentum[2] += m * b->vel.z;
        t.moment[0] += m * b->pos.x;
        t.moment[1] += m * b->pos.y;
        t.moment[2] += m * b->pos.z;
    }
    return t;
}

static void check_totals(const sb_world_t *w, totals_t before)
{
    const totals_t after = totals(w);
    assert(fabs(after.mass - before.mass) < 3e-6);
    for (unsigned i = 0; i < 3u; ++i) {
        assert(fabs(after.momentum[i] - before.momentum[i]) < 3e-6);
        assert(fabs(after.moment[i] - before.moment[i]) < 2e-5);
    }
}

static sb_impact_event_t finish_shatter(sb_world_t *w, uint32_t parent)
{
    const int at = sb_find_body(w, parent);
    assert(at >= 0);
    const float duration = w->bodies[at].shatter.duration;
    assert(duration >= .32f && duration <= .45f);
    const unsigned steps = (unsigned)lroundf(duration / SB_PLAY_DT);
    for (unsigned i = 1; i < steps; ++i) {
        sb_step(w, SB_PLAY_DT, .01f);
        assert(w->shatter_count == 0u && sb_find_body(w, parent) >= 0);
    }
    totals_t before = totals(w);
    for (unsigned i = 0; i < 3; ++i)
        before.moment[i] += SB_PLAY_DT * before.momentum[i];
    sb_step(w, SB_PLAY_DT, .01f);
    assert(w->shatter_count == 1u && sb_find_body(w, parent) < 0);
    check_totals(w, before);
    return w->shatter_bursts[0];
}

static void test_pool(void)
{
    sb_world_t w;
    sb_world_clear(&w);
    assert(sb_world_add_typed(&w, (sb_vec3_t){0}, (sb_vec3_t){0}, 1.0f, 1.0f, SB_TYPE_EARTH) == 0);
    const uint32_t former = w.bodies[0].id;
    for (unsigned i = 1; i < SANDBOX_MAX_BODIES; ++i) {
        const int j = sb_world_add(&w, (sb_vec3_t){20.0f + 2.0f * i, 0, 0},
                                  (sb_vec3_t){0, .1f, 0}, .001f + .0002f * i);
        assert(j >= 0);
        w.bodies[j].fragment = 1;
    }
    const totals_t before = totals(&w);
    assert(sb_explode_body(&w, former) && w.count == SANDBOX_MAX_BODIES);
    check_totals(&w, before);
    assert(finish_shatter(&w, former).fragments == 14u && w.count == SANDBOX_MAX_BODIES);
    puts("PASS full pool coalesces its lightest debris and conserves mass and momentum");
}

static void test_tides(void)
{
    sb_world_t w;
    sb_world_clear(&w);
    assert(sb_world_add(&w, (sb_vec3_t){0}, (sb_vec3_t){0}, 4.8f) == 0);
    assert(sb_world_add(&w, (sb_vec3_t){2.3f, 0, 0}, (sb_vec3_t){0, 1.44f, 0}, .012f) == 1);
    w.bodies[0].type = SB_TYPE_RINGED;
    w.bodies[0].radius = 1.0f;
    w.bodies[1].type = SB_TYPE_ROCK;
    w.bodies[1].radius = .32f;
    const uint32_t former = w.bodies[1].id, host = w.bodies[0].id;
    const float limit = sb_roche_limit(&w.bodies[1], &w.bodies[0]);
    assert(limit > 2.8f && limit < 3.2f);
    for (unsigned i = 0; i < 30u; ++i)
        assert(sb_resolve_tides(&w, .004f) == 0);
    assert(w.bodies[1].tide_primary == host && w.bodies[1].tide_time > .11f);
    w.bodies[1].pos.x = limit + .2f;
    assert(sb_resolve_tides(&w, .004f) == 0 && w.bodies[1].tide_time == 0.0f);
    w.bodies[1].pos.x = 2.3f;
    const totals_t before = totals(&w);
    for (unsigned i = 0; i < 54u; ++i)
        assert(sb_resolve_tides(&w, .004f) == 0);
    for (unsigned i = 0; i < 3u && w.bodies[1].shatter.duration == 0.0f; ++i)
        sb_resolve_tides(&w, .004f);
    assert(w.count == 2u && w.bodies[1].shatter.primary_id == host);
    check_totals(&w, before);
    const sb_impact_event_t burst = finish_shatter(&w, former);
    assert(w.count == 9u && sb_find_body(&w, former) < 0);
    assert(burst.kind == SB_IMPACT_TIDE && burst.primary_id == host);
    assert(sb_resolve_collisions(&w) == 0u);
    puts("PASS continuous Roche-limit dwell, exit reset, and conserved tidal breakup");
}

static void test_gas_tides(sb_body_type_t type, sb_body_type_t host_type)
{
    sb_world_t w;
    sb_world_clear(&w);
    sb_surface_grid_t grid;
    sb_surface_attach(&w.surfaces, &grid, 1u, NULL);
    const float initial_mass = type == SB_TYPE_RINGED ? .35f : .48f;
    const float initial_radius = type == SB_TYPE_RINGED ? 1.0f : .86f;
    assert(sb_world_add_typed(&w, (sb_vec3_t){0}, (sb_vec3_t){0}, 24.0f,
                              host_type == SB_TYPE_STAR ? 1.46f : .68f, host_type) == 0);
    assert(sb_world_add_typed(&w, (sb_vec3_t){0}, (sb_vec3_t){0},
                              initial_mass, initial_radius, type) == 1);
    sb_body_t *primary = &w.bodies[0], *planet = &w.bodies[1];
    const uint32_t id = planet->id;
    assert(sb_surface_claim(&w.surfaces, id, 1, 0));
    const float roche = sb_roche_limit(planet, primary);
    planet->previous_pos.x = planet->pos.x = .59f * roche;
    assert(sb_set_circular_orbit(&w, id));
    const totals_t before = totals(&w);
    unsigned steps = 0;
    for (; steps < 1000u && planet->type == type; ++steps) {
        sb_step(&w, SB_PLAY_DT, .01f);
        assert(sb_resolve_collisions(&w) == 0u);
        const float mass = planet->mass, radius = planet->radius;
        assert(sb_resolve_tides(&w, SB_PLAY_DT) == 0u);
        assert(w.count == 2u && planet->id == id && !planet->fragment);
        assert(isfinite(primary->mass) && isfinite(primary->vel.y) && isfinite(planet->radius));
        assert(planet->mass < mass && mass - planet->mass < .002f * initial_mass);
        assert(planet->radius < radius && radius - planet->radius < .004f * initial_radius);
        if (planet->type == type)
            assert(w.gas_tide_active == 1u && planet->tide_primary == primary->id);
        if (steps == 90u) {
            const sb_vec3_t inside = planet->pos;
            const float paused_mass = planet->mass, paused_radius = planet->radius;
            const float ring_loss = planet->gas_tide.ring_loss;
            assert(type != SB_TYPE_RINGED || (ring_loss > 0.0f && ring_loss < 1.0f));
            planet->pos.x = primary->pos.x + roche * 1.30f;
            for (unsigned i = 0; i < 90u; ++i) {
                sb_resolve_tides(&w, SB_PLAY_DT);
                assert(!w.gas_tide_active && !planet->tide_primary && planet->gas_tide.flow == 0.0f);
                assert(planet->mass == paused_mass && planet->radius == paused_radius);
                assert(planet->gas_tide.ring_loss == ring_loss);
            }
            planet->pos = inside;
        }
    }
    assert(steps * SB_PLAY_DT >= 2.0f && steps * SB_PLAY_DT <= 4.0f);
    assert(sb_body_is_chthonian(planet) && !sb_body_is_shard(planet) && planet->heat >= .9f);
    assert(planet->temp_k >= 2500.0f && planet->radius < .36f * initial_radius);
    assert(fabsf(planet->mass / initial_mass - .10f) < .0001f);
    assert(!sb_surface_get(&w.surfaces, id) && !w.gas_tide_active);
    assert(type != SB_TYPE_RINGED || planet->gas_tide.ring_loss == 1.0f);
    const totals_t after = totals(&w);
    assert(fabs(after.mass - before.mass) < 3e-6);
    for (unsigned i = 0; i < 3; ++i)
        assert(fabs(after.momentum[i] - before.momentum[i]) < 5e-5);

    for (unsigned i = 0; i < 100u; ++i) {
        sb_step(&w, SB_PLAY_DT, .01f);
        sb_resolve_tides(&w, SB_PLAY_DT);
    }
    assert(w.count == 2u && planet->temp_k > 2200.0f && !planet->shatter.duration);
    const float touch = primary->radius + planet->radius;
    const float solid_limit = sb_roche_limit(planet, primary);
    assert(solid_limit > touch);
    planet->pos = primary->pos;
    planet->pos.x += .5f * (touch + solid_limit);
    for (unsigned i = 0; i < 60u; ++i)
        sb_resolve_tides(&w, SB_PLAY_DT);
    assert(planet->shatter.duration > 0.0f && planet->shatter.primary_id == primary->id);
}

static void test_editor(void)
{
    sb_world_t w;
    sb_world_clear(&w);
    assert(sb_world_launch(&w, SB_AMMO_STAR, (sb_vec3_t){0}, (sb_vec3_t){.02f, 0, 0}) == 0);
    assert(sb_world_launch(&w, SB_AMMO_EARTH, (sb_vec3_t){3, 0, 0}, (sb_vec3_t){-.3f, .9f, 0}) == 1);
    const uint32_t star = w.bodies[0].id, planet = w.bodies[1].id;
    const totals_t before = totals(&w);
    assert(sb_set_circular_orbit(&w, planet) == 1);
    check_totals(&w, before);
    const float rx = w.bodies[1].vel.x - w.bodies[0].vel.x;
    const float ry = w.bodies[1].vel.y - w.bodies[0].vel.y;
    assert(fabsf(rx) < 1e-6f && fabsf(ry - sqrtf(25.0f / 3.0f)) < 2e-6f);
    assert(sb_set_circular_orbit(&w, star) == 0);

    const float incoming = w.bodies[1].vel.x;
    assert(sb_explode_body(&w, star) == 1);
    assert(w.impact.kind == SB_IMPACT_SUPERNOVA && w.impact.fragments == 12u);
    assert(w.bodies[0].type == SB_TYPE_BLACKHOLE && w.bodies[0].id == star);
    assert(w.bodies[1].vel.x > incoming + .2f);
    assert(sb_explode_body(&w, star) == 0);
    check_totals(&w, before);
    assert(sb_world_delete(&w, star) == 1 && sb_find_body(&w, star) < 0);
    assert(sb_find_body(&w, planet) == 0);

    sb_world_clear(&w);
    assert(sb_world_launch(&w, SB_AMMO_MOON, (sb_vec3_t){0}, (sb_vec3_t){.5f, 0, 0}) == 0);
    const uint32_t moon = w.bodies[0].id;
    const totals_t moon_before = totals(&w);
    assert(sb_explode_body(&w, moon) && sb_find_body(&w, moon) == 0);
    assert(!sb_explode_body(&w, moon) && w.impact.kind == SB_IMPACT_DISRUPT && w.impact.shatter_pending);
    check_totals(&w, moon_before);
    const sb_impact_event_t burst = finish_shatter(&w, moon);
    assert(w.count == 14u);
    unsigned core = 0, shell = 0;
    for (unsigned i = 0; i < w.count; ++i) {
        const sb_body_t *part = &w.bodies[i];
        const float x = part->pos.x - burst.origin.x, y = part->pos.y - burst.origin.y;
        const float z = part->pos.z - burst.origin.z;
        const float distance = sqrtf(x*x + y*y + z*z) / burst.radius;
        assert(part->fragment == SB_FRAGMENT_SHATTER && part->shatter_family == moon);
        assert(distance < 1.12f);
        core += distance < .63f;
        shell += distance > .69f;
    }
    assert(core >= 2u && shell >= 8u && sb_resolve_collisions(&w) == 0u);

    sb_world_clear(&w);
    assert(sb_world_launch(&w, SB_AMMO_MOON, (sb_vec3_t){0}, (sb_vec3_t){.5f, 0, 0}) == 0);
    w.ejecta_limit = 1u;
    const uint32_t crowded = w.bodies[0].id;
    assert(sb_explode_body(&w, crowded));
    assert(finish_shatter(&w, crowded).fragments == 1u);
    assert(w.count == 1u && w.bodies[0].fragment == SB_FRAGMENT_SHATTER);
    puts("PASS circularization, recoil-balanced supernova, planetary explosion, and stable deletion IDs");
}

int main(void)
{
    test_pool();
    test_tides();
    test_gas_tides(SB_TYPE_GAS_GIANT, SB_TYPE_STAR);
    test_gas_tides(SB_TYPE_RINGED, SB_TYPE_STAR);
    test_gas_tides(SB_TYPE_GAS_GIANT, SB_TYPE_BLACKHOLE);
    puts("PASS Jupiter and Saturn strip over several seconds, stop on exit, and leave molten cores");
    test_editor();
    return 0;
}
