#include "backdrop.h"
#include "assets/steam_photo_data.h"
#include "ui/core/hub_jpeg_decode.h"
#include "ui/core/hub_simd.h"
#include "hub_theme_config.h"
#include <string.h>

#if HUB_THEME_BUNDLE
#include "ui/hub_theme_workspace.h"
#define backdrop hub_theme_workspace.steampunk
#else
static steam_backdrop_t backdrop;
#endif

static void flip_180(uint16_t *pixels)
{
    uint32_t n = STEAM_PANEL_W * STEAM_PANEL_H;
    for (uint32_t i = 0; i < n / 2U; i++) {
        uint16_t t = pixels[i];
        pixels[i] = pixels[n - 1U - i];
        pixels[n - 1U - i] = t;
    }
}

void steam_backdrop_reset(void)
{
    backdrop.modal_rotation = -1;
}

bool steam_backdrop_decode_home(uint8_t rotation, uint16_t *dst_native)
{
    const uint8_t *jpg = (rotation & 1U) ? steam_jpg_home_1 : steam_jpg_home_0;
    uint32_t sz = (rotation & 1U) ? STEAM_JPG_HOME_1_SIZE : STEAM_JPG_HOME_0_SIZE;
    if (!hub_jpeg_decode_480x854_rgb565(jpg, sz, dst_native)) return false;
    /* home_1 is stored 90 CCW (matching rot=3); rot=1 and rot=2 need a 180 flip. */
    if (rotation == 1U || rotation == 2U) flip_180(dst_native);
    return true;
}

unsigned steam_backdrop_save(const uint16_t *src_native)
{
    hub_ui_copy_pixels(backdrop.home, src_native, STEAM_PANEL_W * STEAM_PANEL_H);
    return STEAM_PANEL_W * STEAM_PANEL_H * 2U;
}

void steam_backdrop_copy(const hub_canvas_t *c, hub_rect_t native)
{
    if (native.w <= 0 || native.h <= 0) return;
    int x0 = hub_clampi(native.x, 0, STEAM_PANEL_W);
    int y0 = hub_clampi(native.y, 0, STEAM_PANEL_H);
    int x1 = hub_clampi(native.x + native.w, 0, STEAM_PANEL_W);
    int y1 = hub_clampi(native.y + native.h, 0, STEAM_PANEL_H);
    if (x0 >= x1 || y0 >= y1) return;
    uint32_t count = (uint32_t)(x1 - x0);
    unsigned opacity = c->opacity;
    uint8_t brightness = c->s->brightness;

    if (opacity == 256U && brightness == 100U) {
        for (int y = y0; y < y1; y++) {
            uint32_t off = (uint32_t)y * STEAM_PANEL_W + (uint32_t)x0;
            hub_ui_copy_pixels(c->p + off, backdrop.home + off, count);
        }
        return;
    }
    if (opacity == 256U) {
        for (int y = y0; y < y1; y++) {
            uint32_t off = (uint32_t)y * STEAM_PANEL_W + (uint32_t)x0;
            hub_ui_copy_brightness(c->p + off, backdrop.home + off, count, brightness, 100U);
        }
        return;
    }
    uint16_t red[32], green[64], blue[32];
    for (unsigned i = 0; i < 64U; i++) {
        green[i] = (uint16_t)((i * brightness / 100U) << 5);
        if (i < 32U) {
            blue[i] = (uint16_t)(i * brightness / 100U);
            red[i] = (uint16_t)(blue[i] << 11);
        }
    }
    for (int y = y0; y < y1; y++) {
        uint32_t off = (uint32_t)y * STEAM_PANEL_W + (uint32_t)x0;
        const uint16_t *src = backdrop.home + off;
        uint16_t *dst = c->p + off;
        for (uint32_t i = 0; i < count; i++) {
            uint16_t v = src[i];
            if (brightness != 100U) v = red[v >> 11] | green[(v >> 5) & 63U] | blue[v & 31U];
            dst[i] = hub_blend(dst[i], v, opacity);
        }
    }
}

bool steam_backdrop_blit_modal(hub_canvas_t *c, hub_rect_t p)
{
    uint8_t rot = c->s->rotation;
    bool land = (rot & 1U) != 0U;
    if (backdrop.modal_rotation != (int)(rot & 1U)) {
        const uint8_t *jpg = land ? steam_jpg_reg_1 : steam_jpg_reg_0;
        uint32_t sz = land ? STEAM_JPG_REG_1_SIZE : STEAM_JPG_REG_0_SIZE;
        if (!hub_jpeg_decode_480x854_rgb565(jpg, sz, backdrop.modal)) return false;
        backdrop.modal_rotation = (int)(rot & 1U);
    }

    int x0 = p.x > c->x0 ? p.x : c->x0;
    int x1 = p.x + p.w < c->x1 ? p.x + p.w : c->x1;
    int y0 = p.y > c->y0 ? p.y : c->y0;
    int y1 = p.y + p.h < c->y1 ? p.y + p.h : c->y1;
    if (x0 >= x1 || y0 >= y1) return true;

    uint16_t red[32], green[64], blue[32];
    unsigned brightness = c->s->brightness;
    if (brightness != 100U) {
        for (unsigned i = 0; i < 64U; i++) {
            green[i] = (uint16_t)((i * brightness / 100U) << 5);
            if (i < 32U) {
                blue[i] = (uint16_t)(i * brightness / 100U);
                red[i] = (uint16_t)(blue[i] << 11);
            }
        }
    }

    /* The landscape JPEG is stored 90 degrees CCW. Walk its native
     * rows so neither orientation needs a strided per-pixel transpose.
     * The same mapping handles clipped controls during a cache refresh. */
    const int rows = land ? x1 - x0 : y1 - y0;
    const int count = land ? y1 - y0 : x1 - x0;
    const int mx = land ? y0 - p.y : x0 - p.x;
    const int step = (rot == 1 || rot == 2) ? -1 : 1;
    if (mx < 0 || mx + count > STEAM_PANEL_W) return false;
    for (int row = 0; row < rows; row++) {
        int x = land ? x0 + row : x0;
        int y = land ? y0 : y0 + row;
        int my = land ? STEAM_REG_L_W - 1 - (x - p.x) : y - p.y;
        if ((unsigned)my >= STEAM_PANEL_H) return false;
        const uint16_t *src = backdrop.modal + my * STEAM_PANEL_W + mx;
        int px, py;
        hub_ui_to_panel(c->s, x, y, &px, &py);
        uint16_t *dst = c->p + py * c->s->panel_w + px;
        if (c->opacity == 256U && brightness == 100U) {
            if (step > 0) hub_ui_copy_pixels(dst, src, (uint32_t)count);
            else for (int i = 0; i < count; i++) dst[-i] = src[i];
            continue;
        }
        for (int i = 0; i < count; i++) {
            uint16_t v = src[i];
            if (brightness != 100U) v = red[v >> 11] | green[(v >> 5) & 63U] | blue[v & 31U];
            uint16_t *pixel = dst + i * step;
            *pixel = c->opacity == 256U ? v : hub_blend(*pixel, v, c->opacity);
        }
    }
    return true;
}
