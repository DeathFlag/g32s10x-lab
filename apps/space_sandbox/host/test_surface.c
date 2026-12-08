#include "sandbox_sim.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static sb_surface_grid_t memory[SB_SURFACE_POOL];

static void test_terrain(void)
{
    static const uint16_t pixels[] = {0x041eu, 0x3d42u};
    const sb_texture_t atlas = {.pixels = pixels, .width = 2, .height = 1};
    static uint8_t water[SB_SURFACE_HEIGHT][SB_SURFACE_WIDTH];
    sb_surface_water_map(water, &atlas);
    sb_surface_pool_t pool;
    sb_surface_attach(&pool, memory, SB_SURFACE_POOL, water);
    sb_surface_grid_t *g = sb_surface_claim(&pool, 1u, 0, 1);
    assert(g && g->cell[16][16].water == 255u && g->cell[16][48].water == 0u);
    const float v = 16.0f / (SB_SURFACE_HEIGHT - 1u);
    const unsigned vq = (unsigned)(v * 65535.0f + .5f);
    const sb_surface_cell_t far = g->cell[16][23];
    const unsigned vapor = sb_surface_deposit(g, .25f, v, .22f, 39.0f, 190.0f);
    assert(vapor > 200u && g->cell[16][16].water == 0u);
    const int initial = g->cell[16][16].elev;
    assert(initial < -30);
    unsigned raised = 0;
    for (unsigned i = 12u; i < 21u; ++i)
        raised += g->cell[16][i].elev > 0;
    assert(raised > 0u);
    const sb_surface_sample_t left = sb_surface_sample(g, 15u * 1024u + 512u, vq);
    const sb_surface_sample_t right = sb_surface_sample(g, 16u * 1024u + 512u, vq);
    assert(left.elev < 0 && right.elev < 0 && left.du < -3 && right.du > 3);
    assert(abs(left.elev - right.elev) < 6);
    sb_surface_deposit(g, .25f, v, .22f, 39.0f, 190.0f);
    assert(g->cell[16][16].elev < initial && g->cell[16][16].heat == 255u);
    const unsigned h = g->cell[14][16].heat;
    sb_surface_step(g, 288.0f, .040f);
    assert(g->cell[14][16].heat > h && g->cell[16][16].heat < 255u);
    for (unsigned i = 0; i < 200u; ++i)
        sb_surface_step(g, 288.0f, .040f);
    assert(g->cell[16][16].heat == 0u && g->cell[16][16].elev < initial);
    assert(far.water == g->cell[16][23].water && g->cell[16][23].scorch == 0u);
    sb_surface_step(g, 780.0f, .040f);
    assert(g->cell[16][23].water < far.water);
    assert(sb_surface_get(&pool, 1u) == g);
    sb_surface_release(&pool, 1u);
    sb_surface_grid_t *reused = sb_surface_claim(&pool, 2u, 0, 1);
    assert(reused == g && reused->cell[16][16].elev == 0 && reused->cell[16][16].water == 255u);
    puts("PASS Ocean albedo, local evaporation, relief gradients, heat diffusion and grid reuse");
}

static void test_atmosphere(void)
{
    sb_surface_pool_t pool;
    sb_surface_attach(&pool, memory, SB_SURFACE_POOL, NULL);
    sb_surface_grid_t *g = sb_surface_claim(&pool, 3u, 1, 0);
    const float v = 16.0f / (SB_SURFACE_HEIGHT - 1u);
    for (unsigned i = 0; i < 3u; ++i)
        sb_surface_deposit(g, 0.0f, v, .18f, 90.0f, 240.0f);
    const sb_surface_sample_t a = sb_surface_sample(g, 65535u, (unsigned)(v * 65535.0f));
    assert(a.heat > 200u && a.elev == 0 && a.du == 0 && a.dv == 0);
    const unsigned before = g->cell[16][60].scorch;
    for (unsigned i = 0; i < 32u; ++i)
        sb_surface_step(g, 165.0f, .128f);
    /* Row 16 is an eastward jet. The plume crosses the seam both when it is
     * deposited and as it is subsequently advected by its neighboring rows. */
    assert(g->cell[16][4].scorch > before && g->cell[16][60].scorch == 0u);
    for (unsigned y = 0; y < SB_SURFACE_HEIGHT; ++y)
        for (unsigned x = 0; x < SB_SURFACE_WIDTH; ++x)
            assert(!g->cell[y][x].elev && !g->cell[y][x].water);
    for (unsigned i = 32u; i < 171u; ++i)
        sb_surface_step(g, 165.0f, .128f);
    assert(sb_surface_get(&pool, 3u) == g);
    for (unsigned i = 0; i < 2u; ++i)
        sb_surface_step(g, 165.0f, .128f);
    assert(!sb_surface_get(&pool, 3u));
    puts("PASS Gas shear across the longitude seam, zero relief and 22 second healing");
}

static void test_radial_scar(void)
{
    static uint8_t water[SB_SURFACE_HEIGHT][SB_SURFACE_WIDTH];
    for (unsigned y = 0; y < SB_SURFACE_HEIGHT; ++y)
        for (unsigned x = 0; x < SB_SURFACE_WIDTH; ++x)
            water[y][x] = 255u;
    sb_surface_pool_t pool;
    sb_surface_attach(&pool, memory, SB_SURFACE_POOL, water);
    sb_surface_grid_t *g = sb_surface_claim(&pool, 4u, 0, 1);
    const float v = 16.0f / (SB_SURFACE_HEIGHT - 1u);
    const unsigned vq = (unsigned)(v * 65535.0f + .5f);
    const unsigned center_u = 32768u;
    for (unsigned i = 0; i < 2; ++i)
        sb_surface_deposit(g, .50f, v, .59f, 45.0f, 138.0f);
    const sb_surface_sample_t center = sb_surface_sample(g, center_u, vq);
    const sb_surface_sample_t shoulder = sb_surface_sample(g, center_u + 4u * 1024u, vq);
    const sb_surface_sample_t mid = sb_surface_sample(g, center_u + 4u * 1024u + 512u, vq);
    const sb_surface_sample_t tail = sb_surface_sample(g, center_u + 5u * 1024u, vq);
    assert(center.water == 0 && shoulder.water > 0u && shoulder.water < 255u);
    assert(shoulder.elev < mid.elev && mid.elev < tail.elev);
    assert(shoulder.heat > mid.heat && mid.heat > tail.heat);
    assert(shoulder.water < mid.water && mid.water < tail.water);
    assert(shoulder.scorch > mid.scorch && mid.scorch > tail.scorch);
    assert(g->cell[16][37].scorch > 0u && g->cell[21][37].scorch == 0u);

    for (unsigned i = 0; i < 200; ++i)
        sb_surface_step(g, 288.0f, .040f);
    for (unsigned q = center_u + 3u * 1024u; q < center_u + 7u * 1024u; q += 16u) {
        const sb_surface_sample_t a = sb_surface_sample(g, q, vq);
        const sb_surface_sample_t b = sb_surface_sample(g, q + 16u, vq);
        assert(a.heat == 0u);
        assert(abs((int)b.water - (int)a.water) <= 6);
        assert(abs((int)b.scorch - (int)a.scorch) <= 6);
        assert(abs(b.elev - a.elev) <= 2 && abs(b.du - a.du) <= 2);
    }
    puts("PASS radial evaporation, relief and cooled scorch with continuous grid-edge sampling");
}

int main(void)
{
    test_terrain();
    test_atmosphere();
    test_radial_scar();
    return 0;
}
