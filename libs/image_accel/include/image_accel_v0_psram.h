#ifndef IMAGE_ACCEL_V0_PSRAM_H
#define IMAGE_ACCEL_V0_PSRAM_H

#include <stdint.h>

typedef struct {
    uint16_t *base;
    uint16_t *target;
    uint8_t *alpha;
    const uint16_t *out;
    unsigned capacity;
} image_accel_v0_psram_buffers_t;

/*
 * Experimental, single serialized V1 owner. Ready verifies repeated
 * bidirectional writes across a dedicated, uncached V0 PSRAM window.
 * All calls return 0 on success, 1 for pending, or a negative SDK error.
 */
int image_accel_v0_psram_ready(uint32_t *probe_us);
int image_accel_v0_psram_buffers(image_accel_v0_psram_buffers_t *buffers);

/*
 * Write inputs directly into the provided arena before submitting. Keep
 * hands off all arena buffers until matching poll/discard completes.
 * If submission fails, obtain buffers again before writing more data.
 */
int image_accel_v0_psram_submit(unsigned count, uint32_t *seq);
int image_accel_v0_psram_poll(uint32_t seq);
int image_accel_v0_psram_discard(uint32_t seq);

#endif
