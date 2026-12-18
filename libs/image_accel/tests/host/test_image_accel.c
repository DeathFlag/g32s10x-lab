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

static void reset_core(void)
{
    memset(slots, 0, sizeof(slots));
    next_ticket = 0;
    __atomic_store_n(&opened, 0U, __ATOMIC_RELAXED);
#if defined(IMAGE_ACCEL_ENABLE_TNPU)
    tnpu_used = false;
#endif
}

static void fresh(void)
{
    mock_reset();
    reset_core();
    CHECK(image_accel_open() == 0);
}

static void fill_blend(uint16_t *base, uint16_t *tint, uint8_t *alpha, unsigned count)
{
    for (unsigned i = 0; i < count; ++i) {
        base[i] = (uint16_t)(0x1234U + i * 0x1111U);
        tint[i] = (uint16_t)(0xabcdU - i * 0x0222U);
        alpha[i] = (uint8_t)(i % 33U);
    }
}

static void check_blend(const uint16_t *base, const uint16_t *tint,
                        const uint8_t *alpha, const uint16_t *out, unsigned count)
{
    for (unsigned i = 0; i < count; ++i) {
        const unsigned inverse = 32U - alpha[i];
        const unsigned rb = ((base[i] & 0xf81fU) * inverse + (tint[i] & 0xf81fU) * alpha[i]) >> 5;
        const unsigned green = ((base[i] & 0x07e0U) * inverse + (tint[i] & 0x07e0U) * alpha[i]) >> 5;
        const uint16_t gold = (uint16_t)((rb & 0xf81fU) | (green & 0x07e0U));
        CHECK(out[i] == gold);
    }
}

static void test_open_close_ready(void)
{
    fresh();
    CHECK(image_accel_open() == IMAGE_ACCEL_BUSY);
    CHECK(image_accel_ready(IMAGE_ACCEL_CPU) == 0);
    CHECK(image_accel_ready((enum image_accel_engine)99) == IMAGE_ACCEL_INVALID);
    CHECK(image_accel_close() == 0);
    CHECK(image_accel_tnpu_check() == 0);
    CHECK(mock.tnpu_selftest_calls == 1);
    CHECK(image_accel_close() == IMAGE_ACCEL_INVALID);
    CHECK(image_accel_submit(NULL, NULL) == IMAGE_ACCEL_INVALID);
    CHECK(image_accel_ready(IMAGE_ACCEL_CPU) == IMAGE_ACCEL_INVALID);
    CHECK(image_accel_poll(1, NULL) == IMAGE_ACCEL_INVALID);
    CHECK(image_accel_discard(1) == IMAGE_ACCEL_INVALID);
}

static void test_blend_cpu_normal_inplace(void)
{
    enum { N = 8 };
    uint16_t base[N], tint[N], out[N];
    uint8_t alpha[N];
    fill_blend(base, tint, alpha, N);
    alpha[0] = 0;
    alpha[3] = 32;

    fresh();
    image_accel_job_t job = {0};
    job.engine = IMAGE_ACCEL_CPU;
    job.operation = IMAGE_ACCEL_BLEND565;
    job.work.blend = (image_accel_blend_t){base, tint, alpha, out, N};
    memset(out, 0xa5, sizeof(out));
    uint32_t ticket = 0;
    CHECK(image_accel_submit(&job, &ticket) == 0);
    CHECK(ticket != 0);
    image_accel_result_t result = {0};
    CHECK(image_accel_poll(ticket, &result) == 0);
    CHECK(result.engine == IMAGE_ACCEL_CPU);
    check_blend(base, tint, alpha, out, N);
    CHECK(image_accel_poll(ticket, &result) == IMAGE_ACCEL_INVALID);
    CHECK(image_accel_discard(ticket) == IMAGE_ACCEL_INVALID);

    uint16_t work[N];
    memcpy(work, base, sizeof(work));
    job.work.blend = (image_accel_blend_t){work, tint, alpha, work, N};
    CHECK(image_accel_submit(&job, &ticket) == 0);
    CHECK(image_accel_poll(ticket, &result) == 0);
    check_blend(base, tint, alpha, work, N);

    memcpy(work, tint, sizeof(work));
    job.work.blend = (image_accel_blend_t){base, work, alpha, work, N};
    CHECK(image_accel_submit(&job, &ticket) == 0);
    CHECK(image_accel_poll(ticket, &result) == 0);
    check_blend(base, tint, alpha, work, N);

    memcpy(work, base, sizeof(work));
    job.work.blend = (image_accel_blend_t){work, work, alpha, out, N};
    CHECK(image_accel_submit(&job, &ticket) == 0);
    CHECK(image_accel_poll(ticket, &result) == 0);
    check_blend(base, base, alpha, out, N);
}

static void test_blend_rejections(void)
{
    _Alignas(8) uint8_t arena[512];
    memset(arena, 0, sizeof(arena));
    uint16_t *base = (uint16_t *)(void *)(arena + 0);
    uint16_t *tint = (uint16_t *)(void *)(arena + 32);
    uint16_t *out = (uint16_t *)(void *)(arena + 64);
    uint8_t *alpha = arena + 96;
    enum { N = 8 };
    fill_blend(base, tint, alpha, N);
    memset(out, 0x5a, N * sizeof(uint16_t));
    uint8_t before[512];
    memcpy(before, arena, sizeof(before));

    fresh();
    image_accel_job_t job = {0};
    job.operation = IMAGE_ACCEL_BLEND565;
    job.engine = IMAGE_ACCEL_CPU;
    uint32_t ticket = 0xdeadbeefU;

#define EXPECT_BLEND_INVALID(label) do { \
    memcpy(before, arena, sizeof(before)); \
    ticket = 0xdeadbeefU; \
    int rc_ = image_accel_submit(&job, &ticket); \
    ++checks; \
    if (rc_ != IMAGE_ACCEL_INVALID) { \
        ++failures; printf("FAIL %s rc=%d\n", label, rc_); \
    } \
    ++checks; \
    if (ticket != 0xdeadbeefU) { \
        ++failures; printf("FAIL %s ticket=%u\n", label, ticket); \
    } \
    ++checks; \
    if (memcmp(arena, before, sizeof(before)) != 0) { \
        ++failures; printf("FAIL %s memory changed\n", label); \
    } \
    ++checks; \
    if (slots[0].ticket || slots[1].ticket || slots[2].ticket) { \
        ++failures; printf("FAIL %s slot occupied\n", label); \
    } \
} while (0)

    job.work.blend = (image_accel_blend_t){base, tint, alpha, base + 1, N};
    EXPECT_BLEND_INVALID("blend out=base+1");
    job.work.blend = (image_accel_blend_t){base, tint, alpha, tint + 1, N};
    EXPECT_BLEND_INVALID("blend out=tint+1");
    job.work.blend = (image_accel_blend_t){base, tint, alpha, out, N};
    job.work.blend.alpha = (const uint8_t *)(void *)out;
    EXPECT_BLEND_INVALID("blend alpha=out");
    job.work.blend.alpha = (const uint8_t *)(void *)(out + 1);
    EXPECT_BLEND_INVALID("blend alpha=out+1");
    job.work.blend = (image_accel_blend_t){base, tint, alpha, out, N};
    job.engine = IMAGE_ACCEL_V0;
    job.work.blend.out = base + 1;
    EXPECT_BLEND_INVALID("v0 out=base+1");
    CHECK(mock.v0_submit_calls == 0);
    job.engine = IMAGE_ACCEL_CPU;

    job.work.blend = (image_accel_blend_t){base, tint, alpha, out, N};
    job.work.blend.out = (uint16_t *)(void *)(arena + 65);
    EXPECT_BLEND_INVALID("blend unaligned out");
    job.work.blend = (image_accel_blend_t){(const uint16_t *)(const void *)(arena + 1), tint, alpha, out, N};
    EXPECT_BLEND_INVALID("blend unaligned base");
    job.work.blend = (image_accel_blend_t){base, (const uint16_t *)(const void *)(arena + 33), alpha, out, N};
    EXPECT_BLEND_INVALID("blend unaligned tint");

    job.work.blend = (image_accel_blend_t){base, tint, alpha, out, 0};
    EXPECT_BLEND_INVALID("blend count=0");
    job.work.blend = (image_accel_blend_t){base, tint, alpha, out, IMAGE_ACCEL_BLEND_MAX + 1U};
    EXPECT_BLEND_INVALID("blend count=4097");
    job.work.blend = (image_accel_blend_t){base, tint, alpha, out, N};
    job.work.blend.base = NULL;
    EXPECT_BLEND_INVALID("blend base=NULL");
    job.work.blend = (image_accel_blend_t){base, tint, alpha, out, N};
    job.work.blend.tint = NULL;
    EXPECT_BLEND_INVALID("blend tint=NULL");
    job.work.blend = (image_accel_blend_t){base, tint, alpha, out, N};
    job.work.blend.alpha = NULL;
    EXPECT_BLEND_INVALID("blend alpha=NULL");
    job.work.blend = (image_accel_blend_t){base, tint, alpha, out, N};
    job.work.blend.out = NULL;
    EXPECT_BLEND_INVALID("blend out=NULL");

    job.work.blend = (image_accel_blend_t){base, tint, alpha, out, N};
    alpha[7] = 33;
    EXPECT_BLEND_INVALID("blend alpha=33");
    alpha[7] = 32;

    job.work.blend = (image_accel_blend_t){
        (const uint16_t *)(uintptr_t)(UINTPTR_MAX - (uintptr_t)1U), tint, alpha, out, 2U};
    EXPECT_BLEND_INVALID("blend base pointer wrap");
    job.work.blend = (image_accel_blend_t){
        base, tint, (const uint8_t *)(uintptr_t)UINTPTR_MAX, out, 2U};
    EXPECT_BLEND_INVALID("blend alpha pointer wrap");

    job.work.blend = (image_accel_blend_t){base, tint, alpha, out, N};
    job.engine = IMAGE_ACCEL_CPU;
    uint32_t t1 = 0;
    CHECK(image_accel_submit(&job, &t1) == 0);
    CHECK(image_accel_poll(t1, NULL) == 0);
    CHECK(memcmp(arena, before, 0) == 0);
}

static void test_blend_max_count(void)
{
    enum { N = IMAGE_ACCEL_BLEND_MAX };
    static uint16_t base[N], tint[N], out[N];
    static uint8_t alpha[N];
    for (unsigned i = 0; i < N; ++i) {
        base[i] = (uint16_t)(i * 73U);
        tint[i] = (uint16_t)(0xffffU - i * 31U);
        alpha[i] = (uint8_t)(i % 33U);
    }
    fresh();
    image_accel_job_t job = {0};
    job.engine = IMAGE_ACCEL_CPU;
    job.operation = IMAGE_ACCEL_BLEND565;
    job.work.blend = (image_accel_blend_t){base, tint, alpha, out, N};
    uint32_t ticket = 0;
    CHECK(image_accel_submit(&job, &ticket) == 0);
    CHECK(image_accel_poll(ticket, NULL) == 0);
    check_blend(base, tint, alpha, out, N);
}

static void test_filter_normal_and_rejections(void)
{
    enum { STRIDE = 40, N = IMAGE_ACCEL_FILTER_EDGE };
    static uint8_t input[N * STRIDE];
    static uint8_t out[N * STRIDE];
    static uint8_t gold[N * STRIDE];
    static const int8_t kernel[9] = {-1, 0, 1, -2, 0, 2, -1, 0, 1};
    for (unsigned i = 0; i < sizeof(input); ++i) {
        input[i] = (uint8_t)(i * 17U + 3U);
    }
    memset(out, 0xa5, sizeof(out));
    memset(gold, 0xa5, sizeof(gold));
    image_accel_filter_t reference = {input, gold, STRIDE, STRIDE, {0}};
    memcpy(reference.kernel, kernel, sizeof(kernel));
    image_accel_filter_cpu(&reference);

    fresh();
    image_accel_job_t job = {0};
    job.engine = IMAGE_ACCEL_CPU;
    job.operation = IMAGE_ACCEL_FILTER3;
    job.work.filter = (image_accel_filter_t){input, out, STRIDE, STRIDE, {0}};
    memcpy(job.work.filter.kernel, kernel, sizeof(kernel));
    uint32_t ticket = 0;
    CHECK(image_accel_submit(&job, &ticket) == 0);
    CHECK(image_accel_poll(ticket, NULL) == 0);
    CHECK(memcmp(out, gold, sizeof(out)) == 0);

    memset(out, 0xa5, sizeof(out));
    job.engine = IMAGE_ACCEL_TNPU;
    mock.tnpu_wait_rc = 0;
    CHECK(image_accel_submit(&job, &ticket) == 0);
    CHECK(mock.tnpu_submit_calls == 1);
    CHECK(mock.tnpu_src == input && mock.tnpu_stride == STRIDE);
    CHECK(mock.tnpu_kernel != NULL && memcmp(mock.tnpu_kernel, job.work.filter.kernel, 9) == 0);
    CHECK(image_accel_poll(ticket, NULL) == 0);
    CHECK(mock.tnpu_dst == out && mock.tnpu_dst_stride == STRIDE);
    CHECK(memcmp(out, gold, sizeof(out)) != 0); /* mock leaves output untouched */

    _Alignas(8) uint8_t arena[4096];
    for (unsigned i = 0; i < sizeof(arena); ++i) arena[i] = (uint8_t)i;
    uint8_t before[4096];
    uint32_t badticket = 0x11223344U;
    job.engine = IMAGE_ACCEL_CPU;

#define EXPECT_FILTER_INVALID(label) do { \
    memcpy(before, arena, sizeof(before)); \
    badticket = 0x11223344U; \
    int rc_ = image_accel_submit(&job, &badticket); \
    ++checks; \
    if (rc_ != IMAGE_ACCEL_INVALID) { \
        ++failures; printf("FAIL %s rc=%d\n", label, rc_); \
    } \
    ++checks; \
    if (badticket != 0x11223344U) { \
        ++failures; printf("FAIL %s ticket\n", label); \
    } \
    ++checks; \
    if (memcmp(arena, before, sizeof(before)) != 0) { \
        ++failures; printf("FAIL %s memory changed\n", label); \
    } \
    ++checks; \
    if (slots[0].ticket || slots[1].ticket || slots[2].ticket) { \
        ++failures; printf("FAIL %s slot occupied\n", label); \
    } \
} while (0)

    job.work.filter = (image_accel_filter_t){arena, arena + 1, N, N, {0}};
    EXPECT_FILTER_INVALID("filter out=input+1");
    job.work.filter = (image_accel_filter_t){arena, arena, N, N, {0}};
    EXPECT_FILTER_INVALID("filter out=input same start");
    job.work.filter = (image_accel_filter_t){arena, arena + 36, STRIDE, STRIDE, {0}};
    EXPECT_FILTER_INVALID("filter cross-row overlap");
    job.work.filter = (image_accel_filter_t){arena, arena + 1024, STRIDE, 31, {0}};
    EXPECT_FILTER_INVALID("filter output_stride=31");
    job.work.filter = (image_accel_filter_t){arena, arena + 1024, 31, N, {0}};
    EXPECT_FILTER_INVALID("filter input_stride=31");
    job.work.filter = (image_accel_filter_t){arena, arena + 1024, SIZE_MAX / IMAGE_ACCEL_FILTER_EDGE + 1U, N, {0}};
    EXPECT_FILTER_INVALID("filter input_stride overflow");
    job.work.filter = (image_accel_filter_t){arena, arena + 1024, N, SIZE_MAX / IMAGE_ACCEL_FILTER_EDGE + 1U, {0}};
    EXPECT_FILTER_INVALID("filter output_stride overflow");
    job.work.filter = (image_accel_filter_t){
        (const uint8_t *)(uintptr_t)(UINTPTR_MAX - (uintptr_t)10U), arena + 1024, N, N, {0}};
    EXPECT_FILTER_INVALID("filter input pointer wrap");
    job.work.filter = (image_accel_filter_t){arena, (uint8_t *)(uintptr_t)(UINTPTR_MAX - (uintptr_t)10U), N, N, {0}};
    EXPECT_FILTER_INVALID("filter output pointer wrap");
    job.work.filter = (image_accel_filter_t){NULL, arena, N, N, {0}};
    EXPECT_FILTER_INVALID("filter input NULL");
    job.work.filter = (image_accel_filter_t){arena, NULL, N, N, {0}};
    EXPECT_FILTER_INVALID("filter out NULL");
    job.engine = IMAGE_ACCEL_TNPU;
    job.work.filter = (image_accel_filter_t){arena, arena + 1, N, N, {0}};
    EXPECT_FILTER_INVALID("tnpu filter out=input+1");
    CHECK(mock.tnpu_submit_calls == 1);

    /* Non-overlapping padded rows adjacent in one allocation are valid. */
    job.engine = IMAGE_ACCEL_CPU;
    const unsigned input_end = (N - 1U) * STRIDE + N;
    job.work.filter = (image_accel_filter_t){arena, arena + input_end, STRIDE, N, {0}};
    memcpy(job.work.filter.kernel, kernel, sizeof(kernel));
    CHECK(input_end == (N - 1U) * STRIDE + N);
    memset(out, 0xa5, sizeof(out));
    image_accel_filter_t ref2 = job.work.filter;
    ref2.out = gold;
    memset(gold, 0xa5, sizeof(gold));
    for (unsigned i = 0; i < sizeof(arena); ++i) arena[i] = (uint8_t)(i * 13U + 5U);
    image_accel_filter_cpu(&ref2);
    badticket = 0;
    CHECK(image_accel_submit(&job, &badticket) == 0);
    CHECK(image_accel_poll(badticket, NULL) == 0);
    CHECK(memcmp(arena + input_end, gold, N * N) == 0);
}

static void test_bank_normal_and_rejections(void)
{
    enum { STRIDE = 40, COUNT = 3, OUT_STRIDE = IMAGE_ACCEL_FILTER_EDGE * COUNT + 8 };
    static uint8_t input[IMAGE_ACCEL_FILTER_EDGE * STRIDE];
    static uint8_t out[IMAGE_ACCEL_FILTER_EDGE * OUT_STRIDE];
    static uint8_t gold[IMAGE_ACCEL_FILTER_EDGE * OUT_STRIDE];
    static int8_t kernels[COUNT * 9];
    for (unsigned i = 0; i < sizeof(input); ++i) input[i] = (uint8_t)(i * 29U + 7U);
    for (unsigned i = 0; i < sizeof(kernels); ++i) kernels[i] = (int8_t)((int)(i % 7U) - 3);
    memset(out, 0xa5, sizeof(out));
    memset(gold, 0xa5, sizeof(gold));

    image_accel_filter_bank_t ref = {input, gold, STRIDE, OUT_STRIDE, kernels, COUNT};
    image_accel_filter_bank_cpu(&ref);

    fresh();
    image_accel_job_t job = {0};
    job.engine = IMAGE_ACCEL_CPU;
    job.operation = IMAGE_ACCEL_FILTER_BANK3;
    job.work.bank = (image_accel_filter_bank_t){input, out, STRIDE, OUT_STRIDE, kernels, COUNT};
    uint32_t ticket = 0;
    CHECK(image_accel_submit(&job, &ticket) == 0);
    CHECK(image_accel_poll(ticket, NULL) == 0);
    CHECK(memcmp(out, gold, sizeof(out)) == 0);

    memset(out, 0xa5, sizeof(out));
    job.engine = IMAGE_ACCEL_TNPU;
    mock.tnpu_bank_wait_rc = 0;
    CHECK(image_accel_submit(&job, &ticket) == 0);
    CHECK(mock.tnpu_bank_submit_calls == 1);
    CHECK(mock.tnpu_src == input && mock.tnpu_stride == STRIDE);
    CHECK(mock.tnpu_kernel == kernels && mock.tnpu_count == COUNT);
    CHECK(image_accel_poll(ticket, NULL) == 0);
    CHECK(mock.tnpu_dst == out && mock.tnpu_dst_stride == OUT_STRIDE);

    _Alignas(8) uint8_t arena[4096];
    memset(arena, 0, sizeof(arena));
    uint8_t before[4096];
    uint32_t badticket = 0x55667788U;
    job.engine = IMAGE_ACCEL_CPU;

#define EXPECT_BANK_INVALID(label) do { \
    memcpy(before, arena, sizeof(before)); \
    badticket = 0x55667788U; \
    int rc_ = image_accel_submit(&job, &badticket); \
    ++checks; \
    if (rc_ != IMAGE_ACCEL_INVALID) { \
        ++failures; printf("FAIL %s rc=%d\n", label, rc_); \
    } \
    ++checks; \
    if (badticket != 0x55667788U) { \
        ++failures; printf("FAIL %s ticket\n", label); \
    } \
    ++checks; \
    if (memcmp(arena, before, sizeof(before)) != 0) { \
        ++failures; printf("FAIL %s memory changed\n", label); \
    } \
    ++checks; \
    if (slots[0].ticket || slots[1].ticket || slots[2].ticket) { \
        ++failures; printf("FAIL %s slot occupied\n", label); \
    } \
} while (0)

    job.work.bank = (image_accel_filter_bank_t){arena + 512, arena, 32, 64, (int8_t *)arena, 2};
    EXPECT_BANK_INVALID("bank out overlaps kernels same start");
    job.work.bank = (image_accel_filter_bank_t){arena + 512, arena, 32, 64, (int8_t *)(arena + 5), 1};
    EXPECT_BANK_INVALID("bank out overlaps kernels partial");
    job.work.bank = (image_accel_filter_bank_t){arena, arena + 36, STRIDE, STRIDE, (int8_t *)(arena + 2048), 1};
    EXPECT_BANK_INVALID("bank cross-row overlap");
    job.work.bank = (image_accel_filter_bank_t){arena + 512, arena, 32, 32 * COUNT - 1, (int8_t *)(arena + 2048), COUNT};
    EXPECT_BANK_INVALID("bank output_stride too small");
    job.work.bank = (image_accel_filter_bank_t){arena + 512, arena, 32, 64, (int8_t *)(arena + 2048), 0};
    EXPECT_BANK_INVALID("bank count=0");
    job.work.bank = (image_accel_filter_bank_t){arena + 512, arena, 32, 64, (int8_t *)(arena + 2048), 65};
    EXPECT_BANK_INVALID("bank count=65");
    job.work.bank = (image_accel_filter_bank_t){arena + 512, arena, 32, 64, NULL, 1};
    EXPECT_BANK_INVALID("bank kernels NULL");
    job.work.bank = (image_accel_filter_bank_t){arena + 512, arena, 31, 64, (int8_t *)(arena + 2048), 1};
    EXPECT_BANK_INVALID("bank input_stride=31");
    job.work.bank = (image_accel_filter_bank_t){arena + 512, arena, SIZE_MAX / IMAGE_ACCEL_FILTER_EDGE + 1U, 64, (int8_t *)(arena + 2048), 1};
    EXPECT_BANK_INVALID("bank input_stride overflow");
    job.work.bank = (image_accel_filter_bank_t){
        (const uint8_t *)(uintptr_t)(UINTPTR_MAX - (uintptr_t)10U), arena, 32, 64, (int8_t *)(arena + 2048), 1};
    EXPECT_BANK_INVALID("bank input pointer wrap");
    job.engine = IMAGE_ACCEL_TNPU;
    job.work.bank = (image_accel_filter_bank_t){arena + 512, arena, 32, 64, (int8_t *)arena, 2};
    EXPECT_BANK_INVALID("tnpu bank out overlaps kernels");
    CHECK(mock.tnpu_bank_submit_calls == 1);

    /* count=64 upper bound accepted and matches CPU reference. */
    enum { BIG_COUNT = IMAGE_ACCEL_FILTER_BANK_MAX };
    static uint8_t big_in[IMAGE_ACCEL_FILTER_EDGE * IMAGE_ACCEL_FILTER_EDGE];
    static uint8_t big_out[IMAGE_ACCEL_FILTER_EDGE * IMAGE_ACCEL_FILTER_EDGE * BIG_COUNT];
    static uint8_t big_gold[IMAGE_ACCEL_FILTER_EDGE * IMAGE_ACCEL_FILTER_EDGE * BIG_COUNT];
    static int8_t big_kernels[BIG_COUNT * 9];
    for (unsigned i = 0; i < sizeof(big_in); ++i) big_in[i] = (uint8_t)(i * 7U + 1U);
    for (unsigned i = 0; i < sizeof(big_kernels); ++i) big_kernels[i] = (int8_t)((int)(i % 5U) - 2);
    memset(big_out, 0xa5, sizeof(big_out));
    memset(big_gold, 0xa5, sizeof(big_gold));
    image_accel_filter_bank_t big_ref = {
        big_in, big_gold, IMAGE_ACCEL_FILTER_EDGE,
        IMAGE_ACCEL_FILTER_EDGE * BIG_COUNT, big_kernels, BIG_COUNT};
    image_accel_filter_bank_cpu(&big_ref);
    job.engine = IMAGE_ACCEL_CPU;
    job.work.bank = (image_accel_filter_bank_t){
        big_in, big_out, IMAGE_ACCEL_FILTER_EDGE,
        IMAGE_ACCEL_FILTER_EDGE * BIG_COUNT, big_kernels, BIG_COUNT};
    ticket = 0;
    CHECK(image_accel_submit(&job, &ticket) == 0);
    CHECK(image_accel_poll(ticket, NULL) == 0);
    CHECK(memcmp(big_out, big_gold, sizeof(big_out)) == 0);
}

static void test_queue_full_and_tickets(void)
{
    enum { N = 2 };
    uint16_t base[4][N], tint[4][N], out[4][N];
    uint8_t alpha[4][N];
    for (unsigned j = 0; j < 4; ++j) {
        fill_blend(base[j], tint[j], alpha[j], N);
        memset(out[j], 0xa5, sizeof(out[j]));
    }
    fresh();
    image_accel_job_t jobs[4] = {0};
    uint32_t tickets[4] = {0};
    for (unsigned j = 0; j < 4; ++j) {
        jobs[j].engine = IMAGE_ACCEL_CPU;
        jobs[j].operation = IMAGE_ACCEL_BLEND565;
        jobs[j].work.blend = (image_accel_blend_t){base[j], tint[j], alpha[j], out[j], N};
    }
    for (unsigned j = 0; j < 3; ++j) {
        CHECK(image_accel_submit(&jobs[j], &tickets[j]) == 0);
        CHECK(tickets[j] != 0);
        for (unsigned k = 0; k < j; ++k) CHECK(tickets[j] != tickets[k]);
    }
    uint32_t t4 = 0xabcdef01U;
    CHECK(image_accel_submit(&jobs[3], &t4) == IMAGE_ACCEL_BUSY);
    CHECK(t4 == 0xabcdef01U);
    const uint16_t sentinel = 0xa5a5U;
    for (unsigned i = 0; i < N; ++i) CHECK(out[3][i] == sentinel);

    image_accel_job_t invalid = jobs[3];
    invalid.work.blend.out = base[3] + 1;
    CHECK(image_accel_submit(&invalid, &t4) == IMAGE_ACCEL_INVALID);
    CHECK(t4 == 0xabcdef01U);
    CHECK(image_accel_close() == IMAGE_ACCEL_BUSY);

    CHECK(image_accel_poll(tickets[0], NULL) == 0);
    check_blend(base[0], tint[0], alpha[0], out[0], N);
    CHECK(image_accel_submit(&jobs[3], &tickets[3]) == 0);
    CHECK(tickets[3] != 0 && tickets[3] != tickets[0]);
    for (unsigned j = 1; j < 4; ++j) {
        CHECK(image_accel_poll(tickets[j], NULL) == 0);
        check_blend(base[j], tint[j], alpha[j], out[j], N);
    }
    CHECK(image_accel_close() == 0);
}

static void test_ticket_wrap(void)
{
    enum { N = 1 };
    uint16_t base[2] = {0x1111U, 0x2222U}, tint[2] = {0x3333U, 0x4444U};
    uint16_t out[2] = {0, 0};
    uint8_t alpha[2] = {16, 16};
    fresh();
    image_accel_job_t job = {0};
    job.engine = IMAGE_ACCEL_CPU;
    job.operation = IMAGE_ACCEL_BLEND565;
    job.work.blend = (image_accel_blend_t){base, tint, alpha, out, N};
    uint32_t t1 = 0;
    CHECK(image_accel_submit(&job, &t1) == 0);
    CHECK(t1 == 1U);
    next_ticket = UINT32_MAX;
    uint32_t t2 = 0;
    CHECK(image_accel_submit(&job, &t2) == 0);
    CHECK(t2 == 2U);
    CHECK(t2 != t1);
    uint32_t t3 = 0;
    CHECK(image_accel_submit(&job, &t3) == 0);
    CHECK(t3 == 3U);
    CHECK(t3 != t1 && t3 != t2);
    CHECK(image_accel_poll(t1, NULL) == 0);
    CHECK(image_accel_poll(t2, NULL) == 0);
    CHECK(image_accel_poll(t3, NULL) == 0);

    next_ticket = UINT32_MAX;
    uint32_t wrap1 = 0;
    CHECK(image_accel_submit(&job, &wrap1) == 0);
    CHECK(wrap1 == 1U);
    CHECK(image_accel_poll(wrap1, NULL) == 0);
}

static void test_v0_mock_semantics(void)
{
    enum { N = 4 };
    uint16_t base[N], tint[N], out[N];
    uint8_t alpha[N];
    fill_blend(base, tint, alpha, N);
    memset(out, 0x5a, sizeof(out));

    fresh();
    mock.v0_init_rc = 1;
    CHECK(image_accel_ready(IMAGE_ACCEL_V0) == 1);
    mock.v0_init_rc = 0;
    CHECK(image_accel_ready(IMAGE_ACCEL_V0) == 0);
    mock.v0_init_rc = -9;
    CHECK(image_accel_ready(IMAGE_ACCEL_V0) == IMAGE_ACCEL_FAILED);

    image_accel_job_t job = {0};
    job.engine = IMAGE_ACCEL_V0;
    job.operation = IMAGE_ACCEL_BLEND565;
    job.work.blend = (image_accel_blend_t){base, tint, alpha, out, N};
    mock_reset();
    uint32_t ticket = 0;
    mock.v0_poll_pending = 1;
    CHECK(image_accel_submit(&job, &ticket) == 0);
    CHECK(ticket != 0);
    CHECK(mock.v0_submit_calls == 1);
    CHECK(mock.v0_base == base && mock.v0_target == tint && mock.v0_alpha == alpha);
    CHECK(mock.v0_out == out && mock.v0_count == N);
    image_accel_result_t result = {0};
    CHECK(image_accel_poll(ticket, &result) == IMAGE_ACCEL_PENDING);
    CHECK(mock.v0_poll_calls == 1);
    CHECK(mock.v0_last_poll_seq == mock.next_device_seq);
    CHECK(image_accel_poll(ticket, &result) == 0);
    CHECK(result.engine == IMAGE_ACCEL_V0);
    CHECK(image_accel_poll(ticket, &result) == IMAGE_ACCEL_INVALID);

    uint32_t t2 = 0x12345678U;
    job.work.blend = (image_accel_blend_t){base, tint, alpha, out, N};
    CHECK(image_accel_submit(&job, &t2) == 0);
    uint32_t t3 = 0x87654321U;
    CHECK(image_accel_submit(&job, &t3) == IMAGE_ACCEL_BUSY);
    CHECK(t3 == 0x87654321U);
    CHECK(mock.v0_submit_calls == 2);
    int discards = mock.v0_discard_calls;
    CHECK(image_accel_discard(t2) == 0);
    CHECK(mock.v0_discard_calls == discards + 1);
    CHECK(mock.v0_last_discard_seq == mock.next_device_seq);
    CHECK(image_accel_poll(t2, NULL) == IMAGE_ACCEL_INVALID);
    CHECK(image_accel_discard(t2) == IMAGE_ACCEL_INVALID);

    mock.v0_submit_rc = -5;
    uint32_t t4 = 0x11112222U;
    CHECK(image_accel_submit(&job, &t4) == IMAGE_ACCEL_FAILED);
    CHECK(t4 == 0x11112222U);
    CHECK(slots[0].ticket == 0 && slots[1].ticket == 0 && slots[2].ticket == 0);
    mock.v0_submit_rc = 0;
    CHECK(image_accel_submit(&job, &t4) == 0);
    CHECK(image_accel_discard(t4) == 0);
}

static void test_tnpu_mock_semantics(void)
{
    enum { STRIDE = 36 };
    static uint8_t input[IMAGE_ACCEL_FILTER_EDGE * STRIDE];
    static uint8_t out[IMAGE_ACCEL_FILTER_EDGE * STRIDE];
    static int8_t kernels[2 * 9] = {1, 0, -1, 2, 0, -2, 1, 0, -1, 0, 1, 0, 1, 0, 1, 0, 1, 0};
    memset(input, 7, sizeof(input));
    memset(out, 0xa5, sizeof(out));
    image_accel_job_t job = {0};
    job.engine = IMAGE_ACCEL_TNPU;
    job.operation = IMAGE_ACCEL_FILTER3;
    job.work.filter = (image_accel_filter_t){input, out, STRIDE, STRIDE, {0}};
    for (unsigned i = 0; i < 9; ++i) job.work.filter.kernel[i] = (int8_t)((int)i - 3);

    fresh();
    CHECK(image_accel_ready(IMAGE_ACCEL_TNPU) == 0);
    mock.tnpu_wait_pending = 1;
    uint32_t ticket = 0;
    CHECK(image_accel_submit(&job, &ticket) == 0);
    CHECK(mock.tnpu_submit_calls == 1);
    CHECK(mock.tnpu_src == input && mock.tnpu_stride == STRIDE);
    CHECK(mock.tnpu_kernel != NULL);
    for (unsigned i = 0; i < 9; ++i) CHECK(mock.tnpu_kernel[i] == job.work.filter.kernel[i]);
    CHECK(mock.tnpu_wait_calls == 0);
    image_accel_result_t result = {0};
    CHECK(image_accel_poll(ticket, &result) == IMAGE_ACCEL_PENDING);
    CHECK(mock.tnpu_wait_calls == 1);
    CHECK(mock.tnpu_timeout == 0);
    CHECK(image_accel_poll(ticket, &result) == 0);
    CHECK(result.engine == IMAGE_ACCEL_TNPU);
    CHECK(mock.tnpu_dst == out && mock.tnpu_dst_stride == STRIDE);
    CHECK(image_accel_poll(ticket, &result) == IMAGE_ACCEL_INVALID);

    job.operation = IMAGE_ACCEL_FILTER_BANK3;
    job.work.bank = (image_accel_filter_bank_t){
        input, out, STRIDE, STRIDE, kernels, 1};
    memset(out, 0xa5, sizeof(out));
    mock.tnpu_bank_wait_pending = 1;
    ticket = 0;
    CHECK(image_accel_submit(&job, &ticket) == 0);
    CHECK(mock.tnpu_bank_submit_calls == 1);
    CHECK(mock.tnpu_src == input && mock.tnpu_stride == STRIDE);
    CHECK(mock.tnpu_kernel == kernels && mock.tnpu_count == 1);
    CHECK(image_accel_poll(ticket, &result) == IMAGE_ACCEL_PENDING);
    CHECK(image_accel_poll(ticket, &result) == 0);
    CHECK(mock.tnpu_dst == out && mock.tnpu_dst_stride == STRIDE);

    /* TNPU discard pending keeps slot; next discard releases it. */
    mock.tnpu_discard_pending = 1;
    job.operation = IMAGE_ACCEL_FILTER3;
    ticket = 0;
    CHECK(image_accel_submit(&job, &ticket) == 0);
    CHECK(image_accel_discard(ticket) == IMAGE_ACCEL_PENDING);
    CHECK(slots[0].ticket || slots[1].ticket || slots[2].ticket);
    CHECK(image_accel_poll(ticket, &result) == 0);
    CHECK(image_accel_poll(ticket, NULL) == IMAGE_ACCEL_INVALID);

    /* Poll failure while TNPU discard stays pending keeps the slot. */
    mock.tnpu_wait_rc = -1;
    mock.tnpu_discard_rc = 0;
    mock.tnpu_discard_pending = 1;
    ticket = 0;
    CHECK(image_accel_submit(&job, &ticket) == 0);
    const int before_discard = mock.tnpu_discard_calls;
    CHECK(image_accel_poll(ticket, &result) == IMAGE_ACCEL_PENDING);
    CHECK(mock.tnpu_discard_calls == before_discard + 1);
    CHECK(image_accel_poll(ticket, &result) == IMAGE_ACCEL_FAILED);
    CHECK(mock.tnpu_discard_calls == before_discard + 2);
    CHECK(image_accel_poll(ticket, NULL) == IMAGE_ACCEL_INVALID);

    mock.tnpu_discard_pending = 0;
    mock.tnpu_wait_rc = 0;
    mock.tnpu_submit_rc = -1;
    uint32_t failed_ticket = 0x99887766U;
    CHECK(image_accel_submit(&job, &failed_ticket) == IMAGE_ACCEL_FAILED);
    CHECK(failed_ticket == 0x99887766U);
    CHECK(slots[0].ticket == 0 && slots[1].ticket == 0 && slots[2].ticket == 0);
    mock.tnpu_submit_rc = 0;

    /* Same TNPU engine cannot have two queued jobs at once. */
    ticket = 0;
    CHECK(image_accel_submit(&job, &ticket) == 0);
    uint32_t second = 0x55aa55aaU;
    CHECK(image_accel_submit(&job, &second) == IMAGE_ACCEL_BUSY);
    CHECK(second == 0x55aa55aaU);
    CHECK(image_accel_discard(ticket) == 0);
}

static void test_overlap_invariant_examples(void)
{
    enum { N = 4 };
    _Alignas(8) uint8_t arena[256];
    memset(arena, 0x3c, sizeof(arena));
    uint16_t *base = (uint16_t *)(void *)(arena + 0);
    uint16_t *tint = (uint16_t *)(void *)(arena + 32);
    uint16_t *out = (uint16_t *)(void *)(arena + 64);
    uint8_t *alpha = arena + 96;
    fill_blend(base, tint, alpha, N);

    fresh();
    image_accel_job_t job = {0};
    job.engine = IMAGE_ACCEL_CPU;
    job.operation = IMAGE_ACCEL_BLEND565;
    uint32_t ticket = 0xdeadbeefU;
    uint8_t guard[256];
    memcpy(guard, arena, sizeof(guard));

    job.work.blend = (image_accel_blend_t){base, tint, alpha, base + 1, N};
    CHECK(image_accel_submit(&job, &ticket) == IMAGE_ACCEL_INVALID);
    CHECK(ticket == 0xdeadbeefU);
    CHECK(memcmp(arena, guard, sizeof(arena)) == 0);

    job.work.blend = (image_accel_blend_t){base, tint, alpha, tint + 1, N};
    CHECK(image_accel_submit(&job, &ticket) == IMAGE_ACCEL_INVALID);
    CHECK(ticket == 0xdeadbeefU);
    CHECK(memcmp(arena, guard, sizeof(arena)) == 0);

    job.work.blend = (image_accel_blend_t){base, tint, (const uint8_t *)(void *)out, out, N};
    CHECK(image_accel_submit(&job, &ticket) == IMAGE_ACCEL_INVALID);
    CHECK(memcmp(arena, guard, sizeof(arena)) == 0);

    static int8_t kernels[9];
    job.engine = IMAGE_ACCEL_CPU;
    job.operation = IMAGE_ACCEL_FILTER_BANK3;
    job.work.bank = (image_accel_filter_bank_t){
        arena + 128, arena, 32, 64, (int8_t *)(void *)arena, 1};
    CHECK(image_accel_submit(&job, &ticket) == IMAGE_ACCEL_INVALID);
    CHECK(ticket == 0xdeadbeefU);
    CHECK(memcmp(arena, guard, sizeof(arena)) == 0);

    job.operation = IMAGE_ACCEL_FILTER3;
    job.work.filter = (image_accel_filter_t){
        arena, arena + 36, 40, 40, {0}};
    CHECK(image_accel_submit(&job, &ticket) == IMAGE_ACCEL_INVALID);
    CHECK(ticket == 0xdeadbeefU);
    CHECK(memcmp(arena, guard, sizeof(arena)) == 0);

    CHECK(slots[0].ticket == 0 && slots[1].ticket == 0 && slots[2].ticket == 0);
    CHECK(mock.v0_submit_calls == 0 && mock.tnpu_submit_calls == 0);
    (void)kernels;
}

static void test_pointer_arithmetic_bounds(void)
{
    enum { N = 4 };
    uint16_t base[N], tint[N], out[N];
    uint8_t alpha[N];
    fill_blend(base, tint, alpha, N);
    fresh();
    image_accel_job_t job = {0};
    job.engine = IMAGE_ACCEL_CPU;
    job.operation = IMAGE_ACCEL_BLEND565;
    uint32_t ticket = 0x12121212U;

    job.work.blend = (image_accel_blend_t){
        (const uint16_t *)(uintptr_t)(UINTPTR_MAX - (uintptr_t)7U), tint, alpha, out, N};
    CHECK(image_accel_submit(&job, &ticket) == IMAGE_ACCEL_INVALID);
    CHECK(ticket == 0x12121212U);
    job.work.blend = (image_accel_blend_t){
        base, (const uint16_t *)(uintptr_t)(UINTPTR_MAX - (uintptr_t)1U), alpha, out, N};
    CHECK(image_accel_submit(&job, &ticket) == IMAGE_ACCEL_INVALID);
    job.work.blend = (image_accel_blend_t){
        base, tint, (const uint8_t *)(uintptr_t)(UINTPTR_MAX - (uintptr_t)3U), out, N};
    CHECK(image_accel_submit(&job, &ticket) == IMAGE_ACCEL_INVALID);

    _Alignas(8) uint8_t fbuf[256];
    uint8_t *fin = fbuf;
    uint8_t *fout = fbuf + 128;
    memset(fbuf, 0, sizeof(fbuf));
    job.operation = IMAGE_ACCEL_FILTER3;
    const size_t border = SIZE_MAX / IMAGE_ACCEL_FILTER_EDGE;
    job.work.filter = (image_accel_filter_t){fin, fout, border + 1U, IMAGE_ACCEL_FILTER_EDGE, {0}};
    CHECK(image_accel_submit(&job, &ticket) == IMAGE_ACCEL_INVALID);
    job.work.filter = (image_accel_filter_t){fin, fout, IMAGE_ACCEL_FILTER_EDGE, border + 1U, {0}};
    CHECK(image_accel_submit(&job, &ticket) == IMAGE_ACCEL_INVALID);
    job.work.filter = (image_accel_filter_t){
        (const uint8_t *)(uintptr_t)(UINTPTR_MAX - (uintptr_t)100U), fout, border, IMAGE_ACCEL_FILTER_EDGE, {0}};
    CHECK(image_accel_submit(&job, &ticket) == IMAGE_ACCEL_INVALID);
    CHECK(ticket == 0x12121212U);

    job.operation = IMAGE_ACCEL_FILTER_BANK3;
    static int8_t kernels[9];
    job.work.bank = (image_accel_filter_bank_t){
        fin, fout, IMAGE_ACCEL_FILTER_EDGE, IMAGE_ACCEL_FILTER_EDGE * 2U - 1U, kernels, 2};
    CHECK(image_accel_submit(&job, &ticket) == IMAGE_ACCEL_INVALID);
    job.work.bank = (image_accel_filter_bank_t){
        fin, fout, IMAGE_ACCEL_FILTER_EDGE, border + 1U, kernels, 1};
    CHECK(image_accel_submit(&job, &ticket) == IMAGE_ACCEL_INVALID);
    job.work.bank = (image_accel_filter_bank_t){
        (const uint8_t *)(uintptr_t)(UINTPTR_MAX - (uintptr_t)100U), fout,
        IMAGE_ACCEL_FILTER_EDGE, IMAGE_ACCEL_FILTER_EDGE, kernels, 1};
    CHECK(image_accel_submit(&job, &ticket) == IMAGE_ACCEL_INVALID);
    job.work.bank = (image_accel_filter_bank_t){
        fin, fout, IMAGE_ACCEL_FILTER_EDGE, IMAGE_ACCEL_FILTER_EDGE, kernels, 1};
    job.work.bank.kernels = (const int8_t *)(uintptr_t)(UINTPTR_MAX - (uintptr_t)4U);
    CHECK(image_accel_submit(&job, &ticket) == IMAGE_ACCEL_INVALID);
    job.work.bank.kernels = kernels;
    job.work.bank.out = (uint8_t *)(uintptr_t)(UINTPTR_MAX - (uintptr_t)100U);
    CHECK(image_accel_submit(&job, &ticket) == IMAGE_ACCEL_INVALID);
    CHECK(ticket == 0x12121212U);

    job.engine = IMAGE_ACCEL_CPU;
    job.operation = IMAGE_ACCEL_FILTER3;
    job.work.filter = (image_accel_filter_t){
        (const uint8_t *)(uintptr_t)(UINTPTR_MAX - (uintptr_t)100U), fout, 32, 32, {0}};
    CHECK(image_accel_submit(&job, &ticket) == IMAGE_ACCEL_INVALID);
    CHECK(ticket == 0x12121212U);
}

static void test_ticket_wrap_full(void)
{
    enum { N = 1 };
    uint16_t base[3] = {0x1001U, 0x2002U, 0x3003U};
    uint16_t tint[3] = {0x4004U, 0x5005U, 0x6006U};
    uint16_t out[3] = {0, 0, 0};
    uint8_t alpha[3] = {10, 20, 30};
    fresh();
    image_accel_job_t job = {0};
    job.engine = IMAGE_ACCEL_CPU;
    job.operation = IMAGE_ACCEL_BLEND565;
    job.work.blend = (image_accel_blend_t){base, tint, alpha, out, N};
    uint32_t a = 0, b = 0, c = 0;
    CHECK(image_accel_submit(&job, &a) == 0 && a == 1U);
    next_ticket = UINT32_MAX;
    CHECK(image_accel_submit(&job, &b) == 0);
    CHECK(b != 0 && b != a);
    CHECK(image_accel_submit(&job, &c) == 0);
    CHECK(c != 0 && c != a && c != b);
    CHECK(image_accel_poll(a, NULL) == 0);
    CHECK(image_accel_poll(b, NULL) == 0);
    CHECK(image_accel_poll(c, NULL) == 0);

    next_ticket = UINT32_MAX - 1U;
    for (unsigned i = 0; i < 6; ++i) {
        uint32_t t = 0;
        CHECK(image_accel_submit(&job, &t) == 0);
        CHECK(t != 0);
        CHECK(image_accel_poll(t, NULL) == 0);
    }
}

static void test_blend_reference_sweep(void)
{
    enum { N = IMAGE_ACCEL_BLEND_MAX };
    _Alignas(16) static uint16_t base[N], tint[N], out[N], gold[N];
    _Alignas(16) static uint8_t alpha[N];

    /* Independent scalar reference, no shared arithmetic with the implementation. */
    for (unsigned a = 0; a <= 32U; ++a) {
        for (unsigned c = 0; c < 8U; ++c) {
            base[c] = (uint16_t)((c * 0x1f1fU) ^ 0x8410U);
            tint[c] = (uint16_t)(0xf7deU - c * 0x0821U);
            alpha[c] = (uint8_t)a;
        }
        for (unsigned c = 8U; c < N; ++c) {
            base[c] = (uint16_t)((c * 2654435761U) >> 16);
            tint[c] = (uint16_t)((c * 40503U + 12345U) >> 4);
            alpha[c] = (uint8_t)((c + a) % 33U);
        }
        for (unsigned c = 0; c < N; ++c) {
            const unsigned i_alpha = alpha[c];
            const unsigned inv = 32U - i_alpha;
            const unsigned r = (((base[c] >> 11) & 31U) * inv + ((tint[c] >> 11) & 31U) * i_alpha) >> 5;
            const unsigned g = (((base[c] >> 5) & 63U) * inv + ((tint[c] >> 5) & 63U) * i_alpha) >> 5;
            const unsigned b = ((base[c] & 31U) * inv + (tint[c] & 31U) * i_alpha) >> 5;
            gold[c] = (uint16_t)((r << 11) | (g << 5) | b);
        }
        memset(out, 0xa5, sizeof(out));
        fresh();
        image_accel_job_t job = {0};
        job.engine = IMAGE_ACCEL_CPU;
        job.operation = IMAGE_ACCEL_BLEND565;
        job.work.blend = (image_accel_blend_t){base, tint, alpha, out, N};
        uint32_t ticket = 0;
        CHECK(image_accel_submit(&job, &ticket) == 0);
        CHECK(image_accel_poll(ticket, NULL) == 0);
        for (unsigned c = 0; c < N; ++c) CHECK(out[c] == gold[c]);
    }

    /* In-place forms with packed path: out == base, out == tint, base == tint. */
    for (unsigned c = 0; c < 64U; ++c) {
        base[c] = (uint16_t)(0x1234U + c * 0x421U);
        tint[c] = (uint16_t)(0xcdefU - c * 0x333U);
        alpha[c] = (uint8_t)(c % 33U);
    }
    for (unsigned mode = 0; mode < 3U; ++mode) {
        uint16_t work[64];
        memcpy(work, mode == 1U ? tint : base, sizeof(work));
        fresh();
        image_accel_job_t job = {0};
        job.engine = IMAGE_ACCEL_CPU;
        job.operation = IMAGE_ACCEL_BLEND565;
        if (mode == 0U) {
            job.work.blend = (image_accel_blend_t){work, tint, alpha, work, 64U};
        } else if (mode == 1U) {
            job.work.blend = (image_accel_blend_t){base, work, alpha, work, 64U};
        } else {
            job.work.blend = (image_accel_blend_t){work, work, alpha, out, 64U};
        }
        uint32_t ticket = 0;
        CHECK(image_accel_submit(&job, &ticket) == 0);
        CHECK(image_accel_poll(ticket, NULL) == 0);
        const uint16_t *ref_base = mode == 2U ? work : base;
        const uint16_t *ref_tint = mode == 2U ? work : tint;
        for (unsigned c = 0; c < 64U; ++c) {
            const unsigned i_alpha = alpha[c];
            const unsigned inv = 32U - i_alpha;
            const unsigned r = (((ref_base[c] >> 11) & 31U) * inv + ((ref_tint[c] >> 11) & 31U) * i_alpha) >> 5;
            const unsigned g = (((ref_base[c] >> 5) & 63U) * inv + ((ref_tint[c] >> 5) & 63U) * i_alpha) >> 5;
            const unsigned b = ((ref_base[c] & 31U) * inv + (ref_tint[c] & 31U) * i_alpha) >> 5;
            const uint16_t expected = (uint16_t)((r << 11) | (g << 5) | b);
            CHECK((mode == 2U ? out[c] : work[c]) == expected);
        }
    }

    /* First/last pixel alpha extremes at max count and reference function parity. */
    for (unsigned c = 0; c < N; ++c) {
        base[c] = (uint16_t)((c * 1103U) ^ 0x5a5aU);
        tint[c] = (uint16_t)((c * 7919U + 3U) ^ 0x1234U);
        alpha[c] = (uint8_t)((c * 7U + c / 3U) % 33U);
    }
    alpha[0] = 0;
    alpha[N - 1U] = 32;
    memset(out, 0xa5, sizeof(out));
    memset(gold, 0x5a, sizeof(gold));
    image_accel_blend_t ref = {base, tint, alpha, gold, N};
    image_accel_blend_cpu(&ref);
    fresh();
    image_accel_job_t job = {0};
    job.engine = IMAGE_ACCEL_CPU;
    job.operation = IMAGE_ACCEL_BLEND565;
    job.work.blend = (image_accel_blend_t){base, tint, alpha, out, N};
    uint32_t ticket = 0;
    CHECK(image_accel_submit(&job, &ticket) == 0);
    CHECK(image_accel_poll(ticket, NULL) == 0);
    CHECK(memcmp(out, gold, sizeof(out)) == 0);

    /* Tail and fallback sizes around the 8-pixel vector boundary. */
    static const unsigned sizes[] = {1U, 7U, 8U, 15U, 16U, 17U, 23U, 24U, 25U, 32U, 4095U};
    for (unsigned s = 0; s < sizeof(sizes) / sizeof(sizes[0]); ++s) {
        const unsigned n = sizes[s];
        for (unsigned c = 0; c < N; ++c) {
            if (c < n) {
                base[c] = (uint16_t)((c * 1237U + 5U) ^ 0x7bdeU);
                tint[c] = (uint16_t)((c * 3571U + 9U) ^ 0x1f3dU);
                alpha[c] = (uint8_t)((c * 13U + 2U) % 33U);
            } else {
                base[c] = 0U;
                tint[c] = 0U;
                alpha[c] = 0U;
            }
        }
        alpha[0] = 0;
        alpha[n - 1U] = 32;
        memset(gold, 0x5a, sizeof(gold));
        image_accel_blend_t ref = {base, tint, alpha, gold, n};
        image_accel_blend_cpu(&ref);
        memset(out, 0xa5, sizeof(out));
        fresh();
        image_accel_job_t job = {0};
        job.engine = IMAGE_ACCEL_CPU;
        job.operation = IMAGE_ACCEL_BLEND565;
        job.work.blend = (image_accel_blend_t){base, tint, alpha, out, n};
        uint32_t ticket = 0;
        CHECK(image_accel_submit(&job, &ticket) == 0);
        CHECK(image_accel_poll(ticket, NULL) == 0);
        CHECK(memcmp(out, gold, n * sizeof(uint16_t)) == 0);
        for (unsigned c = n; c < IMAGE_ACCEL_BLEND_MAX; ++c) CHECK(out[c] == 0xa5a5U);
    }

    /* Unaligned start fallback (out/tint/base offset by one pixel). */
    {
        _Alignas(16) static uint16_t ubase[64], utint[64], uout[64], ugold[64];
        static uint8_t ualpha[64];
        for (unsigned c = 0; c < 64U; ++c) {
            ubase[c] = (uint16_t)(0x2104U + c * 0x1111U);
            utint[c] = (uint16_t)(0xf79eU - c * 0x0222U);
            ualpha[c] = (uint8_t)(c % 33U);
        }
        memset(ugold, 0x5a, sizeof(ugold));
        image_accel_blend_t uref = {ubase + 1, utint + 1, ualpha, ugold, 32U};
        image_accel_blend_cpu(&uref);
        memset(uout, 0xa5, sizeof(uout));
        fresh();
        image_accel_job_t job = {0};
        job.engine = IMAGE_ACCEL_CPU;
        job.operation = IMAGE_ACCEL_BLEND565;
        job.work.blend = (image_accel_blend_t){ubase + 1, utint + 1, ualpha, uout + 1, 32U};
        uint32_t ticket = 0;
        CHECK(image_accel_submit(&job, &ticket) == 0);
        CHECK(image_accel_poll(ticket, NULL) == 0);
        CHECK(memcmp(uout + 1, ugold, 32U * sizeof(uint16_t)) == 0);
        CHECK(uout[0] == 0xa5a5U);
        CHECK(uout[33] == 0xa5a5U);
    }
}

#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
extern int sim_scalar_blend_calls;
#endif

static void test_aie_tnpu_inflight_fallback(void)
{
    enum { N = IMAGE_ACCEL_BLEND_MAX, STRIDE = IMAGE_ACCEL_FILTER_EDGE, BANK_COUNT = 16,
           BANK_OUT_STRIDE = IMAGE_ACCEL_FILTER_EDGE * BANK_COUNT + 8 };
    _Alignas(16) static uint16_t base[N], tint[N], out[N], gold[N];
    _Alignas(16) static uint8_t alpha[N];
    static uint8_t bank_in[STRIDE * STRIDE], bank_out[STRIDE * BANK_OUT_STRIDE];
    static int8_t bank_kernels[IMAGE_ACCEL_FILTER_BANK_MAX * 9];
    for (unsigned i = 0; i < N; ++i) {
        base[i] = (uint16_t)((i * 1237U + 5U) ^ 0x7bdeU);
        tint[i] = (uint16_t)((i * 3571U + 9U) ^ 0x1f3dU);
        alpha[i] = (uint8_t)((i * 13U + 2U) % 33U);
    }
    for (unsigned i = 0; i < sizeof(bank_in); ++i) bank_in[i] = (uint8_t)(i * 19U + 7U);
    for (unsigned i = 0; i < sizeof(bank_kernels); ++i) bank_kernels[i] = (int8_t)((int)(i % 5U) - 2);

    image_accel_blend_t ref = {base, tint, alpha, gold, N};
    image_accel_blend_cpu(&ref);
    image_accel_job_t blend = {0};
    blend.engine = IMAGE_ACCEL_CPU;
    blend.operation = IMAGE_ACCEL_BLEND565;
    blend.work.blend = (image_accel_blend_t){base, tint, alpha, out, N};

    image_accel_job_t bank = {0};
    bank.engine = IMAGE_ACCEL_TNPU;
    bank.operation = IMAGE_ACCEL_FILTER_BANK3;
    bank.work.bank = (image_accel_filter_bank_t){
        bank_in, bank_out, STRIDE, BANK_OUT_STRIDE, bank_kernels, BANK_COUNT};

    /* 1. Before any TNPU ticket exists: AIE path computes blend. */
    fresh();
    memset(out, 0xa5, sizeof(out));
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
    sim_scalar_blend_calls = 0;
#endif
    uint32_t blend_ticket = 0;
    CHECK(image_accel_submit(&blend, &blend_ticket) == 0);
    CHECK(image_accel_poll(blend_ticket, NULL) == 0);
    CHECK(memcmp(out, gold, sizeof(out)) == 0);
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
    CHECK(sim_scalar_blend_calls == 0);
#endif

    /* 2. In-flight TNPU ticket (pending): CPU blend uses exact scalar fallback. */
    fresh();
    mock.tnpu_bank_wait_pending = 1;
    uint32_t tnpu_ticket = 0;
    CHECK(image_accel_submit(&bank, &tnpu_ticket) == 0);
    CHECK(mock.tnpu_bank_submit_calls == 1);
    memset(out, 0xa5, sizeof(out));
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
    sim_scalar_blend_calls = 0;
#endif
    blend_ticket = 0;
    CHECK(image_accel_submit(&blend, &blend_ticket) == 0);
    CHECK(image_accel_poll(blend_ticket, NULL) == 0);
    CHECK(memcmp(out, gold, sizeof(out)) == 0);
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
    CHECK(sim_scalar_blend_calls == 1);
#endif
    CHECK(image_accel_poll(tnpu_ticket, NULL) == IMAGE_ACCEL_PENDING);
    CHECK(image_accel_poll(tnpu_ticket, NULL) == 0);
    CHECK(image_accel_poll(tnpu_ticket, NULL) == IMAGE_ACCEL_INVALID);

    /* 3. After TNPU ticket is reaped: AIE path resumes. */
    memset(out, 0xa5, sizeof(out));
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
    sim_scalar_blend_calls = 0;
#endif
    blend_ticket = 0;
    CHECK(image_accel_submit(&blend, &blend_ticket) == 0);
    CHECK(image_accel_poll(blend_ticket, NULL) == 0);
    CHECK(memcmp(out, gold, sizeof(out)) == 0);
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
    CHECK(sim_scalar_blend_calls == 0);
#endif

    /* 4. After TNPU ticket is discarded: AIE path resumes. */
    fresh();
    mock.tnpu_bank_wait_pending = 0;
    tnpu_ticket = 0;
    CHECK(image_accel_submit(&bank, &tnpu_ticket) == 0);
    CHECK(image_accel_discard(tnpu_ticket) == 0);
    memset(out, 0xa5, sizeof(out));
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
    sim_scalar_blend_calls = 0;
#endif
    blend_ticket = 0;
    CHECK(image_accel_submit(&blend, &blend_ticket) == 0);
    CHECK(image_accel_poll(blend_ticket, NULL) == 0);
    CHECK(memcmp(out, gold, sizeof(out)) == 0);
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
    CHECK(sim_scalar_blend_calls == 0);
#endif

    /* 5. A V0 in-flight ticket must not force scalar fallback. */
    fresh();
    uint16_t v0_base[N], v0_tint[N], v0_out[N];
    static uint8_t v0_alpha[N];
    memcpy(v0_base, base, sizeof(v0_base));
    memcpy(v0_tint, tint, sizeof(v0_tint));
    memcpy(v0_alpha, alpha, sizeof(v0_alpha));
    image_accel_job_t v0job = {0};
    v0job.engine = IMAGE_ACCEL_V0;
    v0job.operation = IMAGE_ACCEL_BLEND565;
    v0job.work.blend = (image_accel_blend_t){v0_base, v0_tint, v0_alpha, v0_out, N};
    mock.v0_poll_pending = 1;
    uint32_t v0_ticket = 0;
    CHECK(image_accel_submit(&v0job, &v0_ticket) == 0);
    memset(out, 0xa5, sizeof(out));
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
    sim_scalar_blend_calls = 0;
#endif
    blend_ticket = 0;
    CHECK(image_accel_submit(&blend, &blend_ticket) == 0);
    CHECK(image_accel_poll(blend_ticket, NULL) == 0);
    CHECK(memcmp(out, gold, sizeof(out)) == 0);
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
    CHECK(sim_scalar_blend_calls == 0);
#endif
    CHECK(image_accel_poll(v0_ticket, NULL) == IMAGE_ACCEL_PENDING);
    CHECK(image_accel_poll(v0_ticket, NULL) == 0);

    /* 6. A TNPU ticket already reaped by poll does not force fallback, and an
     * active CPU blend ticket in another slot does not confuse the check. */
    fresh();
    tnpu_ticket = 0;
    CHECK(image_accel_submit(&bank, &tnpu_ticket) == 0);
    mock.tnpu_bank_wait_pending = 0;
    CHECK(image_accel_poll(tnpu_ticket, NULL) == 0);
    blend_ticket = 0;
    uint32_t blend_ticket2 = 0;
    memset(out, 0xa5, sizeof(out));
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
    sim_scalar_blend_calls = 0;
#endif
    CHECK(image_accel_submit(&blend, &blend_ticket) == 0);
    CHECK(image_accel_submit(&blend, &blend_ticket2) == 0);
    CHECK(image_accel_poll(blend_ticket, NULL) == 0);
    CHECK(image_accel_poll(blend_ticket2, NULL) == 0);
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
    CHECK(sim_scalar_blend_calls == 0);
#endif
}

int main(void)
{
    test_open_close_ready();
    test_blend_cpu_normal_inplace();
    test_blend_rejections();
    test_blend_max_count();
    test_filter_normal_and_rejections();
    test_bank_normal_and_rejections();
    test_queue_full_and_tickets();
    test_ticket_wrap();
    test_v0_mock_semantics();
    test_tnpu_mock_semantics();
    test_overlap_invariant_examples();
    test_pointer_arithmetic_bounds();
    test_ticket_wrap_full();
    test_blend_reference_sweep();
    test_aie_tnpu_inflight_fallback();
    printf("checks=%d failures=%d\n", checks, failures);
    return failures ? 1 : 0;
}
