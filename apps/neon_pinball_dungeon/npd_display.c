#include "evb_display.h"
#include "npd_display.h"

#include "board_pins.h"
#include "board_touch.h"
#include "im_error.h"
#include "im_input.h"
#include "im_log.h"
#include "im_time.h"
#include "im_touch.h"

#include <stddef.h>
#include <string.h>

#ifndef NPD_TARGET_LCD_HZ
#define NPD_TARGET_LCD_HZ 60U
#endif

#define NPD_GT9XX_TRACKS 10U

static im_input_handle_t *s_touch;
static int32_t s_last_x[NPD_GT9XX_TRACKS];
static int32_t s_last_y[NPD_GT9XX_TRACKS];
static uint8_t s_track_down[NPD_GT9XX_TRACKS];
static uint32_t s_touch_events;

uint64_t npd_now_us(void)
{
    return sys_time_get_us();
}

static void npd_touch_start(void)
{
    memset(s_last_x, 0, sizeof(s_last_x));
    memset(s_last_y, 0, sizeof(s_last_y));
    memset(s_track_down, 0, sizeof(s_track_down));
    s_touch_events = 0U;

    if (board_touch_init() == IM_OK) {
        s_touch = im_input_open(BOARD_TOUCH_INPUT_NAME);
        if (s_touch) {
            IM_LOGI("NPD touch: opened %s (multi-touch ready)", BOARD_TOUCH_INPUT_NAME);
        } else {
            IM_LOGW("NPD touch: im_input_open(%s) failed", BOARD_TOUCH_INPUT_NAME);
        }
    } else {
        IM_LOGW("NPD touch: board_touch_init failed");
    }
}

int npd_display_init(void)
{
    if (evb_chain_start(NPD_DISP_W, NPD_DISP_H, NPD_TARGET_LCD_HZ, false)) {
        IM_LOGE("NPD display: enable/swapchain init failed");
        return -1;
    }
    npd_touch_start();
    return 0;
}

uint16_t *npd_display_acquire(uint32_t *stride_out)
{
    gfx_surface_t surface;
    gfx_swapchain_t *chain = gfx_panel_chain();
    if (gfx_swapchain_acquire(chain, &surface)) return NULL;
    if (surface.pixel_format != GFX_FMT_RGB565 || surface.width != NPD_DISP_W ||
        surface.height != NPD_DISP_H || !gfx_surface_valid(&surface)) {
        gfx_swapchain_discard(chain);
        return NULL;
    }
    if (stride_out) *stride_out = surface.planes[0].stride / sizeof(uint16_t);
    return surface.planes[0].data;
}

void npd_display_discard(void)
{
    gfx_swapchain_discard(gfx_panel_chain());
}

int npd_display_present(uint32_t draw_us)
{
    return gfx_swapchain_present(gfx_panel_chain(), draw_us, NULL);
}

int npd_display_wait_idle(void)
{
    return gfx_swapchain_wait_idle(gfx_panel_chain());
}

uint32_t npd_display_stride(void)
{
    return (gfx_panel_chain()->info.stride / 2U);
}

unsigned npd_display_measure(npd_display_state_t *state, uint32_t first,
                             uint32_t *draws, uint32_t *pans, unsigned capacity)
{
    return gfx_swapchain_measure(gfx_panel_chain(), state, first, draws, pans, capacity);
}

int npd_display_capture(uint16_t *pixels, uint32_t width, uint32_t height, uint32_t step)
{
    if (!height || !width || width > SIZE_MAX / sizeof(*pixels) / height) return -1;
    const gfx_surface_t dst = {
        .pixel_format = GFX_FMT_RGB565, .width = width, .height = height,
        .planes = {{pixels, width * height * sizeof(*pixels), width * sizeof(*pixels)}}
    };
    return gfx_swapchain_copy_front(gfx_panel_chain(), &dst, step);
}

unsigned npd_display_poll_touch(npd_touch_ev_t *out, unsigned max_events)
{
    im_input_event_t ev;
    unsigned count = 0U;

    if (!s_touch || !out || max_events == 0U) {
        return 0U;
    }

    while (count < max_events && im_input_read(s_touch, &ev, 0U) == IM_OK) {
        uint32_t id = ev.id;
        if (id >= NPD_GT9XX_TRACKS) {
            id = id % NPD_GT9XX_TRACKS;
        }
        bool released = im_touch_event_is_release(&ev);
        int32_t x, y;
        if (released) {
            /* Forward last active contact coordinates so card/UI release hits accurately. */
            x = s_last_x[id];
            y = s_last_y[id];
            s_track_down[id] = 0U;
        } else {
            x = ev.pos.x;
            y = ev.pos.y;
            if (x < 0) x = 0;
            if (x >= (int32_t)NPD_DISP_W) x = (int32_t)NPD_DISP_W - 1;
            if (y < 0) y = 0;
            if (y >= (int32_t)NPD_DISP_H) y = (int32_t)NPD_DISP_H - 1;
            s_last_x[id] = x;
            s_last_y[id] = y;
            s_track_down[id] = 1U;
        }
        out[count].id = (int)id;
        out[count].x = (int)x;
        out[count].y = (int)y;
        out[count].down = released ? 0 : 1;
        out[count].timestamp_us = ev.timestamp_us ? ev.timestamp_us : npd_now_us();
        count++;
        s_touch_events++;
    }
    return count;
}

bool npd_display_touch_ready(void)
{
    return s_touch != NULL;
}

uint32_t npd_display_touch_events_seen(void)
{
    return s_touch_events;
}
