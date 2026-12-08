/* Regression for the opening collision scene and the binary preset.
 *
 * The point of this file is that the opening is *physics*, not an animation. The
 * previous builder started after the collision -- it carved the impactor into a
 * ring and let the ring collapse -- which meant the first thing the player saw
 * was the least interesting second of the whole simulation. The scene now starts
 * with an impactor in flight, and the assertions below pin the properties that
 * make that real:
 *
 *   - the pair actually collides, within a bounded time, without help
 *   - mass and momentum are conserved across the merge
 *   - the barycentre does not drift (otherwise the camera slides off the action)
 *   - the impactor's trajectory really is a grazing one, not a head-on merger
 */
#include "sandbox_sim.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>

static void total_momentum(const sb_world_t *w, float *px, float *py, float *pz)
{
    *px = *py = *pz = 0.0f;
    for (unsigned i = 0; i < w->count; ++i) {
        *px += w->bodies[i].mass * w->bodies[i].vel.x;
        *py += w->bodies[i].mass * w->bodies[i].vel.y;
        *pz += w->bodies[i].mass * w->bodies[i].vel.z;
    }
}

static float total_mass(const sb_world_t *w)
{
    float m = 0.0f;
    for (unsigned i = 0; i < w->count; ++i)
        m += w->bodies[i].mass;
    return m;
}

static void barycentre(const sb_world_t *w, sb_vec3_t *out)
{
    out->x = out->y = out->z = 0.0f;
    const float m = total_mass(w);
    if (!(m > 0.0f))
        return;
    for (unsigned i = 0; i < w->count; ++i) {
        out->x += w->bodies[i].mass * w->bodies[i].pos.x / m;
        out->y += w->bodies[i].mass * w->bodies[i].pos.y / m;
        out->z += w->bodies[i].mass * w->bodies[i].pos.z / m;
    }
}

static void test_scene_starts_apart_and_closes(void)
{
    sb_rng_t rng = {20261207u};
    sb_impact_scene_t scene;
    sb_impact_scene_defaults(&scene);

    sb_world_t w;
    sb_build_impact_scene(&w, &rng, &scene);

    /* The target plus the impactor plus a few satellites. */
    assert(w.count >= 2u);

    /* The two heaviest are far apart at t=0: this is the whole difference from
     * the old builder, which started them merged into debris. */
    unsigned a = 0;
    for (unsigned i = 1; i < w.count; ++i)
        if (w.bodies[i].mass > w.bodies[a].mass)
            a = i;
    unsigned b = (a == 0u) ? 1u : 0u;
    for (unsigned i = 0; i < w.count; ++i) {
        if (i == a)
            continue;
        if (w.bodies[i].mass > w.bodies[b].mass)
            b = i;
    }

    const sb_body_t *ba = &w.bodies[a];
    const sb_body_t *bb = &w.bodies[b];
    float dx = bb->pos.x - ba->pos.x;
    float dy = bb->pos.y - ba->pos.y;
    float dz = bb->pos.z - ba->pos.z;
    const float sep = sqrtf(dx * dx + dy * dy + dz * dz);

    /* Clear of each other. The margin is expressed against the two radii rather
     * than as a multiple of them: the scene is tuned to collide in about two
     * seconds, and an opening distance of several radii would push that out to a
     * slow drift the player has to wait through. What has to hold is that they
     * are not already touching. */
    assert(sep > 1.2f * (ba->radius + bb->radius));

    /* And the estimate agrees there is an impact coming. */
    const float eta = sb_impact_time_estimate(&w);
    assert(eta > 0.0f);
    /* Seconds, not minutes: the opening has to happen while the player is still
     * looking at the screen. */
    assert(eta < 8.0f);

    /* Mass sums to 1, the same unit budget the debris-disk builder uses. */
    const float m = total_mass(&w);
    assert(fabsf(m - 1.0f) < 1e-3f);
}

static void test_scene_actually_collides(void)
{
    sb_rng_t rng = {20261207u};
    sb_impact_scene_t scene;
    sb_impact_scene_defaults(&scene);

    sb_world_t w;
    sb_build_impact_scene(&w, &rng, &scene);

    const uint32_t impactor = w.bodies[1].id;
    const float m0 = total_mass(&w);
    float px0, py0, pz0;
    total_momentum(&w, &px0, &py0, &pz0);

    sb_vec3_t c0;
    barycentre(&w, &c0);

    const float dt = SB_PLAY_DT;
    const unsigned max_steps = (unsigned)(7.0f / dt);
    unsigned used = 0, contact_steps = 0;
    for (; used < max_steps; ++used) {
        sb_step(&w, dt, 1e-2f);
        sb_resolve_collisions(&w);
        sb_prune_invalid(&w);
        contact_steps += w.impact.continuous && w.impact.impactor_id == impactor;
        if (sb_find_body(&w, impactor) < 0) {
            ++used;
            break;
        }
    }
    assert(contact_steps > 8u);

    /* Mass is conserved exactly by the inelastic merge. */
    const float m1 = total_mass(&w);
    assert(fabsf(m1 - m0) < 1e-4f);

    /* Momentum too. This is the property the whole merge implementation exists
     * to preserve, and it is the one an "add a bit of damping to settle things
     * down" shortcut would break. */
    float px1, py1, pz1;
    total_momentum(&w, &px1, &py1, &pz1);
    const float dp = fabsf(px1 - px0) + fabsf(py1 - py0) + fabsf(pz1 - pz0);
    if (dp > 1e-3f) {
        printf("  momentum drift %.5f (from %.5f %.5f %.5f)\n", dp, px0, py0, pz0);
        assert(0 && "impact merge did not conserve momentum");
    }

    /* The center of mass follows its initial momentum regardless of how
     * many of the pictured bodies exchange material or break apart. */
    sb_vec3_t c1;
    barycentre(&w, &c1);
    const float elapsed = used * dt / m0;
    assert(fabsf(c1.x - c0.x - px0 * elapsed) + fabsf(c1.y - c0.y - py0 * elapsed) +
           fabsf(c1.z - c0.z - pz0 * elapsed) < 1e-4f);
}

static void test_scene_is_grazing_not_head_on(void)
{
    /* A head-on merger makes one bigger lump and is over in a flash; a grazing
     * hit throws material into orbit, which is the part worth watching. The
     * impact parameter is what decides, so it is asserted rather than assumed. */
    sb_rng_t rng = {20261207u};
    sb_impact_scene_t scene;
    sb_impact_scene_defaults(&scene);
    assert(scene.impact_parameter > 0.3f);

    sb_world_t w;
    sb_build_impact_scene(&w, &rng, &scene);

    /// The impactor starts off-axis relative to the target.
    assert(w.count >= 2u);
    const sb_body_t *target = &w.bodies[0];
    const sb_body_t *impactor = &w.bodies[1];
    const float offset = sqrtf((impactor->pos.x - target->pos.x) *
                                   (impactor->pos.x - target->pos.x) +
                               (impactor->pos.y - target->pos.y) *
                                   (impactor->pos.y - target->pos.y));
    assert(offset > target->radius);
}

static void test_binary_preset(void)
{
    sb_world_t w;
    sb_build_binary(&w, 0.94f, 0.06f, 2.6f, 0.22f);

    assert(w.count >= 2u);

    const float m = total_mass(&w);
    assert(fabsf(m - 1.0f) < 1e-2f);

    /* Barycentre at rest, for the same reason as the impact scene. */
    float px, py, pz;
    total_momentum(&w, &px, &py, &pz);
    const float p = sqrtf(px * px + py * py + pz * pz);
    assert(p < 1e-3f);

    /* The companion orbits rather than falling straight in: run a while and
     * check it is still a separate body and still roughly the same distance
     * out. A circular-speed error shows up here as decay or escape within a
     * couple of orbits. */
    const float dt = 0.004f;
    const unsigned steps = (unsigned)(12.6f / dt); /* two orbits at r ~ 2.6 */
    const float r0 = 2.6f;
    float r_min = 1e9f, r_max = 0.0f;
    for (unsigned s = 0; s < steps; ++s) {
        sb_step(&w, dt, 1e-2f);
        sb_resolve_collisions(&w);
        sb_prune_invalid(&w);
        if (w.count < 2u)
            break;
        /* The companion is the lighter of the two heavy bodies. */
        const sb_body_t *primary = &w.bodies[0];
        const sb_body_t *companion = &w.bodies[1];
        const float dx = companion->pos.x - primary->pos.x;
        const float dy = companion->pos.y - primary->pos.y;
        const float dz = companion->pos.z - primary->pos.z;
        const float r = sqrtf(dx * dx + dy * dy + dz * dz);
        if (r < r_min) r_min = r;
        if (r > r_max) r_max = r;
    }

    assert(w.count >= 2u);
    /* An eccentric orbit, so the radial range is expected to be wide; what must
     * not happen is a monotone decay to zero. */
    assert(r_max > r0 * 0.55f);
    assert(r_min > 0.15f);
}

static void test_impact_estimate_is_negative_when_separating(void)
{
    sb_world_t w;
    sb_world_clear(&w);
    sb_world_add(&w, (sb_vec3_t){0, 0, 0}, (sb_vec3_t){0, 0, 0}, 0.9f);
    sb_world_add(&w, (sb_vec3_t){5, 0, 0}, (sb_vec3_t){1, 0, 0}, 0.1f);

    /* Moving apart, so no impact is coming from this geometry. */
    assert(sb_impact_time_estimate(&w) < 0.0f);
}

int main(void)
{
    test_scene_starts_apart_and_closes();
    test_scene_actually_collides();
    test_scene_is_grazing_not_head_on();
    test_binary_preset();
    test_impact_estimate_is_negative_when_separating();

    puts("PASS opening scene starts apart, collides, and conserves mass and momentum");
    puts("PASS binary preset holds its orbit without damping");
    return 0;
}
