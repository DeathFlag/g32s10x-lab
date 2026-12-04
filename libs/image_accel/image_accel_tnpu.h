#ifndef IMAGE_ACCEL_TNPU_H
#define IMAGE_ACCEL_TNPU_H

#include <stddef.h>
#include <stdint.h>

#define IMAGE_ACCEL_TNPU_TILE 32U
#define IMAGE_ACCEL_TNPU_BANK_MAX 64U
#define IMAGE_ACCEL_TNPU_ERROR (-1)
#define IMAGE_ACCEL_TNPU_BUSY (-2)
#define IMAGE_ACCEL_TNPU_PENDING 1

typedef struct {
    uint32_t prepare_us;     /* Layout, weights and cache maintenance. */
    uint32_t submit_us;      /* Completion sentinel and middleware submission. */
    uint32_t completion_us;  /* Submission to observed completion, incl. submit_us. */
    uint32_t collect_us;     /* Result cache, validation or output conversion. */
    uint32_t edge_us;        /* CPU staging of exact edges, possibly during completion. */
} image_accel_tnpu_times_t;

/*
 * Single outstanding native 32x32 U8 plane. Coefficients are signed row-major
 * 3x3 cross-correlation, input zero 0, output clamp(sum + 128, 0, 255).
 * Strides are in bytes. The plane has zero padding; the perimeter is computed
 * with the same scalar formula from the preserved input and the interior is
 * native TNPU. submit consumes the source before returning.
 *
 * wait(..., 0) polls and returns IMAGE_ACCEL_TNPU_PENDING when unfinished.
 * A timed-out wait leaves the original submission and buffers intact.
 */
int image_accel_tnpu_submit(const uint8_t *src, size_t stride, const int8_t kernel[9]);
int image_accel_tnpu_wait(uint8_t *dst, size_t stride, unsigned timeout_ms);

/*
 * One input plane, 1..64 filters in kernels[count][9], and a fully interleaved
 * destination [32][32][count]. Identical arithmetic and edge policy to gray.
 * Source stride >= 32. Destination row stride >= 32 * count, in bytes.
 */
int image_accel_tnpu_bank_submit(const uint8_t *src, size_t stride, const int8_t *kernels,
                                uint8_t count);
int image_accel_tnpu_bank_wait(uint8_t *dst, size_t stride, unsigned timeout_ms);

/* Original 64-channel SDK fixture with independent golden bytes and guards. */
int image_accel_tnpu_fixture_submit(void);
int image_accel_tnpu_fixture_wait(unsigned timeout_ms);
int image_accel_tnpu_selftest(void);
int image_accel_tnpu_last_times(image_accel_tnpu_times_t *times);

/* Diagnostic A/B switch. Default 0 enables staged edges and aligned unpack.
 * Use 1 for the original scalar-edge and byte-copy reference path. Set only while idle. */
int image_accel_tnpu_set_reference_collect(int enabled);

/*
 * Wait or poll for the outstanding job, discard its output, and return 0
 * once its slot may be safely reused. A deadline or unknown state preserves
 * that slot. No per-job cancellation is provided by the TNPU middleware.
 */
int image_accel_tnpu_discard(unsigned timeout_ms);

/* Releases the module's memory/library only while idle. */
void image_accel_tnpu_release(void);

#endif
