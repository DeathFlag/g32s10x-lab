#ifndef PLANT_LIFE_LENIA_H
#define PLANT_LIFE_LENIA_H

#include "life_sim.h"

typedef struct { uint32_t conv_us, growth_us, pack_us; } life_lenia_timings_t;
void life_lenia_timing(uint32_t (*clock)(void), life_lenia_timings_t *timing);
const float *life_lenia_weights(unsigned radius);
void life_lenia_reference(life_sim_t *sim, float moisture, float light);
int life_lenia_fft_slice(life_sim_t *sim, unsigned rows, float moisture, float light);
void life_lenia_abort(void);
void life_lenia_release(void);

#endif
