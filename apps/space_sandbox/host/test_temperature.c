#include "sandbox_sim.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>

static int add(sb_world_t *w, sb_body_type_t type, float x, float mass, float radius)
{
    const int i = sb_world_add(w, (sb_vec3_t){x, 0, 0}, (sb_vec3_t){0}, mass);
    assert(i >= 0);
    w->bodies[i].type = (uint8_t)type;
    w->bodies[i].radius = radius;
    return i;
}

static void test_radiation(void)
{
    sb_world_t w;
    sb_world_clear(&w);
    const unsigned planet = (unsigned)add(&w, SB_TYPE_EARTH, 0, 1.0f, .43f);
    assert(sb_equilibrium_k(&w, planet) == SB_SPACE_TEMP_K);
    for (unsigned i = 0; i < 500u; ++i)
        sb_thermal_step(&w, .04f);
    assert(w.bodies[planet].temp_k < 200.0f && w.bodies[planet].temp_k > SB_SPACE_TEMP_K);

    const unsigned star = (unsigned)add(&w, SB_TYPE_STAR, 5.4f, 24.0f, 1.46f);
    const float near = sb_equilibrium_k(&w, planet);
    assert(fabsf(near - 288.0f) < .2f);
    float inner, outer;
    assert(sb_habitable_zone(&w.bodies[star], &inner, &outer));
    w.bodies[planet].pos.x = w.bodies[star].pos.x + inner;
    assert(fabsf(sb_equilibrium_k(&w, planet) - 345.0f) < .1f);
    w.bodies[planet].pos.x = w.bodies[star].pos.x + outer;
    assert(fabsf(sb_equilibrium_k(&w, planet) - 265.0f) < .1f);
    w.bodies[planet].pos.x = 0;
    w.bodies[star].pos.x = 10.8f;
    assert(fabsf(sb_equilibrium_k(&w, planet) - 288.0f * sqrtf(.5f)) < .5f);
    w.bodies[star].pos.x = 5.4f;
    add(&w, SB_TYPE_STAR, -5.4f, 24.0f, 1.46f);
    const float both = sb_equilibrium_k(&w, planet);
    assert(fabsf(both - near * sqrtf(sqrtf(2.0f))) < .3f);
    for (unsigned i = 0; i < 800u; ++i)
        sb_thermal_step(&w, .04f);
    assert(fabsf(w.bodies[planet].temp_k - both) < .1f);
}

static void test_biomes_and_impact(void)
{
    assert(sb_climate(198.0f).freeze == 1.0f && !sb_climate(264.0f).habitable);
    assert(sb_climate(265.0f).habitable && sb_climate(345.0f).habitable);
    assert(sb_climate(346.0f).dry == 0.0f && !sb_climate(346.0f).habitable);
    assert(sb_climate(360.0f).dry == 0.0f && sb_climate(650.0f).dry > .5f);
    assert(sb_climate(900.0f).lava == 0.0f && sb_climate(1500.0f).lava > .4f);

    sb_world_t w;
    sb_world_clear(&w);
    static sb_surface_grid_t grid;
    sb_surface_attach(&w.surfaces, &grid, 1u, NULL);
    const unsigned planet = (unsigned)add(&w, SB_TYPE_EARTH, 0, .9f, .9f);
    const unsigned rock = (unsigned)add(&w, SB_TYPE_MARS, 1.1f, .1f, .36f);
    w.bodies[rock].vel.x = -1.8f;
    const uint32_t id = w.bodies[planet].id;
    assert(sb_resolve_collisions(&w) == 0 && w.bodies[rock].contact.target == id);
    for (unsigned i = 0; i < 5u; ++i)
        sb_resolve_collisions(&w);
    const int core = sb_find_body(&w, id);
    assert(core >= 0);
    const float baseline = w.bodies[core].temp_k;
    assert(fabsf(baseline - SB_REFERENCE_TEMP_K) < .01f && grid.cell[16][48].heat > 60u);
    assert(grid.cell[16][16].heat == 0u);
    for (unsigned i = 0; i < 20u; ++i)
        sb_thermal_step(&w, .04f);
    assert(w.bodies[core].temp_k < baseline && w.bodies[core].temp_k > SB_SPACE_TEMP_K);
}

int main(void)
{
    test_radiation();
    test_biomes_and_impact();
    puts("PASS combined stellar flux, habitable-zone edges, cooling, climate thresholds, and impact heating");
    return 0;
}
