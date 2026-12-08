/* Regression for the visual spark field.
 *
 * Sparks exist to make a collision look like it released energy. They are not
 * bodies and are not part of the N-body solve, so the properties worth pinning
 * are different from the physics tests:
 *
 *   - a burst is deterministic for a given seed (so a captured frame can be
 *     reproduced)
 *   - every live spark has finite state at every step (a NaN here paints a
 *     random pixel somewhere, which is nearly impossible to diagnose later)
 *   - sparks expire, and the pool stops reporting them
 *   - rendering writes only inside the viewport, and only adds light
 */
#include "sandbox_sparks.h"
#include "sandbox_sim.h"
#include "sandbox_view.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define W 160u
#define H 240u

static uint16_t pixels[W * H];

static int finite_vec(sb_vec3_t v)
{
    return isfinite(v.x) && isfinite(v.y) && isfinite(v.z);
}

static void test_burst_is_deterministic(void)
{
    /* Two bursts from the same seed must be identical. A captured frame is only
     * reproducible if this holds, and a scene that cannot be reproduced cannot
     * be compared between builds. */
    sb_sparks_t a, b;
    sb_sparks_clear(&a);
    sb_sparks_clear(&b);

    sb_rng_t ra = {12345u}, rb = {12345u};
    const sb_vec3_t origin = {0.2f, -0.1f, 0.0f};
    const sb_vec3_t bias = {1.0f, 0.0f, 0.0f};

    sb_sparks_burst(&a, &ra, origin, bias, 0.8f, 0.3f, 120u);
    sb_sparks_burst(&b, &rb, origin, bias, 0.8f, 0.3f, 120u);

    assert(a.live == b.live);
    assert(a.live >= 120u);

    for (unsigned i = 0; i < SANDBOX_MAX_SPARKS; ++i) {
        if (a.spark[i].life != b.spark[i].life ||
            a.spark[i].pos.x != b.spark[i].pos.x ||
            a.spark[i].pos.y != b.spark[i].pos.y ||
            a.spark[i].pos.z != b.spark[i].pos.z ||
            a.spark[i].vel.x != b.spark[i].vel.x) {
            fprintf(stderr,
                    "  slot %u: a life=%g pos=(%g,%g,%g) vel.x=%g\n"
                    "           b life=%g pos=(%g,%g,%g) vel.x=%g\n", i,
                    a.spark[i].life, a.spark[i].pos.x, a.spark[i].pos.y,
                    a.spark[i].pos.z, a.spark[i].vel.x, b.spark[i].life,
                    b.spark[i].pos.x, b.spark[i].pos.y, b.spark[i].pos.z,
                    b.spark[i].vel.x);
            assert(0 && "burst is not reproducible from a seed");
        }
    }
}

static void test_burst_respects_capacity(void)
{
    /* Asking for more than the pool holds must fill it and stop, not wrap. */
    sb_sparks_t s;
    sb_sparks_clear(&s);
    sb_rng_t rng = {7u};

    sb_sparks_burst(&s, &rng, (sb_vec3_t){0, 0, 0}, (sb_vec3_t){0, 0, 0}, 0.8f,
                    0.3f, SANDBOX_MAX_SPARKS * 2u);

    unsigned live = 0;
    for (unsigned i = 0; i < SANDBOX_MAX_SPARKS; ++i)
        if (s.spark[i].life > 0.0f)
            ++live;
    assert(live == SANDBOX_MAX_SPARKS);
    assert(s.live == SANDBOX_MAX_SPARKS);
}

static void test_sparks_stay_finite_and_expire(void)
{
    /* Every spark's state has to stay finite for its whole life. A single NaN
     * reaches the projection and paints one arbitrary pixel; on the panel that
     * reads as a stuck bright dot, and finding it later is a long day. */
    sb_sparks_t s;
    sb_sparks_clear(&s);
    sb_rng_t rng = {99u};

    sb_world_t w;
    sb_world_clear(&w);
    const int star = sb_world_add(&w, (sb_vec3_t){0, 0, 0}, (sb_vec3_t){0, 0, 0},
                                  1.0f);
    assert(star >= 0);

    sb_sparks_burst(&s, &rng, (sb_vec3_t){1.0f, 0.0f, 0.0f},
                    (sb_vec3_t){0.3f, 0.9f, 0.0f}, 1.2f, 0.35f, 150u);

    const float dt = 0.004f;
    unsigned ever_finite = 0;
    for (unsigned step = 0; step < 1200u; ++step) {
        sb_sparks_step(&s, &w, star, dt);
        for (unsigned i = 0; i < SANDBOX_MAX_SPARKS; ++i) {
            const sb_spark_t *sp = &s.spark[i];
            if (!(sp->life > 0.0f))
                continue;
            ++ever_finite;
            if (!finite_vec(sp->pos) || !finite_vec(sp->vel) ||
                !isfinite(sp->life) || !isfinite(sp->size)) {
                printf("  spark %u went non-finite at step %u\n", i, step);
                assert(0 && "spark state is not finite");
            }
            /* Bound the position: a spark that leaves the scene entirely is a
             * lost particle, and 40 time units is far outside any orbit the
             * attractor could hold. */
            const float r = sqrtf(sp->pos.x * sp->pos.x +
                                  sp->pos.y * sp->pos.y +
                                  sp->pos.z * sp->pos.z);
            if (r > 40.0f) {
                printf("  spark %u escaped to r=%.2f\n", i, r);
                assert(0 && "spark escaped the scene");
            }
        }
    }

    assert(ever_finite > 0u);
    /* After 4.8 simulated seconds, with lifetimes of at most 2.1, the pool must
     * be empty. A leak here means sparks never die and the pool fills up with
     * ghosts. */
    assert(s.live == 0u);
}

static void test_burst_spawns_at_the_impact(void)
{
    /* The burst has to originate where the collision was, not at the origin, or
     * the light appears somewhere the player is not looking.
     *
     * The sparks are spread over a shell around the impact point -- an impact
     * ejects from a region of the surface, not from one mathematical point -- so
     * the check is that every spark starts within the shell radius of the point
     * and that they are not all on top of each other. */
    sb_sparks_t s;
    sb_sparks_clear(&s);
    sb_rng_t rng = {3u};

    const sb_vec3_t at = {2.0f, -1.0f, 0.5f};
    const float shell = 0.15f;
    sb_sparks_burst(&s, &rng, at, (sb_vec3_t){0, 0, 0}, 0.5f, shell, 64u);

    unsigned near_impact = 0;
    unsigned distinct = 0;
    float seen_x[64];
    float seen_y[64];

    for (unsigned i = 0; i < SANDBOX_MAX_SPARKS; ++i) {
        const sb_spark_t *sp = &s.spark[i];
        if (!(sp->life > 0.0f))
            continue;
        const float d = sqrtf((sp->pos.x - at.x) * (sp->pos.x - at.x) +
                              (sp->pos.y - at.y) * (sp->pos.y - at.y) +
                              (sp->pos.z - at.z) * (sp->pos.z - at.z));
        /* Within the shell, plus a hair for float rounding. */
        if (d <= shell * 1.01f)
            ++near_impact;

        /* Count positions that are not a duplicate of an earlier one. */
        unsigned k = 0;
        for (; k < distinct; ++k)
            if (fabsf(seen_x[k] - sp->pos.x) < 1e-6f &&
                fabsf(seen_y[k] - sp->pos.y) < 1e-6f)
                break;
        if (k == distinct && distinct < 64u) {
            seen_x[distinct] = sp->pos.x;
            seen_y[distinct] = sp->pos.y;
            ++distinct;
        }
    }
    assert(near_impact == 64u);
    /* Spread over a shell, not piled on a point: a point source renders as a
     * single bright dot that expands into a ring, which is what the first
     * on-board capture showed. */
    assert(distinct > 50u);
}

static void test_render_only_draws_inside_the_viewport(void)
{
    /* Same contract as the body renderer: nothing below the viewport. The
     * viewport here is a sub-rectangle of a larger buffer, which is how the board
     * draws when the drawer is open. */
    sb_sparks_t s;
    sb_sparks_clear(&s);
    sb_rng_t rng = {11u};
    sb_sparks_burst(&s, &rng, (sb_vec3_t){0, 0, 0}, (sb_vec3_t){0, 0, 0}, 0.9f,
                    0.4f, 180u);

    const sb_viewport_t vp = {.x = 0, .y = 0, .w = W, .h = H};
    const sb_camera_t cam = sb_camera_orbit((sb_vec3_t){0, 0, 0}, 0.0f, 0.2f,
                                            4.0f, &vp);
    sb_view_t v;
    sb_view_build(&cam, &v);

    /* Sentinel everywhere, then render into a sub-rectangle. */
    for (unsigned i = 0; i < W * H; ++i)
        pixels[i] = 0xDEADu;

    const sb_viewport_t inner = {.x = 20, .y = 30, .w = W - 40, .h = H - 60};
    sb_sparks_render(&s, &v, pixels, W, &inner);

    /* Outside the inner rectangle nothing changed. */
    for (unsigned y = 0; y < H; ++y) {
        for (unsigned x = 0; x < W; ++x) {
            const int inside = (x >= (unsigned)inner.x &&
                                x < (unsigned)(inner.x + (int)inner.w) &&
                                y >= (unsigned)inner.y &&
                                y < (unsigned)(inner.y + (int)inner.h));
            if (!inside) {
                if (pixels[y * W + x] != 0xDEADu) {
                    printf("  spark wrote outside the viewport at (%u,%u)\n", x,
                           y);
                    assert(0 && "spark wrote outside the viewport");
                }
            }
        }
    }

    /* And it drew something: a renderer that clipped everything would pass the
     * check above for the wrong reason. */
    unsigned touched = 0;
    for (unsigned i = 0; i < W * H; ++i)
        if (pixels[i] != 0xDEADu)
            ++touched;
    assert(touched > 0u);
}

static void test_render_adds_light(void)
{
    /* Additive, not replacing: a spark has to brighten what is under it. A dark
     * sky stays dark-ish, but a spark over a lit body must not dim it -- which is
     * what a straight overwrite would do wherever the spark is dimmer. */
    sb_sparks_t s;
    sb_sparks_clear(&s);
    sb_rng_t rng = {21u};
    sb_sparks_burst(&s, &rng, (sb_vec3_t){0, 0, 0}, (sb_vec3_t){0, 0, 0}, 0.6f,
                    0.2f, 40u);

    const sb_viewport_t vp = {.x = 0, .y = 0, .w = W, .h = H};
    const sb_camera_t cam = sb_camera_orbit((sb_vec3_t){0, 0, 0}, 0.0f, 0.2f,
                                            4.0f, &vp);
    sb_view_t v;
    sb_view_build(&cam, &v);

    /* A mid-grey field, so both brightening and dimming would be visible. */
    const uint16_t base = (uint16_t)((12u << 11) | (30u << 5) | 12u);
    for (unsigned i = 0; i < W * H; ++i)
        pixels[i] = base;

    sb_sparks_render(&s, &v, pixels, W, &vp);

    unsigned brighter = 0, darker = 0;
    for (unsigned i = 0; i < W * H; ++i) {
        if (pixels[i] == base)
            continue;
        const unsigned r0 = (base >> 11) & 0x1Fu;
        const unsigned g0 = (base >> 5) & 0x3Fu;
        const unsigned b0 = base & 0x1Fu;
        const unsigned r1 = (pixels[i] >> 11) & 0x1Fu;
        const unsigned g1 = (pixels[i] >> 5) & 0x3Fu;
        const unsigned b1 = pixels[i] & 0x1Fu;
        if (r1 < r0 || g1 < g0 || b1 < b0)
            ++darker;
        else if (r1 > r0 || g1 > g0 || b1 > b0)
            ++brighter;
    }
    assert(brighter > 0u);
    assert(darker == 0u);
}

static void test_render_rejects_nothing_to_draw(void)
{
    /* An empty pool must be a cheap no-op, not a clear of the frame: the sparks
     * are drawn over a scene the caller has already rendered. */
    sb_sparks_t s;
    sb_sparks_clear(&s);

    const sb_viewport_t vp = {.x = 0, .y = 0, .w = W, .h = H};
    const sb_camera_t cam = sb_camera_orbit((sb_vec3_t){0, 0, 0}, 0.0f, 0.2f,
                                            4.0f, &vp);
    sb_view_t v;
    sb_view_build(&cam, &v);

    for (unsigned i = 0; i < W * H; ++i)
        pixels[i] = 0x1234u;

    sb_sparks_render(&s, &v, pixels, W, &vp);

    for (unsigned i = 0; i < W * H; ++i)
        assert(pixels[i] == 0x1234u);
}

static void test_atmospheric_plume(void)
{
    sb_sparks_t still, moving;
    sb_sparks_clear(&still);
    sb_sparks_clear(&moving);
    sb_rng_t a = {123u}, b = {123u};
    sb_impact_event_t event = {.kind = SB_IMPACT_ACCRETE, .atmospheric = 1u,
        .origin = {0, 0, 1}, .normal = {0, 0, 1}, .ejecta = {.6f, 0, .8f}, .survivor_id = 1u,
        .radius = 1.0f, .heat = .8f, .survivor_mass = 5.0f};
    sb_sparks_impact(&still, &a, &event);
    event.velocity = (sb_vec3_t){2.0f, -1.0f, .5f};
    sb_sparks_impact(&moving, &b, &event);
    assert(still.live == moving.live && moving.live > 50u && moving.wave_size == 0.0f);
    for (unsigned i = 0; i < moving.live; ++i) {
        const sb_spark_t *sp = &moving.spark[i], *reference = &still.spark[i];
        assert(sp->anchor_id == 1u && sp->life > 0.0f && sp->life < 1.3f && sp->pos.z > 1.0f);
        assert(fabsf(sp->vel.x - reference->vel.x - 2.0f) < 1e-6f);
        assert(fabsf(sp->vel.y - reference->vel.y + 1.0f) < 1e-6f);
        assert(fabsf(sp->vel.z - reference->vel.z - .5f) < 1e-6f);
    }
    puts("PASS atmospheric plume uses short-lived visual sparks anchored to the moving giant");
}

static void test_ember_cloud(void)
{
    sb_sparks_t s;
    sb_sparks_clear(&s);
    sb_rng_t rng = {51u};
    sb_impact_event_t event = {.kind = SB_IMPACT_DISRUPT, .radius = 1.0f,
        .velocity = {.25f, 0, 0}, .heat = 1.0f, .impactor_mass = 1.0f, .energy = .70f};
    sb_sparks_shatter(&s, &rng, &event);
    assert(s.ember_count == 1u && s.live >= 60u);
    const sb_viewport_t vp = {.w = W, .h = H};
    sb_view_t v;
    const sb_camera_t camera = sb_camera_orbit((sb_vec3_t){0}, 0.0f, 0.0f, 4.0f, &vp);
    sb_view_build(&camera, &v);
    s.live = 0u;  /* Measure the cloud with the separate sparks hidden. */
    memset(pixels, 0, sizeof(pixels));
    sb_sparks_render(&s, &v, pixels, W, &vp);
    const unsigned center = (H / 2u) * W + W / 2u;
    assert(pixels[center] == 0xffffu);
    sb_sparks_step(&s, NULL, -1, .39f);
    assert(fabsf(s.embers[0].pos.x - .0975f) < 1e-6f);
    memset(pixels, 0, sizeof(pixels));
    sb_sparks_render(&s, &v, pixels, W, &vp);
    assert(pixels[center] > 0 && pixels[center] < 0xffffu);
    sb_sparks_step(&s, NULL, -1, .65f);
    assert(s.ember_count == 0u);
    puts("PASS breakup flashes white, coasts with expanding dust, and fades");
}

static void test_tidal_gas(void)
{
    sb_sparks_t s;
    sb_sparks_clear(&s);
    sb_rng_t rng = {18u};
    sb_world_t w;
    sb_world_clear(&w);
    assert(sb_world_add_typed(&w, (sb_vec3_t){0}, (sb_vec3_t){0}, 24.0f, 1.46f, SB_TYPE_STAR) == 0);
    assert(sb_world_add_typed(&w, (sb_vec3_t){4, 0, 0}, (sb_vec3_t){0, 2.46f, 0},
                             .48f, .86f, SB_TYPE_GAS_GIANT) == 1);
    sb_resolve_tides(&w, SB_PLAY_DT);
    sb_sparks_gas_tides(&s, &rng, &w, SB_PLAY_DT);
    assert(s.live == 2u && s.tidal_gas == 2u);
    const sb_spark_t *inner = &s.spark[0], *outer = &s.spark[1];
    assert(inner->anchor_id == w.bodies[0].id && outer->anchor_id == inner->anchor_id);
    assert(inner->pos.x < 3.0f && outer->pos.x > 5.0f && inner->vel.x < 0.0f && outer->vel.x > 0.0f);
    const float outer_vx = outer->vel.x;
    for (unsigned i = 0; i < 80u; ++i)
        sb_sparks_step(&s, &w, -1, SB_PLAY_DT);
    assert(outer->vel.x < outer_vx - .15f && outer->pos.y > .20f);
    assert(inner->pos.x < 2.70f || inner->life == 0.0f);
    assert(finite_vec(inner->pos) && finite_vec(outer->pos));

    const sb_viewport_t vp = {.x = 12, .y = 18, .w = W - 24, .h = H - 36};
    const sb_camera_t cam = {.eye = {3.5f, 0, 10}, .target = {3.5f, 0, 0},
                             .fov = .94f, .aspect = (float)vp.w / vp.h};
    sb_view_t view;
    sb_view_build(&cam, &view);
    memset(pixels, 0, sizeof(pixels));
    sb_sparks_render(&s, &view, pixels, W, &vp);
    unsigned touched = 0;
    for (unsigned y = 0; y < H; ++y) {
        for (unsigned x = 0; x < W; ++x) {
            if (!pixels[y * W + x])
                continue;
            assert(x >= (unsigned)vp.x && x < (unsigned)vp.x + vp.w &&
                   y >= (unsigned)vp.y && y < (unsigned)vp.y + vp.h);
            ++touched;
        }
    }
    assert(touched > 3u);

    w.bodies[1].pos.x = 12.0f;
    for (unsigned i = 0; i < 800u; ++i) {
        sb_resolve_tides(&w, SB_PLAY_DT);
        const unsigned before = s.tidal_gas;
        sb_sparks_gas_tides(&s, &rng, &w, SB_PLAY_DT);
        assert(s.tidal_gas == before);
        sb_sparks_step(&s, &w, -1, SB_PLAY_DT);
    }
    assert(!s.live && !s.tidal_gas);
    puts("PASS L1/L2 gas bends toward its primary, clips to the viewport and fades after Roche exit");
}

int main(void)
{
    test_burst_is_deterministic();
    test_burst_respects_capacity();
    test_sparks_stay_finite_and_expire();
    test_burst_spawns_at_the_impact();
    test_render_only_draws_inside_the_viewport();
    test_render_adds_light();
    test_render_rejects_nothing_to_draw();
    test_atmospheric_plume();
    test_ember_cloud();
    test_tidal_gas();

    puts("PASS sparks stay finite and expire; rendering is additive and clipped");
    return 0;
}
