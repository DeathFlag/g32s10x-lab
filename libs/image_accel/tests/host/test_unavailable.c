#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "image_accel.h"
#include "mock_backends.h"
#include "../../image_accel.c"

static int checks;
static int failures;

#define CHECK(expr) do { \
    ++checks; \
    if (!(expr)) { \
        ++failures; \
        printf("FAIL line %d: %s\n", __LINE__, #expr); \
    } \
} while (0)

int main(void)
{
    mock_reset();
    memset(slots, 0, sizeof(slots));
    next_ticket = 0;
    __atomic_store_n(&opened, 0U, __ATOMIC_RELAXED);

    CHECK(image_accel_open() == 0);
    CHECK(image_accel_ready(IMAGE_ACCEL_CPU) == 0);
    CHECK(image_accel_ready(IMAGE_ACCEL_V0) == IMAGE_ACCEL_UNAVAILABLE);
    CHECK(image_accel_ready(IMAGE_ACCEL_TNPU) == IMAGE_ACCEL_UNAVAILABLE);
    CHECK(image_accel_tnpu_check() == IMAGE_ACCEL_UNAVAILABLE);

    enum { N = 4, EDGE = IMAGE_ACCEL_FILTER_EDGE };
    uint16_t base[N] = {0x1111U, 0x2222U, 0x3333U, 0x4444U};
    uint16_t tint[N] = {0x5555U, 0x6666U, 0x7777U, 0x8888U};
    uint16_t out[N];
    uint8_t alpha[N] = {0, 11, 22, 32};
    uint16_t gold[N];
    memset(out, 0xa5, sizeof(out));
    for (unsigned i = 0; i < N; ++i) {
        const unsigned inverse = 32U - alpha[i];
        const unsigned rb = ((base[i] & 0xf81fU) * inverse + (tint[i] & 0xf81fU) * alpha[i]) >> 5;
        const unsigned green = ((base[i] & 0x07e0U) * inverse + (tint[i] & 0x07e0U) * alpha[i]) >> 5;
        gold[i] = (uint16_t)((rb & 0xf81fU) | (green & 0x07e0U));
    }
    image_accel_job_t job = {0};
    job.engine = IMAGE_ACCEL_V0;
    job.operation = IMAGE_ACCEL_BLEND565;
    job.work.blend = (image_accel_blend_t){base, tint, alpha, out, N};
    uint32_t ticket = 0xfeedbeefU;
    CHECK(image_accel_submit(&job, &ticket) == IMAGE_ACCEL_UNAVAILABLE);
    CHECK(ticket == 0xfeedbeefU);
    CHECK(mock.v0_submit_calls == 0);
    for (unsigned i = 0; i < N; ++i) CHECK(out[i] == 0xa5a5U);
    CHECK(slots[0].ticket == 0 && slots[1].ticket == 0 && slots[2].ticket == 0);

    job.engine = IMAGE_ACCEL_CPU;
    ticket = 0xfeedbeefU;
    CHECK(image_accel_submit(&job, &ticket) == 0);
    CHECK(ticket != 0);
    CHECK(image_accel_poll(ticket, NULL) == 0);
    for (unsigned i = 0; i < N; ++i) CHECK(out[i] == gold[i]);

    job.engine = IMAGE_ACCEL_V0;
    job.work.blend.out = base + 1;
    ticket = 0xfeedbeefU;
    CHECK(image_accel_submit(&job, &ticket) == IMAGE_ACCEL_INVALID);
    CHECK(ticket == 0xfeedbeefU);
    job.work.blend.out = out;

    static uint8_t input[EDGE * EDGE], filtered[EDGE * EDGE], filter_gold[EDGE * EDGE];
    static int8_t kernel[9] = {-1, 0, 1, -2, 0, 2, -1, 0, 1};
    for (unsigned i = 0; i < sizeof(input); ++i) input[i] = (uint8_t)(i * 31U + 9U);
    memset(filtered, 0x5a, sizeof(filtered));
    memset(filter_gold, 0x5a, sizeof(filter_gold));
    image_accel_filter_t reference = {input, filter_gold, EDGE, EDGE, {0}};
    memcpy(reference.kernel, kernel, sizeof(kernel));
    image_accel_filter_cpu(&reference);

    job.engine = IMAGE_ACCEL_TNPU;
    job.operation = IMAGE_ACCEL_FILTER3;
    job.work.filter = (image_accel_filter_t){input, filtered, EDGE, EDGE, {0}};
    memcpy(job.work.filter.kernel, kernel, sizeof(kernel));
    ticket = 0xfeedbeefU;
    CHECK(image_accel_submit(&job, &ticket) == IMAGE_ACCEL_UNAVAILABLE);
    CHECK(ticket == 0xfeedbeefU);
    CHECK(mock.tnpu_submit_calls == 0);
    for (unsigned i = 0; i < sizeof(filtered); ++i) CHECK(filtered[i] == 0x5a);
    CHECK(slots[0].ticket == 0 && slots[1].ticket == 0 && slots[2].ticket == 0);

    job.engine = IMAGE_ACCEL_CPU;
    CHECK(image_accel_submit(&job, &ticket) == 0);
    CHECK(image_accel_poll(ticket, NULL) == 0);
    CHECK(memcmp(filtered, filter_gold, sizeof(filtered)) == 0);

    static uint8_t bank_out[EDGE * EDGE * 2], bank_gold[EDGE * EDGE * 2];
    static int8_t kernels[2 * 9] = {1, 0, -1, 2, 0, -2, 1, 0, -1, 0, 1, 0, 1, 0, 1, 0, 1, 0};
    memset(bank_out, 0x3c, sizeof(bank_out));
    memset(bank_gold, 0x3c, sizeof(bank_gold));
    image_accel_filter_bank_t bank_ref = {input, bank_gold, EDGE, EDGE * 2, kernels, 2};
    image_accel_filter_bank_cpu(&bank_ref);
    job.engine = IMAGE_ACCEL_TNPU;
    job.operation = IMAGE_ACCEL_FILTER_BANK3;
    job.work.bank = (image_accel_filter_bank_t){input, bank_out, EDGE, EDGE * 2, kernels, 2};
    ticket = 0xfeedbeefU;
    CHECK(image_accel_submit(&job, &ticket) == IMAGE_ACCEL_UNAVAILABLE);
    CHECK(ticket == 0xfeedbeefU);
    CHECK(mock.tnpu_bank_submit_calls == 0);
    for (unsigned i = 0; i < sizeof(bank_out); ++i) CHECK(bank_out[i] == 0x3c);
    CHECK(slots[0].ticket == 0 && slots[1].ticket == 0 && slots[2].ticket == 0);

    job.engine = IMAGE_ACCEL_CPU;
    CHECK(image_accel_submit(&job, &ticket) == 0);
    CHECK(image_accel_poll(ticket, NULL) == 0);
    CHECK(memcmp(bank_out, bank_gold, sizeof(bank_out)) == 0);

    CHECK(image_accel_close() == 0);
    printf("checks=%d failures=%d\n", checks, failures);
    return failures ? 1 : 0;
}
