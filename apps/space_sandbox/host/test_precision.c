/* Short-range gravity in float32.
 *
 * The design doc (§6.5) splits precision by region: far orbits can live in the
 * global frame, but a close pair must be evaluated from one body's local frame
 * or the subtraction of two large nearly-equal positions destroys the mantissa.
 *
 * At 1000 units from the origin a float32 has a resolution of about 6e-5, so a
 * pair separated by 0.01 keeps only a couple of significant digits on the
 * separation. Computing the difference once and working locally keeps it exact.
 */
#include "sandbox_sim.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>

int main(void)
{
    /* Two bodies a hundredth apart, a long way from the origin. */
    sb_world_t w;
    sb_world_clear(&w);
    sb_world_add(&w, (sb_vec3_t){1000.0f, 1000.0f, 1000.0f},
                 (sb_vec3_t){0, 0, 0}, 1.0f);
    sb_world_add(&w, (sb_vec3_t){1000.01f, 1000.0f, 1000.0f},
                 (sb_vec3_t){0, 0, 0}, 1.0f);

    sb_vec3_t a[SANDBOX_MAX_BODIES];
    sb_gravity_local(&w, 0, a);

    assert(isfinite(a[0].x) && isfinite(a[1].x));

    /* Separation 0.01 with G=1 and m=1 gives 1e4. */
    assert(a[0].x > 100.0f);
    assert(fabsf(a[0].x + a[1].x) < a[0].x * 1e-3f);

    /* The local frame must agree with the plain one when the origin is near. */
    sb_world_t small;
    sb_world_clear(&small);
    sb_world_add(&small, (sb_vec3_t){0, 0, 0}, (sb_vec3_t){0, 0, 0}, 1.0f);
    sb_world_add(&small, (sb_vec3_t){2, 0, 0}, (sb_vec3_t){0, 0, 0}, 1.0f);
    sb_vec3_t plain[SANDBOX_MAX_BODIES], local[SANDBOX_MAX_BODIES];
    sb_gravity(&small, plain, 0.0f);
    sb_gravity_local(&small, 0, local);
    for (unsigned i = 0; i < small.count; ++i) {
        assert(fabsf(plain[i].x - local[i].x) < 1e-6f);
        assert(fabsf(plain[i].y - local[i].y) < 1e-6f);
        assert(fabsf(plain[i].z - local[i].z) < 1e-6f);
    }

    /* Coincident bodies must not produce Inf or NaN. */
    sb_world_t same;
    sb_world_clear(&same);
    sb_world_add(&same, (sb_vec3_t){5, 5, 5}, (sb_vec3_t){0, 0, 0}, 1.0f);
    sb_world_add(&same, (sb_vec3_t){5, 5, 5}, (sb_vec3_t){0, 0, 0}, 1.0f);
    sb_gravity_local(&same, 0, local);
    assert(isfinite(local[0].x) && isfinite(local[1].x));

    /* A lone body still feels exactly nothing. */
    sb_world_t one;
    sb_world_clear(&one);
    sb_world_add(&one, (sb_vec3_t){7, 7, 7}, (sb_vec3_t){0, 0, 0}, 1.0f);
    sb_gravity_local(&one, 0, local);
    assert(local[0].x == 0.0f && local[0].y == 0.0f && local[0].z == 0.0f);

    puts("PASS local frame keeps short-range gravity finite");
    return 0;
}
