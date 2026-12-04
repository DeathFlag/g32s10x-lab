#ifndef MOUNTAIN_STORE_H
#define MOUNTAIN_STORE_H
#include "mountain_sim.h"
bool mountain_store_start(mountain_sim_t *world);
bool mountain_store_request(const mountain_sim_t *world);
void mountain_store_status(void);
#endif
