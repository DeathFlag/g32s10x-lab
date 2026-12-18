#include "image_accel_v0.h"
#include "image_accel_tnpu.h"

#include <stdint.h>
#include <string.h>

#include "mock_backends.h"

mock_backends_t mock;

uint64_t sys_time_get_us(void)
{
    mock.time_us += 10U;
    return mock.time_us;
}

void mock_reset(void)
{
    memset(&mock, 0, sizeof(mock));
}

int image_accel_v0_init(void)
{
    ++mock.v0_init_calls;
    return mock.v0_init_rc;
}

int image_accel_v0_submit(const uint16_t *base, const uint16_t *target,
                          const uint8_t *alpha, uint16_t *out,
                          unsigned count, uint32_t *seq)
{
    ++mock.v0_submit_calls;
    mock.v0_base = base;
    mock.v0_target = target;
    mock.v0_alpha = alpha;
    mock.v0_out = out;
    mock.v0_count = count;
    if (mock.v0_submit_rc != 0) {
        return mock.v0_submit_rc;
    }
    *seq = ++mock.next_device_seq;
    return 0;
}

int image_accel_v0_poll(uint32_t seq)
{
    ++mock.v0_poll_calls;
    mock.v0_last_poll_seq = seq;
    if (mock.v0_poll_pending > 0) {
        --mock.v0_poll_pending;
        return 1;
    }
    return mock.v0_poll_rc;
}

int image_accel_v0_discard(uint32_t seq)
{
    ++mock.v0_discard_calls;
    mock.v0_last_discard_seq = seq;
    return mock.v0_discard_rc;
}

int image_accel_v0_submit_profile(const uint16_t *base, const uint16_t *target,
                                  const uint8_t *alpha, uint16_t *out, unsigned count,
                                  enum image_accel_v0_kernel kernel, uint32_t *seq)
{
    (void)kernel;
    return image_accel_v0_submit(base, target, alpha, out, count, seq);
}

int image_accel_v0_get_profile(uint32_t seq, image_accel_v0_profile_t *profile)
{
    (void)seq;
    (void)profile;
    return 0;
}

int image_accel_tnpu_submit(const uint8_t *src, size_t stride, const int8_t kernel[9])
{
    ++mock.tnpu_submit_calls;
    mock.tnpu_src = src;
    mock.tnpu_stride = stride;
    mock.tnpu_kernel = kernel;
    return mock.tnpu_submit_rc;
}

int image_accel_tnpu_wait(uint8_t *dst, size_t stride, unsigned timeout_ms)
{
    ++mock.tnpu_wait_calls;
    mock.tnpu_dst = dst;
    mock.tnpu_dst_stride = stride;
    mock.tnpu_timeout = timeout_ms;
    if (mock.tnpu_wait_pending > 0) {
        --mock.tnpu_wait_pending;
        return IMAGE_ACCEL_TNPU_PENDING;
    }
    return mock.tnpu_wait_rc;
}

int image_accel_tnpu_bank_submit(const uint8_t *src, size_t stride, const int8_t *kernels,
                                uint8_t count)
{
    ++mock.tnpu_bank_submit_calls;
    mock.tnpu_src = src;
    mock.tnpu_stride = stride;
    mock.tnpu_kernel = kernels;
    mock.tnpu_count = count;
    return mock.tnpu_bank_submit_rc;
}

int image_accel_tnpu_bank_wait(uint8_t *dst, size_t stride, unsigned timeout_ms)
{
    ++mock.tnpu_bank_wait_calls;
    mock.tnpu_dst = dst;
    mock.tnpu_dst_stride = stride;
    mock.tnpu_timeout = timeout_ms;
    if (mock.tnpu_bank_wait_pending > 0) {
        --mock.tnpu_bank_wait_pending;
        return IMAGE_ACCEL_TNPU_PENDING;
    }
    return mock.tnpu_bank_wait_rc;
}

int image_accel_tnpu_fixture_submit(void)
{
    return 0;
}

int image_accel_tnpu_fixture_wait(unsigned timeout_ms)
{
    (void)timeout_ms;
    return 0;
}

int image_accel_tnpu_selftest(void)
{
    ++mock.tnpu_selftest_calls;
    return mock.tnpu_selftest_rc;
}

int image_accel_tnpu_last_times(image_accel_tnpu_times_t *times)
{
    if (times) {
        memset(times, 0, sizeof(*times));
    }
    return 0;
}

int image_accel_tnpu_set_reference_collect(int enabled)
{
    (void)enabled;
    return 0;
}

int image_accel_tnpu_discard(unsigned timeout_ms)
{
    ++mock.tnpu_discard_calls;
    mock.tnpu_timeout = timeout_ms;
    if (mock.tnpu_discard_pending > 0) {
        --mock.tnpu_discard_pending;
        return IMAGE_ACCEL_TNPU_PENDING;
    }
    return mock.tnpu_discard_rc;
}

void image_accel_tnpu_release(void)
{
    ++mock.tnpu_release_calls;
}
