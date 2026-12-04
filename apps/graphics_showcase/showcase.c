#include "showcase.h"

#include <stdbool.h>
#include <string.h>

extern const uint16_t showcase_matte[];

const graphics565_surface_t *showcase_background(void)
{
    /* This descriptor is exposed only for reading or background restoration. */
    static const graphics565_surface_t matte = {
        .pixels = (uint16_t *)showcase_matte,
        .pixel_count = SHOWCASE_WIDTH * SHOWCASE_HEIGHT,
        .width = SHOWCASE_WIDTH,
        .height = SHOWCASE_HEIGHT,
        .stride = SHOWCASE_WIDTH,
    };
    return &matte;
}

static int draw(uint16_t *pixels, uint32_t stride, uint32_t phase, int steer,
                graphics3d_mode_t mode, showcase_fx_backend_t backend,
                showcase_scene_lights_t *previous, showcase_draw_stats_t *stats,
                bool copy_matte, graphics565_damage_t *damage)
{
    if (!pixels || stride < SHOWCASE_WIDTH || !previous || !stats)
        return -1;
    if (damage)
        damage->count = 0;
    showcase_scene_stats_t geometry = {0};
    showcase_scene_lights_t current = {0};
    showcase_fx_light_t lights[SHOWCASE_SCENE_MAX_LIGHTS];
    const unsigned count = previous->count;
    for (unsigned i = 0; i < count; ++i) {
        const showcase_scene_light_t light = previous->items[i];
        const unsigned red = light.color565 >> 11;
        const unsigned blue = light.color565 & 31U;
        lights[i] = (showcase_fx_light_t){light.x, light.y, light.intensity, red > blue};
    }

    const uint32_t start = showcase_now_us();
    showcase_fx_begin(lights, count, phase, backend);
    if (copy_matte) {
        if (stride == SHOWCASE_WIDTH) {
            memcpy(pixels, showcase_matte, SHOWCASE_WIDTH * SHOWCASE_HEIGHT * sizeof(*pixels));
        } else {
            for (unsigned y = 0; y < SHOWCASE_HEIGHT; ++y)
                memcpy(pixels + y * stride, showcase_matte + y * SHOWCASE_WIDTH,
                       SHOWCASE_WIDTH * sizeof(*pixels));
        }
    }
    showcase_fx_background_damage(pixels, stride, phase, damage);
    const uint32_t before_raster = showcase_now_us();
    const int rc = showcase_scene_draw(pixels, SHOWCASE_WIDTH, SHOWCASE_HEIGHT, stride,
                                       phase, steer, mode, &geometry, &current);
    const uint32_t after_raster = showcase_now_us();
    if (damage && !rc) {
        const graphics3d_rect_t bounds = geometry.bounds;
        graphics565_damage_add(damage,
                               (graphics565_rect_t){bounds.x, bounds.y, bounds.width, bounds.height},
                               SHOWCASE_WIDTH, SHOWCASE_HEIGHT);
    }
    showcase_fx_finish_damage(pixels, stride, &stats->effects, damage);
    stats->compose_us = before_raster - start + (showcase_now_us() - after_raster);
    stats->geometry_us = geometry.geometry_us;
    stats->raster_us = geometry.raster_us;
    stats->raster = geometry.raster;
    if (!rc)
        *previous = current;
    return rc;
}

int showcase_draw(uint16_t *pixels, uint32_t stride, uint32_t phase, int steer,
                  graphics3d_mode_t mode, showcase_fx_backend_t backend,
                  showcase_scene_lights_t *previous, showcase_draw_stats_t *stats)
{
    return draw(pixels, stride, phase, steer, mode, backend, previous, stats, true, NULL);
}

int showcase_draw_damage(uint16_t *pixels, uint32_t stride, uint32_t phase, int steer,
                         graphics3d_mode_t mode, showcase_fx_backend_t backend,
                         showcase_scene_lights_t *previous, showcase_draw_stats_t *stats,
                         graphics565_damage_t *damage)
{
    return draw(pixels, stride, phase, steer, mode, backend, previous, stats, false, damage);
}
