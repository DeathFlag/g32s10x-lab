#include "evb_display.h"
#include "evb_panel.h"
#include "board_lcd.h"
#include "fb_dpu.h"
#ifndef LAB_EVB_DIRECT
#include "graphics565_swapchain.h"
#include "../panel_state.h"
extern error_code_t fb_dpu_register_buffers(const lcd_panel_t *, unsigned)
    __attribute__((weak));
#endif

static lcd_panel_t panel;
static fb_handle_t *handle;

static void release_display(void)
{
    (void)board_lcd_backlight_set(false);
    (void)fb_disable(handle);
    (void)fb_close(handle);
    handle = NULL;
}

static int open_display(fb_info_t *info, unsigned width, unsigned height, unsigned hz, bool triple)
{
    if (handle || !width || !height) return -1;
    const lcd_panel_t *descriptor = evb_bind_panel();
    if (!descriptor) return -1;
    panel = *descriptor;
    panel.default_fb_format = FB_PIXEL_FORMAT_RGB565;
    error_code_t rc;
#ifndef LAB_EVB_DIRECT
    panel.dsi.hsync_active = LCD_PANEL_LEVEL_HIGH;
    panel.dsi.vsync_active = LCD_PANEL_LEVEL_HIGH;
    if (hz) {
        panel.timing.refresh_hz = hz;
        panel.timing.pixclock_hz = 0;
    }
    if (hz && fb_dpu_register_buffers) {
        rc = fb_dpu_register_buffers(&panel, triple ? 3U : 2U);
        if (triple && rc != IM_OK && rc != IM_ERR_ALREADY_REGISTERED)
            rc = fb_dpu_register_buffers(&panel, 2U);
    } else
#else
    (void)hz;
    (void)triple;
#endif
    {
        rc = fb_dpu_register(&panel);
    }
    if (rc != IM_OK && rc != IM_ERR_ALREADY_REGISTERED) return -1;
    if (fb_open("fb0", &handle) != IM_OK) return -1;
    if (fb_enable(handle) != IM_OK || fb_get_info(handle, info) != IM_OK ||
        info->format != FB_PIXEL_FORMAT_RGB565 || info->width != width ||
        info->height != height || !info->fb_mem || info->frame_count < 2 ||
        info->bytes_per_frame > (UINTPTR_MAX - (uintptr_t)info->fb_mem) / 2 ||
        (info->bytes_per_frame & 1U) ||
        !gfx_plane_valid((gfx_plane_t){info->fb_mem, info->bytes_per_frame,
                                        info->bytes_per_line}, width * 2U, height, 2) ||
        info->bytes_per_line > info->bytes_per_frame / height ||
        board_lcd_backlight_set(true) != IM_OK) {
        release_display();
        return -1;
    }
    return 0;
}

#ifdef LAB_EVB_DIRECT
int evb_direct_start(gfx_geometry_t *geometry, unsigned width, unsigned height)
{
    fb_info_t info;
    if (!geometry || open_display(&info, width, height, 0, false)) return -1;
    *geometry = (gfx_geometry_t){
        .pixel_format = GFX_FMT_RGB565, .width = width, .height = height, .pages = 2,
        .stride = info.bytes_per_line, .page_bytes = info.bytes_per_frame,
        .plane = {info.fb_mem, (uint8_t *)info.fb_mem + info.bytes_per_frame}
    };
    return 0;
}

uint32_t evb_direct_scans(void)
{
    uint64_t count = 0;
    if (!handle || fb_get_frame_end_count(handle, &count) != IM_OK) return 0;
    return (uint32_t)count;
}

int evb_direct_submit(unsigned page)
{
    if (!handle || page >= 2) return -1;
    return fb_pan_display(handle, page);
}
#else
/* Only the producer changes these flags. A failed backlight transition
 * leaves the controller and the light independently retryable. */
static bool parked, lit;

bool evb_chain_active(void)
{
    return handle && !parked && lit;
}

static int park_chain(void)
{
    int rc = gfx_panel_suspend();
    parked = gfx_panel_suspended();
    return rc;
}

int evb_chain_start(unsigned width, unsigned height, unsigned hz, bool triple)
{
    fb_info_t info;
    if (handle) {
        if (width != gfx_panel_chain()->info.width || height != gfx_panel_chain()->info.height)
            return -1;
        if (parked) {
            if (gfx_panel_recover(handle)) return -1;
            parked = false;
            lit = false; /* Reassert the light even if the old off command failed. */
        }
        if (!lit && board_lcd_backlight_set(true) != IM_OK) {
            (void)park_chain();
            return -1;
        }
        lit = true;
        return 0;
    }
    if (open_display(&info, width, height, hz, triple)) return -1;
    if (graphics565_swapchain_init(handle, triple)) {
        release_display();
        return -1;
    }
    lit = true;
    return 0;
}

int evb_chain_stop(void)
{
    if (!handle) return 0;
    int rc = park_chain();
    if (rc) return rc;
    if (lit && board_lcd_backlight_set(false) != IM_OK) return -1;
    lit = false;
    return 0;
}
#endif
