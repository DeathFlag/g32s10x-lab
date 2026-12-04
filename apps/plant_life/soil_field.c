#include "soil_field.h"

enum { SURFACE_WATER_ROWS = 3 };

static unsigned minimum(unsigned a, unsigned b) { return a < b ? a : b; }
static unsigned distance(unsigned a, unsigned b) { return a > b ? a - b : b - a; }

void plant_soil_fill(plant_soil_field_t *field, uint16_t moisture)
{
    for (unsigned i = 0; i < SOIL_FIELD_SIZE; i++) field->cell[i] = moisture;
}

uint16_t plant_soil_water(plant_soil_field_t *field, unsigned column, uint16_t amount,
                          uint16_t capacity)
{
    unsigned added = 0;
    if (column == SOIL_FIELD_ALL) {
        for (unsigned i = 0; i < SOIL_FIELD_SIZE; i++) {
            unsigned before = field->cell[i];
            unsigned after = minimum(before + amount, capacity);
            field->cell[i] = (uint16_t)after;
            added += after - before;
        }
    } else if (column < SOIL_FIELD_WIDTH) {
        for (unsigned y = 0; y < SURFACE_WATER_ROWS; y++) {
            for (unsigned x = 0; x < SOIL_FIELD_WIDTH; x++) {
                unsigned d = distance(x, column);
                if (d > 5) continue;
                unsigned at = y * SOIL_FIELD_WIDTH + x;
                unsigned before = field->cell[at];
                unsigned dose = (unsigned)amount * (6U - d) * (SURFACE_WATER_ROWS - y) / 9U;
                unsigned after = minimum(before + dose, capacity);
                field->cell[at] = (uint16_t)after;
                added += after - before;
            }
        }
    }
    return (uint16_t)((added + SOIL_FIELD_SIZE - 1U) / SOIL_FIELD_SIZE);
}

unsigned plant_soil_root_weight(unsigned extent, unsigned x, unsigned y)
{
    unsigned spread = 2U + minimum(extent, 100U) / 14U;
    unsigned depth = 3U + minimum(extent, 100U) / 9U;
    unsigned d = distance(2U * x, SOIL_FIELD_WIDTH - 1U);
    if (d > 2U * spread || y >= depth) return 0;
    return (2U * spread + 1U - d) * (depth - y);
}

uint16_t plant_soil_root_moisture(const plant_soil_field_t *field, unsigned extent)
{
    unsigned sum = 0, weights = 0;
    for (unsigned y = 0; y < SOIL_FIELD_HEIGHT; y++) {
        for (unsigned x = 0; x < SOIL_FIELD_WIDTH; x++) {
            unsigned weight = plant_soil_root_weight(extent, x, y);
            sum += weight * field->cell[y * SOIL_FIELD_WIDTH + x];
            weights += weight;
        }
    }
    return (uint16_t)((sum + weights / 2U) / weights);
}

static void transfer(const uint16_t *source, int16_t *change, unsigned from, unsigned to,
                     uint16_t diffusion, unsigned fall)
{
    int flux = (((int)source[from] - source[to]) * diffusion) / 1000 + (int)fall;
    change[from] -= (int16_t)flux;
    change[to] += (int16_t)flux;
}

plant_soil_hour_t plant_soil_advance(plant_soil_field_t *field, unsigned extent,
    uint16_t evaporation, uint16_t uptake, uint16_t retention, uint16_t diffusion,
    uint16_t drainage, uint16_t capacity)
{
    int16_t change[SOIL_FIELD_SIZE] = {0};
    unsigned total_evap = 0, total_uptake = 0, total_drainage = 0;
    for (unsigned y = 0; y < SOIL_FIELD_HEIGHT; y++) {
        for (unsigned x = 0; x < SOIL_FIELD_WIDTH; x++) {
            unsigned at = y * SOIL_FIELD_WIDTH + x;
            if (x + 1U < SOIL_FIELD_WIDTH)
                transfer(field->cell, change, at, at + 1U, diffusion, 0);
            if (y + 1U < SOIL_FIELD_HEIGHT) {
                unsigned water = field->cell[at];
                unsigned excess = water > retention ? water - retention : 0;
                transfer(field->cell, change, at, at + SOIL_FIELD_WIDTH, diffusion, excess / 16U);
            }
        }
    }
    for (unsigned y = 0; y < SOIL_FIELD_HEIGHT; y++) {
        for (unsigned x = 0; x < SOIL_FIELD_WIDTH; x++) {
            unsigned at = y * SOIL_FIELD_WIDTH + x;
            int after_flow = (int)field->cell[at] + change[at];
            unsigned water = after_flow > 0 ? (unsigned)after_flow : 0;
            unsigned evaporated = minimum(water, evaporation);
            water -= evaporated;
            unsigned absorbed = plant_soil_root_weight(extent, x, y) ? minimum(water, uptake) : 0;
            water -= absorbed;
            unsigned drained = water > retention ? (water - retention) * drainage / 1000U : 0;
            water -= drained;
            unsigned kept = minimum(water, capacity);
            field->cell[at] = (uint16_t)kept;
            total_evap += evaporated;
            total_uptake += absorbed;
            total_drainage += drained + water - kept;
        }
    }
    return (plant_soil_hour_t){
        (uint16_t)(total_evap / SOIL_FIELD_SIZE),
        (uint16_t)(total_uptake / SOIL_FIELD_SIZE),
        (uint16_t)(total_drainage / SOIL_FIELD_SIZE)
    };
}
