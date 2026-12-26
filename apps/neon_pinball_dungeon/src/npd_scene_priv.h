#ifndef NPD_SCENE_PRIV_H
#define NPD_SCENE_PRIV_H

#include <stdint.h>
#include "npd_types.h"
#include "npd_pixels.h"
#include "npd_math.h"
#include "npd_table_art.h"
#include "npd_render.h"

static inline uint16_t C565(int r, int g, int b) { return npd_rgb565(r, g, b); }
#define COL_DARK   C565(10,8,14)
#define COL_IRON   C565(48,44,54)
#define COL_STEEL  C565(119,123,134)
#define COL_BONE   C565(255,240,202)
#define COL_RUST   C565(122,57,33)
#define COL_BRASS  C565(192,120,61)
#define COL_AMBER  C565(255,183,59)
#define COL_EMBER  C565(248,82,17)
#define COL_BLOOD  C565(188,27,25)
#define COL_FROST  C565(140,202,255)

static inline uint16_t enamel(int stage)
{
    return stage == 1 ? COL_FROST : stage == 2 ? C565(251,58,36) : COL_AMBER;
}

/* All game coordinates are physical pixels. Snap only at rasterization. */
static inline int snap(float x) { return 2 * npd_iround(x * .5f); }
static inline void dot(uint16_t *fb, uint32_t stride, int x, int y, uint16_t c)
{
    x &= ~1;
    y &= ~1;
    if ((unsigned)x >= NPD_W || (unsigned)y >= NPD_H) return;
    uint16_t *p = fb + y * stride + x;
    p[0] = p[1] = p[stride] = p[stride+1] = c;
}
void pixel_line(uint16_t *fb, uint32_t stride, int x, int y, int u, int v, int w, uint16_t c);
void pixel_disc(uint16_t *fb, uint32_t stride, int x, int y, int radius, uint16_t c);
void pixel_part(uint16_t *fb, uint32_t stride, int id, int x, int y, int flash);
void pixel_arc(uint16_t *fb, uint32_t stride, int x, int y, int u, int v, unsigned seed, uint16_t c);
void pixel_plate(uint16_t *fb, uint32_t stride, int l, int t, int r, int b, int selected);
void pixel_bolt(uint16_t *fb, uint32_t stride, int x, int y);
void pixel_dmd(uint16_t *fb, uint32_t stride, int x, int y, const char *text, int pitch);
void pixel_guardian(uint16_t *fb, uint32_t stride, int stage, int x, int y, const npd_sim_t *s);
void pixel_button(uint16_t *fb, uint32_t stride, int id, const char *title, int primary);
void pixel_heading(uint16_t *fb, uint32_t stride, int y, const char *title, const char *subtitle);
void npd_ui_draw_title(uint16_t *fb, uint32_t stride, const npd_sim_t *s, const npd_ui_t *ui);
void npd_ui_draw_clear(uint16_t *fb, uint32_t stride, const npd_sim_t *s, const npd_ui_t *ui);
void npd_ui_draw_pause(uint16_t *fb, uint32_t stride, const npd_sim_t *s, const npd_ui_t *ui);
int npd_ui_text_wrap(uint16_t *fb, uint32_t stride, int tier, int x, int y, int maxw, int line_h,
                     const char *text, uint16_t color, int alpha, int max_lines);

void npd_scene_background(uint16_t *fb, uint32_t stride, const npd_sim_t *s);
void npd_scene_lights(uint16_t *fb, uint32_t stride, const npd_sim_t *s);
void npd_scene_slingshots(uint16_t *fb, uint32_t stride, const npd_sim_t *s);
void npd_scene_bumpers(uint16_t *fb, uint32_t stride, const npd_sim_t *s);
void npd_scene_targets(uint16_t *fb, uint32_t stride, const npd_sim_t *s);
void npd_scene_pads(uint16_t *fb, uint32_t stride, const npd_sim_t *s);
void npd_scene_gate_plunger(uint16_t *fb, uint32_t stride, const npd_sim_t *s);
void npd_scene_vortex(uint16_t *fb, uint32_t stride, const npd_sim_t *s);
void npd_scene_emps(uint16_t *fb, uint32_t stride, const npd_sim_t *s);
void npd_scene_shield(uint16_t *fb, uint32_t stride, const npd_sim_t *s);
void npd_scene_flippers(uint16_t *fb, uint32_t stride, const npd_sim_t *s, const npd_ui_t *ui);
void npd_scene_boss(uint16_t *fb, uint32_t stride, const npd_sim_t *s);
void npd_scene_enemies(uint16_t *fb, uint32_t stride, const npd_sim_t *s);
void npd_scene_balls(uint16_t *fb, uint32_t stride, const npd_sim_t *s);
void npd_scene_fx(uint16_t *fb, uint32_t stride, const npd_sim_t *s);
void npd_scene_hud(uint16_t *fb, uint32_t stride, const npd_sim_t *s, const npd_ui_t *ui);
void npd_scene_touch_dots(uint16_t *fb, uint32_t stride, const npd_ui_t *ui);
void npd_cannon(uint16_t *fb, uint32_t stride, const npd_sim_t *s);
#endif
