/* Host regression for the space sandbox physics core.
 * Built and run on the PC; no SDK, no board.
 *
 *   clang -std=c11 -O2 -I.. -o build/test_sandbox_sim test_sandbox_sim.c ../sandbox_sim.c
 *
 * On a Linux/WSL build machine add -lm; the MSVC target links the CRT instead.
 */
#include "sandbox_sim.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>

static void test_world_add_and_radius(void)
{
    sb_world_t w;
    sb_world_clear(&w);
    assert(w.count == 0);

    int i = sb_world_add(&w, (sb_vec3_t){0, 0, 0}, (sb_vec3_t){0, 0, 0}, 1.0f);
    assert(i == 0);
    assert(w.count == 1);
    assert(fabsf(w.bodies[0].radius - 1.0f) < 1e-6f);

    int j = sb_world_add(&w, (sb_vec3_t){2, 0, 0}, (sb_vec3_t){0, 1, 0}, 8.0f);
    assert(j == 1);
    assert(fabsf(w.bodies[1].radius - 2.0f) < 1e-5f);

    sb_world_clear(&w);
    assert(w.count == 0);

    puts("PASS world add, radius from mass, clear");
}

static void test_gravity_two_bodies(void)
{
    sb_world_t w;
    sb_world_clear(&w);
    sb_world_add(&w, (sb_vec3_t){0, 0, 0}, (sb_vec3_t){0, 0, 0}, 1.0f);
    sb_world_add(&w, (sb_vec3_t){2, 0, 0}, (sb_vec3_t){0, 0, 0}, 1.0f);

    sb_vec3_t a[SANDBOX_MAX_BODIES];
    sb_gravity(&w, a, 0.0f);

    /* Each body feels G*m/r^2 = 1/4, pulling toward the other. */
    assert(fabsf(a[0].x - 0.25f) < 1e-6f);
    assert(fabsf(a[1].x + 0.25f) < 1e-6f);
    assert(fabsf(a[0].y) < 1e-6f && fabsf(a[0].z) < 1e-6f);

    puts("PASS gravity between two bodies");
}

static void test_gravity_single_body_is_zero(void)
{
    sb_world_t w;
    sb_world_clear(&w);
    sb_world_add(&w, (sb_vec3_t){0, 0, 0}, (sb_vec3_t){0, 0, 0}, 1.0f);

    sb_vec3_t a[SANDBOX_MAX_BODIES];
    sb_gravity(&w, a, 0.01f);

    /* A lone body must feel exactly nothing, not a softened self-interaction. */
    assert(a[0].x == 0.0f && a[0].y == 0.0f && a[0].z == 0.0f);

    puts("PASS single body falls through with zero acceleration");
}

static void test_gravity_softening_bounds(void)
{
    sb_world_t w;
    sb_world_clear(&w);
    sb_world_add(&w, (sb_vec3_t){0, 0, 0}, (sb_vec3_t){0, 0, 0}, 1.0f);
    sb_world_add(&w, (sb_vec3_t){0.001f, 0, 0}, (sb_vec3_t){0, 0, 0}, 1.0f);

    sb_vec3_t a[SANDBOX_MAX_BODIES];
    sb_gravity(&w, a, 0.05f);

    assert(isfinite(a[0].x) && isfinite(a[1].x));
    /* Without softening this would be 1e6; the softening length caps it. */
    assert(fabsf(a[0].x) < 1e3f);

    puts("PASS softening bounds a near-singular pair");
}

/* Two equal masses on a circular orbit about the origin: each sits at radius
 * r, and the required speed is v = sqrt(G*m/(4r)) because the separation is 2r. */
static void build_circular_pair(sb_world_t *w, float r, float m)
{
    const float v = sqrtf(SB_G * m / (4.0f * r));
    sb_world_clear(w);
    sb_world_add(w, (sb_vec3_t){-r, 0, 0}, (sb_vec3_t){0, -v, 0}, m);
    sb_world_add(w, (sb_vec3_t){r, 0, 0}, (sb_vec3_t){0, v, 0}, m);
}

static void test_two_body_orbit_conserves_energy(void)
{
    sb_world_t w;
    build_circular_pair(&w, 1.0f, 1.0f);

    const float e0 = sb_energy(&w);
    assert(isfinite(e0));
    assert(e0 < 0.0f); /* bound system */

    for (int i = 0; i < 10000; ++i)
        sb_step(&w, 0.005f, 0.0f);

    const float e1 = sb_energy(&w);
    const float drift = fabsf((e1 - e0) / e0);
    /* Symplectic integrators bound energy error. An Euler step would have
     * grown monotonically and blown past this long before 10k steps. */
    assert(drift < 1e-3f);

    printf("PASS two-body orbit conserves energy (drift %.3e)\n", (double)drift);
}

static void test_orbit_radius_stable(void)
{
    sb_world_t w;
    build_circular_pair(&w, 1.0f, 1.0f);
    for (int i = 0; i < 20000; ++i)
        sb_step(&w, 0.005f, 0.0f);

    const float dx = w.bodies[1].pos.x - w.bodies[0].pos.x;
    const float dy = w.bodies[1].pos.y - w.bodies[0].pos.y;
    const float dz = w.bodies[1].pos.z - w.bodies[0].pos.z;
    const float sep = sqrtf(dx * dx + dy * dy + dz * dz);

    /* The separation must still be 2r after a hundred-odd orbits. */
    assert(fabsf(sep - 2.0f) / 2.0f < 0.01f);

    /* And the pair must not have drifted off the origin. */
    const float cx = 0.5f * (w.bodies[0].pos.x + w.bodies[1].pos.x);
    const float cy = 0.5f * (w.bodies[0].pos.y + w.bodies[1].pos.y);
    assert(fabsf(cx) < 0.05f && fabsf(cy) < 0.05f);

    printf("PASS orbit radius stable after 20000 steps (sep %.4f)\n", (double)sep);
}

static void test_merge_conserves_mass_and_momentum(void)
{
    sb_world_t w;
    sb_world_clear(&w);
    sb_world_add(&w, (sb_vec3_t){0, 0, 0}, (sb_vec3_t){1, 0, 0}, 2.0f);
    sb_world_add(&w, (sb_vec3_t){0.5f, 0, 0}, (sb_vec3_t){-1, 0, 0}, 2.0f);

    const float m0 = w.bodies[0].mass + w.bodies[1].mass;
    const float px0 = w.bodies[0].mass * w.bodies[0].vel.x +
                      w.bodies[1].mass * w.bodies[1].vel.x;

    const unsigned merged = sb_resolve_collisions(&w);
    assert(merged == 1);
    assert(w.count == 1);

    const float m1 = w.bodies[0].mass;
    const float px1 = w.bodies[0].mass * w.bodies[0].vel.x;
    assert(fabsf(m1 - m0) < 1e-6f);
    assert(fabsf(px1 - px0) < 1e-5f);

    /* The survivors sit at the mass-weighted centre with the summed momentum,
     * so two equal masses cancelling each other stop dead at the midpoint. */
    assert(fabsf(w.bodies[0].pos.x - 0.25f) < 1e-5f);
    assert(fabsf(w.bodies[0].vel.x) < 1e-6f);

    puts("PASS merge conserves mass and momentum");
}

static void test_merge_radius_follows_mass(void)
{
    sb_world_t w;
    sb_world_clear(&w);
    sb_world_add(&w, (sb_vec3_t){0, 0, 0}, (sb_vec3_t){0, 0, 0}, 1.0f);
    sb_world_add(&w, (sb_vec3_t){0.9f, 0, 0}, (sb_vec3_t){0, 0, 0}, 1.0f);
    sb_resolve_collisions(&w);

    assert(w.count == 1);
    /* Radius must be recomputed from the new mass, not inherited from a parent. */
    const float expected = cbrtf(2.0f);
    assert(fabsf(w.bodies[0].radius - expected) < 1e-5f);

    puts("PASS merged radius follows the summed mass");
}

static void test_overlapping_pair_merges_after_a_step(void)
{
    /* The collision test lives in the step loop: two bodies drifting into each
     * other must become one, not pass through. */
    sb_world_t w;
    sb_world_clear(&w);
    sb_world_add(&w, (sb_vec3_t){-0.9f, 0, 0}, (sb_vec3_t){0.5f, 0, 0}, 1.0f);
    sb_world_add(&w, (sb_vec3_t){0.9f, 0, 0}, (sb_vec3_t){-0.5f, 0, 0}, 1.0f);

    for (int i = 0; i < 200 && w.count > 1; ++i) {
        sb_step(&w, 0.01f, 0.0f);
        sb_resolve_collisions(&w);
    }
    assert(w.count == 1);

    puts("PASS drifting pair merges instead of passing through");
}

static void test_prune_removes_invalid(void)
{
    sb_world_t w;
    sb_world_clear(&w);
    sb_world_add(&w, (sb_vec3_t){0, 0, 0}, (sb_vec3_t){0, 0, 0}, 1.0f);
    sb_world_add(&w, (sb_vec3_t){5, 0, 0}, (sb_vec3_t){0, 0, 0}, 1.0f);
    w.bodies[1].mass = 0.0f;
    sb_prune_invalid(&w);
    assert(w.count == 1);

    w.bodies[0].pos.x = NAN;
    sb_prune_invalid(&w);
    assert(w.count == 0);

    puts("PASS prune drops zero-mass and non-finite bodies");
}

int main(void)
{
    test_world_add_and_radius();
    test_gravity_two_bodies();
    test_gravity_single_body_is_zero();
    test_gravity_softening_bounds();
    test_two_body_orbit_conserves_energy();
    test_orbit_radius_stable();
    test_merge_conserves_mass_and_momentum();
    test_merge_radius_follows_mass();
    test_overlapping_pair_merges_after_a_step();
    test_prune_removes_invalid();
    return 0;
}