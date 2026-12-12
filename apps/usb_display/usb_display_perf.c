#include <limits.h>
#include <stddef.h>
#include <string.h>
#include "usb_display_perf.h"

/* Single V1 core: short IRQ guards prevent torn RV32 reads of 64-bit values.
 * No allocation, logging, heap scan or hardware wait occurs inside a guard. */
#ifndef USB_PERF_HOST_TEST
#include "irqflags.h"
#define PERF_LOCK() irq_flags_t flags; local_irq_save(flags)
#define PERF_UNLOCK() local_irq_restore(flags)
#else
#define PERF_LOCK() ((void)0)
#define PERF_UNLOCK() ((void)0)
#endif

const char *const usb_perf_counter_names[UP_COUNTER_COUNT] = {
    "rx_packets", "usb_bytes", "payload_bytes", "raw_packets", "commands",
    "present_requests", "repeats", "submitted", "bad_packet", "reject",
    "decoded", "decode_error", "submit_error", "alloc_error", "rx_no_buffer",
    "put_error", "superseded", "rx_batches", "jpeg_queued",
    "rx_overlap_packets", "rx_overlap_bytes", "rect_applied", "rect_reject",
    "mjpeg_submitted", "rgb_submitted", "rect_copy_bytes"
};
const char *const usb_perf_stage_names[UP_STAGE_COUNT] = {
    "rx_wait", "copy", "assembly", "decode", "osd", "submit", "present",
    "media_queue", "pan_to_submit"
};

static struct {
    uint64_t counters[UP_COUNTER_COUNT];
    usb_perf_timing_t window[UP_STAGE_COUNT];
    usb_perf_snapshot_t last;
    uint64_t start_us;
    uint64_t last_us;
    uint64_t last_idle_us;
    bool heap_seen;
} s_perf;
static uint32_t s_session;

static uint32_t perf_rate(uint64_t delta, uint32_t scale, uint64_t elapsed)
{
    uint64_t value;
    if (elapsed == 0U) {
        return 0U;
    }
    /* Usually one multiply/divide. The rare overflow path uses integer long
     * division, so even extreme elapsed times cannot turn 100% into UINT_MAX. */
    if (delta > UINT64_MAX / scale) {
        uint64_t whole = delta / elapsed;
        uint64_t part = delta % elapsed;
        uint64_t remainder = 0U;
        uint64_t fraction = 0U;
        if (whole > UINT32_MAX / scale) {
            return UINT32_MAX;
        }
        for (int bit = 31; bit >= 0; --bit) {
            fraction *= 2U;
            if (remainder >= elapsed - remainder) {
                remainder -= elapsed - remainder;
                fraction++;
            } else {
                remainder *= 2U;
            }
            if ((scale >> bit) & 1U) {
                if (remainder >= elapsed - part) {
                    remainder -= elapsed - part;
                    fraction++;
                } else {
                    remainder += part;
                }
            }
        }
        value = whole * scale + fraction;
    } else {
        value = delta * scale / elapsed;
    }
    return value > UINT32_MAX ? UINT32_MAX : (uint32_t)value;
}

void usb_perf_init(uint64_t now_us, uint64_t idle_us)
{
    PERF_LOCK();
    memset(&s_perf, 0, sizeof(s_perf));
    s_perf.start_us = now_us;
    s_perf.last_us = now_us;
    s_perf.last_idle_us = idle_us;
    s_perf.last.session = ++s_session;
    PERF_UNLOCK();
}

void usb_perf_add(usb_perf_counter_t counter, uint64_t value)
{
    if ((unsigned)counter < UP_COUNTER_COUNT) {
        PERF_LOCK();
        s_perf.counters[counter] += value;
        PERF_UNLOCK();
    }
}

void usb_perf_record(usb_perf_stage_t stage, uint64_t elapsed_us)
{
    if ((unsigned)stage < UP_STAGE_COUNT) {
        PERF_LOCK();
        usb_perf_timing_t *t = &s_perf.window[stage];
        t->count++;
        t->sum_us += elapsed_us;
        if (elapsed_us > t->max_us) {
            t->max_us = elapsed_us;
        }
        PERF_UNLOCK();
    }
}

void usb_perf_sample(uint64_t now_us, uint64_t idle_us,
                     const usb_perf_heap_t *heap)
{
    uint64_t elapsed;
    uint64_t idle;
    PERF_LOCK();
    if (now_us <= s_perf.last_us) {
        PERF_UNLOCK();
        return;
    }
    elapsed = now_us - s_perf.last_us;
    idle = idle_us - s_perf.last_idle_us;
    s_perf.last.window_us = elapsed;
    s_perf.last.at_us = now_us;
    s_perf.last.sequence++;
    s_perf.last.osd.rates_valid = true;
    s_perf.last.osd.submit_fps_x10 = perf_rate(
        s_perf.counters[UP_SUBMITTED] - s_perf.last.counters[UP_SUBMITTED],
        10000000U, elapsed);
    s_perf.last.osd.payload_bytes_s = perf_rate(
        s_perf.counters[UP_PAYLOAD_BYTES] - s_perf.last.counters[UP_PAYLOAD_BYTES],
        1000000U, elapsed);
    s_perf.last.osd.cpu_valid = idle_us >= s_perf.last_idle_us && idle <= elapsed;
    s_perf.last.osd.cpu_busy_x10 = s_perf.last.osd.cpu_valid
        ? perf_rate(elapsed - idle, 1000U, elapsed) : 0U;
    s_perf.last.osd.uptime_s = (uint32_t)((now_us - s_perf.start_us) / 1000000U);
    s_perf.last.heap = *heap;
    s_perf.last.osd.heap_valid = heap->valid;
    s_perf.last.osd.heap_free = heap->free_bytes;
    if (heap->valid && (!s_perf.heap_seen || heap->free_bytes < s_perf.last.heap_min_sampled)) {
        s_perf.last.heap_min_sampled = heap->free_bytes;
        s_perf.heap_seen = true;
    }
    memcpy(s_perf.last.counters, s_perf.counters, sizeof(s_perf.counters));
    memcpy(s_perf.last.timing, s_perf.window, sizeof(s_perf.window));
    memset(s_perf.window, 0, sizeof(s_perf.window));
    s_perf.last_us = now_us;
    s_perf.last_idle_us = idle_us;
    PERF_UNLOCK();
}

void usb_perf_sample_cost(uint64_t elapsed_us)
{
    PERF_LOCK();
    s_perf.last.sample_cost_us = elapsed_us;
    PERF_UNLOCK();
}

void usb_perf_snapshot(usb_perf_snapshot_t *out)
{
    PERF_LOCK();
    *out = s_perf.last;
    PERF_UNLOCK();
}

void usb_perf_osd(usb_perf_osd_t *out)
{
    PERF_LOCK();
    *out = s_perf.last.osd;
    PERF_UNLOCK();
}
