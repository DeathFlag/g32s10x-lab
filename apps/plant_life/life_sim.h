/**
 * @file life_sim.h
 * @brief 人工生命：Gray-Scott 反应扩散（常玩）与 Lenia（可选重型）。
 *
 * 固定步长、双缓冲。每步只在步边界提交，画面层永远读已提交的状态。
 * 参考实现（浮点）与优化后端（定点、分块）共用同一套接口，便于逐位对照。
 */
#ifndef PLANT_LIFE_H
#define PLANT_LIFE_H

#include <stdint.h>

#define LIFE_MAX_GRID     512
#define LIFE_MAX_CELLS    (LIFE_MAX_GRID * LIFE_MAX_GRID)

typedef enum {
    LIFE_MODE_GRAY_SCOTT = 0,
    LIFE_MODE_LENIA = 1
} life_mode_t;

typedef enum {
    LIFE_BACKEND_SCALAR = 0,   /* 浮点参考实现 */
    LIFE_BACKEND_FIXED = 1,    /* Gray–Scott 定点；Lenia FFT */
    LIFE_BACKEND_VECTOR,
    LIFE_BACKEND_COUNT
} life_backend_t;

typedef struct {
    const char *id;
    const char *name;
    float feed;
    float kill;
    float diffuse_a;
    float diffuse_b;
    float dt;
} life_preset_t;

typedef struct {
    const char *id;
    const char *name;
    float mu;
    float sigma;
    float dt;
    uint8_t kernel_radius;
} lenia_preset_t;

typedef struct {
    uint16_t grid;             /* 128 / 256 / 512 */
    uint8_t  mode;             /* life_mode_t */
    uint8_t  backend;          /* life_backend_t */
    uint8_t  preset;           /* 当前预设索引 */
    uint8_t  steps_per_frame;
    uint32_t seed;
    uint32_t step_count;
    float   *a;                /* 前缓冲 A */
    float   *b;                /* 前缓冲 B */
    float   *na;               /* 后缓冲 A */
    float   *nb;               /* 后缓冲 B */
    uint8_t *raster;           /* 颜色面 RGBA8888，与 grid 同边长 */
    uint32_t last_step_us;
    uint32_t last_render_us;
} life_sim_t;

/** 全局初始化：分配一次，之后只切 grid 不重分配。 */
int  life_init(void);
void life_shutdown(void);
/** 取全局实例。必须在 life_init 之后调用。 */
life_sim_t *life_handle(void);
/** 当前可用的最大网格。 */
uint16_t life_max_grid(void);

/** 准备一档网格；返回 0 成功。 */
int  life_resize(life_sim_t *sim, uint16_t grid);
/** 用固定种子初始化场。 */
void life_seed_field(life_sim_t *sim, uint32_t seed);
/** 套用预设参数。 */
void life_set_preset(life_sim_t *sim, uint8_t preset);
/** 推进 n 步，内部在每步结束时交换缓冲。 */
void life_step(life_sim_t *sim, uint8_t steps, uint32_t light_mod, uint32_t moisture_mod);
/* Returns 1 only after a complete state has been committed. */
int life_slice(life_sim_t *sim, unsigned work, uint32_t light_mod, uint32_t moisture_mod);
/** 把已提交状态转成 RGBA8888 颜色面（内建色表）。 */
void life_render(life_sim_t *sim, uint32_t light_mod);
/** 在网格坐标 (x, y) 处施加一次扰动（浇水或触摸）。 */
void life_perturb(life_sim_t *sim, uint16_t x, uint16_t y, uint8_t radius, float strength);
/** 擦除一块区域。 */
void life_erase(life_sim_t *sim, uint16_t x, uint16_t y, uint8_t radius);
/** 取某个格子的两个浓度，用于测试与调试。 */
void life_sample(const life_sim_t *sim, uint16_t x, uint16_t y, float *a, float *b);
/** 全场求和，用于长序列稳定性判定（不应该溢出或变成 NaN）。 */
void life_totals(const life_sim_t *sim, float *sum_a, float *sum_b);
/** 返回非有限值（NaN/Inf）的格子数。 */
uint32_t life_poisoned(const life_sim_t *sim);

enum {
    LIFE_GS_CORAL = 0,
    LIFE_GS_SPOTS,
    LIFE_GS_BLOBS,
    LIFE_GS_WORMS
};

uint8_t life_preset_count(uint8_t mode);
const life_preset_t *life_gray_scott_preset(uint8_t index);
const lenia_preset_t *life_lenia_preset(uint8_t index);

#endif /* PLANT_LIFE_H */
