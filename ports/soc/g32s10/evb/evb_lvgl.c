#include "evb_display.h"
#include "evb_panel.h"
#include "lvgl.h"
#include "lv_port_disp.h"

int evb_lvgl_start(void)
{
    /* lv_port_disp_init performs the only framebuffer registration. */
    const lcd_panel_t *panel = evb_bind_panel();
    if (!panel) return -1;
    lv_init();
    return lv_port_disp_init(panel);
}
