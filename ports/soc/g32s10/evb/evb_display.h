#ifndef LAB_EVB_DISPLAY_H
#define LAB_EVB_DISPLAY_H
#include "gfx_display.h"

/* One physical output. The three owners below are mutually exclusive. */
gfx_swapchain_t *gfx_panel_chain(void);
int evb_chain_start(unsigned width, unsigned height, unsigned hz, bool triple);
int evb_chain_stop(void);
bool evb_chain_active(void);

/* LVGL DIRECT owns the two writable pages. Submit is synchronous. */
int evb_direct_start(gfx_geometry_t *geometry, unsigned width, unsigned height);
int evb_direct_submit(unsigned page);
uint32_t evb_direct_scans(void);

/* Standard SDK LVGL driver owns registration and flush. */
int evb_lvgl_start(void);
#endif
