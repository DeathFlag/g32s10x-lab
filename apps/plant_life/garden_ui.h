/**
 * @file garden_ui.h
 * @brief LVGL 界面：三视图、顶部栏、工具栏、性能叠加。
 *
 * 界面只读快照：控制器在每次状态更新后递增 serial，界面按 serial 变化刷新，
 * 不直接改世界状态。所有写操作都通过 garden_action_* 回到控制器。
 */
#ifndef PLANT_GARDEN_UI_H
#define PLANT_GARDEN_UI_H

#include <stdint.h>

#include "life_sim.h"
#include "habitat.h"
#include "world.h"

typedef enum {
    GARDEN_VIEW_PLANT = 0,   /* 培养视图 */
    GARDEN_VIEW_ROOT,        /* 根区水分 */
    GARDEN_VIEW_LIFE,        /* 生态纹样 */
    GARDEN_VIEW_COUNT
} garden_view_t;

/** 控制器对外暴露的只读状态快照。 */
typedef struct {
    uint32_t serial;
    uint32_t day;
    uint8_t  hour;
    uint8_t  paused;
    uint8_t  speed;
    uint8_t  drainage_mask;
    uint8_t  can_rescue;
    uint16_t next_pot_price;
    uint32_t coins;
    uint8_t  pot_slots;
    uint8_t  active_pot;
    uint8_t  view;
    uint8_t  lamp_on;
    uint8_t  shade;
    uint8_t  order_count;
    world_order_t orders[WORLD_MAX_ORDERS];
    world_item_t inventory[WORLD_MAX_INVENTORY];
    uint16_t seeds[PLANT_CROP_COUNT];
    plant_env_t environment;
    plant_pot_t pot;          /* 当前盆位 */
    uint32_t traits_seed;
    uint16_t pot_moisture[WORLD_MAX_POTS];
    uint8_t  pot_crop[WORLD_MAX_POTS];
    /* 性能 */
    uint32_t frame_us;
    uint32_t frame_us_p95;
    uint32_t sim_step_us;
    uint32_t render_us;
    uint32_t touch_us;
    uint32_t heap_free;
    uint32_t heap_min;
    uint32_t life_steps;
    uint32_t life_step_us;
    uint8_t  show_perf;
    uint8_t validation;
    uint8_t  life_paused;
    uint16_t life_grid;
    uint8_t life_mode, life_steps_per_frame, life_preset;
    uint32_t touch_p95, touch_samples, drawn_us, panel_us, panel_frame_p95, io_errors;
    char notice[96];
    uint32_t presented;
    uint32_t storage_us;
    uint32_t tnpu_pack, tnpu_submit, tnpu_wait, tnpu_jobs;
    char storage_status[96];
} garden_ui_state_t;

/** 界面动作：回传给控制器执行。 */
typedef enum {
    GARDEN_ACT_NONE = 0,
    GARDEN_ACT_SOW,
    GARDEN_ACT_WATER,
    GARDEN_ACT_HARVEST,
    GARDEN_ACT_SELL,
    GARDEN_ACT_ORDER,
    GARDEN_ACT_TOGGLE_PAUSE,
    GARDEN_ACT_STEP_HOUR,
    GARDEN_ACT_STEP_SIX,
    GARDEN_ACT_TOGGLE_LAMP,
    GARDEN_ACT_TOGGLE_SHADE,
    GARDEN_ACT_TOGGLE_SPEED,
    GARDEN_ACT_SELECT_POT,
    GARDEN_ACT_SET_VIEW,
    GARDEN_ACT_BUY_POT,
    GARDEN_ACT_BUY_SOIL,
    GARDEN_ACT_TOGGLE_PERF,
    GARDEN_ACT_SAVE,
    GARDEN_ACT_RESET,
    GARDEN_ACT_LIFE_PERTURB,
    GARDEN_ACT_LIFE_ERASE,
    GARDEN_ACT_LIFE_STEP,
    GARDEN_ACT_LIFE_PRESET,
    GARDEN_ACT_LIFE_GRID,
    GARDEN_ACT_CROP_NEXT,
    GARDEN_ACT_LIGHT_NEXT,
    GARDEN_ACT_LIFE_PAUSE,
    GARDEN_ACT_CLEAR_POT,
    GARDEN_ACT_BUY_SEED,
    GARDEN_ACT_IMPROVE_DRAINAGE,
    GARDEN_ACT_RESCUE,
    GARDEN_ACT_LOAD,
    GARDEN_ACT_EXPORT,
    GARDEN_ACT_SAVE_SEED,
    GARDEN_ACT_LOAD_SEED,
    GARDEN_ACT_LIFE_MODE,
    GARDEN_ACT_LIFE_SPEED,
    GARDEN_ACT_SHOWCASE,
    GARDEN_ACT_SHOWCASE_EXIT,
    GARDEN_ACT_SHOWCASE_TURN,
    GARDEN_ACT_SHOWCASE_SPEED,
    GARDEN_ACT_SHOWCASE_PATTERN
} garden_action_kind_t;

typedef struct {
    garden_action_kind_t kind;
    uint8_t arg0;
    uint8_t arg1;
} garden_action_t;

/** 创建界面。state 由调用方持有并持续更新。 */
void garden_ui_create(garden_ui_state_t *state);
/** 绑定触摸输入句柄（garden_board 打开的那个）。 */
struct im_input_handle;
void garden_ui_attach_touch(struct im_input_handle *touch);
/** 按 serial 变化刷新界面。 */
void garden_ui_refresh(garden_ui_state_t *state);
/** 取界面上待处理的动作；无动作返回 0。 */
int garden_ui_take_action(garden_action_t *out);
/** 把最新一帧纹样贴到生态视图上（由控制器在渲染后调用）。 */
int garden_ui_needs_scene(void);
void garden_ui_growth_tick(uint32_t now);
uint32_t garden_ui_bake_us(void);
int garden_ui_draw_scene(const life_sim_t *sim, const habitat_soil_t *soil);
/** 生态视图里的触摸坐标换算成网格坐标；返回 0 表示不在生态视图内。 */
int garden_ui_life_pick(const life_sim_t *sim, int16_t screen_x, int16_t screen_y,
                        uint16_t *gx, uint16_t *gy);

void garden_ui_showcase_open(void);
void garden_ui_showcase_close(void);
void garden_ui_showcase_controls(uint32_t now,int rotate,unsigned speed,int pattern);
int garden_ui_showcase_draw(const habitat_view_t *view,const life_sim_t *life,int pattern_changed);

#endif /* PLANT_GARDEN_UI_H */
