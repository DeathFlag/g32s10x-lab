#ifndef SANDBOX_ORBIT_H
#define SANDBOX_ORBIT_H

#include "sandbox_sim.h"

#define SB_PREDICTION_STEPS 84u

typedef enum {
    SB_ORBIT_CLOSED, SB_ORBIT_ELLIPTIC, SB_ORBIT_IMPACT, SB_ORBIT_ESCAPE
} sb_orbit_kind_t;

typedef struct {
    sb_vec3_t points[SB_PREDICTION_STEPS + 1u];
    unsigned count;
    sb_orbit_kind_t kind;
    float dt;
} sb_prediction_t;

void sb_predict_orbit(const sb_world_t *world, sb_vec3_t position, sb_vec3_t velocity,
                      float mass, sb_prediction_t *prediction);
void sb_predict_orbit_ammo(const sb_world_t *world, sb_vec3_t position, sb_vec3_t velocity,
                           sb_ammo_t ammo, sb_prediction_t *prediction);

#endif
