#ifndef EXAMPLE_TIME_H
#define EXAMPLE_TIME_H
#include <time.h>
#include <stdint.h>

/* CPU time on a single-threaded host. */
static inline uint64_t sys_time_get_us(void)
{
    return (uint64_t)clock() * 1000000ULL / CLOCKS_PER_SEC;
}
#endif
