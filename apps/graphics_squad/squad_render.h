#ifndef GRAPHICS_SQUAD_RENDER_H
#define GRAPHICS_SQUAD_RENDER_H

#include "graphics3d.h"
#include "squad_sim.h"
#include "squad_particles.h"

enum { SQUAD_WIDTH = 480, SQUAD_HEIGHT = 854, SQUAD_LIGHTS = 24 };

typedef struct {
    int16_t x, y;
    uint8_t strength, warm;
} squad_light_t;

typedef struct {
    squad_light_t lights[SQUAD_LIGHTS];
    unsigned light_count, v0_rendered, cpu_particles;
    squad_particles_timing_t particle_timing;
    graphics3d_stats_t raster;
    uint32_t background_us, arena_us, actors_us, effects_us, hud_us;
} squad_render_stats_t;

typedef void (*squad_light_begin_t)(const squad_light_t *lights, unsigned count, uint32_t frame);
typedef void (*squad_light_finish_t)(uint16_t *pixels, unsigned stride);

int squad_render(uint16_t *pixels, unsigned stride, const squad_sim_t *sim,
                 squad_render_stats_t *stats, squad_light_begin_t begin,
                 squad_light_finish_t finish, bool use_v0);
bool squad_screen_ground(const squad_sim_t *sim, unsigned x, unsigned y, float *wx, float *wz);
uint32_t squad_now_us(void);

#endif
