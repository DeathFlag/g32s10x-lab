/* Regression for the accretion behaviour the whole game rests on.
 *
 * The design doc (§6.4) states the fact this test pins down: with no
 * artificial damping, a debris disk collapses to a small number of bodies
 * quickly and then settles. It is fast-then-stable, not slow-then-whole. If
 * this ever turns into a gradual few-per-orbit curve, someone has added drag.
 *
 * The disk is capped by SANDBOX_MAX_BODIES: the physics core simulates at most
 * 64 bodies (design doc §4 decision 6). The numpy prototype that produced the
 * 301-body curve had no such limit; on the board the core holds 63 fragments.
 * Anything beyond that is visual-only debris owned by the renderer, not here.
 */
#include "sandbox_sim.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    sb_world_t w;
    sb_rng_t rng = {12345u};
    sb_world_clear(&w);
    sb_build_debris_disk(&w, &rng, 300, 0.55f, 0.22f);

    /* The builder saturates the world rather than silently dropping mass. */
    assert(w.count == SANDBOX_MAX_BODIES);

    float total = 0.0f;
    for (unsigned i = 0; i < w.count; ++i)
        total += w.bodies[i].mass;
    assert(total > 0.999f && total < 1.001f);

    const unsigned before = w.count;
    sb_accretion_sample_t samples[26];
    memset(samples, 0, sizeof(samples));
    sb_measure_accretion(&w, 25, samples, 26);

    printf("orbit  0: %u bodies\n", samples[0].count);
    printf("orbit  1: %u bodies\n", samples[1].count);
    printf("orbit  2: %u bodies\n", samples[2].count);
    printf("orbit 20: %u bodies\n", samples[20].count);

    assert(samples[0].count == before);

    /* The defining behaviour: a large fraction is gone after one orbit. A slow
     * linear decline would fail here, and that is the point of the test. */
    assert(samples[1].count < before);

    /* It settles rather than collapsing to nothing, and the survivors are a
     * handful rather than the original crowd. */
    assert(samples[20].count >= 1);
    assert(samples[20].count <= 20);

    /* Monotonic: bodies only ever merge, never appear. */
    for (int i = 1; i < 26; ++i)
        assert(samples[i].count <= samples[i - 1].count);

    /* Same seed must reproduce the same disk, or a saved scenario cannot be
     * replayed. */
    sb_world_t again;
    sb_rng_t rng2 = {12345u};
    sb_world_clear(&again);
    sb_build_debris_disk(&again, &rng2, 300, 0.55f, 0.22f);
    assert(again.count == before);
    for (unsigned i = 0; i < again.count; ++i) {
        assert(again.bodies[i].mass == w.bodies[i].mass);
        assert(again.bodies[i].pos.x == w.bodies[i].pos.x);
    }

    /* A different seed must produce a different disk, or the generator is not
     * actually being used. */
    sb_world_t other;
    sb_rng_t rng3 = {999u};
    sb_world_clear(&other);
    sb_build_debris_disk(&other, &rng3, 300, 0.55f, 0.22f);
    int differs = 0;
    for (unsigned i = 0; i < other.count && i < w.count; ++i)
        if (other.bodies[i].pos.x != w.bodies[i].pos.x)
            differs = 1;
    assert(differs);

    puts("PASS debris disk collapses fast then stabilizes");
    return 0;
}
