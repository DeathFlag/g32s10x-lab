#include "sandbox_saver.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>

static const sb_viewport_t panel = {.w = 480, .h = 854};
static sb_saver_t saver;

static void advance(sb_saver_t *s, unsigned steps)
{
    sb_world_t *w = &s->world;
    for (unsigned i = 0; i < steps; ++i) {
        sb_clock_step_once(&s->clock);
        sb_step(w, SB_PLAY_DT, .01f);
        sb_resolve_collisions(w);
        sb_resolve_tides(w, SB_PLAY_DT);
        sb_trails_sample(&s->trails, w, SB_PLAY_DT);
    }
}

static unsigned stars(const sb_world_t *w)
{
    unsigned n = 0;
    for (unsigned i = 0; i < w->count; ++i)
        n += w->bodies[i].type == SB_TYPE_STAR;
    return n;
}

static void check_world(const sb_world_t *w)
{
    assert(w->count <= SANDBOX_MAX_BODIES);
    for (unsigned i = 0; i < w->count; ++i) {
        const sb_body_t *b = &w->bodies[i];
        assert(sb_find_body(w, b->id) == (int)i);
        assert(isfinite(b->mass) && b->mass > 0.0f);
        assert(isfinite(b->pos.x) && isfinite(b->pos.y) && isfinite(b->pos.z));
        assert(isfinite(b->vel.x) && isfinite(b->vel.y) && isfinite(b->vel.z));
        assert(isfinite(b->temp_k) && b->temp_k >= SB_SPACE_TEMP_K);
    }
}

static void check_initial_three(const sb_saver_t *s)
{
    const sb_world_t *w = &s->world;
    check_world(w);
    assert(w->count == 4u && stars(w) == 3u);
    assert(w->bodies[3].type == SB_TYPE_EARTH && w->bodies[3].id == s->planet_id);
    float kinetic = 0.0f, px = 0.0f, py = 0.0f, pz = 0.0f;
    for (unsigned i = 0; i < w->count; ++i) {
        const sb_body_t *b = &w->bodies[i];
        if (i < 3u)
            assert(b->spectrum == SB_SPECTRUM_BLUE + i);
        px += b->mass * b->vel.x;
        py += b->mass * b->vel.y;
        pz += b->mass * b->vel.z;
        kinetic += .5f * b->mass * (b->vel.x * b->vel.x + b->vel.y * b->vel.y + b->vel.z * b->vel.z);
    }
    assert(fabsf(px) + fabsf(py) + fabsf(pz) < .00015f);
    const float energy = sb_energy(w);
    const float virial = kinetic / (kinetic - energy);
    assert(energy < 0.0f && virial > .44f && virial < .56f);
}

static void check_clear(const sb_saver_t *s)
{
    assert(sb_elapsed_us(&s->clock) == 0u && s->world.thermal_elapsed == 0.0f);
    assert(s->sparks.live == 0u && s->sparks.wave_size == 0.0f && !s->sparks.nova && !s->sparks.ember_count);
    assert(s->world.impact.kind == SB_IMPACT_NONE && !s->world.shatter_count && s->trails.since_sample == 0.0f);
    assert(s->age_us == 0u && s->restart_at_us == 0u && s->pending == SB_SAVER_CONTINUE);
    for (unsigned i = 0; i < SANDBOX_MAX_BODIES; ++i) {
        assert(!sb_surface_get(&s->world.surfaces, s->world.bodies[i].id));
        assert(s->trails.trail[i].count == 0u && s->trails.trail[i].body_id == 0u);
        assert(s->trails.trail[i].point[3].x == 0.0f);
    }
}

static void test_chaos(void)
{
    saver.rng.state = 5678u;
    unsigned seen = 0;
    for (unsigned i = 0; i < SB_SAVER_FAMILIES; ++i) {
        sb_saver_start(&saver, SB_SAVER_CHAOS);
        seen |= 1u << saver.family;
        assert(saver.world.count >= 6u);
    }
    assert(seen == (1u << SB_SAVER_FAMILIES) - 1u);

    sb_world_t *w = &saver.world;
    while (w->count > 3u)
        assert(sb_world_delete(w, w->bodies[w->count - 1u].id));
    const int index = sb_world_add_typed(w, (sb_vec3_t){95, 0, 0}, (sb_vec3_t){5, 0, 0},
                                       .04f, .20f, SB_TYPE_ROCK);
    assert(index >= 0);
    const uint32_t escaped = w->bodies[index].id;
    sb_saver_update_t result = sb_saver_update(&saver, 4100000u);
    assert(result.recycled == 1u && result.refilled == 0u && sb_find_body(w, escaped) < 0);
    result = sb_saver_update(&saver, 100000u);
    assert(result.refilled >= 2u && result.refilled <= 4u && w->count == 3u + result.refilled);
    assert(!sb_saver_update(&saver, 20000u).refilled);

    while (w->count < SANDBOX_MAX_BODIES)
        assert(sb_world_add(w, (sb_vec3_t){0}, (sb_vec3_t){0}, .001f) >= 0);
    assert(sb_saver_update(&saver, 4200000u).refilled == 0u && w->count == SANDBOX_MAX_BODIES);
    assert(sb_world_delete(w, saver.core_id));
    assert(sb_saver_update(&saver, 1000u).restarted == SB_SAVER_CONTINUE);
    assert(sb_saver_update(&saver, 700000u).restarted == SB_SAVER_CORE_LOST);
    check_clear(&saver);
    for (unsigned i = 0; i < 1500u; ++i) {
        advance(&saver, 5u);
        sb_saver_update(&saver, 20000u);
        assert(w->count <= w->ejecta_limit);
        check_world(w);
    }
    sb_saver_start(&saver, SB_SAVER_CHAOS);
    assert(sb_saver_update(&saver, 239640000u).restarted == SB_SAVER_CONTINUE);
    assert(saver.pending == SB_SAVER_TIMEOUT && sb_saver_opacity(&saver) == 32u);
    assert(sb_saver_update(&saver, 180000u).restarted == SB_SAVER_CONTINUE);
    assert(sb_saver_opacity(&saver) == 16u);
    assert(sb_saver_update(&saver, 180000u).restarted == SB_SAVER_TIMEOUT);
    check_clear(&saver);
    puts("PASS CHAOS shuffle, recycling, refill, core-loss restart, and timed round fade");
}

static void check_camera(sb_saver_t *s)
{
    const sb_camera_t camera = sb_saver_camera(s, &panel, .02f);
    for (unsigned i = 0; i < s->world.count; ++i) {
        const sb_body_t *b = &s->world.bodies[i];
        if (b->fragment)
            continue;
        float x, y, z;
        sb_project(&camera, b->pos, panel.w, panel.h, &x, &y, &z);
        assert(z > 0.0f && x > 0.0f && x < panel.w && y > 0.0f && y < panel.h);
    }
}

static void test_three(void)
{
    for (unsigned seed = 1u; seed <= 8u; ++seed) {
        saver.rng.state = 9871u * seed;
        saver.used_families[1] = 0u;
        unsigned seen = 0;
        for (unsigned round = 0; round < SB_SAVER_FAMILIES; ++round) {
            sb_saver_start(&saver, SB_SAVER_3BODY);
            seen |= 1u << saver.family;
            check_initial_three(&saver);
            for (unsigned i = 0; i < 60u; ++i) {
                advance(&saver, 30u);
                check_camera(&saver);
            }
            assert(stars(&saver.world) == 3u && sb_find_body(&saver.world, saver.planet_id) >= 0);
            check_world(&saver.world);
        }
        assert(seen == (1u << SB_SAVER_FAMILIES) - 1u);
    }

    sb_saver_start(&saver, SB_SAVER_3BODY);
    saver.age_us = UINT32_MAX - 800000u;
    saver.world.bodies[0].pos = saver.world.bodies[1].pos;
    assert(sb_resolve_collisions(&saver.world) > 0 && stars(&saver.world) < 3u);
    assert(sb_saver_update(&saver, 20000u).restarted == SB_SAVER_CONTINUE);
    assert(saver.restart_at_us > UINT32_MAX && saver.pending == SB_SAVER_STARS_MERGED);
    assert(sb_saver_update(&saver, 2099000u).restarted == SB_SAVER_CONTINUE);
    assert(sb_saver_update(&saver, 1000u).restarted == SB_SAVER_STARS_MERGED);
    check_clear(&saver);
    check_initial_three(&saver);

    saver.world.bodies[0].pos = (sb_vec3_t){150, 0, 0};
    saver.world.bodies[0].vel = (sb_vec3_t){-10, 0, 0};
    sb_saver_update(&saver, 20000u);
    assert(!saver.pending);
    saver.world.bodies[0].vel = (sb_vec3_t){10, 0, 0};
    sb_saver_update(&saver, 20000u);
    assert(saver.pending == SB_SAVER_STAR_ESCAPED);
    assert(sb_saver_update(&saver, 1499000u).restarted == SB_SAVER_CONTINUE);
    assert(sb_saver_update(&saver, 1000u).restarted == SB_SAVER_STAR_ESCAPED);
    check_clear(&saver);
    check_initial_three(&saver);
    puts("PASS four calibrated three-body families, zero momentum, camera framing and delayed terminal restarts");
}

static void test_planet_lost(void)
{
    sb_saver_start(&saver, SB_SAVER_3BODY);
    saver.age_us = UINT64_C(4501000000);
    const int at = sb_find_body(&saver.world, saver.planet_id);
    assert(at >= 0);
    sb_body_t *planet = &saver.world.bodies[at];
    planet->pos = (sb_vec3_t){100, 0, 0};
    planet->vel = (sb_vec3_t){-9.0f, 0, 0};
    assert(sb_saver_update(&saver, 17000u).restarted == SB_SAVER_CONTINUE && !saver.pending);
    planet->vel.x = 9.0f;
    assert(sb_saver_update(&saver, 17000u).restarted == SB_SAVER_CONTINUE);
    assert(saver.pending == SB_SAVER_PLANET_LOST);
    assert(sb_saver_update(&saver, 1799999u).restarted == SB_SAVER_CONTINUE);
    assert(sb_saver_update(&saver, 1u).restarted == SB_SAVER_PLANET_LOST);
    check_clear(&saver);

    planet = &saver.world.bodies[sb_find_body(&saver.world, saver.planet_id)];
    planet->pos = saver.world.bodies[0].pos;
    planet->vel = saver.world.bodies[0].vel;
    assert(sb_resolve_collisions(&saver.world) == 1u);
    assert(stars(&saver.world) == 3u && sb_find_body(&saver.world, saver.planet_id) < 0);
    assert(sb_saver_update(&saver, 20000u).restarted == SB_SAVER_CONTINUE);
    assert(saver.pending == SB_SAVER_PLANET_LOST);
    assert(sb_saver_update(&saver, 1800000u).restarted == SB_SAVER_PLANET_LOST);
    check_clear(&saver);
    check_initial_three(&saver);
    puts("PASS three surviving stars restart after their planet is absorbed or escapes outward");
}

static void build_stable_hierarchy(sb_saver_t *s)
{
    sb_world_clear(&s->world);
    const float masses[] = {24.0f, .75f, .32f, .01f};
    const float ranges[] = {0.0f, 2.0f, 7.5f, 18.6f};
    assert(sb_world_add_typed(&s->world, (sb_vec3_t){0}, (sb_vec3_t){0},
                             masses[0], .46f, SB_TYPE_STAR) == 0);
    float total = masses[0];
    for (unsigned i = 1u; i < 4u; ++i) {
        total += masses[i];
        const float shift = masses[i] / total;
        const float speed = sqrtf(SB_G * total / ranges[i]);
        for (unsigned j = 0u; j < i; ++j) {
            s->world.bodies[j].pos.x -= shift * ranges[i];
            s->world.bodies[j].vel.y -= shift * speed;
        }
        const int added = sb_world_add_typed(&s->world, (sb_vec3_t){(1.0f - shift) * ranges[i], 0, 0},
            (sb_vec3_t){0, (1.0f - shift) * speed, 0}, masses[i], .10f, i == 3u ? SB_TYPE_EARTH : SB_TYPE_STAR);
        assert(added == (int)i);
    }
    s->planet_id = s->world.bodies[3].id;
}

static void test_long_three(void)
{
    sb_saver_start(&saver, SB_SAVER_3BODY);
    build_stable_hierarchy(&saver);
    const unsigned round = saver.rounds;
    for (unsigned i = 0; i < 45100u; ++i) {
        advance(&saver, 25u);
        const sb_saver_update_t tick = sb_saver_update(&saver, 100000u);
        assert(tick.restarted == SB_SAVER_CONTINUE && !saver.pending && saver.rounds == round);
        if (i % 100u == 0u)
            check_camera(&saver);
    }
    assert(saver.age_us == UINT64_C(4510000000) && sb_elapsed_us(&saver.clock) > UINT32_MAX);
    assert(saver.world.count == 4u && stars(&saver.world) == 3u && sb_saver_opacity(&saver) == 32u);
    check_world(&saver.world);

    /* Compare the reduced camera against a double precision reference after
     * hours of elapsed time, including the next display frame's motion. */
    saver.age_us = UINT64_C(43200735113);
    for (unsigned i = 0; i < 2u; ++i) {
        const sb_camera_t got = sb_saver_camera(&saver, &panel, .021f);
        const double time = (double)saver.age_us / 1e6;
        const double turns = 6.283185307179586;
        const float yaw = saver.initial_yaw + (float)fmod(.050 * time, turns);
        const float pitch = .16f + .14f * (float)sin(.22 * time);
        const sb_camera_t ref = sb_camera_orbit(got.target, yaw, pitch, saver.distance, &panel);
        const float tolerance = .00006f * saver.distance;
        assert(fabsf(got.eye.x - ref.eye.x) < tolerance);
        assert(fabsf(got.eye.y - ref.eye.y) < tolerance);
        assert(fabsf(got.eye.z - ref.eye.z) < tolerance);
        saver.age_us += 21000u;
    }
    puts("PASS bound 3BODY evolves for 75m10s across the 32-bit boundary with a stable 12-hour camera");
}

static void test_temperature(void)
{
    sb_saver_start(&saver, SB_SAVER_3BODY);
    sb_world_t *w = &saver.world;
    sb_body_t *p = &w->bodies[3];
    w->bodies[0].pos = (sb_vec3_t){0};
    w->bodies[1].pos = (sb_vec3_t){-100, 0, 0};
    w->bodies[2].pos = (sb_vec3_t){0, -100, 0};
    float inner, outer;
    assert(sb_habitable_zone(&w->bodies[0], &inner, &outer));
    const float dist[] = {30.0f, .5f * (inner + outer), .82f};
    for (unsigned i = 0; i < 3u; ++i) {
        p->pos = (sb_vec3_t){dist[i], 0, 0};
        for (unsigned j = 0; j < 3000u; ++j)
            sb_thermal_step(w, .04f);
        const sb_climate_t climate = sb_climate(p->temp_k);
        assert(fabsf(p->temp_k - sb_equilibrium_k(w, 3u)) < .25f);
        assert(i == 0u ? climate.freeze > 0.0f : (i == 1u ? climate.habitable : climate.lava > 0.0f));
    }
    puts("PASS three-body planet freezes, thaws and develops lava under combined stellar irradiation");
}

static void test_repeated_rounds(void)
{
    sb_saver_start(&saver, SB_SAVER_3BODY);
    const unsigned first = saver.rounds;
    static sb_surface_grid_t grid;
    for (unsigned i = 0; i < 120u; ++i) {
        advance(&saver, 320u);
        check_world(&saver.world);
        sb_surface_attach(&saver.world.surfaces, &grid, 1u, NULL);
        assert(sb_surface_claim(&saver.world.surfaces, saver.planet_id, 0, 1));
        saver.trails.trail[0].point[3].x = 25.0f;
        saver.sparks.live = 1u;
        saver.sparks.wave_size = 1.0f;
        assert(!sb_saver_update(&saver, 225000000u).restarted);
        assert(saver.pending != SB_SAVER_TIMEOUT);
        sb_world_delete(&saver.world, saver.planet_id);
        assert(!sb_saver_update(&saver, 1000u).restarted);
        const sb_saver_restart_t restart = sb_saver_update(&saver, 2100000u).restarted;
        assert(restart == SB_SAVER_PLANET_LOST || restart == SB_SAVER_STARS_MERGED ||
               restart == SB_SAVER_STAR_ESCAPED);
        check_clear(&saver);
    }
    assert(saver.rounds == first + 120u);
    puts("PASS 120 rounds across 7.5 hours of scene scheduling with finite states and clean restarts");
}

int main(void)
{
    test_chaos();
    test_three();
    test_planet_lost();
    test_long_three();
    test_temperature();
    test_repeated_rounds();
    return 0;
}
