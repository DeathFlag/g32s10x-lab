#ifndef GARDEN_SHOWCASE_H
#define GARDEN_SHOWCASE_H

#include "habitat.h"
#include "plant_sim.h"

typedef struct {
    plant_pot_t pot;
    plant_soil_field_t soil;
    plant_env_t climate;
    uint32_t rng, traits_seed, clock_us, age_us, turn_us, plants;
    int (*entropy)(uint32_t *value);
    uint16_t mature_hours;
    uint8_t speed, rotate, pattern;
    float prior_canopy, canopy, prior_fruit, prior_bolt;
} garden_showcase_t;

void garden_showcase_start(garden_showcase_t *show,uint32_t seed);
void garden_showcase_start_seeded(garden_showcase_t *show,uint32_t seed,int (*entropy)(uint32_t *));
void garden_showcase_set_speed(garden_showcase_t *show,uint8_t speed);
void garden_showcase_update(garden_showcase_t *show,uint32_t elapsed_us);
void garden_showcase_hour(garden_showcase_t *show);
void garden_showcase_pose(const garden_showcase_t *show,habitat_view_t *pose);

#endif
