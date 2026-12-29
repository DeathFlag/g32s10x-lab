#ifndef MOUNTAIN_RAYS_H
#define MOUNTAIN_RAYS_H
#include "mountain_sim.h"
#include "mountain_ray_wire.h"

typedef struct {
    uint8_t direct, ambient, green;
    uint16_t reflection;
} mtn_surface_light_t;
typedef struct {
    uint32_t submitted, v0, tnpu, applied, failures, cycles, rays, hits, refl_hits, refl_sky;
    uint32_t v0_us, filter_us, phase_mask, filtered_cells, retries;
    uint32_t cpu_tiles, cpu_filters, cpu_us;
} mtn_ray_stats_t;
void mountain_rays_begin(const mountain_sim_t *sim, mtn_vec3_t key, mtn_vec3_t eye,
                         const uint8_t low[3], const uint8_t high[3], unsigned key_strength);
const mtn_surface_light_t *mountain_rays_collect(void);
void mountain_rays_set(unsigned quality);
unsigned mountain_rays_quality(void);
int mountain_rays_ore(mtn_vec3_t *position, float *radius, const uint16_t **colors);
const mtn_ray_stats_t *mountain_rays_stats(void);
#endif
