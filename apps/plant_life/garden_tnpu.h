#ifndef PLANT_GARDEN_TNPU_H
#define PLANT_GARDEN_TNPU_H

#include <stdint.h>
typedef struct {
    uint32_t quant_us, pack_us, cache_us, submit_us, wait_us, update_us;
    uint32_t jobs;
} garden_tnpu_stats_t;

int garden_tnpu_bench(void (*log)(const char *line), garden_tnpu_stats_t *last);

#endif
