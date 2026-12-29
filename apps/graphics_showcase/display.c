#include "display.h"
#include "scene.h"

uint16_t *lab_display_back(void)
{
    gfx_surface_t s;
    if (gfx_swapchain_acquire(gfx_panel_chain(),&s)) return NULL;
    if (s.pixel_format==GFX_FMT_RGB565) return s.planes[0].data;
    lab_display_release();
    return NULL;
}

int lab_display_capture(uint16_t *pixels)
{
    const gfx_surface_t destination={GFX_FMT_RGB565,LAB_SHOT_WIDTH,LAB_SHOT_HEIGHT,
        {{pixels,LAB_SHOT_WIDTH*LAB_SHOT_HEIGHT*2U,LAB_SHOT_WIDTH*2U}}};
    return gfx_swapchain_copy_front(gfx_panel_chain(),&destination,2U);
}
