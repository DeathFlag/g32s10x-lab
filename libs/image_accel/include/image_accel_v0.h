#ifndef IMAGE_ACCEL_V0_H
#define IMAGE_ACCEL_V0_H

#include <stdint.h>

#define IMAGE_ACCEL_V0_MAX_PIXELS 4096U

/*
 * Call from one serialized V1 context after platform IRQ startup.
 * Initialization is nonblocking and returns 0 when ready or 1 while waiting.
 */
int image_accel_v0_init(void);

/*
 * Submit one packed RGB565 blend with per-pixel alpha in [0, 32].
 * Inputs are copied before return. Keep out valid until poll or discard
 * completes. A successful poll is the only operation that writes to out.
 */
int image_accel_v0_submit(const uint16_t *base, const uint16_t *target,
                          const uint8_t *alpha, uint16_t *out,
                          unsigned count, uint32_t *seq);

enum image_accel_v0_kernel {
    IMAGE_ACCEL_V0_KERNEL_BASELINE,
    IMAGE_ACCEL_V0_KERNEL_PACKED,
    IMAGE_ACCEL_V0_KERNEL_PACKED_BYTES,  /* Profile the old V1 byte-copy transport. */
    IMAGE_ACCEL_V0_KERNEL_BASELINE_BYTES,
};

typedef struct {
    uint32_t copy_in_us;
    uint32_t send_us;
    uint32_t turnaround_us;  /* Before send through matching DONE, including send. */
    uint32_t copy_out_us;
    uint32_t worker_cycles;  /* V0 kernel only, measured by the V0 cycle counter. */
} image_accel_v0_profile_t;

/* Profile on a worker supporting the profiling opcode. Poll as usual. */
int image_accel_v0_submit_profile(const uint16_t *base, const uint16_t *target,
                                 const uint8_t *alpha, uint16_t *out, unsigned count,
                                 enum image_accel_v0_kernel kernel, uint32_t *seq);
/* Read the latest completed profiled job after a successful poll. */
int image_accel_v0_get_profile(uint32_t seq, image_accel_v0_profile_t *profile);

/* Return 0 on completion, 1 while working, or a negative SDK error. */
int image_accel_v0_poll(uint32_t seq);

/* Release the caller output immediately, then drain the V0 reply internally. */
int image_accel_v0_discard(uint32_t seq);

#endif
