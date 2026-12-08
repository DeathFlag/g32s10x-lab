#ifndef SANDBOX_SURFACE_H
#define SANDBOX_SURFACE_H

#include "sandbox_texture.h"

enum {
    SB_SURFACE_POOL = 8,
    SB_SURFACE_WIDTH = 64,
    SB_SURFACE_HEIGHT = 32
};
#define SB_SURFACE_AIR_LIFETIME 22.0f

typedef struct {
    int8_t elev;
    uint8_t heat, water, scorch;
} sb_surface_cell_t;

typedef struct {
    sb_surface_cell_t cell[SB_SURFACE_HEIGHT][SB_SURFACE_WIDTH];
    uint16_t marked[SB_SURFACE_HEIGHT]; /* one bit per four longitude cells */
    uint16_t hot[SB_SURFACE_HEIGHT];
    uint32_t body_id, revision;
    float air_age;
    uint8_t atmospheric, terrestrial, active_heat;
} sb_surface_grid_t;

typedef struct {
    sb_surface_grid_t *grid;
    unsigned capacity;
    unsigned profile_peak_us;
    float solid_time, air_time;
    const uint8_t (*earth)[SB_SURFACE_WIDTH];
} sb_surface_pool_t;

typedef struct {
    int elev, du, dv;
    unsigned heat, water, scorch;
} sb_surface_sample_t;

/* A world uses a fixed slice of caller-owned storage. The board reserves
 * separate slices for play and the screensaver, so switching preserves scars. */
void sb_surface_water_map(uint8_t map[SB_SURFACE_HEIGHT][SB_SURFACE_WIDTH],
                          const sb_texture_t *earth);
void sb_surface_attach(sb_surface_pool_t *pool, sb_surface_grid_t *memory,
                       unsigned capacity, const uint8_t (*earth)[SB_SURFACE_WIDTH]);
const sb_surface_grid_t *sb_surface_get(const sb_surface_pool_t *pool, uint32_t body);
sb_surface_grid_t *sb_surface_claim(sb_surface_pool_t *pool, uint32_t body,
                                    int atmospheric, int terrestrial);
void sb_surface_release(sb_surface_pool_t *pool, uint32_t body);

/* Paint a disc in body-fixed UV, adding a bowl and rim and returning the sum
 * of evaporated coverage (255 is the starting inventory of a full ocean cell).
 * angular_radius is in radians. cut and heat are in cell units. */
unsigned sb_surface_deposit(sb_surface_grid_t *grid, float u, float v,
                             float angular_radius, float cut, float heat);

/* One diffusion / cooling update at the caller's fixed cadence. Atmospheric
 * grids use a longer tick for the zonal flow. Expired grids release themselves. */
void sb_surface_step(sb_surface_grid_t *grid, float baseline_k, float seconds);

static inline unsigned sb_surface_row_q(unsigned v)
{
    return ((uint16_t)v * (SB_SURFACE_HEIGHT - 1u)) >> 8;
}

static inline unsigned sb_surface_visible_cell(const sb_surface_grid_t *grid,
                                                 unsigned u, unsigned v)
{
    const unsigned row = sb_surface_row_q(v) >> 8;
    const unsigned col = (uint16_t)u >> 10;
    /* Relief normals also read one cell beyond each bilinear tap. */
    const unsigned west = (col - 1u) & (SB_SURFACE_WIDTH - 1u);
    const unsigned east = (col + 2u) & (SB_SURFACE_WIDTH - 1u);
    const unsigned mask = (1u << (west >> 2)) | (1u << (east >> 2));
    const unsigned north = row ? row - 1u : row;
    const unsigned south = row + 2u < SB_SURFACE_HEIGHT ? row + 2u : row + 1u;
    return (grid->marked[north] | grid->marked[row] |
            grid->marked[row + 1u] | grid->marked[south]) & mask;
}

/* u wraps, v clamps at the south pole. Inputs use the renderer UV convention
 * (unsigned Q16). Relief normals interpolate centered slopes at the same taps. */
sb_surface_sample_t sb_surface_sample(const sb_surface_grid_t *grid,
                                      unsigned u, unsigned v);

#endif
