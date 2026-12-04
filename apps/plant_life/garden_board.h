/**
 * @file garden_board.h
 * @brief 板级接口：屏幕、触摸、SD 卡与串口计时。
 *
 * 这一层是 plant_life 唯一和 SDK 打交道的入口，上层 UI 与模拟都只依赖
 * 这里的结构体，便于主机测试替身。
 */
#ifndef PLANT_GARDEN_BOARD_H
#define PLANT_GARDEN_BOARD_H

#include <stdint.h>

/** 面板分辨率。 */
#define GARDEN_WIDTH   480
#define GARDEN_HEIGHT  854

/** SD 卡上经营数据的根目录。 */
#ifndef GARDEN_SD_ROOT
#define GARDEN_SD_ROOT "/mscblk1p0/plant_life"
#endif

/**
 * @brief 初始化面板、LVGL 与触摸。
 *
 * @return 0 成功；负值为错误码。
 */
int garden_board_init(void);

/** @brief LVGL 心跳推进：把自上次调用以来的毫秒数交给 lv_tick_inc。 */
void garden_board_tick(void);

/** @brief 驱动一次 lv_timer_handler，返回其处理的毫秒数（近似）。 */
uint32_t garden_board_loop(void);

/** @brief 单调微秒时钟，用于计时。 */
uint32_t garden_board_us(void);

/**
 * @brief 读取一个来自芯片 DTRNG 的 32 位随机字。
 *
 * 仅从展示线程播种时调用。成功返回 0，失败时不修改输出。
 */
int garden_board_entropy(uint32_t *word);

/** @brief 读取硬件随机字成功与失败次数。 */
void garden_board_entropy_counts(unsigned *success, unsigned *failure);

/** @brief 毫秒睡眠。 */
void garden_board_sleep_ms(uint32_t ms);

/** @brief SD 卡是否挂载可用。 */
int garden_board_sd_ready(void);

/**
 * @brief 触摸事件累计计数。
 *
 * 用于在没有人工操作的情况下判断触摸链路是否活着：
 * 手指按在屏上时这个数字会涨，`plant_life touch` 会打印它。
 */
uint32_t garden_board_touch_events(void);

/** @brief 最后一次触摸的屏幕坐标。 */
void garden_board_touch_last(int16_t *x, int16_t *y);

/**
 * @brief 取当前帧缓冲里的一个像素（ARGB8888）。
 *
 * 用于把真实屏幕内容导成字符画，让「界面到底长什么样」在没有摄像头时
 * 也能被验证。返回 0 成功；未初始化或越界返回负值。
 */
int garden_board_read_pixel(uint16_t x, uint16_t y, uint32_t *argb);
int garden_board_capture(uint16_t *pixels);

/** @brief 选择要读的帧缓冲序号（面板是双缓冲）。 */
void garden_board_select_frame(uint32_t frame);
/** @brief 面板帧缓冲的帧数。 */
uint32_t garden_board_frame_count(void);

/** @brief 取整帧影子缓冲的可写指针（GARDEN_WIDTH 宽，ARGB8888）。 */
uint8_t *garden_board_framebuffer(void);

/** @brief 把当前面板内容拷进影子缓冲。返回 0 成功。 */
int garden_board_snapshot_frame(void);

/** @brief 把影子缓冲整帧提交到面板。返回 0 成功。 */
int garden_board_present(void);

/** @brief 确保 GARDEN_SD_ROOT 存在；返回 0 成功。 */
int garden_board_sd_prepare(void);
int garden_board_busy(void);
void garden_board_refresh(void);
unsigned garden_board_presented(void);
unsigned garden_board_front_frame(void);
unsigned garden_board_present_errors(void);
unsigned garden_board_scan_count(void);
unsigned garden_board_pan_us(void);
unsigned garden_board_refresh_us(void);
void garden_board_note_input(void);
unsigned garden_board_touch_us(void);
void garden_board_touch_metrics(uint32_t *samples, uint32_t *p95, uint32_t *frame_p95);
/* Feeds the same LVGL input path for deterministic board validation. */
int garden_board_inject_touch(uint16_t x, uint16_t y, int pressed);
int garden_board_present_status(void);

#endif /* PLANT_GARDEN_BOARD_H */
