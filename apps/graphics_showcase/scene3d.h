#ifndef GRAPHICS_SHOWCASE_SCENE3D_H
#define GRAPHICS_SHOWCASE_SCENE3D_H

#include "graphics3d.h"

#include <stdint.h>

#define SHOWCASE_WIDTH 480U
#define SHOWCASE_HEIGHT 854U
#define SHOWCASE_SCENE_MAX_LIGHTS 12U

typedef struct {
    int16_t x, y;
    uint16_t color565, depth;
    uint8_t intensity;
} showcase_scene_light_t;

typedef struct {
    unsigned count;
    showcase_scene_light_t items[SHOWCASE_SCENE_MAX_LIGHTS];
} showcase_scene_lights_t;

typedef struct {
    uint32_t geometry_us, raster_us;
    graphics3d_stats_t raster;
    graphics3d_rect_t bounds; /* Clipped bounds of all submitted triangles. */
} showcase_scene_stats_t;

/* Called once before drawing. Draw updates the caller's existing color plane. */
void showcase_scene_init(void);
int showcase_scene_draw(uint16_t *pixels, uint32_t width, uint32_t height, uint32_t stride,
                        uint32_t frame, int steer, graphics3d_mode_t mode,
                        showcase_scene_stats_t *stats, showcase_scene_lights_t *lights);
uint32_t showcase_now_us(void);

#endif
