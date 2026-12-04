#ifndef GARDEN_TERRARIUM_H
#define GARDEN_TERRARIUM_H

#include <stdint.h>
#include "life_sim.h"
#include "soil_field.h"

#define HABITAT_W 440
#define HABITAT_H 490
#define HABITAT_X 20
#define HABITAT_Y 106
#define HABITAT_FIELD_X 12
#define HABITAT_FIELD_Y 12
#define HABITAT_FIELD_W 416
#define HABITAT_FIELD_H 411
#define HABITAT_SOIL_W SOIL_FIELD_WIDTH
#define HABITAT_SOIL_H SOIL_FIELD_HEIGHT

typedef struct {
    uint8_t plant;
    uint8_t stage;
    uint8_t bolted;
    float canopy;
    float emergence;
    float fruit_progress;
    float bolt_progress;
    uint32_t traits_seed;
    uint16_t fruit_picked;
    uint8_t uptake_extent;
    uint16_t waterlog_at;
    uint8_t health;
    uint8_t droop;
    uint8_t fruit;
    uint8_t daylight;
    uint8_t root_view;
    uint8_t life_view;
    uint8_t zoom;
    float yaw;
} habitat_view_t;

typedef plant_soil_field_t habitat_soil_t;
typedef struct { int left, top, right, bottom; } habitat_rect_t;

void habitat_seed_life(life_sim_t *life, uint32_t seed);
void habitat_bake(const habitat_view_t *view);
void habitat_compose(const life_sim_t *life, const habitat_soil_t *soil, int root_view);
void habitat_compose_showcase(const life_sim_t *life,int pattern_changed);
const uint16_t *habitat_pixels(void);
const uint16_t *habitat_baked_pixels(void);
#if defined(GARDEN_IMAGE_ACCEL)
int habitat_glass_bench(unsigned samples,void (*log)(const char *));
#endif
habitat_rect_t habitat_damage(void);
void habitat_fill_surround(uint16_t *pixels,unsigned width,unsigned height,unsigned top);
int habitat_root_touch_to_pot(int x,int y,uint8_t *column);
int habitat_touch_to_grid(int x, int y, unsigned grid, uint16_t *gx, uint16_t *gy);

#endif
