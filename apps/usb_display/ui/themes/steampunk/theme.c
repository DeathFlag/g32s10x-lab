/* AETHER 5.1. Decoded plates live in the shared workspace. A retained
 * buffer stores only the state needed to reconstruct its damaged regions. */
#define HUB_THEME_PROVIDER steampunk_
#include "ui/hub_theme.h"
#include "backdrop.h"
#include "ui/core/hub_render.h"
#include "chronometer.h"
#include "mechanisms.h"
#include "materials.h"
#include "type.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#ifdef __riscv
#include "im_shell.h"
#include "im_time.h"
#endif

enum { GOLD = 0xf0daa8, AMBER = 0xdfc286, MUTED = 0xacb5bf, GREEN = 0x97cdb9, CYAN = 0x91c8d4 };
#if HUB_THEME_BUNDLE
#include "hub_theme_ball.h"
const hub_theme_info_t hub_theme = {"steampunk", HUB_STEAMPUNK_VERSION, 0x0a0d12, 360, false, false, true, true};
#else
const hub_theme_info_t hub_theme = {HUB_THEME_ID, HUB_THEME_VERSION, 0x0a0d12, 360, false, false, true, true};
#endif

static unsigned background_bytes;
static int cached_rotation = -1;
static unsigned background_generation, retained_frames;
#ifdef __riscv
static unsigned background_us, background_max_us;
#endif
static steam_motion_t motion;
static bool live_motion;
static struct {
    hub_ui_t ui;
    steam_motion_t motion;
    uint32_t time;
    bool valid;
    uint8_t key_pressed;
    bool key_muted, key_orb_hidden;
} regulator;

bool hub_theme_prepare_glass(const hub_ui_t *s, const uint16_t *small, uint16_t *out)
{
    (void)s; (void)small; (void)out;
    return false;
}

void hub_theme_start(void)
{
    motion = (steam_motion_t){0};
    cached_rotation = -1;
    steam_backdrop_reset();
    regulator.valid = live_motion = false;
    background_generation = background_bytes = retained_frames = 0;
#ifdef __riscv
    background_us = background_max_us = 0;
#endif
}

#if HUB_THEME_BUNDLE
void hub_theme_stop(void)
{
    cached_rotation = -1;
    steam_backdrop_reset();
    regulator.valid = live_motion = false;
}

const hub_theme_ops_t steampunk_ops = {
    .info = &hub_theme, .settings_rect = hub_theme_settings_rect, .slider_rect = hub_theme_slider_rect,
    .buttons = hub_theme_buttons, .render = hub_theme_render, .render_retained = hub_theme_render_retained,
    .frame_period = hub_theme_frame_period, .prepare_glass = hub_theme_prepare_glass, .ball_color = hub_theme_ball_color,
    .start = hub_theme_start, .stop = hub_theme_stop, .is_opaque = hub_theme_is_opaque,
    .can_skip_idle = hub_theme_can_skip_idle, .has_live_motion = hub_theme_has_live_motion,
    .print_status = hub_theme_print_status,
};
#endif

unsigned hub_theme_frame_period(const hub_ui_t *s, uint32_t now)
{
    live_motion = !s->music && hub_ui_amount(s, now) > 0 && hub_ui_settings_amount(s, now) < 256;
    return live_motion ? 15U : 0;
}

bool hub_theme_has_live_motion(void) { return live_motion; }
bool hub_theme_can_skip_idle(void) { return !live_motion; }
bool hub_theme_is_opaque(void) { return true; }

void hub_theme_print_status(void)
{
#ifdef __riscv
    im_shell_printf("AETHER photo=%s incremental=%u motion=%u background_builds=%u background_us=%u background_max_us=%u background_B=%u\r\n",
                    hub_theme.version, retained_frames, live_motion, background_generation, background_us, background_max_us, background_bytes);
#endif
}

static hub_rect_t button_rect(hub_button_t b)
{
    return (hub_rect_t){b.x, b.y, b.w, b.h};
}

static void key_feedback(hub_canvas_t *canvas, hub_button_t b)
{
    hub_canvas_t c = *canvas;
    if (!steam_clip(&c, button_rect(b))) return;
    const steam_map_t map = steam_map(&c);
    const bool play = b.action == HUB_PLAY;
    const bool link = b.action == HUB_THEME_SWITCH;
    /* Walk bottom up so the original engraving is moved exactly once.
     * The play bezel stays fixed. Only the circular insert travels. */
    for (int y = c.y1-1; y >= c.y0; --y) {
        int v = y-b.y, dy = v-b.h/2;
        for (int x = c.x0; x < c.x1; ++x) {
            int u = x-b.x, dx = u-b.w/2;
            int ex = hub_clampi(9 - (u < b.w/2 ? u : b.w-1-u), 0, 9);
            int ey = hub_clampi(9 - (v < b.h/2 ? v : b.h-1-v), 0, 9);
            int d2 = dx*dx+dy*dy;
            if (play ? d2 > 25*25 : ex*ex+ey*ey > 81) continue;
            if (link && (abs(dx)>90 || abs(dy)>13)) continue;
            uint16_t *p = steam_address(&c,&map,x,y);
            uint16_t src = y > c.y0 ? p[-map.dy] : *p;
            if (play) {
                src = hub_blend(src, hub_color(c.s,0x825a29), (unsigned)(74+dy*2));
                if (y > c.y0 && (p[-map.dy] >> 11) > 19 && d2 < 20*20) src = p[-map.dy];
                if (d2 > 23*23) src = hub_blend(src,hub_color(c.s,GOLD),180);
            } else if (!link) {
                src = hub_blend(src,0,v < 5 ? 200U-30U*v : 52U);
            }
            steam_put(&c,&map,x,y,src,256);
        }
    }
}

static void paint_background(hub_canvas_t *canvas)
{
    hub_canvas_t c = *canvas;
    const hub_ui_t *s = c.s;
    if (!steam_backdrop_decode_home(s->rotation, c.p)) {
        hub_rect(&c, 0, 0, c.w, c.h, 0x141b19);
    }
#if HUB_THEME_BUNDLE
    const hub_button_t b = steam_home_buttons(s)[9];
    int x = b.x + b.w/2, y = b.y + b.h/2;
    hub_line(&c,b.x+4,y,x-95,y,0x716550);
    hub_line(&c,x+95,y,b.x+b.w-5,y,0x716550);
    steam_caption(&c,x-79,y,"切换主题",0xc5c9ce);
    steam_caption(&c,x-9,y,"ANCHOR",0xdac69f);
    hub_line_aa(&c,x+66,y,x+80,y,280,GOLD);
    hub_line_aa(&c,x+75,y-5,x+80,y,280,GOLD);
    hub_line_aa(&c,x+75,y+5,x+80,y,280,GOLD);
#endif
    steam_mechanisms_face(&c);
    steam_gauges_face(&c);
}

static bool prepare_background(hub_canvas_t *c)
{
    if (cached_rotation == c->s->rotation) return false;
#ifdef __riscv
    uint64_t start = sys_time_get_us();
#endif
    paint_background(c);
    background_bytes = steam_backdrop_save(c->p);
    cached_rotation = background_bytes ? c->s->rotation : -1;
    background_generation++;
#ifdef __riscv
    background_us = (unsigned)(sys_time_get_us() - start);
    if (background_us > background_max_us) background_max_us = background_us;
#endif
    return true;
}

static hub_rect_t native_clip(const hub_canvas_t *c)
{
    int ax, ay, bx, by;
    hub_ui_to_panel(c->s, c->x0, c->y0, &ax, &ay);
    hub_ui_to_panel(c->s, c->x1 - 1, c->y1 - 1, &bx, &by);
    return (hub_rect_t){ax < bx ? ax : bx, ay < by ? ay : by, abs(bx - ax) + 1, abs(by - ay) + 1};
}

static void paint_reveal(hub_canvas_t *c)
{
    if (c->x0 >= c->x1 || c->y0 >= c->y1) return;
    if (cached_rotation == c->s->rotation) {
        steam_backdrop_copy(c, native_clip(c));
    } else {
        hub_ui_t full = *c->s;
        full.brightness = 100;
        hub_canvas_t tmp = {&full, c->p, c->w, c->h, 0, 0, c->w, c->h, 256};
        prepare_background(&tmp);
        steam_backdrop_copy(c, native_clip(c));
    }
}

static void lamp(hub_canvas_t *c, int x, int y, bool on, uint32_t color)
{
    hub_disk_aa(c, x, y, 5 * 256, 0x111318);
    hub_ring_aa(c, x, y, 5 * 256, 256, 0xb2a586);
    hub_disk_aa(c, x, y, 3 * 256, on ? color : 0x35423b);
    if (on) hub_pixel(c, x - 1, y - 1, 0xf3eccc);
}

static uint16_t button_feedback_mask(const hub_ui_t *s)
{
    uint16_t mask = 0;
    const hub_button_t *buttons = steam_home_buttons(s);
    for (unsigned i = 0; i < STEAM_BUTTONS; i++)
        if (s->pressed == buttons[i].action) mask |= (uint16_t)(1U << i);
    return mask;
}

static void draw_keys(hub_canvas_t *c, uint16_t feedback, bool indicator)
{
    const hub_button_t *buttons = steam_home_buttons(c->s);
    for (unsigned i = 0; i < STEAM_BUTTONS; i++)
        if (feedback & (1U << i)) key_feedback(c, buttons[i]);
    if (!indicator) return;
    hub_button_t ret = buttons[8];
    lamp(c, ret.x + ret.w - 13, ret.y + 13, c->s->video_valid, GREEN);
}

static hub_rect_t status_rect(const hub_canvas_t *c, const steam_layout_t *l)
{
    /* Stays strictly inside the baked recessed obsidian status deck (never clips bezel). */
    bool land = (c->s->rotation & 1) != 0;
    return (hub_rect_t){land ? 434 : 30, l->footer_y - 18, land ? 386 : 420, 36};
}

static uint32_t status_value(const hub_ui_t *s, uint32_t now)
{
    uint32_t key = (s->host_alive ? 1U : 0U) | (s->video_valid ? 2U : 0U) | (s->stream_alive ? 4U : 0U);
    if (s->clock_valid) key |= 1U << 30;
    if (s->flash >= HUB_VOL_DOWN && s->flash <= HUB_CUSTOM && (uint32_t)(now - s->flash_ms) < 900U) {
        if (s->flash == HUB_NOTES && !s->bridge_live && s->host_result == 1) return key | 24U;
        return key | (s->host_result == 1 ? 8U : 16U);
    }
    if (s->spectrum_active) {
        key |= 32U;
        for (unsigned i = 0; i < 8; i++) {
            unsigned band = i * (HUB_SPECTRUM_BANDS / 8);
            unsigned sum = s->spectrum[band] + s->spectrum[band + 1] + s->spectrum[band + 2] + s->spectrum[band + 3];
            key |= (sum / 172U) << (6U + i * 3U);
        }
    }
    return key;
}

static void status_rail(hub_canvas_t *c, uint32_t key)
{
    const steam_layout_t *l = steam_layout(c->s);
    int y = l->footer_y;
    lamp(c,l->gauge_x[0]-39,y,key&1U,GREEN);
    steam_caption(c,l->gauge_x[0]-23,y,key&1U ? "电脑已连" : "电脑离线",0xd0d4d8);
    int mid_x = l->gauge_x[1];
    if (key & 24U) {
        bool sent = (key & 24U) == 8U;
        steam_caption(c,mid_x-(sent ? 22 : 30),y,(key & 24U)==24U ? "系统映射" :
                      sent ? "已发送" : "操作失败",AMBER);
    } else if (key & 32U) {
        int left = mid_x - 38;
        for (unsigned i = 0; i < 8; i++) {
            int h = 3 + (int)((key >> (6U + i * 3U)) & 7U) * 2;
            hub_rect(c, left + (int)i * 10, y - h, 5, h * 2, i < 4 ? CYAN : AMBER);
        }
    } else {
        bool live = (key & 4U) != 0;
        lamp(c,mid_x-31,y,live,CYAN);
        steam_caption(c,mid_x-(live?14:8),y,live ? "投屏中" : "待机",live ? CYAN : MUTED);
    }
    bool synced = (key & (1U<<30)) != 0;
    int rx = l->gauge_x[2];
    lamp(c,rx-(synced?31:39),y,synced,GOLD);
    steam_caption(c,rx-(synced?14:23),y,synced ? "已校时" : "开机时长",0xd0d4d8);
}

static void home_movement(hub_canvas_t *c, uint32_t now, const steam_motion_t *state)
{
    steam_mechanisms_draw(c, state);
    steam_clock_hands(c, now);
    for (unsigned i = 0; i < STEAM_GAUGES; i++) steam_gauge_draw(c, i, steam_gauge_value(c->s, state, i));
    status_rail(c, status_value(c->s, now));
}

typedef struct {
    uint16_t band[STEAM_TILE_ROWS];
} steam_damage_t;

static void mark_tiles(steam_damage_t *damage, int band, int x0, int x1)
{
    x0 = hub_clampi(x0, 0, 479) / STEAM_TILE_W;
    x1 = hub_clampi(x1, 0, 479) / STEAM_TILE_W;
    damage->band[band] |= (uint16_t)((1U << (x1 + 1)) - (1U << x0));
}

static void mark_rect(steam_damage_t *damage, hub_canvas_t c, hub_rect_t rect)
{
    if (!steam_clip(&c, rect)) return;
    hub_rect_t native = native_clip(&c);
    int bottom = (native.y + native.h - 1) / STEAM_TILE_H;
    for (int band = native.y / STEAM_TILE_H; band <= bottom; band++)
        mark_tiles(damage, band, native.x, native.x + native.w - 1);
}

static void mark_hand(steam_damage_t *damage, const hub_ui_t *s, hub_point_q8_t a, hub_point_q8_t b)
{
    int x0, y0, x1, y1;
    hub_ui_to_panel(s, (a.x + 128) / 256, (a.y + 128) / 256, &x0, &y0);
    hub_ui_to_panel(s, (b.x + 128) / 256, (b.y + 128) / 256, &x1, &y1);
    if (y0 > y1) {
        int swap = y0; y0 = y1; y1 = swap;
        swap = x0; x0 = x1; x1 = swap;
    }
    enum { MARGIN = 12 };
    int rise = y1 - y0, run = x1 - x0;
    int top = hub_clampi(y0 - MARGIN, 0, 853) / STEAM_TILE_H;
    int bottom = hub_clampi(y1 + MARGIN, 0, 853) / STEAM_TILE_H;
    for (int band = top; band <= bottom; band++) {
        int left = x0, right = x1;
        if (rise) {
            left = x0 + hub_clampi(band * STEAM_TILE_H - MARGIN - y0, 0, rise) * run / rise;
            right = x0 + hub_clampi((band + 1) * STEAM_TILE_H - 1 + MARGIN - y0, 0, rise) * run / rise;
        }
        mark_tiles(damage, band, (left < right ? left : right) - MARGIN, (left > right ? left : right) + MARGIN);
    }
}

static void mark_dial(steam_damage_t *damage, hub_canvas_t c, const uint16_t turns[3])
{
    hub_point_q8_t paths[3][2];
    steam_clock_paths(c.s, turns, paths);
    for (unsigned i = 0; i < 3; i++) mark_hand(damage, c.s, paths[i][0], paths[i][1]);

}

static void scale_native(const hub_canvas_t *c, hub_rect_t r, unsigned brightness)
{
    if (brightness == 100) return;
    if (r.x == 0 && r.y == 0 && r.w == 480 && r.h == 854) {
        hub_ui_copy_brightness(c->p, c->p, HUB_SETTINGS_PIXELS, brightness, 100);
        return;
    }
    for (int y = r.y; y < r.y + r.h; y++) {
        uint16_t *p = c->p + y * 480 + r.x;
        hub_ui_copy_brightness(p, p, (unsigned)r.w, brightness, 100);
    }
}

static void damage_spans(const hub_canvas_t *c, const steam_damage_t *damage, unsigned brightness, bool restore)
{
    for (int y = 0; y < STEAM_TILE_ROWS; y++) {
        unsigned pending = damage->band[y];
        while (pending) {
            unsigned first = (unsigned)__builtin_ctz(pending), end = first;
            do { pending ^= 1U << end; end++; } while (pending & (1U << end));
            int top = y * STEAM_TILE_H, bottom = hub_clampi(top + STEAM_TILE_H, 0, 854);
            hub_rect_t r = {(int)first * STEAM_TILE_W, top, (int)(end - first) * STEAM_TILE_W, bottom - top};
            if (restore) steam_backdrop_copy(c, r);
            else scale_native(c, r, brightness);
        }
    }
}

static void field_damage(hub_canvas_t c, unsigned paint, unsigned brightness, bool restore)
{
    const steam_layout_t *l = steam_layout(c.s);
    const hub_rect_t patches[] = {
        l->mechanism, l->crank,
        steam_gauge_rect(c.s, 0), steam_gauge_rect(c.s, 1), steam_gauge_rect(c.s, 2),
        status_rect(&c, l)
    };
    for (unsigned i = 0; i < sizeof(patches) / sizeof(patches[0]); i++) {
        if (paint & (1U << i)) {
            hub_canvas_t clip = c;
            if (steam_clip(&clip, patches[i])) {
                hub_rect_t native = native_clip(&clip);
                if (restore) steam_backdrop_copy(&clip, native);
                else scale_native(&clip, native, brightness);
            }
        }
    }
}

static void key_damage(hub_canvas_t c, uint16_t changed, unsigned brightness, bool restore)
{
    const hub_button_t *buttons = steam_home_buttons(c.s);
    for (unsigned i = 0; i < STEAM_BUTTONS; i++) {
        if (changed & (1U << i)) {
            hub_canvas_t clip = c;
            if (steam_clip(&clip, button_rect(buttons[i]))) {
                hub_rect_t box = native_clip(&clip);
                if (restore) steam_backdrop_copy(&clip, box);
                else scale_native(&clip, box, brightness);
            }
        }
    }
}

bool hub_theme_render_retained(const hub_ui_t *s, uint16_t *pixels, uint32_t now,
                               const uint16_t *material, hub_retained_frame_t *frame)
{
    (void)material;
    if (s->music || !s->home || hub_ui_amount(s, now) != 256 || hub_ui_settings_amount(s, now) ||
        s->panel_w != 480 || s->panel_h != 854) return false;
    regulator.valid = false;
    hub_ui_t full = *s;
    full.brightness = 100;
    int w, h;
    hub_ui_size(s, &w, &h);
    hub_canvas_t c = {&full, pixels, w, h, 0, 0, w, h, 256};
    bool fresh = prepare_background(&c);
    bool reuse = !fresh && frame->valid && frame->rotation == s->rotation && frame->brightness == s->brightness &&
                 frame->background_generation == background_generation;
    const hub_rect_t screen = {0, 0, 480, 854};
    const steam_clock_time_t time = steam_clock_display_time(s, now);
    uint16_t turns[] = {(uint16_t)time.hour, (uint16_t)time.minute, (uint16_t)time.second};
    uint16_t feedback = button_feedback_mask(s), changed = feedback;
    steam_damage_t damage = {0};
    steam_motion_update(&motion, s, now);
    uint32_t values[4];
    unsigned paint = 0;
    for (unsigned i = 0; i < STEAM_GAUGES; i++) values[i] = steam_gauge_value(s, &motion, i);
    values[3] = status_value(s, now);
    for (unsigned i = 0; i < 4; i++)
        if (!reuse || values[i] != frame->instrument_values[i]) paint |= 1U << i;
    /* A changed indicator needs its own clean backdrop even if the key is held. */
    bool led_changed = !reuse || ((values[3] ^ frame->instrument_values[3]) & 2U);
    unsigned field_bits = (paint << 2) | 3U;
    if (reuse) {
        changed = feedback ^ frame->button_feedback;
        if (led_changed) changed |= 1U << 8;
        mark_dial(&damage, c, frame->motion_turn);
        if (s->brightness != 100) {
            /* A hand crossing either window must be dimmed exactly once. */
            const steam_layout_t *l = steam_layout(s);
            mark_dial(&damage, c, turns);
            mark_rect(&damage,c,l->mechanism);
            mark_rect(&damage,c,l->crank);
            field_bits &= ~3U;
        }
        damage_spans(&c, &damage, 100, true);
        field_damage(c, field_bits, 100, true);
        key_damage(c, changed, 100, true);
        retained_frames++;
    } else if (!fresh) {
        steam_backdrop_copy(&c, screen);
    }
    steam_mechanisms_draw(&c, &motion);
    steam_clock_hands(&c, now);
    for (unsigned i = 0; i < STEAM_GAUGES; i++)
        if (paint & (1U << i)) steam_gauge_draw(&c, i, values[i]);
    if (paint & 8U) status_rail(&c, values[3]);
    draw_keys(&c, changed & feedback, led_changed || (changed & (1U<<8)));
    if (s->brightness != 100) {
        if (reuse) {
            damage_spans(&c, &damage, s->brightness, false);
            field_damage(c, field_bits, s->brightness, false);
            key_damage(c, changed, s->brightness, false);
        } else {
            scale_native(&c, screen, s->brightness);
        }
    }
    *frame = (hub_retained_frame_t){
        .valid = background_bytes != 0, .rotation = s->rotation, .brightness = s->brightness,
        .background_generation = background_generation, .button_feedback = feedback,
        .motion_turn = {turns[0], turns[1], turns[2]},
        .instrument_values = {values[0], values[1], values[2], values[3]}
    };
    return true;
}

static void slider(hub_canvas_t *c, hub_rect_t r, const hub_ui_t *s, bool volume)
{
    int min = volume ? 0 : 20;
    int level = hub_clampi(volume ? s->volume : s->brightness,min,100);
    int cx = r.x + r.w/2, cy = r.y-28;
    uint32_t tint = volume ? CYAN : AMBER;
    if (volume && !s->volume_valid) {
        steam_reading(c,cx+9,cy,"--",MUTED);
        return;
    }
    int pos = r.y + ((100-level)*(r.h-1)+(100-min)/2)/(100-min);
    for (int dx=-6; dx<6; ++dx) {
        int light = 250 - abs(dx*2+1)*14;
        uint32_t color = steam_mix(volume ? 0x243f50 : 0x69451e,
                                   volume ? 0xb7e5ef : 0xffe2a8,(unsigned)light);
        hub_rect(c,cx+dx,pos,1,r.y+r.h-pos,color);
    }
    hub_round_rect(c,(hub_rect_t){cx-26,pos-8,52,17},4,0x090b0c,0x090b0c,1);
    static const uint32_t titanium[] = {
        0xe0d9c6,0xafaead,0x898a8a,0x6e7074,0x5d6066,0x4d5057,0x41444a,
        0x383b41,0x303339,0x2c2e34,0x27292f,0x22252b,0x1a1c20,0x15171a
    };
    for (int i=0;i<14;i++) {
        int w = i==0 || i==13 ? 22 : i==1 || i==12 ? 24 : 25;
        hub_rect(c,cx-w,pos-7+i,w*2,1,titanium[i]);
    }
    hub_rect(c,cx-13,pos-1,26,2,tint);
    char label[12];
    if (volume && !s->bridge_volume) {
        int half = 100-level;
        snprintf(label,sizeof(label),"%s%d%s",half?"-":"",half/2,half&1?".5":"");
        int end = steam_reading(c,cx-9,cy,label,tint);
        steam_caption(c,end+2,cy+2," dB",tint);
    } else {
        snprintf(label,sizeof(label),"%d%%",level);
        steam_reading(c,cx+(level==100?1:5),cy,label,tint);
    }
}

static void modal_face(hub_canvas_t *c, hub_rect_t p, const hub_ui_t *s)
{
    (void)s;
    if (!steam_backdrop_blit_modal(c, p)) {
        steam_plate(c, p, 27, STEAM_REGULATOR);
    }
}

static void option_key(hub_canvas_t *c, hub_button_t b, bool pressed)
{
    int x = b.x+b.w/2, y = b.y+b.h/2;
    if (b.action == HUB_SETTINGS_CLOSE) {
        hub_disk_aa(c,x,y,18*256,pressed ? 0x594531 : 0x14171d);
        hub_ring_aa(c,x,y,18*256,310,pressed ? GOLD : 0x717276);
        hub_line_aa(c,x-6,y-6,x+6,y+6,415,0xf6f5f0);
        hub_line_aa(c,x-6,y+6,x+6,y-6,415,0xf6f5f0);
        return;
    }
    hub_round_rect(c,button_rect(b),8,0x181b20,pressed ? 0x13161a : 0x444850,1);
    for (int j=1; j<b.h-1; j++) {
        int d = j < b.h/2 ? j : b.h-1-j;
        int m = d<2 ? 7 : d<3 ? 5 : d<4 ? 4 : d<5 ? 3 : d<7 ? 2 : 1;
        uint32_t ink = steam_mix(pressed ? 0x111419 : 0x32363c,pressed ? 0x2d2924 : 0x171a20,
                                 (unsigned)(j*256/b.h));
        hub_rect(c,b.x+m,b.y+j,b.w-2*m,1,ink);
    }
    if (!pressed) hub_line(c,b.x+9,b.y+2,b.x+b.w-10,b.y+2,0x51545a);
    y += pressed ? 2 : 0;
    bool theme = b.action==HUB_THEME_SWITCH;
    bool on = b.action==HUB_MUTE ? c->s->muted : !c->s->orb_hidden;
    steam_caption(c,b.x+13,y,theme ? "切换主题" : b.label,0xf1f0e9);
    steam_caption(c,b.x+b.w-(theme?77:58),y,theme ? "ANCHOR" : on ? "已开启" : "已关闭",
                  theme ? AMBER : on ? CYAN : MUTED);
}

static void modal_keys(hub_canvas_t *c, hub_rect_t p, const hub_ui_t *s, bool refresh)
{
    hub_button_t keys[16];
    hub_ui_t modal = *s;
    modal.settings = true;
    int count = hub_theme_buttons(&modal, keys);
    uint8_t pressed = HUB_NONE;
    for (int i = 0; i < count; i++) {
        hub_button_t k = keys[i];
        bool down = s->pressed == k.action;
        if (down) pressed = k.action;
        hub_canvas_t clip = *c;
        if (refresh) {
            bool changed = down != (regulator.key_pressed == k.action) ||
                (k.action == HUB_MUTE && s->muted != regulator.key_muted) ||
                (k.action == HUB_ORB_TOGGLE && s->orb_hidden != regulator.key_orb_hidden);
            if (!changed || !steam_clip(&clip, button_rect(k))) continue;
            modal_face(&clip, p, s);
        }
        option_key(&clip, k, down);
    }
    if (refresh) {
        regulator.key_pressed = pressed;
        regulator.key_muted = s->muted;
        regulator.key_orb_hidden = s->orb_hidden;
    }
}

static void modal_sliders(hub_canvas_t *c, const hub_ui_t *s, const uint16_t *base)
{
    for (unsigned i = 0; i < 2; i++) {
        bool volume = (i == 0);
        hub_rect_t r;
        hub_theme_slider_rect(s, volume, &r);
        hub_rect_t native = {0};
        if (base && s->brightness != 100) {
            hub_canvas_t clip = *c;
            /* Restore both the track and the independent readout above it. */
            if (steam_clip(&clip,(hub_rect_t){r.x,r.y-43,r.w+18,r.h+53})) {
                native = native_clip(&clip);
                for (int y = native.y; y < native.y + native.h; y++) {
                    unsigned start = (unsigned)(y * 480 + native.x);
                    hub_ui_copy_pixels(c->p + start, base + start, (uint32_t)native.w);
                }
            }
        }
        slider(c, r, s, volume);
        if (native.w) scale_native(c, native, s->brightness);
    }
}

void hub_theme_render(const hub_ui_t *s, uint16_t *pixels, uint32_t now, const uint16_t *material, hub_settings_cache_t *cache)
{
    (void)material;
    unsigned amount = hub_ui_amount(s, now);
    if (!amount || s->panel_w != 480 || s->panel_h != 854) return;
    unsigned modal = hub_ui_settings_amount(s, now);
    hub_ui_t full = *s;
    full.brightness = 100;
    hub_canvas_t c = {.s = amount == 256 ? &full : s, .p = pixels, .opacity = amount};
    hub_ui_size(s, &c.w, &c.h);
    int bx, by, br;
    hub_ui_ball(s, &bx, &by, &br);
    c.x0 = hub_clampi((bx - br) * (int)(256 - amount) / 256, 0, c.w);
    c.y0 = hub_clampi((by - br) * (int)(256 - amount) / 256, 0, c.h);
    c.x1 = hub_clampi(bx + br + (c.w - bx - br) * (int)amount / 256, 0, c.w);
    c.y1 = hub_clampi(by + br + (c.h - by - br) * (int)amount / 256, 0, c.h);

    bool frozen = regulator.valid && regulator.ui.rotation == s->rotation && regulator.ui.settings_ms == s->settings_ms;
    bool cacheable = amount == 256 && modal == 256 && cache && cache->pixels && cache->capacity >= HUB_SETTINGS_PIXELS;
    if (cacheable && frozen && cache->valid && cache->rotation == s->rotation) {
        hub_rect_t p;
        hub_theme_settings_rect(s, &p);
        hub_canvas_t base = c;
        base.p = cache->pixels;
        modal_keys(&base, p, s, true);
        hub_ui_copy_brightness(pixels, base.p, HUB_SETTINGS_PIXELS, s->brightness, 100);
        modal_sliders(&c, s, base.p);
        cache->reuses++;
        return;
    }

    if (amount == 256) {
        if (!prepare_background(&c)) steam_backdrop_copy(&c, (hub_rect_t){0, 0, 480, 854});
    } else {
        paint_reveal(&c);
    }
    if (modal == 256) {
        if (!frozen) {
            steam_motion_update(&motion, s, now);
            regulator.ui = full;
            regulator.ui.flash = HUB_NONE;
            regulator.motion = motion;
            regulator.time = now;
            regulator.valid = true;
        }
        hub_canvas_t fr = c;
        fr.s = &regulator.ui;
        home_movement(&fr, regulator.time, &regulator.motion);
        draw_keys(&fr,0,true);
    } else {
        regulator.valid = false;
        steam_motion_update(&motion, s, now);
        home_movement(&c, now, &motion);
        draw_keys(&c, button_feedback_mask(s), true);
    }
    if (modal) {
        hub_rect_alpha(&c, 0, 0, c.w, c.h, 0x080810, modal * 201 / 256);
        hub_canvas_t overlay = c;
        overlay.opacity = amount * modal / 256;
        hub_rect_t p;
        hub_theme_settings_rect(s, &p);
        int dx = (int)((256 - modal) * (unsigned)p.w / 512);
        int dy = (int)((256 - modal) * (unsigned)p.h / 512);
        if (steam_clip(&overlay, (hub_rect_t){p.x + dx, p.y + dy, p.w - 2 * dx, p.h - 2 * dy})) {
            uint64_t start = cacheable && cache->clock_us ? cache->clock_us() : 0;
            modal_face(&overlay, p, s);
            modal_keys(&overlay, p, s, false);
            if (cacheable) {
                hub_ui_copy_pixels(cache->pixels, pixels, HUB_SETTINGS_PIXELS);
                cache->valid = true;
                cache->rotation = s->rotation;
                cache->brightness = 100;
                cache->at_ms = now;
                cache->builds++;
                regulator.key_pressed = s->pressed;
                regulator.key_muted = s->muted;
                regulator.key_orb_hidden = s->orb_hidden;
                cache->build_us = cache->clock_us ? (uint32_t)(cache->clock_us() - start) : 0;
                if (cache->build_us > cache->max_us) cache->max_us = cache->build_us;
            }
            modal_sliders(&overlay, s, NULL);
        }
    }
    if (amount == 256) scale_native(&c, (hub_rect_t){0, 0, 480, 854}, s->brightness);
}
