#include "sandbox_orbit.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>

static float distance(sb_vec3_t a, sb_vec3_t b)
{
    const float x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
    return sqrtf(x * x + y * y + z * z);
}

int main(void)
{
    sb_world_t world;
    sb_world_clear(&world);
    sb_world_add(&world, (sb_vec3_t){0}, (sb_vec3_t){0}, 1.0f);
    const sb_vec3_t start = {4.0f, 0, 0};
    const sb_vec3_t circular = {0, .5f, 0};
    sb_prediction_t p;
    sb_predict_orbit(&world, start, circular, SB_LAUNCH_MASS, &p);
    assert(p.count == SB_PREDICTION_STEPS + 1u && p.kind == SB_ORBIT_CLOSED);
    assert(distance(start, p.points[p.count - 1u]) < .22f);

    sb_world_t integration = world;
    const int rock = sb_world_add(&integration, start, circular, SB_LAUNCH_MASS);
    assert(rock >= 0);
    const unsigned steps = (unsigned)(p.dt * 42u / .004f + .5f);
    for (unsigned i = 0; i < steps; ++i)
        sb_step(&integration, .004f, .01f);
    assert(distance(integration.bodies[rock].pos, p.points[42]) < .08f);

    sb_predict_orbit(&world, start, (sb_vec3_t){0, .58f, 0}, SB_LAUNCH_MASS, &p);
    assert(p.count == SB_PREDICTION_STEPS + 1u && p.kind == SB_ORBIT_ELLIPTIC);
    sb_predict_orbit(&world, start, (sb_vec3_t){.6f, .58f, 0}, SB_LAUNCH_MASS, &p);
    assert(p.count == SB_PREDICTION_STEPS + 1u && p.kind == SB_ORBIT_ESCAPE);
    sb_predict_orbit(&world, start, (sb_vec3_t){-1.65f, 0, 0}, SB_LAUNCH_MASS, &p);
    assert(p.count < SB_PREDICTION_STEPS + 1u && p.kind == SB_ORBIT_IMPACT);
    const float collision_radius = world.bodies[0].radius + sb_radius_from_mass(SB_LAUNCH_MASS);
    assert(fabsf(p.points[p.count - 1u].x - collision_radius) < .015f);
    assert(world.count == 1u && world.bodies[0].pos.x == 0);
    puts("PASS 84-step prediction matches live Verlet and classifies four outcomes");

    const sb_vec3_t approach = {-1.65f, 0, 0};
    sb_prediction_t heavy;
    sb_predict_orbit_ammo(&world, start, approach, SB_AMMO_BHOLE, &heavy);
    assert(heavy.kind == SB_ORBIT_IMPACT);
    assert(heavy.points[heavy.count - 1u].x > p.points[p.count - 1u].x + .7f);
    integration = world;
    const int hole = sb_world_launch(&integration, SB_AMMO_BHOLE, start, approach);
    assert(hole >= 0);
    for (unsigned i = 0; i < 5u; ++i)
        sb_step_motion(&integration, heavy.dt, .01f);
    assert(distance(integration.bodies[hole].pos, heavy.points[5]) < 1e-5f);
    assert(integration.bodies[0].pos.x > .01f);
    puts("PASS selected black-hole ammo uses its actual radius and makes the target recoil");
    return 0;
}
