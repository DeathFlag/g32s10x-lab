#ifndef GFX_DISPLAY_H
#define GFX_DISPLAY_H
#include "gfx.h"
#ifdef __cplusplus
extern "C" {
#endif
#define GFX_HISTORY 240U
enum {
    GFX_OBSERVE_QUEUE = 1U << 0,
    GFX_OBSERVE_SUBMIT = 1U << 1,
    GFX_OBSERVE_WAIT = 1U << 2,
    GFX_OBSERVE_RETIRE = 1U << 3,
    GFX_OBSERVE_ALL = 0x0FU,
};
typedef struct {
    gfx_format_t pixel_format;
    unsigned width, height, pages, rotation; /* clockwise degrees */
    size_t stride, page_bytes;
    void *plane[3];
    bool supports_proof;
} gfx_geometry_t;
typedef struct {
    uint32_t scan, address;
    bool scan_valid, confirmed;
    uint32_t count_errors;
} gfx_scan_proof_t;

typedef struct {
    uint32_t draw_us, present_us;
} gfx_frame_sample_t;

typedef struct {
    /* Only drawing is writable by the producer. The other indices, including
     * retiring, stay reserved until the presenter proves them safe to reuse. */
    int front, drawing, queued, presenting, retiring;
    uint32_t next_draw_us, retire_scan, submitted, presented, errors;
    uint32_t confirmed, fallback, last_site;
    bool failed, async, use_site, retire_scan_valid;
    unsigned buffers;
    /* Observation counters, updated at events under display_lock. */
    uint32_t obs_queued, obs_queue_waits, obs_queue_timeouts;
    uint32_t obs_submit_ok, obs_submit_failed, obs_full_pans;
    uint32_t obs_pending_waits, obs_pending_timeouts;
    uint32_t obs_retire_confirmed, obs_retire_conservative, obs_retire_released;
    uint32_t obs_scan_count_errors;
} gfx_pipeline_t;

typedef struct {
    const uint16_t *background;
    uint32_t generation, stride;
    gfx_damage_t damage;
} gfx_slot_content_t;

typedef struct {
    uint32_t submitted, presented, errors, scans, time_us;
    uint32_t site_confirmed, site_fallback, last_site;
    unsigned buffers;
    bool asynchronous, site_enabled;
} gfx_swapchain_state_t;

typedef struct {
    uint32_t queued, queue_waits, queue_timeouts;
    uint32_t submit_ok, submit_failed, full_pans;
    uint32_t pending_waits, pending_timeouts;
    uint32_t retire_confirmed, retire_conservative, retire_released;
    uint32_t scan_count_errors;
} gfx_swapchain_observe_t;


typedef struct {
    int (*get_geometry)(void *, gfx_geometry_t *);
    int (*cache_sync)(void *, unsigned, const gfx_damage_t *); /* NULL = full */
    int (*commit)(void *, unsigned); /* success includes a latched completion */
    bool (*query_retire)(void *, uint32_t *); /* monotonic frame end count */
    gfx_scan_proof_t (*prove_scanout)(void *, unsigned, bool);
    int (*drain_and_reset)(void *); /* returns 0 only once stopped */
    uint32_t (*now_us)(void *);
    void (*yield_ms)(void *);
    void (*lock)(void *), (*unlock)(void *);
} gfx_display_ops_t;

/* Zero initialize. One producer, at most one pump. Join the pump before close.
 * Fields are private storage. Do not copy a live instance. */
typedef struct {
    const gfx_display_ops_t *ops;
    void *device;
    gfx_geometry_t info;
    gfx_pipeline_t pipeline;
    gfx_slot_content_t contents[3];
    bool lease_restored, needs_full[3];
    gfx_frame_sample_t history[GFX_HISTORY];
} gfx_swapchain_t;

int gfx_swapchain_open(gfx_swapchain_t *, const gfx_display_ops_t *, void *, bool triple);
int gfx_swapchain_close(gfx_swapchain_t *);
int gfx_swapchain_acquire(gfx_swapchain_t *, gfx_surface_t *);
int gfx_swapchain_restore(gfx_swapchain_t *, const gfx_surface_t *, uint32_t, size_t *);
void gfx_swapchain_discard(gfx_swapchain_t *);
int gfx_swapchain_present(gfx_swapchain_t *, uint32_t, const gfx_damage_t *);
int gfx_swapchain_pump(gfx_swapchain_t *);
int gfx_swapchain_wait_idle(gfx_swapchain_t *);
int gfx_swapchain_set_async(gfx_swapchain_t *, bool);
int gfx_swapchain_set_proof(gfx_swapchain_t *, bool);
unsigned gfx_swapchain_measure(gfx_swapchain_t *, gfx_swapchain_state_t *, uint32_t,
                               uint32_t *, uint32_t *, unsigned);
unsigned gfx_swapchain_observe(gfx_swapchain_t *, unsigned, gfx_swapchain_observe_t *);
int gfx_swapchain_copy_front(gfx_swapchain_t *, const gfx_surface_t *, uint32_t);
#ifdef __cplusplus
}
#endif
#endif
