#ifndef USB_DISPLAY_PERF_H
#define USB_DISPLAY_PERF_H

#include <stdbool.h>
#include <stdint.h>

/* Counters reset on service start. All byte counters are 64-bit. */
typedef enum {
    UP_RX_PACKETS, UP_USB_BYTES, UP_PAYLOAD_BYTES, UP_RAW_PACKETS,
    UP_COMMANDS, UP_PRESENT_REQUESTS, UP_REPEATS, UP_SUBMITTED,
    UP_BAD_PACKET, UP_REJECT, UP_DECODED, UP_DECODE_ERROR,
    UP_SUBMIT_ERROR, UP_ALLOC_ERROR, UP_RX_NO_BUFFER, UP_PUT_ERROR,
    UP_SUPERSEDED, UP_RX_BATCHES, UP_JPEG_QUEUED,
    UP_RX_OVERLAP_PACKETS, UP_RX_OVERLAP_BYTES,
    UP_RECT_APPLIED, UP_RECT_REJECT, UP_MJPEG_SUBMITTED, UP_RGB_SUBMITTED,
    UP_RECT_COPY_BYTES,
    UP_COUNTER_COUNT
} usb_perf_counter_t;

typedef enum {
    UP_RX_WAIT, UP_COPY, UP_ASSEMBLY, UP_DECODE, UP_OSD,
    UP_SUBMIT, UP_PRESENT, UP_MEDIA_QUEUE, UP_PAN_TO_SUBMIT, UP_STAGE_COUNT
} usb_perf_stage_t;

typedef struct {
    uint64_t count;
    uint64_t sum_us;
    uint64_t max_us;
} usb_perf_timing_t;

typedef struct {
    bool valid;
    uint32_t capacity;
    uint32_t free_bytes;
    uint32_t reusable;
    uint32_t uncommitted;
} usb_perf_heap_t;

typedef struct {
    bool rates_valid;
    bool cpu_valid;
    bool heap_valid;
    uint32_t submit_fps_x10;
    uint32_t payload_bytes_s;
    uint32_t cpu_busy_x10;
    uint32_t heap_free;
    uint32_t uptime_s;
} usb_perf_osd_t;

typedef struct {
    uint32_t session;
    uint32_t sequence;
    uint64_t at_us;
    uint64_t window_us;
    uint64_t sample_cost_us;
    usb_perf_osd_t osd;
    usb_perf_heap_t heap;
    uint32_t heap_min_sampled;
    uint64_t counters[UP_COUNTER_COUNT];
    /* Completed calls in the last window, NOT additive CPU time. */
    usb_perf_timing_t timing[UP_STAGE_COUNT];
} usb_perf_snapshot_t;

extern const char *const usb_perf_counter_names[UP_COUNTER_COUNT];
extern const char *const usb_perf_stage_names[UP_STAGE_COUNT];

void usb_perf_init(uint64_t now_us, uint64_t idle_us);
void usb_perf_add(usb_perf_counter_t counter, uint64_t value);
void usb_perf_record(usb_perf_stage_t stage, uint64_t elapsed_us);
void usb_perf_sample(uint64_t now_us, uint64_t idle_us,
                     const usb_perf_heap_t *heap);
void usb_perf_sample_cost(uint64_t elapsed_us);
void usb_perf_snapshot(usb_perf_snapshot_t *out);
void usb_perf_osd(usb_perf_osd_t *out);

#endif
