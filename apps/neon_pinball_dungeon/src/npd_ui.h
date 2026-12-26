/* Neon Pinball Dungeon — cyber UI pages & text drawing (pure C11, RGB565). */
#ifndef NPD_UI_H
#define NPD_UI_H

#include <stdint.h>
#include "npd_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Draw the page overlay for the current state (title / card / clear / pause /
 * result). No-op in plain PLAY state. Called at the end of npd_render_frame. */
void npd_ui_draw_page(uint16_t *fb, uint32_t stride, const npd_sim_t *s, const npd_ui_t *ui);

/* 1-bit bitmap text. `tier` is 0..4 (0=14px,1=18px,2=22px,3=30px,4=44px).
 * `alpha` is 0..32 (32 = opaque). Returns the printed width in pixels. */
int npd_text_draw(uint16_t *fb, uint32_t stride, int tier, int x, int y, const char *utf8, uint16_t color, int alpha);
int npd_text_draw_shadow(uint16_t *fb, uint32_t stride, int tier, int x, int y, const char *utf8,
                         uint16_t color, int alpha, uint16_t shadow_color);
int npd_text_draw_centered(uint16_t *fb, uint32_t stride, int tier, int cx, int y, const char *utf8,
                           uint16_t color, int alpha);
int npd_text_draw_centered_shadow(uint16_t *fb, uint32_t stride, int tier, int cx, int y, const char *utf8,
                                  uint16_t color, int alpha, uint16_t shadow_color);
int npd_text_draw_right(uint16_t *fb, uint32_t stride, int tier, int xright, int y, const char *utf8,
                        uint16_t color, int alpha);
uint16_t npd_ui_text_width(int tier, const char *utf8);
/* Format an unsigned integer with standard right-aligned thousands commas
 * ("4966" -> "4,966", "74394" -> "74,394", "0" -> "0"). `out` must hold >= 16 bytes. */
int npd_fmt_u32_commas(uint32_t v, char *out);

/* Click / hover hit testing. Returns 0 for none, else:
 *   1  title primary   "开始挑战"
 *   2  title secondary "自动演示"
 *   3  HUD pause button
 *   4  pause resume    5 pause restart    7 pause back to title
 *   6  result restart  7 result title     8 result endless (only when won)
 *   16..18  card 0..2 (in CARD state) */
int npd_ui_hit_test(const npd_sim_t *s, int x, int y);
int npd_ui_button_rect(int id, float *x0, float *y0, float *x1, float *y1);
void npd_ui_card_rect(int index, float *x0, float *y0, float *x1, float *y1);

/* Shared palette used by the UI pages. */
uint16_t npd_mod_color(int mod);

#ifdef __cplusplus
}
#endif
#endif
