#include "garden_io.h"
#include "garden_board.h"
#include "os/os.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { IO_IDLE, IO_WORK, IO_DONE };
static unsigned state, available;
static struct {
    char directory[96];
    world_t world;
    garden_seed_t seed;
    uint32_t tag;
    uint16_t *pixels;
    garden_io_result_t result;
} job;

static void garden_io_main(void *unused)
{
    (void)unused;
    for (;;) {
        if (__atomic_load_n(&state, __ATOMIC_ACQUIRE) != IO_WORK) {
            os_msleep(4);
            continue;
        }
        garden_io_result_t *answer = &job.result;
        uint32_t start = garden_board_us();
        switch (answer->kind) {
        case GARDEN_IO_SAVE:
            answer->code = garden_store_save_in(job.directory, &job.world);
            snprintf(answer->detail, sizeof(answer->detail), "%s", garden_store_last_error());
            break;
        case GARDEN_IO_LOAD:
            answer->code = garden_store_load_in(job.directory, &job.world);
            snprintf(answer->detail, sizeof(answer->detail), "%s", garden_store_last_error());
            break;
        case GARDEN_IO_EXPORT:
            answer->code = garden_store_bmp(job.directory, job.pixels, GARDEN_WIDTH, GARDEN_HEIGHT,
                                            job.tag, answer->detail, sizeof(answer->detail));
            free(job.pixels);
            job.pixels = NULL;
            break;
        case GARDEN_IO_SAVE_SEED:
        case GARDEN_IO_LOAD_SEED:
            answer->code = garden_store_seed(job.directory, &job.seed, answer->kind == GARDEN_IO_SAVE_SEED);
            break;
        default:
            answer->code = -1;
            break;
        }
        answer->duration_us = garden_board_us() - start;
        __atomic_store_n(&state, IO_DONE, __ATOMIC_RELEASE);
    }
}

int garden_io_init(void)
{
    thread_ptr_t task = os_thread_create("plant_sd", 16384, garden_io_main, NULL);
    if (!task) return -1;
    available = 1;
    return 0;
}

int garden_io_busy(void)
{
    return __atomic_load_n(&state, __ATOMIC_ACQUIRE) != IO_IDLE;
}

int garden_io_submit(garden_io_kind_t kind, const char *dir, const world_t *world,
                     const garden_seed_t *seed, uint32_t tag)
{
    if (!available || garden_io_busy() || !dir || strlen(dir) >= sizeof(job.directory)) return -1;
    if (kind == GARDEN_IO_SAVE && !world) return -1;
    if (kind == GARDEN_IO_SAVE_SEED && !seed) return -1;
    if (kind == GARDEN_IO_EXPORT) {
        job.pixels = malloc((size_t)GARDEN_WIDTH * GARDEN_HEIGHT * sizeof(*job.pixels));
        if (!job.pixels || garden_board_capture(job.pixels) != 0) {
            free(job.pixels);
            job.pixels = NULL;
            return -2;
        }
    }
    if (world) job.world = *world;
    if (seed) job.seed = *seed;
    job.tag = tag;
    strcpy(job.directory, dir);
    memset(&job.result, 0, sizeof(job.result));
    job.result.kind = kind;
    __atomic_store_n(&state, IO_WORK, __ATOMIC_RELEASE);
    return 0;
}

int garden_io_take(garden_io_result_t *result, world_t *world, garden_seed_t *seed)
{
    if (__atomic_load_n(&state, __ATOMIC_ACQUIRE) != IO_DONE) return 0;
    *result = job.result;
    if (job.result.code == 0) {
        if (world && job.result.kind == GARDEN_IO_LOAD) *world = job.world;
        if (seed && job.result.kind == GARDEN_IO_LOAD_SEED) *seed = job.seed;
    }
    __atomic_store_n(&state, IO_IDLE, __ATOMIC_RELEASE);
    return 1;
}
