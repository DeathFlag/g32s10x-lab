#ifndef PLANT_GARDEN_IO_H
#define PLANT_GARDEN_IO_H

#include "garden_store.h"

typedef enum {
    GARDEN_IO_NONE = 0,
    GARDEN_IO_SAVE, GARDEN_IO_LOAD, GARDEN_IO_EXPORT,
    GARDEN_IO_SAVE_SEED, GARDEN_IO_LOAD_SEED
} garden_io_kind_t;

typedef struct {
    garden_io_kind_t kind;
    int code;
    uint32_t duration_us;
    char detail[64];
} garden_io_result_t;

/* Submit and take are called by the garden task. Disk access runs on its own task. */
int garden_io_init(void);
int garden_io_submit(garden_io_kind_t kind, const char *dir, const world_t *world,
                     const garden_seed_t *seed, uint32_t tag);
int garden_io_busy(void);
int garden_io_take(garden_io_result_t *result, world_t *world, garden_seed_t *seed);

#endif
