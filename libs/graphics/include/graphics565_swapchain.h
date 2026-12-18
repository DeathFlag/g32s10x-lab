#ifndef GRAPHICS565_SWAPCHAIN_H
#define GRAPHICS565_SWAPCHAIN_H

#include <stdbool.h>

#include "fb.h"
#include "graphics565_damage.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GRAPHICS565_SWAPCHAIN_HISTORY 240U

/* Snapshot counters. scans is the SDK frame-end counter, not an independent
 * scan measurement; site_confirmed and site_fallback distinguish retirement
 * proof from conservative frame-end waiting. */
typedef struct {
    uint32_t submitted, presented, errors, scans, time_us;
    uint32_t site_confirmed, site_fallback, last_site;
    unsigned buffers;
    bool asynchronous, site_enabled;
} graphics565_swapchain_state_t;

/*
 * Optional observation sections for graphics565_swapchain_observe(). Counters
 * are fixed-size and updated under the swapchain lock at events, with no
 * framebuffer I/O and no extra scan reads. Only requested sections are copied;
 * fields outside the requested sections are zero. These are additive proof,
 * not an independent scan measurement; scans in measure() remains the SDK
 * frame-end counter, and SITE proof is additional evidence only.
 *
 * QUEUE: queued counts frames admitted to the presenter queue; queue_waits
 *   counts present calls that had to wait for queue space; queue_timeouts
 *   counts those waits that expired without admission.
 * SUBMIT: submit_ok/submit_failed count pan return outcomes; full_pans counts
 *   successful fb_pan_display submissions.
 * WAIT: pending_waits counts calls that had to wait for queued/presenting/
 *   retiring state; pending_timeouts counts those waits that expired.
 * RETIRE: retire_confirmed counts successful SITE proofs;
 *   retire_conservative counts completions left to frame-end count waiting;
 *   retire_released counts retiring slots observed released by a frame-end
 *   count change; scan_count_errors counts failed fb_get_frame_end_count reads.
 */
enum {
    GRAPHICS565_SWAPCHAIN_OBSERVE_QUEUE = 1U << 0,
    GRAPHICS565_SWAPCHAIN_OBSERVE_SUBMIT = 1U << 1,
    GRAPHICS565_SWAPCHAIN_OBSERVE_WAIT = 1U << 2,
    GRAPHICS565_SWAPCHAIN_OBSERVE_RETIRE = 1U << 3,
    GRAPHICS565_SWAPCHAIN_OBSERVE_ALL = 0x0FU,
};

typedef struct {
    uint32_t queued, queue_waits, queue_timeouts;
    uint32_t submit_ok, submit_failed, full_pans;
    uint32_t pending_waits, pending_timeouts;
    uint32_t retire_confirmed, retire_conservative, retire_released;
    uint32_t scan_count_errors;
} graphics565_swapchain_observe_t;

/*
 * Bind the single G32S10 DPU for the firmware lifetime. The caller supplies
 * a freshly enabled, exclusive RGB565 framebuffer handle for continuous
 * TFT/DSI memory scanout. Keep the handle open and leave its layer config and
 * pan operations to the swapchain.
 * Thread context only. Initialize once, before starting the game loop.
 * Third-buffer or presenter allocation failure uses synchronous double
 * buffering. A failed initialization leaves ownership with the caller.
 */
int graphics565_swapchain_init(fb_handle_t *display, bool try_triple_buffer);

/*
 * The renderer is a single producer. An acquired surface is writable until
 * present/discard. Present consumes the lease, including on errors. A scanout
 * error can leave a descriptor in hardware, so its buffer remains reserved
 * and the swapchain stops granting leases. Stride is in 16-bit pixels.
 */
int graphics565_swapchain_acquire(graphics565_surface_t *surface);
void graphics565_swapchain_discard(void);
int graphics565_swapchain_present(uint32_t draw_us);
uint32_t graphics565_swapchain_stride(void);

/*
 * Restore the background once per lease, before drawing. The background must
 * be a separate, immutable surface of the same dimensions. Use a new
 * generation when changing its pixels in place. A slot without a matching
 * background receives a full copy. The same pointer, stride, and generation
 * allow restoration of only the previously submitted damage on that slot.
 */
int graphics565_swapchain_restore_background(const graphics565_surface_t *background,
                                              uint32_t generation, size_t *pixels_restored);

/*
 * Include every pixel drawn over the restored background in damage. An empty
 * list represents a frame containing only the background. If the lease did
 * not restore a background, or damage is NULL, the next restore fully
 * initializes this slot. Both present variants consume the lease.
 */
int graphics565_swapchain_present_damage(uint32_t draw_us, const graphics565_damage_t *damage);

/* Wait for queued, presenting, and retiring buffers. Serialize setters with the producer. */
int graphics565_swapchain_wait_idle(void);
int graphics565_swapchain_set_async(bool active);
int graphics565_swapchain_set_site(bool active);

/* Snapshot counters and optionally copy the most recent timing samples. */
unsigned graphics565_swapchain_measure(graphics565_swapchain_state_t *state, uint32_t first,
                                       uint32_t *draws, uint32_t *pans, unsigned capacity);

/*
 * Copy selected observation sections in one lock acquisition without touching
 * the framebuffer or reading scan counters. Only sections in mask are copied;
 * absent sections read as zero. Returns the copied mask, or 0 on bad arguments.
 * These counters are additive proof and keep the existing measure() path intact.
 */
unsigned graphics565_swapchain_observe(unsigned sections,
                                       graphics565_swapchain_observe_t *state);

/*
 * Copy the last presented frame into a disjoint RGB565 surface. Sampling
 * starts at the top-left pixel. Use a step of one for a full-size copy.
 */
int graphics565_swapchain_copy_front(const graphics565_surface_t *destination, uint32_t step);

#ifdef __cplusplus
}
#endif

#endif
