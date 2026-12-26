#include "cpr_game.h"
#include "cpr_display.h"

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
#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
#include <riscv_aie.h>
typedef aie_vuint16_t Vec8 __attribute__((aligned(16), may_alias));
#define CPR_VECTOR_ROTATE 1
#endif

#ifndef CPR_TARGET_LCD_HZ
#define CPR_TARGET_LCD_HZ 60U
#endif

#define CPR_GT9XX_TRACKS 16U /* GT9xx contact IDs are four bits. */
enum { TILE = 16 };
_Static_assert(CPR_PANEL_W == CPR_H && CPR_PANEL_H == CPR_W && CPR_H % TILE == 0,
               "TFT050 must be the transpose of the landscape canvas");

extern error_code_t fb_dpu_register_buffers(const lcd_panel_t *, unsigned)
    __attribute__((weak));

static lcd_panel_t s_panel;
static fb_handle_t *s_display;
static im_input_handle_t *s_touch;
static int32_t s_last_x[CPR_GT9XX_TRACKS];
static int32_t s_last_y[CPR_GT9XX_TRACKS];
static uint8_t s_track_down[CPR_GT9XX_TRACKS];
static uint32_t s_touch_events;
static unsigned s_rotation = 90;
/* FIFO order is preserved by the SDK. Allow two extra entries for a
 * queued and a presenting frame before the completed history wraps. */
enum { TIMINGS = CPR_DISPLAY_HISTORY + 2 };
static struct { uint32_t rot, logic; bool jp; } s_times[TIMINGS];
static uint32_t s_enqueued;
static struct { uint16_t *dst; uint32_t stride; unsigned pending; } s_planes[3];

uint64_t cpr_now_us(void)
{
    return sys_time_get_us();
}

static void cpr_touch_start(void)
{
    memset(s_last_x, 0, sizeof(s_last_x));
    memset(s_last_y, 0, sizeof(s_last_y));
    memset(s_track_down, 0, sizeof(s_track_down));
    s_touch_events = 0U;

    if (board_touch_init() == IM_OK) {
        s_touch = im_input_open(BOARD_TOUCH_INPUT_NAME);
        if (s_touch) {
            IM_LOGI("CPR touch: opened %s (multi-touch ready)", BOARD_TOUCH_INPUT_NAME);
        } else {
            IM_LOGW("CPR touch: im_input_open(%s) failed", BOARD_TOUCH_INPUT_NAME);
        }
    } else {
        IM_LOGW("CPR touch: board_touch_init failed");
    }
}

int cpr_display_init(void)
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
    s_panel.timing.refresh_hz = CPR_TARGET_LCD_HZ;
    s_panel.timing.pixclock_hz = 0U;

    error_code_t reg;
    if (fb_dpu_register_buffers) {
        reg = fb_dpu_register_buffers(&s_panel, 3U);
        if (reg != IM_OK && reg != IM_ERR_ALREADY_REGISTERED)
            reg = fb_dpu_register_buffers(&s_panel, 2U);
    } else {
        reg = fb_dpu_register(&s_panel);
    }
    if (reg != IM_OK && reg != IM_ERR_ALREADY_REGISTERED) {
        IM_LOGE("CPR display: fb_dpu_register failed rc=%d", (int)reg);
        return -1;
    }

    if (fb_open("fb0", &s_display) != IM_OK) {
        IM_LOGE("CPR display: fb_open failed");
        return -1;
    }

    fb_info_t info;
    if (fb_enable(s_display) != IM_OK ||
        fb_get_info(s_display, &info) != IM_OK ||
        info.width != CPR_PANEL_W ||
        info.height != CPR_PANEL_H ||
        board_lcd_backlight_set(true) != IM_OK ||
        graphics565_swapchain_init(s_display, true) != 0) {
        IM_LOGE("CPR display: enable/swapchain init failed");
        (void)board_lcd_backlight_set(false);
        (void)fb_disable(s_display);
        (void)fb_close(s_display);
        s_display = NULL;
        return -1;
    }

    s_rotation = 90;
    s_enqueued = 0;
    memset(s_planes, 0, sizeof s_planes);
    cpr_touch_start();
    return 0;
}

unsigned cpr_display_rotation(void)
{
    return s_rotation;
}

int cpr_display_set_rotation(unsigned degrees)
{
    if (degrees != 90 && degrees != 270)
        return -1;
    if (s_rotation != degrees)
        memset(s_planes, 0, sizeof s_planes);
    s_rotation = degrees;
    return 0;
}

uint16_t *cpr_display_acquire(uint32_t *stride_out)
{
    graphics565_surface_t surface;
    if (graphics565_swapchain_acquire(&surface) != 0) {
        return NULL;
    }
    /* graphics565 converts bytes_per_line to uint16_t pixels. */
    if (!surface.pixels || surface.width != CPR_PANEL_W || surface.height != CPR_PANEL_H ||
        surface.stride < CPR_PANEL_W || surface.pixel_count < CPR_PANEL_W ||
        surface.stride > (surface.pixel_count - CPR_PANEL_W) / (CPR_PANEL_H - 1U)) {
        graphics565_swapchain_discard();
        return NULL;
    }
    if (stride_out) {
        *stride_out = surface.stride;
    }
    return surface.pixels;
}

#ifdef CPR_VECTOR_ROTATE
/* One 8x8 quadrant. Interleave halfwords, then pairs, then groups of four.
 * Use the same shuffle primitive as graphics3d's AIE fragment packer. */
static inline void transpose8(uint16_t *restrict out, int step,
                              const uint16_t *restrict in, int dy)
{
    Vec8 a[8], b[8];
    for (int i = 0; i < 8; i += 2) {
        Vec8 u = *(const Vec8 *)(in + i * dy);
        Vec8 v = *(const Vec8 *)(in + (i + 1) * dy);
        a[i]   = __builtin_shufflevector(u, v, 0,8,1,9,2,10,3,11);
        a[i+1] = __builtin_shufflevector(u, v, 4,12,5,13,6,14,7,15);
    }
    for (int i = 0; i < 8; i += 4) {
        b[i]   = __builtin_shufflevector(a[i], a[i+2], 0,1,8,9,2,3,10,11);
        b[i+1] = __builtin_shufflevector(a[i], a[i+2], 4,5,12,13,6,7,14,15);
        b[i+2] = __builtin_shufflevector(a[i+1], a[i+3], 0,1,8,9,2,3,10,11);
        b[i+3] = __builtin_shufflevector(a[i+1], a[i+3], 4,5,12,13,6,7,14,15);
    }
    for (int i = 0; i < 4; ++i) {
        *(Vec8 *)(out + (2*i) * step) = __builtin_shufflevector(b[i], b[i+4], 0,1,2,3,8,9,10,11);
        *(Vec8 *)(out + (2*i+1) * step) = __builtin_shufflevector(b[i], b[i+4], 4,5,6,7,12,13,14,15);
    }
}
#endif

static inline void store_row(uint16_t *d, const uint16_t *s)
{
#ifdef CPR_VECTOR_ROTATE
    if (!((uintptr_t)d & 15U)) {
        ((Vec8 *)d)[0] = ((const Vec8 *)s)[0];
        ((Vec8 *)d)[1] = ((const Vec8 *)s)[1];
        return;
    }
#endif
    if (!((uintptr_t)d & 3U)) {
        for (int k = 0; k < TILE; k += 2)
            __builtin_memcpy(__builtin_assume_aligned(d + k, 4),
                             __builtin_assume_aligned(s + k, 4), 4);
    } else {
        /* Odd physical pitches can leave only halfword alignment. */
        __builtin_memcpy(d, s, TILE * sizeof(*d));
    }
}

static inline bool tile_changed(int x, int y, unsigned hud)
{
    /* A tile can intersect both the HUD and the retained 3D side bands. */
    if (x < 132 && ((y < 116 && (hud & HUD_MAG)) ||
                    (y + TILE > TICKET_Y && (hud & HUD_TICKET)) ||
                    (hud & (cpr_card_at(y) | cpr_card_at(y + TILE - 1)))))
        return true;
    if (x + TILE > 722 && ((y < 108 && (hud & HUD_FUNDS)) ||
                           (y + TILE > 108 && y < 308 && (hud & HUD_STATUS)) ||
                           (y + TILE > 308 && (hud & HUD_BAG))))
        return true;
    if (x + TILE <= 132 || x >= 722)
        return false;
    if (y < 37 && (hud & HUD_TOP))
        return true;
    if (y + TILE > 430 && (((x < 254 || x + TILE > 600) && (hud & HUD_BOTTOM)) ||
                           (x + TILE > 254 && x < 600 && (hud & HUD_REWARDS))))
        return true;
    return y < 430 && y + TILE > 37 &&
           ((hud & HUD_SIDES) || (x + TILE > MACHINE_LEFT && x < MACHINE_RIGHT));
}

static void rotate_tiles(uint16_t *restrict dst, uint32_t stride,
                         const uint16_t *restrict land, unsigned hud)
{
    const bool cw = s_rotation == 90;
    /* Keep one 16-row panel band (15 KiB at native pitch) hot. Consecutive
     * tiles finish both halves of each 64-byte destination cache line. */
    for (int x = 0; x < CPR_W; x += TILE) {
        int rows = CPR_W - x < TILE ? CPR_W - x : TILE;
        int py = cw ? x : CPR_W - 1 - x;
        int step = cw ? (int)stride : -(int)stride;
        uint16_t *band = dst + py * stride;
#ifdef CPR_VECTOR_ROTATE
        const bool direct = rows == TILE && !(stride & 7U) && !((uintptr_t)band & 15U);
        int dy = cw ? -CPR_LAND_STRIDE : CPR_LAND_STRIDE;
#endif
        for (int y = 0; y < CPR_H; y += TILE) {
            if (hud != HUD_ALL && !tile_changed(x, y, hud))
                continue;
            int px = cw ? CPR_H - TILE - y : y;
            const uint16_t *src = land + y * CPR_LAND_STRIDE + x;
            _Alignas(16) uint16_t transposed[TILE * TILE];
#ifdef CPR_VECTOR_ROTATE
            /* Aligned full tiles go from the shuffle registers straight to
             * the panel. Only the 6-column tail and odd pitches need staging. */
            uint16_t *out = direct ? band + px : transposed;
            int pitch = direct ? step : TILE;
            if (cw)
                src += (TILE - 1) * CPR_LAND_STRIDE;
            transpose8(out, pitch, src, dy);
            transpose8(out + 8, pitch, src + 8 * dy, dy);
            if (rows > 8) {
                transpose8(out + 8 * pitch, pitch, src + 8, dy);
                transpose8(out + 8 * pitch + 8, pitch, src + 8 * dy + 8, dy);
            }
            if (direct)
                continue;
#else
            _Alignas(16) uint16_t tile[TILE][TILE];
            for (int i = 0; i < TILE; ++i)
                __builtin_memcpy(tile[cw ? 15-i : i], src + i * CPR_LAND_STRIDE, sizeof tile[0]);
            for (int j = 0; j < rows; ++j)
                for (int i = 0; i < TILE; ++i)
                    transposed[j * TILE + i] = tile[i][j];
#endif
            for (int j = 0; j < rows; ++j)
                store_row(band + j * step + px, transposed + j * TILE);
        }
    }
}

/* HUD changes accumulate separately for each physical page, including
 * pages that the presenter has not yet retired. Never write a leased-out page. */
void cpr_display_update(uint16_t *dst, uint32_t stride, const uint16_t *land, unsigned hud)
{
    unsigned index = 3;
    for (unsigned i = 0; i < 3; ++i) {
        if (s_planes[i].dst == dst && s_planes[i].stride == stride)
            index = i;
        else {
            s_planes[i].pending |= hud;
            if (index == 3 && !s_planes[i].dst)
                index = i;
        }
    }
    if (index == 3)
        index = 0;
    if (s_planes[index].dst != dst || s_planes[index].stride != stride)
        hud = HUD_ALL;
    else
        hud |= s_planes[index].pending;
    rotate_tiles(dst, stride, land, hud);
    s_planes[index].dst = dst;
    s_planes[index].stride = stride;
    s_planes[index].pending = 0;
}

void cpr_display_blit(uint16_t *dst, uint32_t stride, const uint16_t *land)
{
    cpr_display_update(dst, stride, land, HUD_ALL);
}

void cpr_display_discard(void)
{
    memset(s_planes, 0, sizeof s_planes);
    graphics565_swapchain_discard();
}

int cpr_display_present(uint32_t draw_us, uint32_t rot_us, uint32_t logic_us, bool jackpot)
{
    int rc = graphics565_swapchain_present(draw_us);
    if (rc) {
        memset(s_planes, 0, sizeof s_planes);
        return rc;
    }
    unsigned slot = s_enqueued++ % TIMINGS;
    s_times[slot].rot = rot_us;
    s_times[slot].logic = logic_us;
    s_times[slot].jp = jackpot;
    return 0;
}

int cpr_display_wait_idle(void)
{
    return graphics565_swapchain_wait_idle();
}

unsigned cpr_display_measure(cpr_display_state_t *state, uint32_t first, cpr_samples_t *s)
{
    if (!s)
        return graphics565_swapchain_measure(state, first, NULL, NULL, 0);
    unsigned n = graphics565_swapchain_measure(state, first, s->draw, s->pan, CPR_DISPLAY_HISTORY);
    s->jp_frames = 0;
    for (unsigned i = 0; i < n; ++i) {
        unsigned slot = (state->presented - n + i) % TIMINGS;
        s->rot[i] = s_times[slot].rot;
        s->logic[i] = s_times[slot].logic;
        s->work[i] = s->draw[i] + s->logic[i] + s->rot[i];
        s->jp_frames += s_times[slot].jp;
    }
    return n;
}

void cpr_display_histogram(const uint32_t *samples, unsigned count, unsigned bins[5])
{
    memset(bins, 0, sizeof(unsigned) * 5);
    for (unsigned i = 0; i < count; ++i) {
        uint32_t t = samples[i];
        ++bins[(t > 4000) + (t > 8000) + (t > 12000) + (t > 16667)];
    }
}

unsigned cpr_display_poll_touch(cpr_touch_ev_t *out, unsigned max_events)
{
    im_input_event_t ev;
    unsigned count = 0U;

    if (!s_touch || !out || max_events == 0U) {
        return 0U;
    }

    while (count < max_events && im_input_read(s_touch, &ev, 0U) == IM_OK) {
        uint32_t id = ev.id;
        if (id >= CPR_GT9XX_TRACKS) {
            continue;
        }
        bool released = im_touch_event_is_release(&ev);
        int event = released ? UP : (s_track_down[id] ? MOVE : DOWN);
        int32_t x, y;
        if (released) {
            if (!s_track_down[id])
                continue;
            /* Forward last active contact coordinates so card/UI release hits accurately. */
            x = s_last_x[id];
            y = s_last_y[id];
            s_track_down[id] = 0U;
        } else {
            /* Clamp before subtraction, including malformed signed inputs. */
            int px = cpr_limit(ev.pos.x, 0, CPR_PANEL_W - 1);
            int py = cpr_limit(ev.pos.y, 0, CPR_PANEL_H - 1);
            x = s_rotation == 90 ? py : CPR_W - 1 - py;
            y = s_rotation == 90 ? CPR_H - 1 - px : px;
            s_last_x[id] = x;
            s_last_y[id] = y;
            s_track_down[id] = 1U;
        }
        out[count].id = (int)id;
        out[count].x = (int)x;
        out[count].y = (int)y;
        out[count].event = event;
        out[count].timestamp_us = ev.timestamp_us ? ev.timestamp_us : cpr_now_us();
        count++;
        __atomic_fetch_add(&s_touch_events, 1U, __ATOMIC_RELAXED);
    }
    return count;
}

bool cpr_display_touch_ready(void)
{
    return s_touch != NULL;
}

uint32_t cpr_display_touch_events_seen(void)
{
    return __atomic_load_n(&s_touch_events, __ATOMIC_RELAXED);
}
