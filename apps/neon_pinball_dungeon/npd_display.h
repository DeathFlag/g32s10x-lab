#ifndef NPD_DISPLAY_H
#define NPD_DISPLAY_H

#include <stdbool.h>
#include <stdint.h>

#include "graphics565_swapchain.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NPD_DISP_W 480U
#define NPD_DISP_H 854U
#define NPD_SHOT_HALF_W (NPD_DISP_W / 2U)
#define NPD_SHOT_HALF_H (NPD_DISP_H / 2U)
#define NPD_DISPLAY_HISTORY GRAPHICS565_SWAPCHAIN_HISTORY

typedef graphics565_swapchain_state_t npd_display_state_t;

typedef struct {
    int id;
    int x;
    int y;
    int down;
    uint64_t timestamp_us;
} npd_touch_ev_t;

uint64_t npd_now_us(void);

int npd_display_init(void);
uint16_t *npd_display_acquire(uint32_t *stride_out);
void npd_display_discard(void);
int npd_display_present(uint32_t draw_us);
int npd_display_wait_idle(void);
uint32_t npd_display_stride(void);
unsigned npd_display_measure(npd_display_state_t *state, uint32_t first,
                             uint32_t *draws, uint32_t *pans, unsigned capacity);
int npd_display_capture(uint16_t *pixels, uint32_t width, uint32_t height, uint32_t step);

/* Drain up to max_events native GT9xx multi-touch events (non-blocking).
 * Tracks last known (x,y) per contact id so finger release passes exact
 * lift-off coordinates instead of (-1,-1). */
unsigned npd_display_poll_touch(npd_touch_ev_t *out, unsigned max_events);
bool npd_display_touch_ready(void);
uint32_t npd_display_touch_events_seen(void);

#ifdef __cplusplus
}
#endif

#endif /* NPD_DISPLAY_H */
