#ifndef CPR_DISPLAY_H
#define CPR_DISPLAY_H

#include <stdbool.h>
#include <stdint.h>

#include "graphics565_swapchain.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CPR_DISP_W 480U
#define CPR_DISP_H 854U
#define CPR_SHOT_HALF_W (CPR_DISP_W / 2U)
#define CPR_SHOT_HALF_H (CPR_DISP_H / 2U)
#define CPR_DISPLAY_HISTORY GRAPHICS565_SWAPCHAIN_HISTORY

typedef graphics565_swapchain_state_t cpr_display_state_t;

typedef struct {
    int id;
    int x;
    int y;
    int event; /* DOWN, MOVE, UP from cpr_game.h */
    uint64_t timestamp_us;
} cpr_touch_ev_t;

uint64_t cpr_now_us(void);

int cpr_display_init(void);
uint16_t *cpr_display_acquire(uint32_t *stride_out);
void cpr_display_discard(void);
int cpr_display_present(uint32_t draw_us);
int cpr_display_wait_idle(void);
uint32_t cpr_display_stride(void);
unsigned cpr_display_measure(cpr_display_state_t *state, uint32_t first,
                             uint32_t *draws, uint32_t *pans, unsigned capacity);
/* Upper limits 4, 8, 12, 16.667 ms, then overflow. */
void cpr_display_histogram(const uint32_t *samples, unsigned count, unsigned bins[5]);
int cpr_display_capture(uint16_t *pixels, uint32_t width, uint32_t height, uint32_t step);

/* Drain up to max_events native GT9xx multi-touch events (non-blocking).
 * Tracks last known (x,y) per contact id so finger release passes exact
 * lift-off coordinates instead of (-1,-1). */
unsigned cpr_display_poll_touch(cpr_touch_ev_t *out, unsigned max_events);
bool cpr_display_touch_ready(void);
uint32_t cpr_display_touch_events_seen(void);

#ifdef __cplusplus
}
#endif

#endif /* CPR_DISPLAY_H */
