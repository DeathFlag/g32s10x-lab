#ifndef TESTS_HOST_MOCK_BACKENDS_H
#define TESTS_HOST_MOCK_BACKENDS_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint64_t time_us;
    uint32_t next_device_seq;
    int v0_init_calls, v0_init_rc;
    int v0_submit_calls, v0_submit_rc;
    const uint16_t *v0_base, *v0_target;
    const uint8_t *v0_alpha;
    uint16_t *v0_out;
    unsigned v0_count;
    int v0_poll_calls, v0_poll_rc, v0_poll_pending;
    uint32_t v0_last_poll_seq;
    int v0_discard_calls, v0_discard_rc;
    uint32_t v0_last_discard_seq;
    int v0_init_ready;
    int tnpu_submit_calls, tnpu_submit_rc;
    const uint8_t *tnpu_src;
    size_t tnpu_stride;
    const int8_t *tnpu_kernel;
    unsigned tnpu_count;
    int tnpu_wait_calls, tnpu_wait_rc, tnpu_wait_pending;
    uint8_t *tnpu_dst;
    size_t tnpu_dst_stride;
    unsigned tnpu_timeout;
    int tnpu_bank_submit_calls, tnpu_bank_submit_rc;
    int tnpu_bank_wait_calls, tnpu_bank_wait_rc, tnpu_bank_wait_pending;
    int tnpu_discard_calls, tnpu_discard_rc, tnpu_discard_pending;
    int tnpu_selftest_calls, tnpu_selftest_rc;
    int tnpu_release_calls;
} mock_backends_t;

extern mock_backends_t mock;

void mock_reset(void);

#endif
