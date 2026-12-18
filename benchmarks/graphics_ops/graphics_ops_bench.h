#ifndef GRAPHICS_OPS_BENCH_H
#define GRAPHICS_OPS_BENCH_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Host / board portable benchmark interface.
 * No hardware access, no OS calls, no dynamic allocation, no floating point.
 * The caller owns the microsecond clock and CSV/reporting sink.
 */
typedef struct {
    unsigned sample;       /* 0 for verify rows, 0..samples-1 for timed rows */
    const char *phase;     /* "verify" or "timed" */
    const char *case_id;
    const char *op;
    const char *backend;
    unsigned width, height;
    /* Destination row pitch in elements (pixels; bytes for RGB888 output). */
    unsigned pitch;
    /* Source row pitch in RGB565 pixels (0 when not applicable). */
    unsigned src_pitch;
    unsigned x, y, rect_w, rect_h;
    unsigned align_bytes;  /* guaranteed alignment of the primary pixel pointer */
    /* Logical target-region byte bound (width * height * element size for the
     * case rectangle); a benchmark workload measure, not actual memory-write
     * traffic (e.g. depth clears write depth only, opacity 0 writes nothing). */
    uint32_t effective_bytes;
    uint32_t elapsed_us;
    uint32_t checksum;
    int check_ok;
} graphics_ops_result_t;

/* Return a free-running microsecond counter; only uint32_t differences are used. */
typedef uint32_t (*graphics_ops_clock_us_fn)(void *user);
typedef void (*graphics_ops_result_fn)(void *user, const graphics_ops_result_t *result);
typedef void (*graphics_ops_text_fn)(void *user, const char *line);

/*
 * Run every fixed case once for independent golden verification outside timing,
 * then collect "samples" timed samples per case. Returns 0 when all checks pass.
 * Static working set is below 6 MiB (compile-time asserted). Call stack use is
 * not fixed here and varies with toolchain, optimization level and call path;
 * verify it for the target toolchain and provide a generous stack covering the
 * benchmark call tree, library calls and the callbacks.
 */
int graphics_ops_run(uint32_t samples, graphics_ops_clock_us_fn clock_us,
                     graphics_ops_result_fn emit, void *user);

/*
 * Board/portable entry adapter: same benchmark and schema as host_main.c,
 * writing CSV lines through a text callback. No stdio, malloc, or SDK symbols.
 */
int graphics_ops_board_run(uint32_t samples, graphics_ops_clock_us_fn clock_us,
                           graphics_ops_text_fn text, void *user);

/* Reusable scalar baselines, explicitly without hardware acceleration. */
void graphics_ops_rotate_rgb565_scalar(uint16_t *dst, unsigned dst_pitch,
                                       const uint16_t *src, unsigned src_pitch,
                                       unsigned width, unsigned height,
                                       unsigned rotation_degrees);
void graphics_ops_rgb565_to_rgb888_scalar(uint8_t *dst, unsigned dst_pitch_bytes,
                                          const uint16_t *src, unsigned src_pitch,
                                          unsigned width, unsigned height);

#ifdef __cplusplus
}
#endif

#endif
