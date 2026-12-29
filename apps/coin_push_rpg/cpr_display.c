#include "evb_display.h"
#include "cpr_game.h"
#include "cpr_display.h"

#include "board_pins.h"
#include "board_touch.h"
#include "im_error.h"
#include "im_input.h"
#include "im_log.h"
#include "im_time.h"
#include "im_touch.h"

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
enum { TILE = CPR_TILE };
_Static_assert(CPR_PANEL_W == CPR_H && CPR_PANEL_H == CPR_W && CPR_H % TILE == 0,
               "Panel must be the transpose of the landscape canvas");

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
static struct {
    uint16_t *dst;
    uint32_t stride;
    CprTiles pending;
} s_planes[3];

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
    if (evb_chain_start(CPR_PANEL_W, CPR_PANEL_H, CPR_TARGET_LCD_HZ, true)) {
        IM_LOGE("CPR display: enable/swapchain init failed");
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
    gfx_surface_t surface;
    gfx_swapchain_t *chain = gfx_panel_chain();
    if (gfx_swapchain_acquire(chain, &surface)) return NULL;
    if (surface.pixel_format != GFX_FMT_RGB565 || surface.width != CPR_PANEL_W ||
        surface.height != CPR_PANEL_H || !gfx_surface_valid(&surface)) {
        gfx_swapchain_discard(chain);
        return NULL;
    }
    if (stride_out) *stride_out = surface.planes[0].stride / sizeof(uint16_t);
    return surface.planes[0].data;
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

static void rotate_tiles(uint16_t *restrict dst, uint32_t stride,
                         const uint16_t *restrict land, const CprTiles *tiles)
{
    const bool cw = s_rotation == 90;
    /* Keep one 16-row panel band (15 KiB at native pitch) hot. Consecutive
     * tiles finish both halves of each 64-byte destination cache line. */
    for (int x = 0; x < CPR_W; x += TILE) {
        uint64_t column = 1ULL << (x / TILE);
        int rows = CPR_W - x < TILE ? CPR_W - x : TILE;
        int py = cw ? x : CPR_W - 1 - x;
        int step = cw ? (int)stride : -(int)stride;
        uint16_t *band = dst + py * stride;
#ifdef CPR_VECTOR_ROTATE
        const bool direct = rows == TILE && !(stride & 7U) && !((uintptr_t)band & 15U);
        int dy = cw ? -CPR_LAND_STRIDE : CPR_LAND_STRIDE;
#endif
        for (int y = 0; y < CPR_H; y += TILE) {
            if (tiles && !(tiles->row[y / TILE] & column))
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

/* Each page accumulates the union of all erased and newly painted tiles
 * since its own last presentation. Never touch a leased-out framebuffer. */
void cpr_display_update(uint16_t *dst, uint32_t stride, const uint16_t *land, unsigned hud)
{
    unsigned index = 3;
    for (unsigned i = 0; i < 3; ++i) {
        if (s_planes[i].dst == dst && s_planes[i].stride == stride) {
            index = i;
            break;
        }
        if (!s_planes[i].dst)
            index = i;
    }
    if (index == 3)
        index = 0;
    bool fresh = s_planes[index].dst != dst || s_planes[index].stride != stride;
    for (unsigned i = 0; i < 3; ++i) {
        if (!s_planes[i].dst)
            continue;
        if (hud == HUD_ALL)
            memset(&s_planes[i].pending, 0xff, sizeof(CprTiles));
        else
            for (int j = 0; j < CPR_BANDS; ++j)
                s_planes[i].pending.row[j] |= cpr_tiles.row[j];
    }
    rotate_tiles(dst, stride, land, fresh || hud == HUD_ALL ? NULL : &s_planes[index].pending);
    s_planes[index].dst = dst;
    s_planes[index].stride = stride;
    memset(&s_planes[index].pending, 0, sizeof(CprTiles));
}

void cpr_display_blit(uint16_t *dst, uint32_t stride, const uint16_t *land)
{
    cpr_display_update(dst, stride, land, HUD_ALL);
}

void cpr_display_discard(void)
{
    memset(s_planes, 0, sizeof s_planes);
    gfx_swapchain_discard(gfx_panel_chain());
}

int cpr_display_present(uint32_t draw_us, uint32_t rot_us, uint32_t logic_us, bool jackpot)
{
    int rc = gfx_swapchain_present(gfx_panel_chain(), draw_us, NULL);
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
    return gfx_swapchain_wait_idle(gfx_panel_chain());
}

unsigned cpr_display_measure(cpr_display_state_t *state, uint32_t first, cpr_samples_t *s)
{
    if (!s)
        return gfx_swapchain_measure(gfx_panel_chain(), state, first, NULL, NULL, 0);
    unsigned n = gfx_swapchain_measure(gfx_panel_chain(), state, first, s->draw, s->pan, CPR_DISPLAY_HISTORY);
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
