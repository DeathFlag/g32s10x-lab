/**
 * @file world.h
 * @brief 多盆经营世界：金币、库存、订单、虚拟时钟、事件队列。
 *
 * 与 plant_sim 一样是可移植 C，可在主机上跑固定回归轨迹。
 * 所有经济变更都在一次事务里完成：状态更新完才通知 UI 读快照。
 */
#ifndef PLANT_WORLD_H
#define PLANT_WORLD_H

#include <stdint.h>

#include "plant_sim.h"

#define WORLD_MAX_POTS        4
#define WORLD_MAX_INVENTORY   PLANT_CROP_COUNT
#define WORLD_MAX_ORDERS      3
#define WORLD_VERSION         2u
#define WORLD_LEGACY_BYTES    308u
#define WORLD_DRAINAGE_PRICE  4u

typedef struct {
    uint8_t  crop;
    uint8_t  quality;       /* 0..100 */
    uint16_t units;
    uint16_t batch_price;   /* 该批入库时的基准价（已含质量补贴） */
} world_item_t;

typedef struct {
    uint8_t  active;
    uint8_t  crop;
    uint8_t  min_quality;
    uint16_t units;
    uint16_t reward;
    uint32_t deadline_day;  /* 到这一天结束仍未交付即失效 */
} world_order_t;

typedef struct {
    uint32_t version;
    uint32_t seed;
    uint32_t rng_state;
    uint32_t day;           /* 1 起算 */
    uint8_t  hour;          /* 0..23 */
    uint8_t  paused;
    uint8_t  auto_advance;
    uint8_t  speed;         /* 自动推进倍率 1..8 */
    uint8_t  shade;
    uint8_t  lamp_on;
    uint32_t coins;
    uint8_t  pot_slots;     /* 已购买的盆位数 1..4 */
    uint8_t  active_pot;    /* 当前近景盆位 */
    uint16_t lamp_cost_per_hour;
    plant_pot_t pots[WORLD_MAX_POTS];
    world_item_t inventory[WORLD_MAX_INVENTORY];
    uint8_t  inventory_count;
    world_order_t orders[WORLD_MAX_ORDERS];
    uint8_t  order_count;
    uint8_t  seeds[PLANT_CROP_COUNT];
    uint8_t  unlocked_soils;
    uint16_t total_harvested;
    uint16_t total_sold;
    uint32_t traits_seed[WORLD_MAX_POTS];  /* 每盆的个体种子，沿用 v1/v2 预留的四个字 */
    uint32_t serial;        /* 状态序号，存档用 */
    /* 生态纹样视图的状态指针由 life_sim 单独持有，世界只记录参数 */
    uint16_t life_mod_light;   /* 光照对纹样的调制 0..1000 */
    uint16_t life_mod_moisture;/* 水分对纹样的调制 0..1000 */
    plant_soil_field_t soil_field[WORLD_MAX_POTS];
    uint8_t shade_mask;
    uint8_t lamp_mask;
    uint8_t drainage_mask;
} world_t;

/** 事件类型：写进事件队列，UI 按帧取。 */
typedef enum {
    WORLD_EV_NONE = 0,
    WORLD_EV_SOW,
    WORLD_EV_WATER,
    WORLD_EV_HARVEST,
    WORLD_EV_SELL,
    WORLD_EV_ORDER_DONE,
    WORLD_EV_ORDER_FAIL,
    WORLD_EV_STAGE_UP,
    WORLD_EV_DEAD,
    WORLD_EV_PURCHASE,
    WORLD_EV_ALARM
} world_event_kind_t;

typedef struct {
    world_event_kind_t kind;
    uint8_t  pot;
    uint8_t  crop;
    uint16_t amount;
    uint8_t  quality;
    char     text[40];
} world_event_t;

#define WORLD_EVENT_QUEUE 16

typedef struct {
    world_t world;
    world_event_t events[WORLD_EVENT_QUEUE];
    uint8_t ev_head;
    uint8_t ev_count;
} world_ctx_t;

/** 新游戏：8 金币、一包罗勒种子、1 个盆位。 */
void world_new_game(world_ctx_t *ctx, uint32_t seed);
/** 载入存档后重建派生字段（订单、库存计数）。 */
void world_rebuild(world_ctx_t *ctx);

/** 当前环境快照。 */
void world_env(const world_t *w, plant_env_t *out);
void world_env_for(const world_t *w, uint8_t pot, plant_env_t *out);
int world_select_pot(world_ctx_t *ctx, uint8_t pot);
int world_validate(const world_t *w);
void world_upgrade_v1(world_t *w);

/** 推进一小时，处理事件。返回本小时的盆位结果数。 */
int world_advance_hour(world_ctx_t *ctx);
/** 推进 n 小时，内部逐小时执行同一组规则。 */
int world_advance_hours(world_ctx_t *ctx, uint32_t hours);

/** 在指定盆位播种；成功返回 0。 */
int world_sow(world_ctx_t *ctx, uint8_t pot, uint8_t crop);
int world_sow_seeded(world_ctx_t *ctx, uint8_t pot, uint8_t crop, uint32_t traits_seed);
/** 浇水；返回实际注入的水分单位。 */
uint16_t world_water(world_ctx_t *ctx, uint8_t pot, uint16_t amount);
uint16_t world_water_at(world_ctx_t *ctx, uint8_t pot, unsigned column, uint16_t amount);
int world_clear_pot(world_ctx_t *ctx, uint8_t pot);
/** 收获；返回入库单位，失败返回 0。 */
uint16_t world_harvest(world_ctx_t *ctx, uint8_t pot);
/** 卖光库存；返回获得金币。 */
uint32_t world_sell_all(world_ctx_t *ctx);
/** 交订单；成功返回奖励金币。 */
uint32_t world_deliver_order(world_ctx_t *ctx, uint8_t order_index);
/** 购买盆位；返回 0 成功。 */
int world_buy_pot(world_ctx_t *ctx);
uint16_t world_pot_price(const world_t *w);
int world_buy_seed(world_ctx_t *ctx, uint8_t crop);
int world_improve_drainage(world_ctx_t *ctx, uint8_t pot);
int world_can_rescue(const world_t *w);
int world_rescue(world_ctx_t *ctx);
/** 更换基质；返回 0 成功。 */
int world_buy_soil(world_ctx_t *ctx, uint8_t pot, uint8_t soil);
/** 切换补光；返回 0 成功（金币不足返回 -1）。 */
int world_toggle_lamp(world_ctx_t *ctx);
/** 切换遮阴。 */
void world_toggle_shade(world_ctx_t *ctx);
/** 新游戏重置与赠种恢复。 */
void world_reset(world_ctx_t *ctx);
int  world_grant_seed(world_ctx_t *ctx, uint8_t crop);
/** 取一条事件；队列空返回 0。 */
int world_poll_event(world_ctx_t *ctx, world_event_t *out);
/** 价格表：标准质量下一批的卖价（含质量补贴）。 */
uint16_t world_unit_price(uint8_t crop, uint8_t quality);
/** 随机数：固定种子可重放。 */
uint32_t world_rand(world_t *w);
uint8_t  world_ordinal_slot(uint32_t slot);

#endif /* PLANT_WORLD_H */
