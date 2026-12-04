#ifndef IMAGE_ACCEL_H
#define IMAGE_ACCEL_H

#include <stddef.h>
#include <stdint.h>

enum image_accel_engine { IMAGE_ACCEL_CPU, IMAGE_ACCEL_V0, IMAGE_ACCEL_TNPU };
enum image_accel_op { IMAGE_ACCEL_BLEND565, IMAGE_ACCEL_FILTER3, IMAGE_ACCEL_FILTER_BANK3 };

enum {
    IMAGE_ACCEL_BLEND_MAX = 4096,
    IMAGE_ACCEL_FILTER_EDGE = 32,
    IMAGE_ACCEL_FILTER_BANK_MAX = 64,
    IMAGE_ACCEL_PENDING = 1,
    IMAGE_ACCEL_INVALID = -1,
    IMAGE_ACCEL_BUSY = -2,
    IMAGE_ACCEL_UNAVAILABLE = -3,
    IMAGE_ACCEL_FAILED = -4,
};

typedef struct {
    const uint16_t *base, *tint;
    const uint8_t *alpha; /* Values 0..32, one per pixel. */
    uint16_t *out;
    unsigned count;
} image_accel_blend_t;

typedef struct {
    const uint8_t *input;
    uint8_t *out;
    size_t input_stride, output_stride;
    int8_t kernel[9]; /* U8 result = saturate(128 + correlation), with zero padding. */
} image_accel_filter_t;

typedef struct {
    const uint8_t *input;
    uint8_t *out;
    size_t input_stride, output_stride;
    const int8_t *kernels; /* Row-major weights [count][9]. */
    uint8_t count;         /* Interleaved output [32][32][count]. */
} image_accel_filter_bank_t;

typedef struct {
    enum image_accel_engine engine;
    enum image_accel_op operation;
    union {
        image_accel_blend_t blend;
        image_accel_filter_t filter;
        image_accel_filter_bank_t bank;
    } work;
} image_accel_job_t;

typedef struct {
    enum image_accel_engine engine;
    uint32_t submit_us, elapsed_us;
} image_accel_result_t;

/* Single device session. The owner task calls submit/poll/close.
 * Coordinate exclusive TNPU access with other SDK clients. */
int image_accel_open(void);
int image_accel_close(void);

/* Poll engine initialization before submitting work. */
int image_accel_ready(enum image_accel_engine engine);

/* Run the SDK fixture with independent native golden output. */
int image_accel_tnpu_check(void);

/* Preserve input/output ownership until the ticket is reaped by poll.
 * A pending poll never cancels the work. Rejected jobs may be retried on CPU. */
int image_accel_submit(const image_accel_job_t *job,uint32_t *ticket);
int image_accel_poll(uint32_t ticket,image_accel_result_t *result);
/* Discard output. Pending means the same ticket must be checked again. */
int image_accel_discard(uint32_t ticket);
void image_accel_blend_cpu(const image_accel_blend_t *job);
void image_accel_filter_cpu(const image_accel_filter_t *job);
void image_accel_filter_bank_cpu(const image_accel_filter_bank_t *job);

#endif
