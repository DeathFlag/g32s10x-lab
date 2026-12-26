#ifndef GRAPHICS_LAB_SCENE_H
#define GRAPHICS_LAB_SCENE_H

#include "graphics3d.h"
#include <stdint.h>

#define LAB_WIDTH 480U
#define LAB_HEIGHT 854U
#define LAB_SHOT_WIDTH (LAB_WIDTH/2U)
#define LAB_SHOT_HEIGHT (LAB_HEIGHT/2U)

typedef struct {
    uint32_t compose_us, geometry_us, raster_us, overlay_us;
    graphics3d_stats_t raster;
} lab_draw_stats_t;

void lab_scene_init(void);
int lab_scene_draw(uint16_t *pixels, uint32_t width, uint32_t height, uint32_t stride,
                   uint32_t frame, int steer, unsigned paused, int mode, lab_draw_stats_t *stats);
uint32_t lab_now_us(void);
#endif
