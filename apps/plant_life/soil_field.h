#ifndef PLANT_SOIL_FIELD_H
#define PLANT_SOIL_FIELD_H

#include <stdint.h>

enum {
    SOIL_FIELD_WIDTH = 24, SOIL_FIELD_HEIGHT = 18,
    SOIL_FIELD_SIZE = SOIL_FIELD_WIDTH * SOIL_FIELD_HEIGHT,
    SOIL_FIELD_ALL = SOIL_FIELD_WIDTH
};

typedef struct {
    uint16_t cell[SOIL_FIELD_SIZE];
} plant_soil_field_t;

typedef struct {
    uint16_t evaporation, uptake, drainage;
} plant_soil_hour_t;

void plant_soil_fill(plant_soil_field_t *field, uint16_t moisture);
uint16_t plant_soil_water(plant_soil_field_t *field, unsigned column, uint16_t amount,
                          uint16_t capacity);
unsigned plant_soil_root_weight(unsigned extent, unsigned x, unsigned y);
uint16_t plant_soil_root_moisture(const plant_soil_field_t *field, unsigned extent);
plant_soil_hour_t plant_soil_advance(plant_soil_field_t *field, unsigned extent,
    uint16_t evaporation, uint16_t uptake, uint16_t retention, uint16_t diffusion,
    uint16_t drainage, uint16_t capacity);

#endif
