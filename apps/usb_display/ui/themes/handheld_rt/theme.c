/* G32S107 Handheld Ray Tracing Fullscreen Studio Theme (Minimal Auto-Hiding HUD) */
#include "ui/hub_theme.h"
#include "usb_display_font.h"
#include "rt_core.h"
#include "rt_font_cn.h"
#include "rt_worker.h"
#include <stdio.h>
#include <string.h>

#if defined(__riscv)
#include "im_time.h"
#include "im_shell.h"
static volatile bool s_check_pixels;
static inline uint64_t theme_now_us(void) { return sys_time_get_us(); }
static inline uint32_t theme_now_ms(void) { return sys_time_get_ms(); }
#else
static inline uint64_t theme_now_us(void) { return 0U; }
static inline uint32_t theme_now_ms(void) { return 0U; }
#endif

const hub_theme_info_t hub_theme = {
    HUB_THEME_ID, HUB_THEME_VERSION, 0x0B1018U, 260, false, false, false, false
};

bool hub_theme_prepare_glass(const hub_ui_t *s, const uint16_t *in, uint16_t *out)
{
    (void)s; (void)in; (void)out;
    return false;
}

/* ---------- Fullscreen Canvas & Compact Auto-Hiding HUD Geometry (480 x 854) ---------- */

#define VP_X  0
#define VP_Y  0
#define VP_W  480
#define VP_H  854

/* Floating menu trigger pill (bottom-right, visible when HUD is hidden) */
#define FAB_X 430
#define FAB_Y 804
#define FAB_W 40
#define FAB_H 36

/* Compact translucent bottom dock (auto-hides after HUD_AUTOHIDE_MS) */
#define DOCK_Y   804
#define DOCK_H   36
#define DOCK_W   76
#define DOCK_GAP 6

/* Contextual slim pop-out strip directly above dock (auto-hides with dock) */
#define SUB_Y    760
#define SUB_H    36

/* Auto-hide delay in milliseconds after last UI interaction */
#define HUD_AUTOHIDE_MS 3500U

typedef enum {
    RT_DRAG_NONE = 0,
    RT_DRAG_VIEWPORT,
    RT_DRAG_LIGHT_SLIDER,
    RT_DRAG_BUTTON,
    RT_DRAG_WAKE
} rt_drag_kind_t;

typedef enum {
    HUD_HIDDEN = 0,
    HUD_DOCK   = 1
} rt_hud_state_t;

typedef enum {
    SUB_NONE  = 0,
    SUB_LIGHT = 1,
    SUB_MORE  = 2
} rt_sub_panel_t;

static rt_drag_kind_t s_drag_kind = RT_DRAG_NONE;
static rt_hud_state_t s_hud_state = HUD_HIDDEN;
static rt_sub_panel_t s_sub_panel = SUB_NONE;
static uint32_t s_hud_last_ms = 0U;
static int s_last_tx = 0, s_last_ty = 0;
static int s_pressed_btn = -1;
static uint32_t s_last_blit_us = 0U;

static inline bool pt_in(int x, int y, int rx, int ry, int rw, int rh)
{
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

static inline bool is_fast_native(const hub_canvas_t *c)
{
    return ((c->s->rotation & 3U) == 0U) && (c->opacity >= 256U);
}

static void hud_touch_activity(uint32_t now_ms)
{
    s_hud_last_ms = now_ms ? now_ms : theme_now_ms();
}

static void hud_hide_now(void)
{
    if (s_hud_state != HUD_HIDDEN || s_sub_panel != SUB_NONE) {
        s_hud_state = HUD_HIDDEN;
        s_sub_panel = SUB_NONE;
        rt_worker_mark_ui_dirty();
    }
}

/* ---------- Fast Native RGB565 Drawing & Translucent Glass Primitives ---------- */

static void fast_fill16(uint16_t *dst, uint32_t n, uint16_t v)
{
    typedef uint32_t alias_u32_t __attribute__((may_alias));
    uint32_t pair = ((uint32_t)v << 16) | v;
    if (((uintptr_t)dst & 3U) && n) {
        *dst++ = v;
        n--;
    }
    alias_u32_t *p32 = (alias_u32_t *)dst;
    while (n >= 8U) {
        p32[0] = pair; p32[1] = pair; p32[2] = pair; p32[3] = pair;
        p32 += 4;
        n -= 8U;
    }
    while (n >= 2U) {
        *p32++ = pair;
        n -= 2U;
    }
    if (n) {
        *(uint16_t *)p32 = v;
    }
}

static inline uint16_t blend565_fast(uint16_t dst, uint32_t src_exp, uint32_t a5)
{
    /* Fast 5-bit alpha blend (a5 in 0..32) using expanded R_B_G bit layout 0x07E0F81F */
    uint32_t d = ((uint32_t)dst | ((uint32_t)dst << 16)) & 0x07E0F81FU;
    uint32_t r = (d + (((src_exp - d) * a5) >> 5)) & 0x07E0F81FU;
    return (uint16_t)(r | (r >> 16));
}

static void fast_rect(hub_canvas_t *c, int x, int y, int w, int h, uint32_t col)
{
    if (!is_fast_native(c)) {
        hub_rect(c, x, y, w, h, col);
        return;
    }
    int x0 = x < c->x0 ? c->x0 : x;
    int y0 = y < c->y0 ? c->y0 : y;
    int x1 = x + w > c->x1 ? c->x1 : x + w;
    int y1 = y + h > c->y1 ? c->y1 : y + h;
    if (x0 >= x1 || y0 >= y1) return;
    uint16_t v = hub_color(c->s, col);
    int stride = c->s->panel_w;
    uint32_t span = (uint32_t)(x1 - x0);
    for (int yy = y0; yy < y1; yy++) {
        fast_fill16(c->p + yy * stride + x0, span, v);
    }
}

static void fast_rect_alpha(hub_canvas_t *c, int x, int y, int w, int h, uint32_t col, uint8_t alpha)
{
    if (!is_fast_native(c)) {
        hub_rect_alpha(c, x, y, w, h, col, alpha);
        return;
    }
    int x0 = x < c->x0 ? c->x0 : x;
    int y0 = y < c->y0 ? c->y0 : y;
    int x1 = x + w > c->x1 ? c->x1 : x + w;
    int y1 = y + h > c->y1 ? c->y1 : y + h;
    if (x0 >= x1 || y0 >= y1) return;
    uint16_t src16 = hub_color(c->s, col);
    uint32_t src_exp = ((uint32_t)src16 | ((uint32_t)src16 << 16)) & 0x07E0F81FU;
    uint32_t a5 = ((uint32_t)alpha + 4U) >> 3;
    if (a5 > 32U) a5 = 32U;
    int stride = c->s->panel_w;
    for (int yy = y0; yy < y1; yy++) {
        uint16_t *row = c->p + yy * stride;
        for (int xx = x0; xx < x1; xx++) {
            row[xx] = blend565_fast(row[xx], src_exp, a5);
        }
    }
}

static void draw_glass_pill(hub_canvas_t *c, int x, int y, int w, int h,
                            uint32_t fill, uint8_t fill_alpha,
                            uint32_t border, uint8_t border_alpha)
{
    if (w < 6 || h < 6) return;
    /* Soft chamfered corners (2px inset on top/bottom rows) for sleek modern pill feel */
    fast_rect_alpha(c, x + 2, y + 1, w - 4, 1, fill, fill_alpha);
    fast_rect_alpha(c, x + 1, y + 2, w - 2, h - 4, fill, fill_alpha);
    fast_rect_alpha(c, x + 2, y + h - 2, w - 4, 1, fill, fill_alpha);

    /* Crisp 1px translucent hairline border */
    fast_rect_alpha(c, x + 2, y, w - 4, 1, border, border_alpha);
    fast_rect_alpha(c, x + 2, y + h - 1, w - 4, 1, border, border_alpha);
    fast_rect_alpha(c, x, y + 2, 1, h - 4, border, border_alpha);
    fast_rect_alpha(c, x + w - 1, y + 2, 1, h - 4, border, border_alpha);
    /* Corner pixels */
    fast_rect_alpha(c, x + 1, y + 1, 1, 1, border, border_alpha);
    fast_rect_alpha(c, x + w - 2, y + 1, 1, 1, border, border_alpha);
    fast_rect_alpha(c, x + 1, y + h - 2, 1, 1, border, border_alpha);
    fast_rect_alpha(c, x + w - 2, y + h - 2, 1, 1, border, border_alpha);
}

static void fast_text(hub_canvas_t *c, int x, int y, const char *str, uint32_t col)
{
    if (!is_fast_native(c)) {
        hub_text(c, x, y, str, 1, col);
        return;
    }
    uint16_t fg = hub_color(c->s, col);
    int stride = c->s->panel_w;
    int max_x = c->x1, max_y = c->y1;
    for (; *str; str++, x += 8) {
        unsigned ch = (unsigned char)*str;
        if (ch < 32U || ch > 126U) continue;
        if (x + 8 <= c->x0 || x >= max_x) continue;
        const uint8_t *glyph = s_osd_font[ch - 32U];
        for (int yy = 0; yy < 16; yy++) {
            int py = y + yy;
            if (py < c->y0 || py >= max_y) continue;
            uint8_t bits = glyph[yy];
            if (!bits) continue;
            uint16_t *row = c->p + py * stride + x;
            for (int xx = 0; xx < 8; xx++) {
                if ((bits & (128U >> xx)) && x + xx >= c->x0 && x + xx < max_x) {
                    row[xx] = fg;
                }
            }
        }
    }
}

static int measure_utf8_px(const char *utf8)
{
    int w = 0;
    const unsigned char *p = (const unsigned char *)utf8;
    while (*p) {
        if (p[0] < 0x80U) {
            w += 8;
            p++;
        } else if ((p[0] & 0xF0U) == 0xE0U && p[1] && p[2]) {
            w += 16;
            p += 3;
        } else {
            break;
        }
    }
    return w;
}

static void draw_cn16(hub_canvas_t *c, int x, int y, const char *utf8, uint32_t col)
{
    bool native = is_fast_native(c);
    uint16_t fg = native ? hub_color(c->s, col) : 0U;
    int stride = c->s->panel_w;
    const unsigned char *p = (const unsigned char *)utf8;
    while (*p) {
        if (p[0] < 0x80U) {
            char tmp[2] = {(char)p[0], '\0'};
            fast_text(c, x, y, tmp, col);
            x += 8;
            p++;
            continue;
        }
        if ((p[0] & 0xF0U) != 0xE0U || !p[1] || !p[2]) {
            break;
        }
        uint32_t code = ((uint32_t)(p[0] & 0x0FU) << 12) |
                        ((uint32_t)(p[1] & 0x3FU) << 6) |
                        (uint32_t)(p[2] & 0x3FU);
        p += 3;
        for (unsigned i = 0; i < sizeof(rt_cn_glyphs) / sizeof(rt_cn_glyphs[0]); i++) {
            if (rt_cn_glyphs[i].code == code) {
                const uint8_t *rows = rt_cn_glyphs[i].rows;
                if (native) {
                    for (int yy = 0; yy < 16; yy++) {
                        int py = y + yy;
                        if (py < c->y0 || py >= c->y1) continue;
                        uint16_t *drow = c->p + py * stride + x;
                        uint16_t bits = (uint16_t)(((uint16_t)rows[yy * 2] << 8) | rows[yy * 2 + 1]);
                        if (!bits) continue;
                        for (int xx = 0; xx < 16; xx++) {
                            if ((bits & (0x8000U >> xx)) && x + xx >= c->x0 && x + xx < c->x1) {
                                drow[xx] = fg;
                            }
                        }
                    }
                } else {
                    for (int yy = 0; yy < 16; yy++) {
                        uint16_t bits = (uint16_t)(((uint16_t)rows[yy * 2] << 8) | rows[yy * 2 + 1]);
                        for (int xx = 0; xx < 16; xx++) {
                            if (bits & (0x8000U >> xx)) {
                                hub_pixel(c, x + xx, y + yy, col);
                            }
                        }
                    }
                }
                break;
            }
        }
        x += 16;
    }
}

static void draw_mini_pill_btn(hub_canvas_t *c, int idx, int x, int y, int w, int h,
                               const char *label, bool active, uint32_t accent)
{
    bool pressed = (s_drag_kind == RT_DRAG_BUTTON && s_pressed_btn == idx);
    uint32_t bg = pressed ? 0x29445DU : (active ? 0x162C3EU : 0x0B121CU);
    uint8_t bg_a = pressed ? 220U : (active ? 205U : 172U);
    uint32_t bd = active ? accent : (pressed ? 0xA8E0FFU : 0x455E76U);
    uint8_t bd_a = active ? 235U : 155U;
    draw_glass_pill(c, x, y, w, h, bg, bg_a, bd, bd_a);
    if (active) {
        /* Subtle 2px bottom accent bar inside active pill */
        fast_rect(c, x + 12, y + h - 4, w - 24, 2, accent);
    }
    int lw = measure_utf8_px(label);
    draw_cn16(c, x + (w - lw) / 2, y + (h - 16) / 2 - (active ? 1 : 0),
              label, active ? 0xF5FBFFU : 0xC8D8E6U);
}

static void draw_fab_trigger(hub_canvas_t *c, rt_tool_mode_t tool, bool pressed)
{
    uint32_t accent = (tool == RT_TOOL_CAMERA) ? 0x4FD1FFU : 0xF5A623U;
    uint32_t bg = pressed ? 0x264058U : 0x0A111AU;
    draw_glass_pill(c, FAB_X, FAB_Y, FAB_W, FAB_H,
                    bg, pressed ? 215U : 148U,
                    accent, pressed ? 240U : 155U);
    /* Crisp minimalist 3-line menu icon */
    int ix = FAB_X + 12;
    fast_rect(c, ix, FAB_Y + 11, 16, 2, 0xE6F2FCU);
    fast_rect(c, ix, FAB_Y + 17, 16, 2, accent);
    fast_rect(c, ix, FAB_Y + 23, 16, 2, 0xE6F2FCU);
}

static void blit_viewport(hub_canvas_t *c, const uint16_t *src, int sw, int sh,
                          int vx, int vy, int vw, int vh, bool fine)
{
    if (!src || sw <= 0 || sh <= 0 || vw <= 0 || vh <= 0) {
        fast_rect(c, vx, vy, vw, vh, 0x0B1018U);
        return;
    }
    /* Fast path: native portrait rotation=0 and full opacity -> AIE 128-bit scanline burst */
    if ((c->s->rotation & 3U) == 0U && c->opacity >= 256U &&
        vx >= 0 && vy >= 0 && vx + vw <= c->s->panel_w && vy + vh <= c->s->panel_h) {
        (fine ? rt_upscale_fine_rgb565 : rt_upscale_rgb565)(src, sw, sh, c->p, c->s->panel_w,
                          vx, vy, vw, vh, c->s->brightness);
#if defined(__riscv)
        if (s_check_pixels && c->s->brightness == 100 && fine) {
            s_check_pixels = false;
            unsigned errors = 0;
            uint32_t hash = 2166136261U;
            for (int y=0; y<vh; ++y) {
                int row = ((vy+y)&1)*sw*sh + (y*sh/vh)*sw;
                for (int x=0; x<vw; ++x) {
                    uint16_t actual = c->p[(vy+y)*c->s->panel_w+vx+x];
                    uint16_t expected = src[2*(row+x*sw/vw)+((vx+x)&1)];
                    errors += actual != expected;
                    hash = (hash ^ actual) * 16777619U;
                }
            }
            im_shell_printf("RT PANEL %s src=%dx%d pixels=%d errors=%u hash=%08lx\r\n",
                errors ? "FAIL" : "PASS",sw,sh,vw*vh,errors,(unsigned long)hash);
        }
#endif
        return;
    }
    /* General rotation/transition path (used by test_theme_contract all-rotations test) */
    for (int y = 0; y < vh; y++) {
        int sy = (y * sh) / vh;
        const uint16_t *srow = src + sy * sw;
        for (int x = 0; x < vw; x++) {
            int sx = (x * sw) / vw;
            uint16_t v;
            if (fine) {
                int yp = (vy + y) & 1;
                int xp = (vx + x) & 1;
                v = src[(yp * sw * sh + sy * sw + sx) * 2 + xp];
            } else {
                v = srow[sx];
            }
            uint32_t r = ((uint32_t)(v >> 11) & 31U) * 255U / 31U;
            uint32_t g = ((uint32_t)(v >> 5) & 63U) * 255U / 63U;
            uint32_t b = ((uint32_t)v & 31U) * 255U / 31U;
            hub_pixel(c, vx + x, vy + y, (r << 16) | (g << 8) | b);
        }
    }
}

static void blit_saver(hub_canvas_t *c, const uint16_t *frame, bool saver_rgb, int w, int h)
{
    if (!frame || w <= 0 || h <= 0) {
        fast_rect(c,0,0,c->w,c->h,0x0B1018U);
        return;
    }
    if (is_fast_native(c) && c->w <= c->s->panel_w && c->h <= c->s->panel_h) {
        rt_upscale_saver_rgb565(frame,saver_rgb,w,h,c->p,c->s->panel_w,0,0,c->w,c->h,c->s->brightness);
#if defined(__riscv)
        if (s_check_pixels) {
            static const uint8_t dither[] = {32,160,224,96};
            s_check_pixels = false;
            unsigned errors = 0;
            uint32_t hash = 2166136261U;
            for (int y = 0; y < c->h; ++y) {
                for (int x = 0; x < c->w; ++x) {
                    unsigned d = dither[((y&1)<<1)|(x&1)];
                    uint32_t rgb = rt_reconstruct_pixel(frame,saver_rgb,w,h,c->w,c->h,x,y);
                    unsigned r = ((rgb >> 16)*c->s->brightness + 50U)/100U;
                    unsigned g = (((rgb >> 8)&255U)*c->s->brightness + 50U)/100U;
                    unsigned b = ((rgb&255U)*c->s->brightness + 50U)/100U;
                    r = (r*31U + d)/255U;
                    g = (g*63U + d)/255U;
                    b = (b*31U + d)/255U;
                    uint16_t actual = c->p[y*c->s->panel_w+x];
                    errors += actual != ((r<<11)|(g<<5)|b);
                    hash = (hash ^ actual) * 16777619U;
                }
            }
            im_shell_printf("RT PANEL %s src=%dx%d pixels=%d errors=%u hash=%08lx decor=filtered aie=%u dim=%u\r\n",
                errors ? "FAIL" : "PASS",w,h,c->w*c->h,errors,(unsigned long)hash,rt_saver_filter_has_aie(),c->s->brightness);
        }
#endif
        return;
    }
    for (int y = 0; y < c->h; ++y)
        for (int x = 0; x < c->w; ++x)
            hub_pixel(c,x,y,rt_reconstruct_pixel(frame,saver_rgb,w,h,c->w,c->h,x,y));
}

static void settings_slider(hub_canvas_t *c, bool volume)
{
    hub_rect_t r;
    hub_theme_slider_rect(c->s, volume, &r);
    int level = volume ? c->s->volume : c->s->brightness;
    int min = volume ? 0 : 20;
    bool valid = !volume || c->s->volume_valid;
    int fill = valid ? (level - min) * r.h / (100 - min) : 0;
    hub_rect(c, r.x, r.y, r.w, r.h, 0x13202CU);
    hub_rect(c, r.x, r.y + r.h - fill, r.w, fill, 0x4FC3F7U);
    char label[16];
    if (valid) snprintf(label, sizeof(label), "%d%%", level);
    else snprintf(label, sizeof(label), "--");
    hub_text(c, r.x + 8, r.y + r.h / 2 - 8, label, 1, 0xE6F5F2U);
    hub_text(c, r.x - 4, r.y + r.h + 12, volume ? "VOLUME" : "BRIGHT", 1, 0x9CB8CEU);
}

static void settings_button(hub_canvas_t *c, hub_button_t b, bool translucent)
{
    bool active = c->s->pressed == b.action;
    if (translucent) {
        draw_glass_pill(c, b.x, b.y, b.w, b.h,
                        active ? 0x2A4864U : 0x0B121CU,
                        active ? 215U : 165U,
                        active ? 0x7FD6FFU : 0x455E76U,
                        active ? 235U : 155U);
        const char *cn = (b.action == HUB_SETTINGS) ? "设置" :
                         (b.action == HUB_RETURN)   ? "返回" : b.label;
        int tw = measure_utf8_px(cn);
        draw_cn16(c, b.x + (b.w - tw) / 2, b.y + (b.h - 16) / 2, cn, 0xE6F5F2U);
    } else {
        draw_glass_pill(c, b.x, b.y, b.w, b.h,
                        active ? 0x355C7AU : 0x1B2B3CU, 245U,
                        active ? 0x7FD6FFU : 0x446078U, 245U);
        int tw = (int)strlen(b.label) * 8;
        hub_text(c, b.x + (b.w - tw) / 2, b.y + (b.h - 16) / 2, b.label, 1, 0xE6F5F2U);
    }
}

/* ---------- Optional Hub Theme Lifecycle & Auto-Hide Hooks ---------- */

void hub_theme_start(void)
{
    s_drag_kind = RT_DRAG_NONE;
    s_hud_state = HUD_HIDDEN;
    s_sub_panel = SUB_NONE;
    s_pressed_btn = -1;
    s_hud_last_ms = theme_now_ms();
    rt_worker_start();
}

void hub_theme_stop(void)
{
    rt_worker_stop();
}

bool hub_theme_needs_redraw(void)
{
    /* Auto-hide floating HUD cleanly after HUD_AUTOHIDE_MS of UI inactivity */
    if (s_hud_state != HUD_HIDDEN &&
        s_drag_kind != RT_DRAG_LIGHT_SLIDER &&
        s_drag_kind != RT_DRAG_BUTTON) {
        uint32_t now = theme_now_ms();
        if (now != 0U && (uint32_t)(now - s_hud_last_ms) >= HUD_AUTOHIDE_MS) {
            s_hud_state = HUD_HIDDEN;
            s_sub_panel = SUB_NONE;
            rt_worker_mark_ui_dirty();
            return true;
        }
    }
    return rt_worker_needs_redraw();
}

bool hub_theme_touch_redraw(void)
{
    return rt_worker_needs_redraw();
}

bool hub_theme_is_opaque(void)
{
    return true;
}

bool hub_theme_can_skip_idle(void)
{
    return rt_worker_can_skip_idle();
}

void hub_theme_on_present(uint32_t submit_us)
{
    rt_worker_record_present(s_last_blit_us, submit_us);
}

void hub_theme_print_status(void)
{
    rt_worker_print_status();
}

int hub_theme_shell_cmd(int argc, char *argv[])
{
#if defined(__riscv)
    if (argc == 1 && strcmp(argv[0],"panelcheck") == 0) {
        s_check_pixels = true;
        rt_worker_mark_ui_dirty();
        return 0;
    }
#endif
    return rt_worker_shell_cmd(argc, argv);
}

/* ---------- Touch Hit-Testing & Interaction ---------- */

static void update_light_slider(int x, uint64_t ev_us)
{
    const int sx = 56, sw = 300;
    int rel = hub_clampi(x - sx, 0, sw);
    float sz = 0.15f + (float)rel * (1.80f - 0.15f) / (float)sw;
    rt_worker_set_light_size(sz, ev_us);
}

static int hit_dock_btn(int x, int y)
{
    /* When HUD is hidden, only the discreet bottom-right menu trigger pill is clickable */
    if (s_hud_state == HUD_HIDDEN) {
        if (pt_in(x, y, FAB_X - 10, FAB_Y - 10, FAB_W + 20, FAB_H + 20)) {
            return 100; /* open dock */
        }
        return -1;
    }

    if (s_sub_panel == SUB_MORE) {
        for (int i = 0; i < 4; ++i)
            if (pt_in(x,y,10+i*116,SUB_Y-48,110,42)) return 30+i;
    }

    /* Main bottom dock: 5 compact pills + close pill */
    for (int i = 0; i < 5; i++) {
        int bx = 10 + i * (DOCK_W + DOCK_GAP);
        if (pt_in(x, y, bx, DOCK_Y - 4, DOCK_W, DOCK_H + 12)) {
            return i; /* 0=cam, 1=light, 2=pause, 3=reset, 4=more */
        }
    }
    if (pt_in(x, y, 420, DOCK_Y - 4, 52, DOCK_H + 12)) {
        return 5; /* collapse HUD */
    }

    /* Contextual pop-out strip directly above dock */
    if (s_sub_panel == SUB_LIGHT) {
        if (pt_in(x, y, 10, SUB_Y - 4, 44, SUB_H + 8)) return 10;  /* light - */
        if (pt_in(x, y, 358, SUB_Y - 4, 44, SUB_H + 8)) return 11; /* light + */
    } else if (s_sub_panel == SUB_MORE) {
        for (int i = 0; i < 5; ++i) {
            if (pt_in(x, y, 10 + i * 93, SUB_Y - 4, 88, SUB_H + 8)) return 20 + i;
        }
    }
    return -1;
}

bool hub_theme_touch(const hub_ui_t *s, bool down, int x, int y, uint32_t now)
{
    int w, h;
    hub_ui_size(s, &w, &h);
    if (s_drag_kind == RT_DRAG_WAKE) {
        if (!down) s_drag_kind = RT_DRAG_NONE;
        return true;
    }
    if (rt_worker_is_saver()) {
        if (down) {
            rt_worker_set_saver(false);
            s_drag_kind = RT_DRAG_WAKE;
            s_hud_state = HUD_DOCK;
            s_sub_panel = SUB_MORE;
            hud_touch_activity(now);
        }
        return true;
    }
    if (w > h) {
        return false;
    }
    /* Let Hub handle top-right Settings / Return pills when HUD is open (or when video is active) */
    if ((s_hud_state != HUD_HIDDEN || s->video_valid) && y < 50 && x >= w - 122) {
        hud_touch_activity(now);
        return false;
    }

    uint64_t ev_us = theme_now_us();
    rt_tool_mode_t tool = rt_worker_tool();

    if (down) {
        if (s_drag_kind == RT_DRAG_NONE) {
            s_last_tx = x;
            s_last_ty = y;

            /* Light-size slider inside pop-out SUB_LIGHT strip */
            if (s_hud_state == HUD_DOCK && s_sub_panel == SUB_LIGHT &&
                pt_in(x, y, 52, SUB_Y - 4, 308, SUB_H + 8)) {
                s_drag_kind = RT_DRAG_LIGHT_SLIDER;
                hud_touch_activity(now);
                rt_worker_set_dragging(true, ev_us);
                update_light_slider(x, ev_us);
                return true;
            }

            /* Compact floating button hit */
            int btn = hit_dock_btn(x, y);
            if (btn >= 0) {
                s_drag_kind = RT_DRAG_BUTTON;
                s_pressed_btn = btn;
                hud_touch_activity(now);
                rt_worker_mark_ui_dirty();
                return true;
            }

            /* Touch anywhere on open canvas -> immediately auto-hide HUD and drag scene! */
            if (pt_in(x, y, VP_X, VP_Y, VP_W, VP_H)) {
                hud_hide_now();
                s_drag_kind = RT_DRAG_VIEWPORT;
                rt_worker_set_dragging(true, ev_us);
                if (tool == RT_TOOL_BALL) rt_worker_ball_down(x,y,ev_us);
                return true;
            }
            return false;
        }

        /* Active drag continuation */
        int dx = x - s_last_tx;
        int dy = y - s_last_ty;
        if (s_drag_kind == RT_DRAG_VIEWPORT) {
            if (dx != 0 || dy != 0) {
                s_last_tx = x;
                s_last_ty = y;
                if (tool == RT_TOOL_CAMERA) {
                    rt_worker_drag_camera(-(float)dx * 0.0075f, (float)dy * 0.0055f, ev_us);
                } else if (tool == RT_TOOL_BALL) {
                    rt_worker_ball_move(x,y,ev_us);
                } else {
                    rt_worker_drag_light((float)dx * 0.011f, (float)dy * 0.011f, ev_us);
                }
            }
            return true;
        }
        if (s_drag_kind == RT_DRAG_LIGHT_SLIDER) {
            hud_touch_activity(now);
            if (dx != 0) {
                s_last_tx = x;
                s_last_ty = y;
                update_light_slider(x, ev_us);
            }
            return true;
        }
        return s_drag_kind == RT_DRAG_BUTTON;
    }

    /* Touch release (UP) */
    if (s_drag_kind == RT_DRAG_NONE) {
        return false;
    }
    if (s_drag_kind == RT_DRAG_VIEWPORT || s_drag_kind == RT_DRAG_LIGHT_SLIDER) {
        bool was_slider = (s_drag_kind == RT_DRAG_LIGHT_SLIDER);
        s_drag_kind = RT_DRAG_NONE;
        if (was_slider) {
            hud_touch_activity(now); /* start auto-hide countdown after slider release */
        }
        if (!was_slider && tool == RT_TOOL_BALL) rt_worker_ball_up(ev_us);
        rt_worker_set_dragging(false, ev_us);
        return true;
    }
    if (s_drag_kind == RT_DRAG_BUTTON) {
        int hit = hit_dock_btn(x, y);
        int pressed = s_pressed_btn;
        s_drag_kind = RT_DRAG_NONE;
        s_pressed_btn = -1;
        if (hit == pressed) {
            hud_touch_activity(now);
            switch (pressed) {
            case 100: /* Open floating mini dock */
                s_hud_state = HUD_DOCK;
                s_sub_panel = SUB_NONE;
                break;
            case 0: /* Camera mode */
                rt_worker_set_tool(RT_TOOL_CAMERA);
                s_sub_panel = SUB_NONE;
                break;
            case 1: /* Light mode + pop out slim light-size slider (auto-hides!) */
                if (tool == RT_TOOL_LIGHT && s_sub_panel == SUB_LIGHT) {
                    s_sub_panel = SUB_NONE;
                } else {
                    rt_worker_set_tool(RT_TOOL_LIGHT);
                    s_sub_panel = SUB_LIGHT;
                }
                break;
            case 2: /* Pause / Resume */
                rt_worker_toggle_pause();
                break;
            case 3: /* Reset */
                rt_worker_reset();
                s_sub_panel = SUB_NONE;
                break;
            case 4: /* More options pop-out strip (auto-hides!) */
                s_sub_panel = (s_sub_panel == SUB_MORE) ? SUB_NONE : SUB_MORE;
                break;
            case 5: /* Collapse HUD immediately */
                s_hud_state = HUD_HIDDEN;
                s_sub_panel = SUB_NONE;
                break;
            case 10: rt_worker_step_light_size(-0.15f, ev_us); break;
            case 11: rt_worker_step_light_size(+0.15f, ev_us); break;
            case 30:
                rt_worker_set_tool(RT_TOOL_BALL);
                hud_hide_now();
                break;
            case 31:
                rt_worker_set_tool(RT_TOOL_BALL);
                rt_worker_add_ball();
                break;
            case 32: rt_worker_remove_ball(); break;
            case 33:
                hud_hide_now();
                rt_worker_set_saver(true);
                break;
            case 20: rt_worker_toggle_preview_res(); break;
            case 21: rt_worker_cycle_fine_res(); break;
            case 22: rt_worker_toggle_aie(); break;
            case 23: rt_worker_toggle_perf_panel(); break;
            case 24: {
                rt_telemetry_t t;
                rt_worker_get_telemetry(&t);
                rt_worker_select_scene(!t.studio);
                break;
            }
            default: break;
            }
        }
        rt_worker_mark_ui_dirty();
        return true;
    }
    return false;
}

/* ---------- Main Theme Render ---------- */

void hub_theme_render(const hub_ui_t *s, uint16_t *pixels, uint32_t now,
                      const uint16_t *material, hub_settings_cache_t *cache)
{
    (void)material; (void)cache;
    unsigned amount = hub_ui_amount(s, now);
    if (!amount) {
        return;
    }

    uint64_t t_blit0 = theme_now_us();

    hub_canvas_t c = {.s = s, .p = pixels, .opacity = amount};
    hub_ui_size(s, &c.w, &c.h);
    c.x1 = c.w;
    c.y1 = c.h;

    int fw = 0, fh = 0;
    rt_telemetry_t t;
    const uint16_t *frame = rt_worker_lock_frame(&fw, &fh, &t);

    if (t.saver || t.saver_rgb) {
        blit_saver(&c,frame,t.saver_rgb,fw,fh);
        rt_worker_unlock_frame();
        s_last_blit_us = (uint32_t)(theme_now_us()-t_blit0);
        return;
    }
    if (c.w <= c.h) {
        /* ===== Fullscreen Edge-to-Edge Portrait Raytracing Canvas (480 x 854) ===== */
        blit_viewport(&c, frame, fw, fh, VP_X, VP_Y, VP_W, VP_H, true);

        /* Ultra-thin 2px bottom edge progress bar ONLY while actively refining */
        if (t.state == RT_STATE_REFINE && t.target_spp > 1U && t.spp < t.target_spp) {
            uint32_t pw = (t.spp * (uint32_t)VP_W) / t.target_spp;
            if (pw > (uint32_t)VP_W) pw = (uint32_t)VP_W;
            fast_rect_alpha(&c, 0, VP_H - 2, VP_W, 2, 0x0B1420U, 140U);
            if (pw > 0U) {
                fast_rect(&c, 0, VP_H - 2, (int)pw, 2, 0x4FD1FFU);
            }
        }

        /* Optional compact translucent telemetry chip (top-left, OFF by default) */
        if (rt_worker_perf_panel_visible()) {
            draw_glass_pill(&c, 10, 12, 276, 44, 0x081018U, 165U, 0x3A556EU, 150U);
            char l1[48], l2[48];
            uint32_t ms10 = t.frame_render_us / 100U;
            snprintf(l1, sizeof(l1), "%dx%d %lu/%lu %lu.%lums %s",
                     t.width, t.height, (unsigned long)t.spp, (unsigned long)t.target_spp,
                     (unsigned long)(ms10 / 10U), (unsigned long)(ms10 % 10U),
                     t.use_aie ? "AIE" : "FPU");
            snprintf(l2, sizeof(l2), "D:%lu.%lums E:%lu.%lums %luM",
                     (unsigned long)(t.drag_frame_p50_us / 1000U),
                     (unsigned long)((t.drag_frame_p50_us / 100U) % 10U),
                     (unsigned long)(t.ev_to_submit_p50_us / 1000U),
                     (unsigned long)((t.ev_to_submit_p50_us / 100U) % 10U),
                     (unsigned long)(t.heap_free / (1024U * 1024U)));
            fast_text(&c, 18, 16, l1, 0xE6F4FFU);
            fast_text(&c, 18, 35, l2, 0x8CE6B0U);
        }

        /* Floating minimal HUD: either single tiny corner trigger OR compact auto-hiding dock */
        if (s_hud_state == HUD_HIDDEN) {
            bool fab_pressed = (s_drag_kind == RT_DRAG_BUTTON && s_pressed_btn == 100);
            draw_fab_trigger(&c, t.tool, fab_pressed);
        } else {
            /* Contextual slim pop-out strip above dock (Light Size or More Options) */
            if (s_sub_panel == SUB_LIGHT) {
                draw_glass_pill(&c, 10, SUB_Y, 460, SUB_H, 0x0A121CU, 188U, 0xF5A623U, 180U);
                draw_mini_pill_btn(&c, 10, 16, SUB_Y + 4, 32, 28, "-", false, 0xF5A623U);
                draw_mini_pill_btn(&c, 11, 364, SUB_Y + 4, 32, 28, "+", false, 0xF5A623U);

                /* Slim amber slider track + thumb */
                fast_rect_alpha(&c, 56, SUB_Y + 15, 300, 6, 0x25374AU, 220U);
                float frac = (t.light_size - 0.15f) / (1.80f - 0.15f);
                if (frac < 0.0f) frac = 0.0f;
                if (frac > 1.0f) frac = 1.0f;
                int knob = (int)(frac * 300.0f + 0.5f);
                if (knob > 0) {
                    fast_rect(&c, 56, SUB_Y + 15, knob, 6, 0xF5A623U);
                }
                fast_rect(&c, 56 + knob - 5, SUB_Y + 7, 10, 22, 0xFFE5AEU);

                char sz_buf[16];
                int sz_cm = (int)(t.light_size * 100.0f + 0.5f);
                snprintf(sz_buf, sizeof(sz_buf), "%d.%02dm", sz_cm / 100, sz_cm % 100);
                fast_text(&c, 405, SUB_Y + 10, sz_buf, 0xFCE0A6U);
            } else if (s_sub_panel == SUB_MORE) {
                char count[24];
                snprintf(count,sizeof(count),"+ 球 %u/%u",t.balls,RT_MAX_SPHERES);
                draw_mini_pill_btn(&c,30,10,SUB_Y-46,110,36,"拖球",t.tool == RT_TOOL_BALL,0x77D9B6U);
                draw_mini_pill_btn(&c,31,126,SUB_Y-46,110,36,count,false,0x77D9B6U);
                draw_mini_pill_btn(&c,32,242,SUB_Y-46,110,36,"- 球",false,0x77D9B6U);
                draw_mini_pill_btn(&c,33,358,SUB_Y-46,110,36,"屏保",false,0xA3BFFFU);
                char p0[20], p1[20];
                if (t.match_resolution) snprintf(p0, sizeof(p0), "1:1");
                else snprintf(p0, sizeof(p0), "\xE9\xA2\x84\xE8\xA7\x88 %d", t.preview_w); /* 预览 W */
                snprintf(p1, sizeof(p1), "\xE7\xB2\xBE\xE7\x94\xBB %d", t.fine_w);    /* 精画 W */
                draw_mini_pill_btn(&c, 20, 10,  SUB_Y, 88, SUB_H, p0,
                                   t.preview_w > RT_PORTRAIT_PREV_W_FAST, 0x4FD1FFU);
                draw_mini_pill_btn(&c, 21, 103, SUB_Y, 88, SUB_H, p1,
                                   t.fine_w >= RT_PORTRAIT_FINE_W_DEF, 0x4CD97BU);
                draw_mini_pill_btn(&c, 22, 196, SUB_Y, 88, SUB_H,
                                   t.use_aie ? "AIE 4x" : "FPU 1x", t.use_aie, 0xB388FFU);
                draw_mini_pill_btn(&c, 23, 289, SUB_Y, 88, SUB_H, "数据",
                                   rt_worker_perf_panel_visible(), 0x7FD6FFU);
                draw_mini_pill_btn(&c, 24, 382, SUB_Y, 88, SUB_H,
                                   t.studio ? "Studio" : "Classic", t.studio, 0xF5A623U);
            }

            /* Compact bottom main dock (10px symmetric left/right margin: 10..470) */
            draw_mini_pill_btn(&c, 0, 10 + 0 * (DOCK_W + DOCK_GAP), DOCK_Y, DOCK_W, DOCK_H,
                               "镜头", t.tool == RT_TOOL_CAMERA, 0x4FD1FFU);
            draw_mini_pill_btn(&c, 1, 10 + 1 * (DOCK_W + DOCK_GAP), DOCK_Y, DOCK_W, DOCK_H,
                               "灯光", t.tool == RT_TOOL_LIGHT, 0xF5A623U);
            draw_mini_pill_btn(&c, 2, 10 + 2 * (DOCK_W + DOCK_GAP), DOCK_Y, DOCK_W, DOCK_H,
                               t.paused ? "继续" : "暂停", t.paused, 0xE67E22U);
            draw_mini_pill_btn(&c, 3, 10 + 3 * (DOCK_W + DOCK_GAP), DOCK_Y, DOCK_W, DOCK_H,
                               "重置", false, 0x62C4E8U);
            draw_mini_pill_btn(&c, 4, 10 + 4 * (DOCK_W + DOCK_GAP), DOCK_Y, DOCK_W, DOCK_H,
                               "更多", s_sub_panel == SUB_MORE, 0xB388FFU);
            draw_mini_pill_btn(&c, 5, 420, DOCK_Y, 50, DOCK_H,
                               "X", false, 0x8CA6BEU);

            /* Discreet translucent top-right Hub buttons (SET / RET) ONLY while HUD is open */
            hub_ui_t page = *s;
            page.settings = false;
            hub_button_t b[16];
            int n = hub_theme_buttons(&page, b);
            for (int i = 0; i < n; i++) {
                settings_button(&c, b[i], true);
            }
        }
    } else {
        /* Fullscreen landscape fallback (for Hub contract rotation tests) */
        blit_viewport(&c, frame, fw, fh, 0, 0, c.w, c.h, true);
        hub_ui_t page = *s;
        page.settings = false;
        hub_button_t b[16];
        int n = hub_theme_buttons(&page, b);
        for (int i = 0; i < n; i++) {
            settings_button(&c, b[i], true);
        }
    }

    rt_worker_unlock_frame();
    s_last_blit_us = (uint32_t)(theme_now_us() - t_blit0);

    /* Display Settings modal (brightness / volume) */
    unsigned modal = hub_ui_settings_amount(s, now);
    if (!modal) {
        return;
    }
    hub_rect_alpha(&c, 0, 0, c.w, c.h, 0x050A10U, modal * 170 / 256);
    hub_rect_t p;
    hub_theme_settings_rect(s, &p);
    c.opacity = amount * modal / 256;
    draw_glass_pill(&c, p.x, p.y, p.w, p.h, 0x121D2AU, 245U, 0x4FC3F7U, 245U);
    hub_text(&c, p.x + 24, p.y + 24, "DISPLAY SETTINGS", 1, 0xE6F5F2U);
    settings_slider(&c, true);
    settings_slider(&c, false);
    hub_ui_t mpage = *s;
    mpage.settings = true;
    hub_button_t mb[16];
    int mn = hub_theme_buttons(&mpage, mb);
    for (int i = 0; i < mn; i++) {
        if (mb[i].action == HUB_MUTE) {
            mb[i].label = s->muted ? "MUTE / ON" : "MUTE / OFF";
        }
        settings_button(&c, mb[i], false);
    }
}
