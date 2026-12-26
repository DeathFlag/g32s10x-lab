/* Neon Pinball Dungeon — 480x854 RGB565 renderer primitives (pure C11).
 * All drawing is clipped to [0,480) x [0,854); stride may be >= 480.
 * No malloc, no stdio, no math.h; uses npd_math.h / npd_pixels.h.
 */
#ifndef NPD_RENDER_H
#define NPD_RENDER_H

#include <stdint.h>
#include "npd_types.h"
#include "npd_table_art.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Master frame: pre-baked table + dynamic table + hostiles + boss + balls +
 * particles + FX + HUD, then the page overlay for npd_g_sim.state. */
void npd_render_frame(uint16_t *fb, uint32_t stride);
/* Playfield only (no page overlay); used by the title attract background. */
void npd_render_scene(uint16_t *fb, uint32_t stride);
/* Page overlay only (title / card / clear / pause / result). */
void npd_render_overlay(uint16_t *fb, uint32_t stride);

/* ---- primitives (rectangles are half-open [x0,x1) x [y0,y1)) ---- */
void npd_draw_fill(uint16_t *fb, uint32_t stride, int x0, int y0, int x1, int y1, uint16_t color);
void npd_draw_blend(uint16_t *fb, uint32_t stride, int x0, int y0, int x1, int y1, uint16_t color, int alpha);
void npd_draw_sprite(uint16_t *fb, uint32_t stride, const npd_ball_sprite_t *spr,
                     float cx, float cy, float scale, int alpha_mul, int additive);
/* Out-of-bounds write counter (clamped writes never increment it; kept for tests). */
uint32_t npd_render_oob_count(void);
void npd_render_oob_reset(void);

#ifdef __cplusplus
}
#endif
#endif
