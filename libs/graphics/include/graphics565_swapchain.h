#ifndef GRAPHICS565_SWAPCHAIN_H
#define GRAPHICS565_SWAPCHAIN_H

#include <stdbool.h>

#include "fb.h"
#include "graphics565_damage.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GRAPHICS565_SWAPCHAIN_HISTORY 240U

typedef struct {
    uint32_t submitted, presented, errors, scans, time_us;
    uint32_t site_confirmed, site_fallback, last_site;
    unsigned buffers;
    bool asynchronous, site_enabled;
} graphics565_swapchain_state_t;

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
 * Copy the last presented frame into a disjoint RGB565 surface. Sampling
 * starts at the top-left pixel. Use a step of one for a full-size copy.
 */
int graphics565_swapchain_copy_front(const graphics565_surface_t *destination, uint32_t step);

#ifdef __cplusplus
}
#endif

#endif
