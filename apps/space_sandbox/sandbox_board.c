/**
 * @file sandbox_board.c
 * @brief 板级接入：DPU + fb0 + swapchain + 触摸。
 *
 * 参照 app/graphics_lab/display.c 的已验证流程（它是 swapchain 的唯一使用者）：
 *   lcd_tft050_v30a05t_set_pins -> get_panel -> fb_dpu_register_buffers
 *   -> fb_open -> fb_enable -> board_lcd_backlight_set
 *   -> graphics565_swapchain_init
 *
 * 与 graphics_lab 的差别：不做 MPLL 切换，用面板默认时钟。实测这块板
 * 默认 pixel clock 是 25806451Hz，正好是面板要的 26596000 的近似，够了。
 */
#include "sandbox_board.h"

#include <stdlib.h>

#include "im_config.h"
#include "im_error.h"
#include "im_input.h"
#include "im_log.h"
#include "im_time.h"
#include "im_touch.h"
#include "lcd_tft050_v30a05t.h"
#include "fb_dpu.h"
#include "graphics565_swapchain.h"
#include "driver_console.h"
#include "os/os.h"

#include "board_pins.h"
#include "board_lcd.h"
#include "board_touch.h"

static lcd_panel_t s_panel;
static fb_handle_t *s_fb;
static im_input_handle_t *s_touch;
static int s_open;

int sandbox_board_open(void)
{
    if (s_open)
        return 0;

    /* The panel's reset and power-enable GPIOs have to be published before the
     * DPU is registered: fb_dpu's power_on drives those pins, and without this
     * call it fails with panel power_on failed: 2 and takes the whole display
     * init down with it. */
    const lcd_tft050_v30a05t_pin_config_t pins = {
        .rst = BOARD_LCD_RST,
        .pwr = BOARD_LCD_PWREN,
    };
    lcd_tft050_v30a05t_set_pins(&pins);

    s_panel = *lcd_tft050_v30a05t_get_panel();
    s_panel.dsi.hsync_active = LCD_PANEL_LEVEL_HIGH;
    s_panel.dsi.vsync_active = LCD_PANEL_LEVEL_HIGH;
    s_panel.default_fb_format = FB_PIXEL_FORMAT_RGB565;

    /* fb_dpu_register, not fb_dpu_register_buffers: this SDK only implements
     * the former (the latter is declared in the header but has no definition,
     * so linking against it fails). The panel's own buffer count is therefore
     * whatever the driver defaults to, and the swapchain falls back to
     * synchronous double buffering when it cannot get a third slot -- which is
     * the behaviour we want anyway, since a third frame is 800 KiB of PSRAM the
     * textures would rather have. */
    error_code_t registered = fb_dpu_register(&s_panel);
    if (registered != IM_OK && registered != IM_ERR_ALREADY_REGISTERED) {
        IM_LOGE("SANDBOX dpu register failed %d", (int)registered);
        return -1;
    }

    if (fb_open("fb0", &s_fb) != IM_OK) {
        IM_LOGE("SANDBOX fb open failed");
        return -1;
    }

    fb_info_t info;
    if (fb_enable(s_fb) != IM_OK || fb_get_info(s_fb, &info) != IM_OK ||
        info.width != SANDBOX_WIDTH || info.height != SANDBOX_HEIGHT ||
        info.format != FB_PIXEL_FORMAT_RGB565) {
        IM_LOGE("SANDBOX unexpected fb %ux%u format=%u",
                (unsigned)info.width, (unsigned)info.height, (unsigned)info.format);
        (void)fb_close(s_fb);
        s_fb = NULL;
        return -1;
    }

    if (board_lcd_backlight_set(true) != IM_OK) {
        (void)fb_close(s_fb);
        s_fb = NULL;
        return -1;
    }

    if (graphics565_swapchain_init(s_fb, false) != 0) {
        IM_LOGE("SANDBOX swapchain init failed");
        (void)board_lcd_backlight_set(false);
        (void)fb_close(s_fb);
        s_fb = NULL;
        return -1;
    }

    s_open = 1;
    IM_LOGI("SANDBOX fb ready %ux%u stride=%u",
            (unsigned)info.width, (unsigned)info.height,
            (unsigned)graphics565_swapchain_stride());
    return 0;
}

void sandbox_board_close(void)
{
    if (!s_open)
        return;
    (void)graphics565_swapchain_wait_idle();
    (void)fb_close(s_fb);
    s_fb = NULL;
    s_open = 0;
}

uint16_t *sandbox_board_back(uint32_t *width, uint32_t *height, uint32_t *stride)
{
    if (!s_open)
        return NULL;
    graphics565_surface_t surface;
    if (graphics565_swapchain_acquire(&surface) != 0)
        return NULL;
    if (width) *width = surface.width;
    if (height) *height = surface.height;
    if (stride) *stride = surface.stride;
    return surface.pixels;
}

int sandbox_board_present(uint32_t draw_us)
{
    if (!s_open)
        return -1;
    return graphics565_swapchain_present(draw_us) == 0 ? 0 : -1;
}

/* Hex digits, lower case, no terminator. */
static const char s_hex[] = "0123456789abcdef";

int sandbox_board_dump_frame(unsigned step)
{
    const unsigned step_px = (step == 0u) ? 1u : step;
    const unsigned ow = (SANDBOX_WIDTH - 1u) / step_px + 1u;
    const unsigned oh = (SANDBOX_HEIGHT - 1u) / step_px + 1u;
    /* Allocate exactly the capture size so native resolution uses the same
     * swapchain API without reserving screenshot memory during play. */
    const size_t count = (size_t)ow * oh;
    uint16_t *shot = malloc(count * sizeof(*shot));
    if (!shot)
        return -1;
    graphics565_surface_t dst = {.pixels = shot, .pixel_count = count,
        .width = ow, .height = oh, .stride = ow};
    if (graphics565_swapchain_copy_front(&dst, step_px) != 0) {
        free(shot);
        return -1;
    }

    /* Header: "SANDBOX|frame|WxHxSTEP". */
    char head[48];
    int n = 0;
    for (const char *p = "SANDBOX|frame|"; *p; ++p)
        head[n++] = *p;
    const unsigned vals[3] = {ow, oh, step_px};
    for (unsigned v = 0; v < 3u; ++v) {
        char tmp[12];
        int t = 0;
        unsigned x = vals[v];
        do { tmp[t++] = (char)('0' + (x % 10u)); x /= 10u; } while (x);
        while (t) head[n++] = tmp[--t];
        head[n++] = (v == 2u) ? '\n' : 'x';
    }
    head[n] = '\0';
    (void)driver_console_write(head);

    /* Each pixel as RGB565 hex or a run of identical pixels, one line a row,
     * with the row index in front.
     *
     * The first version packed the three channels into three nibbles to save
     * bandwidth, and got the widening wrong: a 5-bit channel shifted up by one
     * spans 0..62, and masking that to a nibble wraps, so r=16 came out as 1.
     * The picture was psychedelic -- magenta drawers, a violet sky -- while the
     * earth looked plausible, which is exactly the kind of bug that survives a
     * glance at a thumbnail. Four hex digits is the value itself, no widening,
     * nothing to get wrong. It costs a third more bytes and the frames still
     * arrive in about ten seconds.
     *
     * Hex rather than binary because the console is a text channel with no
     * framing, and the row index because the host-side console buffer is a
     * sliding window: the capture tool polls while the board is still sending,
     * so each row has to carry its own position. */
    static char line[SANDBOX_WIDTH * 4 + 12];
    for (unsigned y = 0; y < oh; ++y) {
        int w = 0;
        /* Row index, decimal, then ':'. */
        char digits[12];
        int nd = 0;
        unsigned v = y;
        do { digits[nd++] = (char)('0' + (v % 10u)); v /= 10u; } while (v);
        while (nd) line[w++] = digits[--nd];
        line[w++] = ':';

        const uint16_t *row = shot + (size_t)y * ow;
        for (unsigned x = 0; x < ow;) {
            const uint16_t c = row[x];
            unsigned repeat = 1;
            while (repeat < 255u && x + repeat < ow && row[x + repeat] == c)
                ++repeat;
            if (repeat >= 3u) {
                line[w++] = 'z';
                line[w++] = s_hex[repeat >> 4];
                line[w++] = s_hex[repeat & 15u];
                x += repeat;
            } else {
                ++x;
            }
            line[w++] = s_hex[(c >> 12) & 0xFu];
            line[w++] = s_hex[(c >> 8) & 0xFu];
            line[w++] = s_hex[(c >> 4) & 0xFu];
            line[w++] = s_hex[c & 0xFu];
        }
        line[w++] = '\n';
        (void)driver_console_write_buffer((const uint8_t *)line, (size_t)w);
    }
    (void)driver_console_write("SANDBOX|frame|end\n");
    free(shot);
    return 0;
}

void sandbox_board_stats(unsigned *submitted, unsigned *presented, unsigned *errors)
{
    graphics565_swapchain_state_t state;
    /* A zero capacity asks the swapchain for counters only. */
    (void)graphics565_swapchain_measure(&state, 0U, NULL, NULL, 0U);
    if (submitted) *submitted = state.submitted;
    if (presented) *presented = state.presented;
    if (errors) *errors = state.errors;
}

int sandbox_board_touch_start(void)
{
    if (s_touch)
        return 0;
    if (board_touch_init() != IM_OK)
        return -1;
    s_touch = im_input_open(BOARD_TOUCH_INPUT_NAME);
    return s_touch ? 0 : -1;
}

bool sandbox_board_touch_read(int *x, int *y, bool *pressed)
{
    if (!s_touch || !x || !y || !pressed)
        return false;
    im_input_event_t event;
    if (im_input_read(s_touch, &event, 0U) != IM_OK)
        return false;
    *x = (int)event.pos.x;
    *y = (int)event.pos.y;
    *pressed = !im_touch_event_is_release(&event);
    return true;
}

uint32_t sandbox_board_us(void)
{
    return (uint32_t)sys_time_get_us();
}

void sandbox_board_sleep_ms(uint32_t ms)
{
    os_msleep(ms);
}
