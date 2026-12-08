#include "sandbox_saver.h"

#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

static const sb_viewport_t panel = {.w = 480, .h = 854};
static sb_saver_t saver;

enum { FIGURE_EIGHT, ASYMMETRIC_TRIANGLE, BINARY_INTRUDER, NESTED_HIERARCHY };

static unsigned advance(sb_saver_t *s, unsigned steps)
{
    sb_world_t *w = &s->world;
    const float softening = s->mode == SB_SAVER_3BODY ? 0.0f : .01f;
    unsigned contacts = 0;
    for (unsigned i = 0; i < steps; ++i) {
        sb_clock_step_once(&s->clock);
        sb_step(w, SB_PLAY_DT, softening);
        contacts += sb_resolve_collisions(w);
        contacts += w->contact_event_count;
        sb_prune_invalid(w);
        sb_resolve_tides(w, SB_PLAY_DT);
        sb_trails_sample(&s->trails, w, SB_PLAY_DT);
    }
    return contacts;
}

static void start_three(unsigned family, uint32_t seed)
{
    const unsigned all = (1u << SB_SAVER_FAMILIES) - 1u;
    saver.rng.state = seed;
    saver.used_families[SB_SAVER_3BODY - SB_SAVER_CHAOS] = all & ~(1u << family);
    sb_saver_start(&saver, SB_SAVER_3BODY);
    assert(saver.family == family);
}

static float distance(sb_vec3_t a, sb_vec3_t b)
{
    const float x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
    return sqrtf(x * x + y * y + z * z);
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
        if (i < 3u) {
            static const float visible[] = {.64f, 1.11f, 1.35f};
            assert(b->spectrum == SB_SPECTRUM_BLUE + i);
            assert(fabsf(sb_body_render_radius(b) - visible[i]) < 1e-6f);
            assert(b->radius < .46f * visible[i]);
        }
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

static void check_framed(const sb_camera_t *camera, const sb_body_t *body)
{
    float x, y, z;
    sb_project(camera, body->pos, panel.w, panel.h, &x, &y, &z);
    assert(z > 0.0f && x > 0.0f && x < panel.w && y > 0.0f && y < panel.h);
}

static void check_camera(sb_saver_t *s, bool stars_only)
{
    const sb_camera_t camera = sb_saver_camera(s, &panel, .02f);
    for (unsigned i = 0; i < s->world.count; ++i) {
        const sb_body_t *b = &s->world.bodies[i];
        if (!b->fragment && (!stars_only || b->type == SB_TYPE_STAR))
            check_framed(&camera, b);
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
                check_camera(&saver, saver.family == FIGURE_EIGHT);
            }
            assert(stars(&saver.world) == 3u && sb_find_body(&saver.world, saver.planet_id) >= 0);
            check_world(&saver.world);
        }
        assert(seen == (1u << SB_SAVER_FAMILIES) - 1u);
    }

    sb_saver_start(&saver, SB_SAVER_3BODY);
    saver.age_us = UINT32_MAX - 800000u;
    saver.world.bodies[0].pos = (sb_vec3_t){-1, 0, 0};
    saver.world.bodies[1].pos = (sb_vec3_t){0};
    saver.world.bodies[2].pos = (sb_vec3_t){5, 0, 0};
    saver.world.bodies[3].pos = (sb_vec3_t){12, 0, 0};
    assert(sb_resolve_collisions(&saver.world) == 0u);
    assert(stars(&saver.world) == 3u);
    saver.world.bodies[0].pos = saver.world.bodies[1].pos;
    assert(sb_resolve_collisions(&saver.world) > 0 && stars(&saver.world) < 3u);
    assert(sb_saver_update(&saver, 20000u).restarted == SB_SAVER_CONTINUE);
    assert(saver.restart_at_us > UINT32_MAX && saver.pending == SB_SAVER_STARS_MERGED);
    assert(sb_saver_update(&saver, 2099000u).restarted == SB_SAVER_CONTINUE);
    assert(sb_saver_update(&saver, 1000u).restarted == SB_SAVER_STARS_MERGED);
    check_clear(&saver);
    check_initial_three(&saver);
    puts("PASS four 3BODY families, zero momentum, camera framing and delayed stellar merger");
}

/* Place a candidate at a specified distance from the other bodies' COM.
 * Velocity components are fractions of the local escape speed. */
static void place_candidate(unsigned slot, float range, float radial, float tangent)
{
    sb_world_t *w = &saver.world;
    sb_vec3_t p = {0}, v = {0};
    float mass = 0.0f;
    for (unsigned j = 0; j < w->count; ++j) {
        if (j == slot)
            continue;
        const sb_body_t *b = &w->bodies[j];
        mass += b->mass;
        p.x += b->mass * b->pos.x;
        p.y += b->mass * b->pos.y;
        p.z += b->mass * b->pos.z;
        v.x += b->mass * b->vel.x;
        v.y += b->mass * b->vel.y;
        v.z += b->mass * b->vel.z;
    }
    const float speed = sqrtf(2.0f * SB_G * mass / range);
    w->bodies[slot].pos = (sb_vec3_t){p.x / mass + range, p.y / mass, p.z / mass};
    w->bodies[slot].vel = (sb_vec3_t){v.x / mass + radial * speed, v.y / mass + tangent * speed, v.z / mass};
}

static void test_three_escape(void)
{
    for (unsigned slot = 2u; slot <= 3u; ++slot) {
        const bool planet = slot == 3u;
        const sb_saver_restart_t reason = planet ? SB_SAVER_PLANET_LOST : SB_SAVER_STAR_ESCAPED;
        const unsigned delay = planet ? 1800000u : 1500000u;
        start_three(NESTED_HIERARCHY, 19u);
        saver.age_us = UINT64_C(4501000000);
        const float bound_ranges[] = {41.0f, 59.0f, 95.0f, 109.0f};
        for (unsigned i = 0; i < sizeof(bound_ranges) / sizeof(bound_ranges[0]); ++i) {
            place_candidate(slot, bound_ranges[i], .2f, .9f);
            assert(sb_saver_update(&saver, 20000u).restarted == SB_SAVER_CONTINUE);
            assert(saver.pending == SB_SAVER_CONTINUE);
        }
        place_candidate(slot, 57.9f, 1.2f, 0.0f);
        sb_saver_update(&saver, 20000u);
        assert(saver.pending == SB_SAVER_CONTINUE);
        place_candidate(slot, 58.1f, -1.2f, 0.0f);
        sb_saver_update(&saver, 20000u);
        assert(saver.pending == SB_SAVER_CONTINUE);
        place_candidate(slot, 58.1f, .2f, 1.0f);
        sb_saver_update(&saver, 20000u);
        assert(saver.pending == reason);
        assert(sb_saver_update(&saver, delay - 1u).restarted == SB_SAVER_CONTINUE);
        assert(sb_saver_update(&saver, 1u).restarted == reason);
        check_clear(&saver);

        start_three(NESTED_HIERARCHY, 19u);
        place_candidate(slot, 110.1f, -.2f, .9f);
        sb_saver_update(&saver, 20000u);
        assert(saver.pending == reason);
        assert(sb_saver_update(&saver, delay).restarted == reason);
        check_clear(&saver);
    }
    puts("PASS bound stars and planets survive beyond radius 58, with energy, outward motion and hard limit checked");
}

static void test_distant_camera(void)
{
    for (unsigned slot = 0u; slot <= 3u; slot += 3u) {
        start_three(FIGURE_EIGHT, 19u);
        sb_camera_t camera = sb_saver_camera(&saver, &panel, .02f);
        for (unsigned frame = 0; frame < 250u; ++frame) {
            const float range = fminf(95.0f, 14.0f + .6f * frame);
            place_candidate(slot, range, .2f, .9f);
            sb_saver_update(&saver, 20000u);
            assert(saver.pending == SB_SAVER_CONTINUE);
            const float previous = saver.distance;
            camera = sb_saver_camera(&saver, &panel, .02f);
            assert(saver.distance <= 68.01f && fabsf(saver.distance - previous) < 4.0f);
        }
        for (unsigned i = 0; i < 3u; ++i) {
            if (i == slot)
                continue;
            const sb_body_t *b = &saver.world.bodies[i];
            check_framed(&camera, b);
            const float pixels = .5f * panel.h * sb_body_render_radius(b) /
                (tanf(.5f * camera.fov) * distance(camera.eye, b->pos));
            assert(pixels > 7.0f);
        }
    }
    puts("PASS smooth bounded zoom keeps the stellar core legible with a distant bound star or planet");
}

static void test_planet_lost(void)
{
    sb_saver_start(&saver, SB_SAVER_3BODY);
    saver.age_us = UINT64_C(4501000000);
    sb_body_t *planet = &saver.world.bodies[3];
    planet->pos = saver.world.bodies[0].pos;
    planet->vel = saver.world.bodies[0].vel;
    assert(sb_resolve_collisions(&saver.world) == 1u);
    assert(stars(&saver.world) == 3u && sb_find_body(&saver.world, saver.planet_id) < 0);
    assert(sb_saver_update(&saver, 20000u).restarted == SB_SAVER_CONTINUE);
    assert(saver.pending == SB_SAVER_PLANET_LOST);
    assert(sb_saver_update(&saver, 1800000u).restarted == SB_SAVER_PLANET_LOST);
    check_clear(&saver);
    check_initial_three(&saver);
    puts("PASS three surviving stars restart after their planet is absorbed");
}

static void test_stable_three(void)
{
    const unsigned families[] = {FIGURE_EIGHT, NESTED_HIERARCHY};
    const char *const names[] = {"figure_eight", "nested_hierarchy"};
    for (unsigned i = 0; i < sizeof(families) / sizeof(families[0]); ++i) {
        for (unsigned seed = 1u; seed <= 4u; ++seed) {
            start_three(families[i], seed * 9871u);
            assert(strcmp(sb_saver_family(&saver), names[i]) == 0);
            sb_world_t *w = &saver.world;
            assert(w->bodies[3].mass == .002f);
            const unsigned round = saver.rounds;
            const uint32_t planet_id = saver.planet_id;
            const float energy = sb_energy(w);
            const sb_vec3_t start[] = {w->bodies[0].pos, w->bodies[1].pos, w->bodies[2].pos};
            if (families[i] == FIGURE_EIGHT) {
                assert(w->bodies[0].mass == w->bodies[1].mass && w->bodies[1].mass == w->bodies[2].mass);
                const float length = distance(start[0], start[2]);
                const float speed = distance(w->bodies[0].vel, w->bodies[2].vel) *
                    sqrtf(length / (SB_G * w->bodies[0].mass)) / 3.0f;
                assert(fabsf(speed - hypotf(.466203685f, .43236573f)) < .00001f);
            } else {
                const float f = w->bodies[1].mass / (w->bodies[0].mass + w->bodies[1].mass);
                const sb_vec3_t inner_com = {
                    start[0].x + f * (start[1].x - start[0].x),
                    start[0].y + f * (start[1].y - start[0].y),
                    start[0].z + f * (start[1].z - start[0].z)
                };
                assert(distance(start[2], inner_com) >= 4.5f * distance(start[0], start[1]));
            }
            for (unsigned frame = 1u; frame <= 30000u; ++frame) {
                assert(advance(&saver, 5u) == 0u);
                assert(sb_saver_update(&saver, 20000u).restarted == SB_SAVER_CONTINUE);
                assert(saver.pending == SB_SAVER_CONTINUE && saver.rounds == round);
                assert(w->count == 4u && stars(w) == 3u && w->bodies[3].id == planet_id);
                if (families[i] == FIGURE_EIGHT && frame == 1133u) {
                    /* The scaled figure-eight period is approximately 22.65 s. */
                    for (unsigned j = 0; j < 3u; ++j)
                        assert(distance(w->bodies[j].pos, start[j]) < .03f);
                }
                if (families[i] == NESTED_HIERARCHY)
                    assert(sb_climate(w->bodies[3].temp_k).habitable);
            }
            assert(saver.age_us == 600000000u && sb_elapsed_us(&saver.clock) >= 600000000u);
            assert(fabsf((sb_energy(w) - energy) / energy) < .002f);
            check_world(w);
        }
        printf("PASS %s survives 600 simulated seconds without contact or restart across four seeds\n", names[i]);
    }
}

static void test_chaotic_three(void)
{
    for (unsigned family = ASYMMETRIC_TRIANGLE; family <= BINARY_INTRUDER; ++family) {
        for (unsigned seed = 1u; seed <= 2u; ++seed) {
            start_three(family, seed * 9871u);
            const unsigned round = saver.rounds;
            sb_saver_restart_t restart = SB_SAVER_CONTINUE;
            for (unsigned frame = 0; frame < 12000u && restart == SB_SAVER_CONTINUE; ++frame) {
                advance(&saver, 5u);
                restart = sb_saver_update(&saver, 20000u).restarted;
            }
            assert(restart == SB_SAVER_STARS_MERGED || restart == SB_SAVER_STAR_ESCAPED ||
                   restart == SB_SAVER_PLANET_LOST);
            assert(saver.rounds == round + 1u);
            check_clear(&saver);
        }
    }
    puts("PASS asymmetric_triangle and binary_intruder both evolve to natural restarts");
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
            check_camera(&saver, true);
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
    test_three_escape();
    test_distant_camera();
    test_planet_lost();
    test_stable_three();
    test_chaotic_three();
    test_long_three();
    test_temperature();
    test_repeated_rounds();
    return 0;
}
