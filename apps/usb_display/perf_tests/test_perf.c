#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "usb_display_perf.h"

int main(void)
{
    usb_perf_snapshot_t p;
    usb_perf_heap_t h = {true, 16000000U, 12000000U, 1000000U, 11000000U};
    usb_perf_init(100U, 20U);
    usb_perf_snapshot(&p);
    assert(!p.osd.rates_valid && !p.osd.cpu_valid && !p.osd.heap_valid);
    usb_perf_add(UP_PRESENT_REQUESTS, 100U);
    usb_perf_add(UP_REPEATS, 50U);
    usb_perf_add(UP_SUBMITTED, 50U);
    usb_perf_add(UP_PAYLOAD_BYTES, 2500000U);
    usb_perf_record(UP_DECODE, 2000U);
    usb_perf_record(UP_DECODE, 4000U);
    usb_perf_sample(1000100U, 750020U, &h);
    usb_perf_snapshot(&p);
    assert(p.window_us == 1000000U && p.osd.submit_fps_x10 == 500U);
    assert(p.osd.payload_bytes_s == 2500000U && p.osd.cpu_busy_x10 == 250U);
    assert(p.osd.cpu_valid && p.heap_min_sampled == 12000000U);
    assert(p.timing[UP_DECODE].count == 2U && p.timing[UP_DECODE].sum_us == 6000U);
    assert(p.timing[UP_DECODE].max_us == 4000U);

    /* No packets: a delayed 1.25-second sample must report zero rates. */
    h.free_bytes = 10000000U;
    usb_perf_sample(2250100U, 2000020U, &h);
    usb_perf_snapshot(&p);
    assert(p.osd.submit_fps_x10 == 0U && p.osd.payload_bytes_s == 0U);
    assert(p.osd.cpu_busy_x10 == 0U && p.osd.cpu_valid);
    assert(p.timing[UP_DECODE].count == 0U && p.timing[UP_DECODE].max_us == 0U);
    assert(p.heap_min_sampled == 10000000U);

    /* Timebase beyond 32-bit microseconds and payload beyond 4 GiB. */
    usb_perf_init((1ULL << 32) + 100U, (1ULL << 32) - 1000U);
    usb_perf_add(UP_PAYLOAD_BYTES, (1ULL << 32) + 1234U);
    usb_perf_add(UP_SUBMITTED, 150U);
    usb_perf_sample((1ULL << 32) + 3000100U, (1ULL << 32) + 1499000U, &h);
    usb_perf_snapshot(&p);
    assert(p.counters[UP_PAYLOAD_BYTES] == (1ULL << 32) + 1234U);
    assert(p.osd.payload_bytes_s == ((1ULL << 32) + 1234U) / 3U);
    assert(p.osd.submit_fps_x10 == 500U && p.osd.cpu_busy_x10 == 500U);
    assert(p.session == 2U && p.sequence == 1U);

    /* Invalid idle accounting never preserves a stale good CPU number. */
    h.valid = false;
    usb_perf_sample((1ULL << 32) + 4000100U, 0U, &h);
    usb_perf_snapshot(&p);
    assert(!p.osd.cpu_valid && !p.osd.heap_valid);
    assert(p.osd.cpu_busy_x10 == 0U);
    usb_perf_sample((1ULL << 32) + 5000100U, 2000000U, &h);
    usb_perf_snapshot(&p);
    assert(!p.osd.cpu_valid);
    usb_perf_sample((1ULL << 32) + 5000100U, 2000000U, &h);
    usb_perf_snapshot(&p);
    assert(p.sequence == 3U); /* Zero elapsed does not consume a window. */

    usb_perf_init(0, 0);
    usb_perf_add(UP_REPEATS, 1000U);
    usb_perf_sample(1000000U, 0U, &h);
    usb_perf_sample_cost(23U);
    usb_perf_snapshot(&p);
    assert(p.osd.cpu_busy_x10 == 1000U && p.osd.submit_fps_x10 == 0U);
    assert(p.sample_cost_us == 23U && p.counters[UP_SUBMITTED] == 0U);
    usb_perf_init(0, 0);
    usb_perf_add(UP_SUBMITTED, 999999999999999999ULL);
    usb_perf_sample(999999999999999999ULL, 333333333333333333ULL, &h);
    usb_perf_snapshot(&p);
    assert(p.osd.submit_fps_x10 == 10000000U);
    assert(p.osd.cpu_busy_x10 == 666U);
    /* Host's 128-bit oracle checks overflow-safe firmware arithmetic. */
    uint64_t rng = 1234567U;
    for (unsigned i = 0; i < 1000; ++i) {
        rng = rng * 6364136223846793005ULL + 1U;
        uint64_t bytes = rng;
        rng = rng * 6364136223846793005ULL + 1U;
        uint64_t elapsed = rng ? rng : 1U;
        __uint128_t expected = (__uint128_t)bytes * 1000000U / elapsed;
        usb_perf_init(0, 0);
        usb_perf_add(UP_PAYLOAD_BYTES, bytes);
        usb_perf_sample(elapsed, elapsed / 2U, &h);
        usb_perf_snapshot(&p);
        assert(p.osd.payload_bytes_s == (expected > UINT32_MAX ? UINT32_MAX : (uint32_t)expected));
        assert(p.osd.cpu_busy_x10 >= 500U && p.osd.cpu_busy_x10 <= 1000U);
    }
    puts("PASS rates, silence, repeats, jitter, >4GiB, >32bit time, invalid CPU, reset, timing windows");
    return 0;
}
