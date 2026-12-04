/**
 * @file garden_render.h
 * @brief 像素级渲染：植株、根区、纹样上色，直接写 ARGB8888 缓冲。
 *
 * 不依赖 LVGL 的绘图 API，只用一块自己的缓冲 + lv_image 引用。
 * 这样 UI 层只负责布局与事件，渲染的时间和画质可以独立测量和优化。
 */
#ifndef PLANT_GARDEN_RENDER_H
#define PLANT_GARDEN_RENDER_H

#include <stdint.h>

#include "life_sim.h"
#include "plant_sim.h"

#define RENDER_W 420
#define RENDER_H 380

/**
 * @brief 生态视图的显示分辨率。
 *
 * 网格本身可以是 128/256/512，但真正需要搬到屏幕上的只有这个尺寸。
 * 原来直接把整张 420×380 图每帧失效，LVGL 在 FULL 模式下要重绘整块
 * 并整帧拷屏，实测占掉 53 ms。改用更小的贴图区后按比例缩小这块成本。
 */
#define RENDER_LIFE_W 210
#define RENDER_LIFE_H 190

/** 初始化渲染缓冲（一次性）。返回 0 成功。 */
int garden_render_init(void);
/** 取当前帧缓冲（ARGB8888，RENDER_W*RENDER_H*4 字节）。 */
uint8_t *garden_render_buffer(void);
/** 缓冲的 LVGL 描述符地址，供 lv_image_set_src 使用。 */
const void *garden_render_dsc(void);
/**
 * @brief 取一个「指针必然与上次不同」的描述符。
 *
 * LVGL9 按 src 指针缓存解码结果，且 set_src 遇到相同指针会直接返回。
 * 反复写同一块缓冲时必须用这个，否则画面停在第一帧。
 */
const void *garden_render_dsc_flip(void);

/** 画培养视图：整盆近景 + 状态表现。 */
void garden_render_plant(const plant_pot_t *pot, const plant_env_t *env,
                         uint16_t moisture, uint8_t stage_progress);
/** 画根区视图：水分场 + 根系范围 + 图例。 */
void garden_render_root(const plant_pot_t *pot, const plant_env_t *env);
/** 把 life_sim 的颜色面缩放贴进缓冲。 */
void garden_render_life(const life_sim_t *sim);
/** 生态视图的独立小缓冲（RENDER_LIFE_W × RENDER_LIFE_H），用于降低刷屏成本。 */
uint8_t *garden_render_life_buffer(void);
const void *garden_render_life_dsc(void);
/** @brief 同 garden_render_dsc_flip，用于生态小缓冲。 */
const void *garden_render_life_dsc_flip(void);
/** 屏幕坐标 -> 渲染缓冲坐标；返回 0 表示不在区域内。 */
int garden_render_hit(int16_t x, int16_t y, uint16_t *rx, uint16_t *ry);
/**
 * @brief 渲染缓冲的指纹（采样校验和 + 非背景像素占比）。
 *
 * 没有人眼截图时，用这个证明「界面上真的画了东西，而且随状态变化」：
 * 换浇水/换盆位后指纹必须变，空盆和成熟植株的覆盖占比必须差得明显。
 */
uint32_t garden_render_fingerprint(uint32_t *coverage_permille);
/** @brief 生态小缓冲的指纹（与培养视图的缓冲不是同一块）。 */
uint32_t garden_render_life_fingerprint(uint32_t *coverage_permille);

#endif /* PLANT_GARDEN_RENDER_H */
