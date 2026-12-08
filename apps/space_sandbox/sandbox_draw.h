/**
 * @file sandbox_draw.h
 * @brief 自绘 UI 层：RGB565 矩、圆角、线、点阵文字。
 *
 * 为什么不引入 LVGL：这个 App 的 UI 只有几个矩形、几行字和几个按钮。
 * LVGL 会带来 1127 个编译目标和整帧 invalidate，而 libs/graphics 的
 * swapchain 已经给了脏区追踪和 DPU 直写。这里只补上 LVGL 唯一提供的
 * 那块能力——文字——用点阵表实现，约 200 行。
 *
 * 字体沿用仓库里 mountain 的做法：5x7 大写点阵，switch 硬编码，自带描边，
 * 不依赖任何生成的头文件。中文另有一张小表，只含 UI 实际用到的字。
 */
#ifndef SANDBOX_DRAW_H
#define SANDBOX_DRAW_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 一块可写的 RGB565 平面。stride 以 16 位像素计。 */
typedef struct {
    uint16_t *pixels;
    unsigned width, height, stride;
} sb_canvas_t;

/* RGB565 打包，分量范围 r/b 0..31、g 0..63。 */
static inline uint16_t sb_rgb(unsigned r, unsigned g, unsigned b)
{
    if (r > 31u) r = 31u;
    if (g > 63u) g = 63u;
    if (b > 31u) b = 31u;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

void sb_fill(sb_canvas_t *c, uint16_t colour);
void sb_rect(sb_canvas_t *c, int x, int y, int w, int h, uint16_t colour);
void sb_rect_alpha(sb_canvas_t *c, int x, int y, int w, int h, uint16_t colour,
                   unsigned alpha256);
void sb_round_rect(sb_canvas_t *c, int x, int y, int w, int h, int radius,
                   uint16_t colour);
void sb_round_outline_alpha(sb_canvas_t *c, int x, int y, int w, int h, int radius,
                            uint16_t fill, unsigned opacity, uint16_t outline,
                            unsigned edge_opacity);
void sb_hline(sb_canvas_t *c, int x, int y, int w, uint16_t colour);
void sb_vline(sb_canvas_t *c, int x, int y, int h, uint16_t colour);
void sb_frame(sb_canvas_t *c, int x, int y, int w, int h, uint16_t colour);

/**
 * @brief Draw uppercase bitmap text.
 *
 * Lowercase is folded to uppercase (the font has only capitals), which is why
 * every caller passes uppercase strings. scale multiplies the 5x7 cell.
 * Returns the advance width so callers can centre or chain runs.
 */
int sb_text(sb_canvas_t *c, int x, int y, const char *text, int scale,
            uint16_t colour);

/** @brief Width the same call to sb_text would advance. */
int sb_text_width(const char *text, int scale);

/**
 * @brief Draw text with a one-pixel dark outline.
 *
 * Panel text on a starfield needs the outline to stay legible: a light glyph on
 * light background vanishes without it.
 */
int sb_text_outlined(sb_canvas_t *c, int x, int y, const char *text, int scale,
                     uint16_t colour, uint16_t outline);

/** @brief Draw text right-aligned so it ends at x_end. */
int sb_text_right(sb_canvas_t *c, int x_end, int y, const char *text, int scale,
                  uint16_t colour, uint16_t outline);

/**
 * @brief Draw a number as text, e.g. sb_text_u32(c, x, y, 1234, 2, col).
 * Returns the advance width.
 */
int sb_text_u32(sb_canvas_t *c, int x, int y, uint32_t value, int scale,
                uint16_t colour);

/**
 * @brief Draw a fixed-point number with one decimal, e.g. 123 -> "12.3".
 *
 * Integer-only formatting: the firmware has no printf float support in this
 * path, and a fixed decimal place is all the readouts need.
 */
int sb_text_fixed1(sb_canvas_t *c, int x, int y, uint32_t value_x10, int scale,
                   uint16_t colour);

/**
 * @brief Draw a small dot-matrix glyph for the handful of Chinese characters
 *        the UI needs, looked up by UTF-8 code point.
 *
 * Returns the advance width (0 when the character is not in the table, so a
 * missing glyph leaves a gap rather than garbage).
 */
int sb_text_cn(sb_canvas_t *c, int x, int y, const char *utf8, int scale,
               uint16_t colour);

#ifdef __cplusplus
}
#endif

#endif /* SANDBOX_DRAW_H */
