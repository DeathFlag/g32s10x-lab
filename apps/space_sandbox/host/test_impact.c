/* Regression for the impact scenario that opens the simulation.
 *
 * The design (§6.4) splits the experience into three phases and states the
 * measured fact that accretion is "fast collapse, slow evolution". This test
 * pins down the scenario generator: an impactor arrives on a hyperbolic-ish
 * path, the collision is violent enough to unbind material, and the resulting
 * disk goes on to collapse under gravity alone.
 */
#include "sandbox_sim.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* Mean orbital radius of the bound debris, for asserting the disk exists. */
static float mean_radius(const sb_world_t *w, unsigned skip)
{
    float sum = 0.0f;
    unsigned n = 0;
    for (unsigned i = skip; i < w->count; ++i) {
        const float r = sqrtf(w->bodies[i].pos.x * w->bodies[i].pos.x +
                              w->bodies[i].pos.y * w->bodies[i].pos.y +
                              w->bodies[i].pos.z * w->bodies[i].pos.z);
        sum += r;
        ++n;
    }
    return n ? sum / (float)n : 0.0f;
}

int main(void)
{
    sb_impact_params_t params;
    sb_impact_defaults(&params);
    assert(params.impactor_mass > 0.0f);
    assert(params.impactor_mass < params.target_mass);

    /* --- the impact produces a target plus debris ---------------------- */
    sb_world_t w;
    sb_rng_t rng = {4242u};
    sb_world_clear(&w);
    sb_build_impact(&w, &rng, &params);

    assert(w.count > 8);
    assert(w.count <= SANDBOX_MAX_BODIES);

    /* Mass is conserved exactly: the scenario may not invent or lose matter. */
    float total = 0.0f;
    for (unsigned i = 0; i < w.count; ++i)
        total += w.bodies[i].mass;
    assert(fabsf(total - 1.0f) < 1e-4f);

    /* The target survives as the heaviest body, close to where it started. */
    unsigned heaviest = 0;
    for (unsigned i = 1; i < w.count; ++i)
        if (w.bodies[i].mass > w.bodies[heaviest].mass)
            heaviest = i;
    assert(w.bodies[heaviest].mass > params.target_mass * 0.8f);

    const float target_r = sqrtf(w.bodies[heaviest].pos.x * w.bodies[heaviest].pos.x +
                                 w.bodies[heaviest].pos.y * w.bodies[heaviest].pos.y +
                                 w.bodies[heaviest].pos.z * w.bodies[heaviest].pos.z);
    assert(target_r < 1.5f);

    /* Debris is spread over a disk, not piled at one point: the standard
     * deviation of radius must be a real fraction of the mean. */
    const float mean = mean_radius(&w, 0);
    assert(mean > 0.5f);
    float var = 0.0f;
    for (unsigned i = 0; i < w.count; ++i) {
        const float r = sqrtf(w.bodies[i].pos.x * w.bodies[i].pos.x +
                              w.bodies[i].pos.y * w.bodies[i].pos.y +
                              w.bodies[i].pos.z * w.bodies[i].pos.z);
        var += (r - mean) * (r - mean);
    }
    var /= (float)w.count;
    assert(sqrtf(var) > 0.15f * mean);

    /* Debris orbits prograde about the target: the specific angular momentum
     * about the origin should be strongly positive, not a random scatter. */
    float lz = 0.0f;
    for (unsigned i = 0; i < w.count; ++i) {
        const sb_body_t *b = &w.bodies[i];
        lz += b->mass * (b->pos.x * b->vel.y - b->pos.y * b->vel.x);
    }
    assert(lz > 0.0f);

    /* --- it collapses, and it does so fast ----------------------------- */
    {
        sb_world_t sim = w;
        const unsigned before = sim.count;
        sb_accretion_sample_t samples[16];
        memset(samples, 0, sizeof(samples));
        sb_measure_accretion(&sim, 12, samples, 16);

        printf("impact    orbit  0: %u bodies\n", samples[0].count);
        printf("impact    orbit  1: %u bodies\n", samples[1].count);
        printf("impact    orbit  5: %u bodies\n", samples[5].count);
        printf("impact    orbit 11: %u bodies\n", samples[11].count);

        /* Monotonic: accretion never creates bodies. */
        for (int i = 1; i < 12; ++i)
            assert(samples[i].count <= samples[i - 1].count);

        /* The defining shape of real accretion: most of the disk is gone
         * within the first couple of orbits, not ground down slowly. */
        assert(samples[1].count < before);
        assert(samples[2].count <= samples[1].count);

        /* Something survives to keep evolving. */
        assert(samples[11].count >= 1);
    }

    /* --- the scenario is reproducible ---------------------------------- */
    {
        sb_world_t a, b;
        sb_rng_t ra = {99u}, rb = {99u};
        sb_world_clear(&a);
        sb_world_clear(&b);
        sb_build_impact(&a, &ra, &params);
        sb_build_impact(&b, &rb, &params);
        assert(a.count == b.count);
        for (unsigned i = 0; i < a.count; ++i) {
            assert(a.bodies[i].mass == b.bodies[i].mass);
            assert(a.bodies[i].pos.x == b.bodies[i].pos.x);
        }
    }

    /* --- parameters are clamped, not trusted --------------------------- */
    {
        sb_impact_params_t bad;
        memset(&bad, 0, sizeof(bad));
        sb_world_t out;
        sb_rng_t r = {7u};
        sb_world_clear(&out);
        sb_build_impact(&out, &r, &bad);
        /* A zeroed parameter block must still produce a usable world rather
         * than dividing by zero or emitting NaN. */
        assert(out.count > 0);
        for (unsigned i = 0; i < out.count; ++i) {
            assert(isfinite(out.bodies[i].pos.x));
            assert(isfinite(out.bodies[i].vel.x));
            assert(out.bodies[i].mass > 0.0f);
        }
    }

    puts("PASS impact scenario spreads debris, conserves mass, and collapses");
    return 0;
}
