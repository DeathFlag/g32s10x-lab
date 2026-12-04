#ifndef PLANT_LIFE_AIE_H
#define PLANT_LIFE_AIE_H

#include "life_sim.h"

void life_gray_scott_vector(life_sim_t *sim, const life_preset_t *parameters);
const char *life_vector_name(void);
void life_lenia_vector_row(const float *data,unsigned n,unsigned y,unsigned radius,
                           const float *kernel,float *row);

void life_quantize_row(const float *source,uint8_t *dest,unsigned count);

#endif
