/**
 * @file sandbox_board.h
 * @brief 板级接口：TFT050 面板 + fb0 + libs/graphics 的 swapchain + 触摸。
 *
 * 这是太空沙盒唯一和 SDK 打交道的入口。上层渲染、UI 与物理都不包含 SDK
 * 头文件，因此它们能在 PC 上原样编译和测试。
 *
 * 显示走 libs/graphics 的 swapchain（与 app/graphics_lab 同一套）：
 *   fb_dpu_register_buffers -> fb_open -> fb_enable -> swapchain_init
 *   -> acquire / present（带脏区追踪）
 * 不引入 LVGL：本 App 的 UI 是几个矩形和几行字，自绘更省更快。
 */
#ifndef SPACE_SANDBOX_BOARD_H
#define SPACE_SANDBOX_BOARD_H

#include <stdbool.h>
#include <stdint.h>

/** 面板分辨率，与 TFT050_V30A05T 一致。 */
#define SANDBOX_WIDTH  480
#define SANDBOX_HEIGHT 854

/**
 * @brief 注册 DPU、打开 fb0、开背光、初始化 swapchain 与触摸。
 *
 * 返回 0 成功，负值为错误码。重复调用是幂等的。
 */
int sandbox_board_open(void);

/** @brief 挂起显示并保留 fb 句柄。失败后可再次关闭或重新打开。 */
void sandbox_board_close(void);

/**
 * @brief 借出下一帧的 RGB565 平面（swapchain 提供，带脏区追踪）。
 *
 * 返回的平面在 sandbox_board_present 之前可写。未打开或没有空槽时返回
 * NULL，调用方应跳过这一帧而不是画到别处。
 */
uint16_t *sandbox_board_back(uint32_t *width, uint32_t *height, uint32_t *stride);

/** @brief 提交刚画好的那一帧。返回 0 成功。 */
int sandbox_board_present(uint32_t draw_us);

/** @brief swapchain 的统计，用于状态行。 */
void sandbox_board_stats(unsigned *submitted, unsigned *presented,
                         unsigned *errors);

/**
 * @brief Write the frame currently on screen out the console UART as hex.
 *
 * This build has no filesystem and no debugger channel, so the console is the
 * only way a picture leaves the board. Full RGB565 at 480x854 is 820 KB, which
 * is minutes at 115200 baud, so the frame is decimated by `step` first.
 *
 * Output is a header line "SANDBOX|frame|WxHxSTEP", then H lines of three hex
 * nibbles per pixel (4 bits a channel), then "SANDBOX|frame|end".
 * tools/grab_frame.py reassembles it into a PNG.
 *
 * Returns 0 on success.
 */
int sandbox_board_dump_frame(unsigned step);

/**
 * @brief Register the touch device. Separate from open so a touch failure does
 *        not take the display down with it.
 */
int sandbox_board_touch_start(void);

/**
 * @brief Read one touch sample.
 *
 * Returns false when there is no new sample. *pressed reports whether the
 * finger is down; the x and y outputs are screen coordinates.
 */
bool sandbox_board_touch_read(int *x, int *y, bool *pressed);

/** @brief Monotonic microsecond clock. */
uint32_t sandbox_board_us(void);

/** @brief Millisecond sleep. */
void sandbox_board_sleep_ms(uint32_t ms);

#endif /* SPACE_SANDBOX_BOARD_H */
