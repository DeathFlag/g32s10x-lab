/**
 * @file plant_sim.h
 * @brief 可移植 C 的逐小时植物、土壤、产量与健康模型。
 *
 * 这一层不依赖 SDK、不依赖 LVGL、不调用任何浮点数学库之外的函数，
 * 因此在主机上可以用同一份代码跑固定轨迹，在板上用同一份代码推进经营时钟。
 *
 * 设计约束：
 *  - 所有状态更新都由「一小时」这一个入口驱动，跨多小时的指令在内部逐小时执行。
 *  - 水分归一化到 0..1000，面板显示的就是这个尺度。
 *  - 时间用「有效生长小时」累计，只有在光照、水分、温度都合适时才计入，
 *    因此好条件下罗勒 7-9 个游戏日进入可采叶阶段。
 */
#ifndef PLANT_SIM_H
#define PLANT_SIM_H

#include <stdint.h>
#include "soil_field.h"

#define PLANT_MOISTURE_MAX   1000
#define PLANT_MAX_STAGES     6
#define PLANT_MAX_UNITS      9999

/* ------------------------------------------------------------------------- */
/* 作物与基质                                                                */
/* ------------------------------------------------------------------------- */

typedef enum {
    PLANT_CROP_NONE = 0,
    PLANT_CROP_BASIL,       /* 甜罗勒：反复采叶 */
    PLANT_CROP_LETTUCE,     /* 生菜：整株收获，高温抽薹 */
    PLANT_CROP_TOMATO,      /* 矮生樱桃番茄：按批采果 */
    PLANT_CROP_COUNT
} plant_crop_t;

enum {
    PLANT_TOMATO_FLOWER_PHASE = 4,
    PLANT_TOMATO_GREEN_FRUIT_PHASE,
    PLANT_TOMATO_RIPE_PHASE
};

typedef enum {
    PLANT_SOIL_NORMAL = 0,  /* 普通土 */
    PLANT_SOIL_RETENTIVE,   /* 保水土：持水高、排水慢 */
    PLANT_SOIL_FAST,        /* 快排土：持水低、排水快 */
    PLANT_SOIL_COUNT
} plant_soil_t;

/** 收获方式：决定 harvest 命令的行为。 */
typedef enum {
    PLANT_HARVEST_NONE = 0,
    PLANT_HARVEST_LEAF,     /* 按批采叶，植株保留 */
    PLANT_HARVEST_HEAD,     /* 整株收头，盆位清空 */
    PLANT_HARVEST_FRUIT     /* 按批采果，植株保留 */
} plant_harvest_t;

typedef struct {
    const char *id;
    const char *name;
    const char *stage_names[PLANT_MAX_STAGES];
    /** 进入第 i 个阶段所需的累计有效小时；stage 0 恒为 0。 */
    float stage_hours[PLANT_MAX_STAGES];
    uint8_t stage_count;
    /** 番茄从开花转入青果所需的有效小时。原存档继续用同一阶段编号。 */
    float fruit_set_hours;
    uint8_t harvest;            /* plant_harvest_t */
    uint16_t comfort_low;       /* 舒适根区水分下界 */
    uint16_t comfort_high;      /* 舒适根区水分上界 */
    uint16_t dry_line;          /* 低于此值开始计缺水胁迫 */
    uint16_t wet_line;          /* 达到此值开始计过度湿润 */
    int16_t  temp_low;          /* 适温下界 */
    int16_t  temp_high;         /* 适温上界 */
    int16_t  heat_line;         /* 持续高于此温度触发抽薹/落果 */
    uint16_t light_lo;          /* 光照系数达到 0 的阈值（千分比） */
    uint16_t light_hi;          /* 光照系数达到 1 的阈值（千分比） */
    /** 每阶段植株耗水系数（千分比），未出苗为 0。 */
    uint16_t uptake_permille[PLANT_MAX_STAGES];
    /** 进入可收获阶段后每有效小时累积的单位（千分比）。 */
    uint16_t yield_permille;
    /** 一次收获最多取走多少单位。 */
    uint16_t yield_batch;
    uint16_t seed_price;
    uint16_t sell_price;        /* 标准质量下一批的卖价 */
} plant_crop_def_t;

typedef struct {
    const char *id;
    const char *name;
    uint16_t capacity;          /* 基质持水能力（水分上限） */
    uint16_t retention;         /* 高于此值的部分开始排水 */
    uint16_t drainage_permille; /* 每小时排掉超出部分的千分比 */
    uint16_t diffusion_permille;/* 邻格扩散强度（网格模型用） */
    uint16_t price;
} plant_soil_def_t;

const plant_crop_def_t *plant_crop_def(uint8_t crop);
const plant_soil_def_t *plant_soil_def(uint8_t soil);
uint8_t plant_crop_count(void);
uint8_t plant_soil_count(void);

/* ------------------------------------------------------------------------- */
/* 环境                                                                      */
/* ------------------------------------------------------------------------- */

typedef struct {
    uint32_t day;           /* 1 起算的游戏日 */
    uint8_t  hour;          /* 0..23 */
    int16_t  temp_c;        /* 当前气温 */
    uint8_t  shade;         /* 1 = 已遮阴 */
    uint8_t  lamp_on;       /* 1 = 补光开启 */
} plant_env_t;

/** 虚拟昼夜曲线，返回 0..1000 的日照强度。 */
uint16_t plant_daylight_permille(uint8_t hour);

/** 该盆当前接受到的光照系数（0..1000），已计入遮阴、补光与作物需求。 */
uint16_t plant_light_permille(const plant_env_t *env, uint8_t crop);

/** 气温曲线：由游戏日与小时决定，允许 ±jitter 由调用方叠加。 */
int16_t plant_ambient_temp(uint32_t day, uint8_t hour);

/* ------------------------------------------------------------------------- */
/* 单个花盆                                                                  */
/* ------------------------------------------------------------------------- */

typedef struct {
    uint8_t  crop;              /* plant_crop_t，NONE 表示空盆 */
    uint8_t  soil;              /* plant_soil_t */
    uint8_t  stage;             /* 存档阶段索引 */
    uint8_t  alive;
    uint8_t  bolted;            /* 生菜抽薹 */
    uint16_t moisture;          /* 0..1000 */
    uint16_t wet_hours;         /* 连续过湿小时 */
    uint16_t dry_hours;         /* 连续缺水小时 */
    uint16_t heat_hours;        /* 连续高温小时 */
    float    growth;            /* 累计有效生长小时 */
    float    health;            /* 0..1 */
    float    stress_total;      /* 累计胁迫（用于质量） */
    float    quality_sum;       /* 生长小时加权健康 */
    float    quality_weight;
    uint16_t harvest_units;     /* 当前可收获单位 */
    uint16_t harvest_total;     /* 历史累计收获单位 */
    uint16_t yield_frac;        /* 产量累积的小数余量（千分位），跨小时保留 */
    uint16_t late_water;        /* 收获前集中浇水的折扣标记 0..100 */
} plant_pot_t;

/** 一次逐小时推进后的分项结果，供 UI 与基准测试读取。 */
typedef struct {
    uint16_t moisture_before;
    uint16_t moisture_after;
    uint16_t evaporation;
    uint16_t uptake;
    uint16_t drainage;
    uint16_t light_permille;
    uint16_t growth_permille;   /* 本小时有效生长系数，含个体长势修正，0..1140 */
    uint8_t  stage_before;
    uint8_t  stage_after;
    uint8_t  stress_now;        /* 本小时胁迫强度 0..255 */
    uint8_t  alarm;             /* plant_alarm_t 位或 */
} plant_hour_t;

typedef enum {
    PLANT_ALARM_NONE       = 0,
    PLANT_ALARM_DRY        = 1u << 0,
    PLANT_ALARM_WET        = 1u << 1,
    PLANT_ALARM_LOW_LIGHT  = 1u << 2,
    PLANT_ALARM_HEAT       = 1u << 3,
    PLANT_ALARM_BOLTED     = 1u << 4,
    PLANT_ALARM_UNHARVEST  = 1u << 5
} plant_alarm_t;

void plant_pot_clear(plant_pot_t *pot, uint8_t soil);
void plant_pot_sow(plant_pot_t *pot, uint8_t crop, uint8_t soil);
/** 浇水：amount 为水分单位，超出基质容量部分被截断并返回实际注入量。 */
uint16_t plant_pot_water(plant_pot_t *pot, uint16_t amount);
/** 推进一小时。返回本小时的分项数据。 */
plant_hour_t plant_pot_hour(plant_pot_t *pot, const plant_env_t *env);
plant_hour_t plant_pot_hour_with_field(plant_pot_t *pot, const plant_env_t *env,
                                      plant_soil_field_t *field, unsigned drainage_bonus);
plant_hour_t plant_pot_hour_with_traits(plant_pot_t *pot, const plant_env_t *env,
                                       plant_soil_field_t *field, unsigned drainage_bonus,
                                       uint32_t traits_seed);
/** 当前阶段名，空盆返回 "--"。 */
const char *plant_pot_stage_name(const plant_pot_t *pot);
/** 当前可见阶段。番茄的青果和成熟分开，存档仍保存原生长刻度。 */
uint8_t plant_pot_visible_stage(const plant_pot_t *pot);
/** 是否已到可收获阶段。 */
int plant_pot_harvestable(const plant_pot_t *pot);
/** 是否已死亡（健康归零）。 */
int plant_pot_dead(const plant_pot_t *pot);
/** 质量 0..100：生长小时加权健康减去累计胁迫。 */
uint8_t plant_pot_quality(const plant_pot_t *pot);
/** 主要问题的一句话，无问题返回 NULL。 */
const char *plant_pot_problem(const plant_pot_t *pot, const plant_env_t *env);
/** 当前阶段与根区计算共用的株形高度，0..100。 */
uint8_t plant_pot_canopy(const plant_pot_t *pot);
/** 用于绘制植株的连续株形高度，0..100。 */
float plant_pot_render_canopy(const plant_pot_t *pot);
/** 从株形高度换算芽体出土和展叶进度，0..1。 */
float plant_render_emergence(uint8_t crop_id,float canopy);
float plant_render_fruit_progress(const plant_pot_t *pot);
float plant_render_bolt_progress(const plant_pot_t *pot);
/** 稳定的个体长势系数，种子为 0 时沿用原模型的 1000。 */
unsigned plant_trait_vigor_permille(uint32_t traits_seed);
/** 胁迫耐受和潜在产量，分别取种子的独立字节，1000 为基准。 */
unsigned plant_trait_resilience_permille(uint32_t traits_seed);
unsigned plant_trait_yield_permille(uint32_t traits_seed);
/** 下垂程度 0..100，缺水时上升。 */
uint8_t plant_pot_droop(const plant_pot_t *pot);

/** 收获：把可收获单位取走，returns 实际取走量。 */
uint16_t plant_pot_harvest(plant_pot_t *pot);

#endif /* PLANT_SIM_H */
