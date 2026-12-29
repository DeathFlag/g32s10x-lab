#include "display.h"
#include "panel_state.h"
#include "scene.h"

#include "graphics565_swapchain.h"
#include "board_lcd.h"
#include "board_pins.h"
#include "board_touch.h"
#include "fb_dpu.h"
#include "hal_dpu_clock.h"
#include "dsi_regs.h"
#include "im_error.h"
#include "im_input.h"
#include "im_time.h"
#include "im_touch.h"
#include "lcd_tft050_v30a05t.h"

#include <stddef.h>

#ifndef GRAPHICS565_ALLOW_TRIPLE
#if defined(CONFIG_SPL_BIN_G32S10_SPL_SFCNAND_EFUSE_792_UART0) || defined(RATED_SPL_792_SELECTED)
#define GRAPHICS565_ALLOW_TRIPLE 0
#else
#define GRAPHICS565_ALLOW_TRIPLE 1
#endif
#endif

extern error_code_t fb_dpu_register_buffers(const lcd_panel_t *, unsigned)
    __attribute__((weak));
extern error_code_t hal_dpu_clock_use_mpll(bool) __attribute__((weak));

static lcd_panel_t panel;
static fb_handle_t *display;
static im_input_handle_t *touch;

static void lab_touch_start(void)
{
    if (board_touch_init() == IM_OK)
        touch = im_input_open(BOARD_TOUCH_INPUT_NAME);
}

static void lab_touch_stop(void)
{
    if (touch) {
        (void)im_input_close(touch);
        touch = NULL;
    }
    board_touch_deinit();
}

uint32_t lab_now_us(void)
{
    return (uint32_t)sys_time_get_us();
}

int lab_display_init_clocked(bool allow_triple_buffer, bool use_mpll)
{
    /* The rated profile defaults to two pages. Triple buffering needs a capable SDK. */
    allow_triple_buffer = allow_triple_buffer && GRAPHICS565_ALLOW_TRIPLE;
    const lcd_tft050_v30a05t_pin_config_t pins = {
        .rst = BOARD_LCD_RST,
        .pwr = BOARD_LCD_PWREN,
    };
    lcd_tft050_v30a05t_set_pins(&pins);
    panel = *lcd_tft050_v30a05t_get_panel();
    panel.dsi.hsync_active = LCD_PANEL_LEVEL_HIGH;
    panel.dsi.vsync_active = LCD_PANEL_LEVEL_HIGH;
    panel.default_fb_format = FB_PIXEL_FORMAT_RGB565;

    if (use_mpll) {
        if (!hal_dpu_clock_use_mpll || hal_dpu_clock_use_mpll(true) != IM_OK)
            return -1;
        panel.timing.pixclock_hz = 25806451U;
    }
    if (fb_dpu_register_buffers) {
        const error_code_t registered = fb_dpu_register_buffers(&panel, allow_triple_buffer ? 3U : 2U);
        if (registered != IM_OK && registered != IM_ERR_ALREADY_REGISTERED)
            return -1;
    } else {
        const error_code_t registered = fb_dpu_register(&panel);
        if (registered != IM_OK && registered != IM_ERR_ALREADY_REGISTERED)
            return -1;
    }
    if (fb_open("fb0", &display) != IM_OK)
        return -1;
    fb_info_t info;
    if (fb_enable(display) != IM_OK || fb_get_info(display, &info) != IM_OK ||
        info.width != LAB_WIDTH || info.height != LAB_HEIGHT ||
        board_lcd_backlight_set(true) != IM_OK ||
        graphics565_swapchain_init(display, allow_triple_buffer)) {
        (void)board_lcd_backlight_set(false);
        (void)fb_disable(display);
        (void)fb_close(display);
        display = NULL;
        return -1;
    }

    lab_touch_start();
    return 0;
}

int lab_display_init(bool allow_triple_buffer)
{
    return lab_display_init_clocked(allow_triple_buffer, false);
}

bool lab_display_touch_event(unsigned *x, unsigned *y, bool *released)
{
    im_input_event_t event;
    if (!touch || !x || !y || !released || im_input_read(touch, &event, 0) != IM_OK)
        return false;
    *x = event.pos.x;
    *y = event.pos.y;
    *released = im_touch_event_is_release(&event);
    return true;
}

/* Rift Circuit: read one raw touch report with its framework timestamp.
 * Returns false when no event is queued. A release is reported with x=y=0
 * and down=false; the timestamp is the monotonic microsecond time the input
 * framework recorded the report. */
bool lab_display_touch_read(int *x, int *y, int *down, uint32_t *timestamp_us)
{
    im_input_event_t event;
    if (!touch || !x || !y || !down || !timestamp_us || im_input_read(touch, &event, 0) != IM_OK)
        return false;
    if (im_touch_event_is_release(&event)) {
        *x = 0; *y = 0; *down = 0;
    } else {
        *x = event.pos.x; *y = event.pos.y; *down = 1;
    }
    *timestamp_us = (uint32_t)event.timestamp_us;
    return true;
}

void lab_display_touch(int *steer,unsigned *paused)
{
    static bool held,button;
    im_input_event_t event;
    if(!touch)return;
    for(unsigned i=0;i<16 && im_input_read(touch,&event,0)==IM_OK;i++){
        if(im_touch_event_is_release(&event)){
            held=false;
            button=false;
            continue;
        }
        if(!held){
            button=event.pos.y>=790 && event.pos.x>=340;
            if(button)*paused^=1u;
        }
        held=true;
        if(!button && event.pos.y<790){
            int x=((int)event.pos.x-(int)LAB_WIDTH/2)*100/(int)(LAB_WIDTH/2);
            *steer=x<-100?-100:x>100?100:x;
        }
    }
}

int lab_display_probe(lab_display_probe_t *probe)
{
    if (!display || !probe)
        return IM_ERR_NOT_READY;

    /* Reading local host registers leaves the video stream running. */
    probe->host_power = MIPI_DSI->pwr_up & DSI_PWR_UP_SHUTDOWNZ_MASK;
    probe->video_mode = (MIPI_DSI->mode_cfg & 1U) == 0U;
    probe->hline = MIPI_DSI->vid_hline_time & DSI_VID_HLINE_TIME_MASK;
    probe->phy = MIPI_DSI->phy_status;
    probe->int0 = MIPI_DSI->int_st0;
    probe->int1 = MIPI_DSI->int_st1;
    return IM_OK;
}

int lab_display_restart(void)
{
    if (!display)
        return IM_ERR_NOT_READY;

    int dark = IM_OK;
    if (!gfx_panel_suspended()) {
        dark = board_lcd_backlight_set(false);
        /* PB6 removes the common LCD and touch supply. Stop the GT9xx worker
         * before any access can race with loss of its I2C power. */
        lab_touch_stop();
        int rc = gfx_panel_suspend();
        if (rc) {
            if (!gfx_panel_suspended()) {
                (void)board_lcd_backlight_set(true);
                lab_touch_start();
            }
            return rc;
        }
    }
    /* Allow the LCD rail to discharge before applying the normal reset pulse. */
    sys_time_delay_ms(180U);
    int rc = gfx_panel_recover(display);
    if (rc) return rc;
    const int light = board_lcd_backlight_set(true);
    if (light != IM_OK) (void)gfx_panel_suspend();
    if (!gfx_panel_suspended()) lab_touch_start();
    return dark != IM_OK ? dark : light;
}
