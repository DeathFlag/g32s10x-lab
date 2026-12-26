#include "npd_display.h"

#include "board_lcd.h"
#include "board_pins.h"
#include "board_touch.h"
#include "fb_dpu.h"
#include "im_error.h"
#include "im_input.h"
#include "im_log.h"
#include "im_time.h"
#include "im_touch.h"
#include "lcd_tft050_v30a05t.h"

#include <stddef.h>
#include <string.h>

#ifndef NPD_TARGET_LCD_HZ
#define NPD_TARGET_LCD_HZ 60U
#endif

#define NPD_GT9XX_TRACKS 10U

extern error_code_t fb_dpu_register_buffers(const lcd_panel_t *, unsigned)
    __attribute__((weak));

static lcd_panel_t s_panel;
static fb_handle_t *s_display;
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
    const lcd_tft050_v30a05t_pin_config_t pins = {
        .rst = BOARD_LCD_RST,
        .pwr = BOARD_LCD_PWREN,
    };

    lcd_tft050_v30a05t_set_pins(&pins);
    s_panel = *lcd_tft050_v30a05t_get_panel();
    s_panel.dsi.hsync_active = LCD_PANEL_LEVEL_HIGH;
    s_panel.dsi.vsync_active = LCD_PANEL_LEVEL_HIGH;
    s_panel.default_fb_format = FB_PIXEL_FORMAT_RGB565;
    /* Run panel at native 60 Hz (31.68 MHz from 792 MHz SCLK_A / 25). */
    s_panel.timing.refresh_hz = NPD_TARGET_LCD_HZ;
    s_panel.timing.pixclock_hz = 0U;

    error_code_t reg;
    if (fb_dpu_register_buffers) {
        reg = fb_dpu_register_buffers(&s_panel, 2U);
    } else {
        reg = fb_dpu_register(&s_panel);
    }
    if (reg != IM_OK && reg != IM_ERR_ALREADY_REGISTERED) {
        IM_LOGE("NPD display: fb_dpu_register failed rc=%d", (int)reg);
        return -1;
    }

    if (fb_open("fb0", &s_display) != IM_OK) {
        IM_LOGE("NPD display: fb_open failed");
        return -1;
    }

    fb_info_t info;
    if (fb_enable(s_display) != IM_OK ||
        fb_get_info(s_display, &info) != IM_OK ||
        info.width != NPD_DISP_W ||
        info.height != NPD_DISP_H ||
        board_lcd_backlight_set(true) != IM_OK ||
        graphics565_swapchain_init(s_display, false) != 0) {
        IM_LOGE("NPD display: enable/swapchain init failed");
        (void)board_lcd_backlight_set(false);
        (void)fb_disable(s_display);
        (void)fb_close(s_display);
        s_display = NULL;
        return -1;
    }

    npd_touch_start();
    return 0;
}

uint16_t *npd_display_acquire(uint32_t *stride_out)
{
    graphics565_surface_t surface;
    if (graphics565_swapchain_acquire(&surface) != 0) {
        return NULL;
    }
    if (stride_out) {
        *stride_out = surface.stride;
    }
    return surface.pixels;
}

void npd_display_discard(void)
{
    graphics565_swapchain_discard();
}

int npd_display_present(uint32_t draw_us)
{
    return graphics565_swapchain_present(draw_us);
}

int npd_display_wait_idle(void)
{
    return graphics565_swapchain_wait_idle();
}

uint32_t npd_display_stride(void)
{
    return graphics565_swapchain_stride();
}

unsigned npd_display_measure(npd_display_state_t *state, uint32_t first,
                             uint32_t *draws, uint32_t *pans, unsigned capacity)
{
    return graphics565_swapchain_measure(state, first, draws, pans, capacity);
}

int npd_display_capture(uint16_t *pixels, uint32_t width, uint32_t height, uint32_t step)
{
    const graphics565_surface_t dst = {
        .pixels = pixels,
        .pixel_count = width * height,
        .width = width,
        .height = height,
        .stride = width,
    };
    return graphics565_swapchain_copy_front(&dst, step);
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
