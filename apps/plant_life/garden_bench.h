#ifndef PLANT_GARDEN_BENCH_H
#define PLANT_GARDEN_BENCH_H

#include <stdint.h>
#include "life_sim.h"
#include "world.h"

typedef uint32_t (*garden_bench_clock_t)(void);
typedef void (*garden_bench_log_t)(const char *line);

typedef struct {
    uint32_t digest, events, harvest, sold, coins;
    uint32_t hour_p50, hour_p95, hour_max;
    uint32_t day;
} garden_replay_t;

int garden_bench_replay(garden_replay_t *out, garden_bench_clock_t clock, garden_bench_log_t log);
int garden_bench_life(life_sim_t *sim, garden_bench_clock_t clock, garden_bench_log_t log,
                      int lenia_only);

#endif
