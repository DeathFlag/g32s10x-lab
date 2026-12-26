#ifndef GRAPHICS_LAB_DISPLAY_H
#define GRAPHICS_LAB_DISPLAY_H

#include "graphics565_swapchain.h"

#define LAB_DISPLAY_HISTORY GRAPHICS565_SWAPCHAIN_HISTORY

typedef graphics565_swapchain_state_t lab_display_state_t;

int lab_display_init(bool allow_triple_buffer);
int lab_display_init_clocked(bool allow_triple_buffer, bool use_mpll);

typedef struct {
    uint32_t host_power, video_mode, hline;
    uint32_t phy, int0, int1;
} lab_display_probe_t;

int lab_display_probe(lab_display_probe_t *probe);
int lab_display_restart(void);
uint16_t *lab_display_back(void);
int lab_display_capture(uint16_t *pixels);
void lab_display_touch(int *steer, unsigned *paused);
bool lab_display_touch_event(unsigned *x, unsigned *y, bool *released);

static inline void lab_display_release(void)
{
    graphics565_swapchain_discard();
}

static inline int lab_display_present(uint32_t draw_us)
{
    return graphics565_swapchain_present(draw_us);
}

static inline uint32_t lab_display_stride(void)
{
    return graphics565_swapchain_stride();
}

static inline unsigned lab_display_measure(lab_display_state_t *state, uint32_t first,
                                           uint32_t *draws, uint32_t *pans, unsigned capacity)
{
    return graphics565_swapchain_measure(state, first, draws, pans, capacity);
}

static inline int lab_display_wait_idle(void)
{
    return graphics565_swapchain_wait_idle();
}

static inline int lab_display_set_async(bool active)
{
    return graphics565_swapchain_set_async(active);
}

static inline int lab_display_set_site(bool active)
{
    return graphics565_swapchain_set_site(active);
}

#endif
