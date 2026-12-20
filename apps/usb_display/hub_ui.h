#ifndef HUB_UI_H
#define HUB_UI_H
#include <stdbool.h>
#include <stdint.h>

#define HUB_BACK_W 120
#define HUB_BACK_H 214
#define HUB_SETTINGS_PIXELS (480U*854U)
#define HUB_SPECTRUM_BANDS 32U

/* Optional complete native RGB565 modal backdrop, owned by the RX renderer. Controls are never
 * stored here. A NULL pixels member selects a cheap translucent fallback. */
typedef struct {
    uint16_t *pixels;
    uint32_t capacity;
    int x,y,w,h;
    uint8_t rotation,brightness;
    bool valid,defer_refresh;
    uint32_t at_ms,builds,reuses,build_us,max_us;
    uint64_t (*clock_us)(void);
} hub_settings_cache_t;

/* Pure UI/state code, also compiled on the host for tests and previews. */
enum {
    HUB_NONE, HUB_OPEN, HUB_RETURN, HUB_DIM_DOWN, HUB_DIM_UP,
    HUB_VOL_DOWN, HUB_VOL_UP, HUB_PLAY, HUB_PREV, HUB_NEXT, HUB_MUTE,
    HUB_FILES, HUB_NOTES, HUB_CALC, HUB_CUSTOM,
    HUB_SETTINGS, HUB_SETTINGS_CLOSE, HUB_SLIDER_VOLUME, HUB_SLIDER_DIM,
    HUB_MUSIC, HUB_MUSIC_HOME, HUB_MUSIC_RETURN, HUB_THEME_SWITCH, HUB_ORB_TOGGLE,
    HUB_DESK, HUB_BACK, HUB_POINTER, HUB_PAD, HUB_SHOW_DESKTOP, HUB_WIN_FILES,
    HUB_HOUR, HUB_MINUTE, HUB_SET_TIME, HUB_TURN,
    HUB_LRC_EARLIER, HUB_LRC_LATER, HUB_ART_DIM, HUB_ART_BRIGHT,
    HUB_SETTINGS_OUTSIDE /* Hit target only. Dispatch CLOSE on a matching release. */
};
typedef struct { int x, y, w, h; uint8_t action; const char *label; } hub_button_t;
typedef struct { int x,y,w,h; } hub_rect_t;
typedef struct {
    int x,y,peak,direction;
    uint32_t started_ms;
    uint8_t side,rotation;
} hub_edge_touch_t;
typedef struct {
    uint16_t panel_w, panel_h;
    uint8_t rotation, brightness;
    uint8_t volume;
    bool volume_valid, muted, settings, orb_hidden;
    bool desktop, pad, bridge_volume, bridge_live;
    uint8_t pointer_mode, edit_hour, edit_minute;
    int16_t gain_db;
    bool gain_mute;
    uint16_t ball_nx, ball_ny;
    int down_x, down_y, ball_down_x, ball_down_y;
    bool dragging;
    uint32_t ball_revision, volume_revision, volume_edit_ms;
    uint16_t transition_from, transition_to, settings_from, settings_to;
    uint32_t transition_ms, settings_ms;
    bool home, user_home, video_valid, stream_alive, host_alive, music;
    bool touching, consumed;
    uint8_t pressed, flash;
    uint32_t flash_ms, last_video_ms, last_host_ms;
    uint32_t clock_seconds;
    uint64_t clock_at_ms;
    bool clock_valid;
    uint32_t uptime_last_ms, uptime_wraps;
    uint8_t host_result;
    uint8_t spectrum[HUB_SPECTRUM_BANDS];
    bool spectrum_local, spectrum_active, local_track;
    uint32_t cpu_x10, heap_free, submit_x10, payload_bytes_s;
    bool cpu_valid, heap_valid, rates_valid;
} hub_ui_t;
void hub_ui_init(hub_ui_t *s, uint16_t w, uint16_t h);
/* Normal RAM only, non-overlapping RGB565 arrays (identity is allowed).
 * Handles either halfword alignment without unaligned word accesses. */
void hub_ui_copy_pixels(uint16_t *dst,const uint16_t *src,uint32_t pixels);
/* Reuse a cached backdrop at another brightness without running its blur.
 * Three tiny component tables; supports identity and in-place mapping. */
void hub_ui_copy_brightness(uint16_t *dst,const uint16_t *src,uint32_t pixels,
                            unsigned brightness,unsigned cached_brightness);
void hub_ui_size(const hub_ui_t *s, int *w, int *h);
void hub_ui_to_panel(const hub_ui_t *s, int x, int y, int *px, int *py);
void hub_ui_from_panel(const hub_ui_t *s, int px, int py, int *x, int *y);
int hub_ui_buttons(const hub_ui_t *s, hub_button_t out[16]);
uint8_t hub_ui_hit(const hub_ui_t *s, int x, int y);
/* Gesture ownership is fixed at DOWN; an UP can never click through a page. */
bool hub_ui_touch(hub_ui_t *s, bool down, int px, int py, uint8_t *action);
/* An undecided edge contact has side != 0 and is buffered by the HID caller. */
void hub_ui_edge_begin(hub_edge_touch_t *,const hub_ui_t *,int px,int py,uint32_t now);
uint8_t hub_ui_edge_move(hub_edge_touch_t *,const hub_ui_t *,int px,int py,uint32_t now);
void hub_ui_action(hub_ui_t *s, uint8_t action, uint32_t now);
void hub_ui_set_home(hub_ui_t *s, bool home, uint32_t now, bool animate);
void hub_ui_advance(hub_ui_t *s, uint32_t now);
/* Millisecond clock extended by hub_ui_advance, including across rollover. */
uint64_t hub_ui_uptime_ms(const hub_ui_t *s, uint32_t now);
uint64_t hub_clock_elapsed(const hub_ui_t *s,uint32_t now);
void hub_clock_set(hub_ui_t *s,uint32_t seconds,uint32_t now);
unsigned hub_ui_amount(const hub_ui_t *s,uint32_t now);
unsigned hub_ui_settings_amount(const hub_ui_t *s,uint32_t now);
void hub_ui_settings_rect(const hub_ui_t *s,hub_rect_t *r);
void hub_ui_slider_rect(const hub_ui_t *s,bool volume,hub_rect_t *r);
void hub_ui_render(const hub_ui_t *s, uint16_t *pixels, uint32_t now);
/* pixels already contains the video background, in native panel orientation. */
void hub_ui_render_over(const hub_ui_t *s,uint16_t *pixels,uint32_t now);
/* RX owner only; shares scratch with settings rendering. Input is the clean
 * 120x214 native-orientation video thumbnail, output is 480x854 RGB565.
 * Build at most 5 Hz, then reuse the finished material between UI frames. */
bool hub_ui_prepare_glass(const hub_ui_t *s,const uint16_t *small,uint16_t *material);
/* NULL material uses the inexpensive non-blurred fallback. With material,
 * fully open pages need no initialized pixels; transitions need raw video. */
void hub_ui_render_cached(const hub_ui_t *s,uint16_t *pixels,uint32_t now,const uint16_t *material);
void hub_ui_render_materials(const hub_ui_t *s,uint16_t *pixels,uint32_t now,
                             const uint16_t *material,hub_settings_cache_t *settings_cache);
/* Ball's logical centre, reused by every video pixel format. */
#define HUB_BALL_RADIUS 25
void hub_ui_ball(const hub_ui_t *s, int *x, int *y, int *r);
#endif
