/* RGB565 leases use byte strides at the port and pixel strides in the rasterizer. */
#include "evb_display.h"
#include "sandbox_board.h"

#include <stdlib.h>

#include "im_config.h"
#include "im_error.h"
#include "im_input.h"
#include "im_log.h"
#include "im_time.h"
#include "im_touch.h"
#include "driver_console.h"
#include "os/os.h"

#include "board_pins.h"
#include "board_touch.h"

static im_input_handle_t *s_touch;

int sandbox_board_open(void)
{
    if (evb_chain_active())
        return 0;

    if (evb_chain_start(SANDBOX_WIDTH, SANDBOX_HEIGHT, 0, false)) return -1;
    IM_LOGI("SANDBOX fb ready %ux%u stride=%u",
            (unsigned)SANDBOX_WIDTH, (unsigned)SANDBOX_HEIGHT,
            (unsigned)(gfx_panel_chain()->info.stride / 2U));
    return 0;
}

void sandbox_board_close(void)
{
    if (evb_chain_stop())
        IM_LOGE("SANDBOX display stop failed");
}

uint16_t *sandbox_board_back(uint32_t *width, uint32_t *height, uint32_t *stride)
{
    if (!evb_chain_active())
        return NULL;
    gfx_surface_t surface;
    gfx_swapchain_t *chain = gfx_panel_chain();
    if (gfx_swapchain_acquire(chain, &surface)) return NULL;
    if (surface.pixel_format != GFX_FMT_RGB565) {
        gfx_swapchain_discard(chain);
        return NULL;
    }
    if (width) *width = surface.width;
    if (height) *height = surface.height;
    if (stride) *stride = surface.planes[0].stride / 2U;
    return surface.planes[0].data;
}

int sandbox_board_present(uint32_t draw_us)
{
    if (!evb_chain_active())
        return -1;
    return gfx_swapchain_present(gfx_panel_chain(), draw_us, NULL) == 0 ? 0 : -1;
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
    gfx_surface_t dst = {GFX_FMT_RGB565, ow, oh, {{shot, count * 2U, ow * 2U}}};
    if (gfx_swapchain_copy_front(gfx_panel_chain(), &dst, step_px) != 0) {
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
    gfx_swapchain_state_t state;
    /* A zero capacity asks the swapchain for counters only. */
    (void)gfx_swapchain_measure(gfx_panel_chain(), &state, 0U, NULL, NULL, 0U);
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
