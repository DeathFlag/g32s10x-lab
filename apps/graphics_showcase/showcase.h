#ifndef GRAPHICS_SHOWCASE_H
#define GRAPHICS_SHOWCASE_H

#include "effects.h"
#include "scene3d.h"

typedef struct {
    uint32_t compose_us, geometry_us, raster_us;
    graphics3d_stats_t raster;
    showcase_fx_stats_t effects;
} showcase_draw_stats_t;

const graphics565_surface_t *showcase_background(void);

/* The native matte is already restored in pixels. Damage is the output list.
 * Background restore time is measured by the lease owner. */
int showcase_draw_damage(uint16_t *pixels, uint32_t stride, uint32_t phase, int steer,
                         graphics3d_mode_t mode, showcase_fx_backend_t backend,
                         showcase_scene_lights_t *previous, showcase_draw_stats_t *stats,
                         graphics565_damage_t *damage);

int showcase_draw(uint16_t *pixels, uint32_t stride, uint32_t phase, int steer,
                  graphics3d_mode_t mode, showcase_fx_backend_t backend,
                  showcase_scene_lights_t *previous, showcase_draw_stats_t *stats);

#endif
