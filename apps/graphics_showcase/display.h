#ifndef GRAPHICS_LAB_DISPLAY_H
#define GRAPHICS_LAB_DISPLAY_H

#include "gfx_display.h"
gfx_swapchain_t *gfx_panel_chain(void);
int gfx_panel_suspend(void);
int gfx_panel_resume(void);

#define LAB_DISPLAY_HISTORY GFX_HISTORY

typedef gfx_swapchain_state_t lab_display_state_t;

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
    gfx_swapchain_discard(gfx_panel_chain());
}

static inline int lab_display_present(uint32_t draw_us)
{
    return gfx_swapchain_present(gfx_panel_chain(),draw_us,NULL);
}

static inline uint32_t lab_display_stride(void)
{
    return (uint32_t)(gfx_panel_chain()->info.stride/2);
}

static inline unsigned lab_display_measure(lab_display_state_t *state, uint32_t first,
                                           uint32_t *draws, uint32_t *pans, unsigned capacity)
{
    return gfx_swapchain_measure(gfx_panel_chain(),state, first, draws, pans, capacity);
}

static inline int lab_display_wait_idle(void)
{
    return gfx_swapchain_wait_idle(gfx_panel_chain());
}

static inline int lab_display_set_async(bool active)
{
    return gfx_swapchain_set_async(gfx_panel_chain(),active);
}

static inline int lab_display_set_site(bool active)
{
    return gfx_swapchain_set_proof(gfx_panel_chain(),active);
}

#endif
