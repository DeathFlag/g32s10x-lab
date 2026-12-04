/**
 * @file main.c
 * @brief G32S107 触屏植物生命箱应用入口。
 *
 * 串口 shell 命令：
 *   plant_life status     打印世界摘要、身份行与性能计数
 *   plant_life save       立刻存档
 *   plant_life load       重新读档
 *   plant_life perf       打印性能分项
 *   plant_life bench      跑固定负载基准（30 日经营回放 + 三档 Gray-Scott）
 *   plant_life identity   打印身份行（供烧录验证脚本比对）
 *
 * 身份行固定格式，便于 hub 侧脚本 grep：
 *   PLANTLIFE identity=<版本> day=<n> hour=<h> coins=<c> hash=<build hash>
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "im_config.h"
#include "im_error.h"
#include "im_log.h"
#include "im_shell.h"
#include "im_time.h"
#include "os/os.h"

#include "garden_board.h"
#if defined(GARDEN_IMAGE_ACCEL)
#include "garden_image_accel.h"
#endif
#include "garden_render.h"
#include "garden_store.h"
#include "garden_io.h"
#include "garden_bench.h"
#include "garden_tnpu.h"
#include "garden_ui.h"
#include "garden_showcase.h"
#include "life_sim.h"
#include "life_lenia.h"
#include "plant_sim.h"
#include "world.h"

/* 身份由构建注入：CMake 里把 PLANT_LIFE_VERSION 和 PLANT_LIFE_HASH 传进来。 */
#ifndef PLANT_LIFE_VERSION
#define PLANT_LIFE_VERSION "0.0.0"
#endif
#ifndef PLANT_LIFE_HASH
#define PLANT_LIFE_HASH "unknown"
#endif

#define GARDEN_TASK_STACK   32768U
#define GARDEN_AUTO_US      1100000U       /* 自动推进的实际间隔（与帧率解耦） */
#define GARDEN_FRAME_LOG_MS 5000U
#define GARDEN_UI_POLL_US 80000U
/* Begin the swap before the panel's next scanout boundary. */
#define GARDEN_PANEL_HZ CONFIG_LCD_TFT050_V30A05T_REFRESH_HZ
#define GARDEN_PANEL_PERIOD_US (1000000U/GARDEN_PANEL_HZ-7000U)
#define GARDEN_PREPARE_AFTER_US 10000U

static world_ctx_t s_ctx;
enum { SHOWCASE_GRID=128, SHOWCASE_PATTERN_US=125000U };
static garden_showcase_t s_showcase={.rotate=1};
static life_sim_t s_showcase_life;
static float *s_showcase_planes;
static uint32_t s_showcase_frame_at,s_showcase_pattern_at;
static int s_showcase_active,s_showcase_pattern_dirty,s_showcase_prepared;
static garden_ui_state_t s_ui;
static life_sim_t *s_life;
static volatile int s_running;
static uint32_t s_auto_accum_us;
static uint32_t s_last_life_us;
static unsigned s_bench_state;
static uint32_t s_shown_life_steps;
static uint32_t s_export_frame;
static unsigned s_export_pending, s_shell_io;
static unsigned s_manual_life_steps, s_lenia_pending;
static uint32_t s_lenia_cpu_us;
static garden_tnpu_stats_t s_tnpu;
enum {
    VERIFY_BEGIN=1, VERIFY_END, VERIFY_CARE, VERIFY_TOUCH, VERIFY_VIEW, VERIFY_GRID,
    VERIFY_SAVE, VERIFY_LOAD, VERIFY_EXPORT, VERIFY_MODE, VERIFY_PRESET, VERIFY_SHOWCASE_HOURS
};
static unsigned s_verify_request, s_verify_active;
static char s_verify_dir[72];
static struct {
    world_t world;
    garden_seed_t seed;
    uint32_t life_steps;
    uint8_t backend,view,paused;
    float *field;
} s_verify_backup;

static uint8_t s_life_paused, s_soil_dirty;

/* 性能统计：环形窗口算 P95 */
#define PERF_WINDOW 64
static uint32_t s_frame_hist[PERF_WINDOW];
static uint8_t s_frame_pos;
static uint32_t s_frame_count;
static uint32_t s_touch_us;
static uint32_t s_render_us;
static uint32_t s_sim_us;
static uint32_t s_life_us;
static uint32_t s_heap_min;
/* 真实帧计数：由主循环累加，shell 只读，不要在自己的循环里数。 */
static volatile uint32_t s_loop_us_last;
static uint32_t s_last_blit_us;
static uint32_t s_blit_count;
static uint32_t s_life_step_us;
static uint32_t s_life_render_us;
static uint32_t s_blit_period_us = GARDEN_PANEL_PERIOD_US;

static uint32_t garden_heap_free(void)
{
    /* 用 FreeRTOS 的空闲堆余量作为「最低可用堆」的近似值。
     * 没有 xPortGetMinimumEverFreeHeapSize 时退化成 0，不引入额外依赖。 */
#if defined(CONFIG_OS_BACKEND_FREERTOS)
    extern size_t xPortGetFreeHeapSize(void);
    extern size_t xPortGetMinimumEverFreeHeapSize(void);
    uint32_t now=(uint32_t)xPortGetFreeHeapSize();
    uint32_t lifetime=(uint32_t)xPortGetMinimumEverFreeHeapSize();
    if(now && (!s_heap_min || now<s_heap_min))s_heap_min=now;
    if(lifetime && lifetime<s_heap_min)s_heap_min=lifetime;
    return now;
#else
    return 0U;
#endif
}

static void perf_record_frame(uint32_t us)
{
    s_frame_hist[s_frame_pos] = us;
    s_frame_pos = (uint8_t)((s_frame_pos + 1U) % PERF_WINDOW);
    if (s_frame_count < PERF_WINDOW) {
        s_frame_count++;
    }
}

static uint32_t perf_p95(void)
{
    uint32_t copy[PERF_WINDOW];
    uint32_t n = s_frame_count;
    if (n == 0U) {
        return 0;
    }
    memcpy(copy, s_frame_hist, sizeof(uint32_t) * n);
    /* 小数组直接插入排序，64 项足够。 */
    for (uint32_t i = 1; i < n; i++) {
        uint32_t key = copy[i];
        uint32_t j = i;
        while (j > 0U && copy[j - 1U] > key) {
            copy[j] = copy[j - 1U];
            j--;
        }
        copy[j] = key;
    }
    return copy[(n * 95U) / 100U];
}

/* ------------------------------------------------------------------------- */
/* 快照                                                                      */
/* ------------------------------------------------------------------------- */

static void snapshot(void)
{
    const world_t *w = &s_ctx.world;
    s_ui.serial = w->serial;
    s_ui.day = w->day;
    s_ui.hour = w->hour;
    s_ui.paused = w->paused;
    s_ui.speed=w->speed;
    s_ui.drainage_mask=w->drainage_mask;
    s_ui.can_rescue=(uint8_t)world_can_rescue(w);
    s_ui.next_pot_price=world_pot_price(w);
    s_ui.coins = w->coins;
    s_ui.pot_slots = w->pot_slots;
    s_ui.active_pot = w->active_pot;
    s_ui.lamp_on = w->lamp_on;
    s_ui.shade = w->shade;
    s_ui.order_count = w->order_count;
    memcpy(s_ui.orders, w->orders, sizeof(w->orders));
    memcpy(s_ui.inventory, w->inventory, sizeof(w->inventory));
    for (uint8_t i = 0; i < PLANT_CROP_COUNT; i++) {
        s_ui.seeds[i] = w->seeds[i];
    }
    s_ui.pot = w->pots[w->active_pot];
    s_ui.traits_seed=w->traits_seed[w->active_pot];
    world_env(w,&s_ui.environment);
    for (uint8_t i = 0; i < WORLD_MAX_POTS; i++) {
        s_ui.pot_moisture[i] = w->pots[i].moisture;
        s_ui.pot_crop[i] = w->pots[i].crop;
    }
    s_ui.life_grid=s_life?s_life->grid:0;
    s_ui.life_mode=s_life?s_life->mode:0;
    s_ui.life_preset=s_life?s_life->preset:0;
    s_ui.life_steps_per_frame=s_life?s_life->steps_per_frame:1;
    s_ui.panel_us=garden_board_pan_us();
    s_ui.tnpu_pack=s_tnpu.pack_us+s_tnpu.cache_us;
    s_ui.tnpu_submit=s_tnpu.submit_us;
    s_ui.tnpu_wait=s_tnpu.wait_us;
    s_ui.tnpu_jobs=s_tnpu.jobs;
    s_ui.drawn_us=garden_board_refresh_us();
    s_ui.presented=garden_board_presented();
    s_ui.frame_us = s_frame_hist[(s_frame_pos + PERF_WINDOW - 1U) % PERF_WINDOW];
    s_ui.sim_step_us = s_sim_us;
    s_ui.render_us = s_render_us;
    s_ui.touch_us = s_touch_us;
    static uint32_t last_metrics;
    uint32_t now=garden_board_us();
    if(!last_metrics || now-last_metrics>=500000U){
        uint32_t frames;
        garden_board_touch_metrics(&s_ui.touch_samples,&s_ui.touch_p95,&frames);
        s_ui.panel_frame_p95=frames;
        s_ui.frame_us_p95=perf_p95();
        s_ui.heap_free=garden_heap_free();
        s_ui.heap_min=s_heap_min?s_heap_min:s_ui.heap_free;
        s_ui.io_errors=garden_board_present_errors();
        last_metrics=now;
    }
    s_ui.life_steps = s_life ? s_life->step_count : 0U;
    s_ui.life_step_us = s_life_us;
    s_ui.life_paused = s_life_paused;
}

/* ------------------------------------------------------------------------- */
/* 身份行                                                                    */
/* ------------------------------------------------------------------------- */

static void print_identity(void)
{
    im_shell_printf("PLANTLIFE identity=%s hash=%s day=%u hour=%u coins=%u pots=%u lcd_hz=%u\n",
                    PLANT_LIFE_VERSION, PLANT_LIFE_HASH,
                    (unsigned)s_ctx.world.day, (unsigned)s_ctx.world.hour,
                    (unsigned)s_ctx.world.coins, (unsigned)s_ctx.world.pot_slots,(unsigned)GARDEN_PANEL_HZ);
}
/* ------------------------------------------------------------------------- */
/* 动作执行                                                                  */
/* ------------------------------------------------------------------------- */

static void garden_advance(unsigned hours)
{
    uint32_t start=garden_board_us();
    world_advance_hours(&s_ctx,hours);
    s_soil_dirty=1;
    s_sim_us=garden_board_us()-start;
}

static void storage_request(garden_io_kind_t kind)
{
    const garden_seed_t seed={
        .seed=s_life->seed,.grid=s_life->grid,.mode=s_life->mode,
        .preset=s_life->preset,.steps=s_life->steps_per_frame
    };
    const char *directory=s_verify_active?s_verify_dir:GARDEN_SD_ROOT;
    int rc=garden_io_submit(kind,directory,&s_ctx.world,&seed,garden_board_us()/1000U);
    snprintf(s_ui.storage_status,sizeof(s_ui.storage_status),"%s",
             rc==0?"正在处理":garden_io_busy()?"存储任务进行中":"存储不可用");
}

static void storage_complete(void)
{
    garden_io_result_t result;
    garden_seed_t seed;
    if(!garden_io_take(&result,&s_ctx.world,&seed))return;
    const char *status="完成";
    if(result.code!=0){
        status=result.code==1?"没有已保存的数据":"操作失败";
    }else if(result.kind==GARDEN_IO_LOAD){
        world_rebuild(&s_ctx);
        s_auto_accum_us=0;
        s_soil_dirty=1;
        status="已读取存档";
    }else if(result.kind==GARDEN_IO_LOAD_SEED){
        s_lenia_pending=0;
        s_life->mode=seed.mode;
        s_life->backend=seed.mode==LIFE_MODE_LENIA?LIFE_BACKEND_FIXED:LIFE_BACKEND_VECTOR;
        s_life->preset=seed.preset;
        s_life->steps_per_frame=seed.steps;
        (void)life_resize(s_life,seed.grid);
        habitat_seed_life(s_life,seed.seed);
        s_soil_dirty=1;
        status="已读取生态种子";
    }else if(result.kind==GARDEN_IO_SAVE){
        status="经营已保存";
    }else if(result.kind==GARDEN_IO_SAVE_SEED){
        status="生态种子已保存";
    }
    snprintf(s_ui.storage_status,sizeof(s_ui.storage_status),"%s",
             result.code==0 && result.kind==GARDEN_IO_EXPORT?result.detail:status);
    s_ui.storage_us=result.duration_us;
    im_shell_printf("PLANTLIFE storage job=%u rc=%d us=%u detail=%s\n",
        (unsigned)result.kind,result.code,(unsigned)result.duration_us,result.detail);
}

static void showcase_seed_pattern(void)
{
    const size_t cells=(size_t)SHOWCASE_GRID*SHOWCASE_GRID;
    if(!s_showcase_planes)s_showcase_planes=malloc(4U*cells*sizeof(float));
    if(!s_showcase_planes){
        s_showcase.pattern=0;
        return;
    }
    s_showcase_life=(life_sim_t){
        .grid=SHOWCASE_GRID,.mode=LIFE_MODE_GRAY_SCOTT,.backend=LIFE_BACKEND_VECTOR,
        .preset=LIFE_GS_CORAL,.steps_per_frame=1,
        .a=s_showcase_planes,.b=s_showcase_planes+cells,
        .na=s_showcase_planes+2U*cells,.nb=s_showcase_planes+3U*cells
    };
    habitat_seed_life(&s_showcase_life,s_showcase.rng^0x819bd753U);
}

static void leave_showcase(void)
{
    s_showcase_active=0;
    s_showcase_prepared=0;
    free(s_showcase_planes);
    s_showcase_planes=NULL;
    s_showcase_life=(life_sim_t){0};
    garden_ui_showcase_close();
    s_soil_dirty=1;
}

static int handle_showcase(const garden_action_t *act,uint32_t now)
{
    if(!s_showcase_active){
        if(act->kind!=GARDEN_ACT_SHOWCASE)return 0;
        garden_showcase_start_seeded(&s_showcase,now^s_ctx.world.rng_state,garden_board_entropy);
        s_showcase_active=1;
        s_showcase_frame_at=now-GARDEN_PANEL_PERIOD_US;
        s_showcase_pattern_at=now;
        s_showcase_pattern_dirty=1;
        s_lenia_pending=0;
        s_lenia_cpu_us=0;
        life_lenia_abort();
        if(s_showcase.pattern)showcase_seed_pattern();
        garden_ui_showcase_open();
        return 1;
    }

    switch(act->kind){
    case GARDEN_ACT_SHOWCASE_EXIT:
        leave_showcase();
        break;
    case GARDEN_ACT_SHOWCASE_TURN:
        s_showcase.rotate=!s_showcase.rotate;
        break;
    case GARDEN_ACT_SHOWCASE_SPEED:
        garden_showcase_set_speed(&s_showcase,(uint8_t)((s_showcase.speed+1U)%3U));
        break;
    case GARDEN_ACT_SHOWCASE_PATTERN:
        s_showcase.pattern=!s_showcase.pattern;
        if(s_showcase.pattern && !s_showcase_planes)showcase_seed_pattern();
        s_showcase_pattern_at=now;
        s_showcase_pattern_dirty=1;
        break;
    default:
        break;
    }
    return 1;
}

static void refresh_showcase(uint32_t now,uint32_t elapsed)
{
    const unsigned previous=s_showcase.plants;
    garden_showcase_update(&s_showcase,elapsed);
    garden_ui_showcase_controls(now,s_showcase.rotate,s_showcase.speed,s_showcase.pattern);
    if(s_showcase.pattern){
        if(previous!=s_showcase.plants){
            showcase_seed_pattern();
            s_showcase_pattern_dirty=1;
        }
        if(s_showcase.pattern && now-s_showcase_pattern_at>=SHOWCASE_PATTERN_US){
            const uint32_t start=garden_board_us();
            const unsigned light=plant_daylight_permille(s_showcase.climate.hour);
            life_step(&s_showcase_life,1,light,s_showcase.pot.moisture);
            s_life_step_us=garden_board_us()-start;
            s_showcase_pattern_at=now;
            s_showcase_pattern_dirty=1;
        }
    }
    uint32_t ready_at=garden_board_us();
    if(s_showcase_prepared && !garden_board_busy() && ready_at-s_last_blit_us>=GARDEN_PANEL_PERIOD_US){
        s_last_blit_us=ready_at;
        garden_board_refresh();
        s_showcase_prepared=0;
    }
    if(!s_showcase_prepared && now-s_showcase_frame_at>=GARDEN_PANEL_PERIOD_US){
        s_showcase_frame_at=now;
        habitat_view_t view;
        garden_showcase_pose(&s_showcase,&view);
        const uint32_t start=garden_board_us();
        if(garden_ui_showcase_draw(&view,s_showcase.pattern?&s_showcase_life:NULL,s_showcase_pattern_dirty)){
            const uint32_t total=garden_board_us()-start;
            const unsigned bake=garden_ui_bake_us();
            s_render_us=total> bake?total-bake:total;
            s_blit_count++;
            s_showcase_pattern_dirty=0;
            s_showcase_prepared=1;
        }
    }
    now=garden_board_us();
    if(!garden_board_busy() && now-s_last_blit_us>=GARDEN_PANEL_PERIOD_US){
        s_last_blit_us=now;
        garden_board_refresh();
        s_showcase_prepared=0;
    }
}

static void handle_action(const garden_action_t *act)
{
    world_t *w = &s_ctx.world;

    switch (act->kind) {
    case GARDEN_ACT_TOGGLE_PAUSE:
        w->paused = (uint8_t)(w->paused ? 0 : 1);
        w->auto_advance=(uint8_t)!w->paused;
        w->serial++;
        break;
    case GARDEN_ACT_STEP_HOUR:
        garden_advance(1);
        break;
    case GARDEN_ACT_STEP_SIX:
        garden_advance(6);
        break;
    case GARDEN_ACT_TOGGLE_SPEED:
        w->speed = (uint8_t)((w->speed >= 8U) ? 1U : (w->speed * 2U));
        w->serial++;
        break;
    case GARDEN_ACT_SOW:{
        uint8_t crop=act->arg0;
        if(!crop){
            for(uint8_t candidate=PLANT_CROP_BASIL;candidate<PLANT_CROP_COUNT;candidate++)
                if(w->seeds[candidate]){crop=candidate;break;}
        }
        if(!crop || crop>=PLANT_CROP_COUNT || !w->seeds[crop] ||
           w->active_pot>=w->pot_slots || w->pots[w->active_pot].crop!=PLANT_CROP_NONE)break;
        uint32_t traits=0;
        if(garden_board_entropy(&traits) || !traits){
            traits=garden_board_us()^w->rng_state^(w->serial*UINT32_C(0x9e3779b9));
            traits^=traits<<13;
            traits^=traits>>17;
            traits^=traits<<5;
            if(!traits)traits=UINT32_C(0x6d2b79f5);
        }
        if(world_sow_seeded(&s_ctx,w->active_pot,crop,traits)==0)s_soil_dirty=1;
        break;
    }
    case GARDEN_ACT_WATER:{
        unsigned column=act->arg1?(unsigned)act->arg0*(SOIL_FIELD_WIDTH-1U)/255U:SOIL_FIELD_ALL;
        unsigned amount=act->arg1?85U:220U;
        if(world_water_at(&s_ctx,w->active_pot,column,(uint16_t)amount)){
            life_perturb(s_life,(uint16_t)((unsigned)act->arg0*s_life->grid/256U),
                          (uint16_t)(s_life->grid*2U/3U),8,0.67f);
            s_soil_dirty=1;
        }
        break;
    }
    case GARDEN_ACT_HARVEST:
        if(world_harvest(&s_ctx,w->active_pot))s_soil_dirty=1;
        break;
    case GARDEN_ACT_CLEAR_POT:
        if(world_clear_pot(&s_ctx,w->active_pot)==0)s_soil_dirty=1;
        break;
    case GARDEN_ACT_LIGHT_NEXT:
        if(w->lamp_on){
            (void)world_toggle_lamp(&s_ctx);
        }else if(w->shade){
            if(world_toggle_lamp(&s_ctx)==0)world_toggle_shade(&s_ctx);
        }else{
            world_toggle_shade(&s_ctx);
        }
        break;
    case GARDEN_ACT_LIFE_PAUSE:s_life_paused=!s_life_paused;break;
    case GARDEN_ACT_SELL:
        (void)world_sell_all(&s_ctx);
        break;
    case GARDEN_ACT_ORDER:
        (void)world_deliver_order(&s_ctx,act->arg0);
        break;
    case GARDEN_ACT_TOGGLE_LAMP:
        (void)world_toggle_lamp(&s_ctx);
        break;
    case GARDEN_ACT_TOGGLE_SHADE:
        world_toggle_shade(&s_ctx);
        break;
    case GARDEN_ACT_SELECT_POT:
        if(world_select_pot(&s_ctx,act->arg0)==0)s_soil_dirty=1;
        break;
    case GARDEN_ACT_SET_VIEW:
        s_ui.view=(act->arg0<GARDEN_VIEW_COUNT)?act->arg0:GARDEN_VIEW_PLANT;
        s_soil_dirty=1;
        break;
    case GARDEN_ACT_BUY_POT:
        (void)world_buy_pot(&s_ctx);
        break;
    case GARDEN_ACT_BUY_SOIL:
        (void)world_buy_soil(&s_ctx,w->active_pot,act->arg0);
        s_soil_dirty=1;
        break;
    case GARDEN_ACT_BUY_SEED:
        (void)world_buy_seed(&s_ctx,act->arg0);
        break;
    case GARDEN_ACT_IMPROVE_DRAINAGE:
        (void)world_improve_drainage(&s_ctx,w->active_pot);
        break;
    case GARDEN_ACT_RESCUE:
        (void)world_rescue(&s_ctx);
        break;
    case GARDEN_ACT_TOGGLE_PERF:
        s_ui.show_perf = (uint8_t)(s_ui.show_perf ? 0 : 1);
        w->serial++;
        break;
    case GARDEN_ACT_SAVE: storage_request(GARDEN_IO_SAVE); break;
    case GARDEN_ACT_LOAD: storage_request(GARDEN_IO_LOAD); break;
    case GARDEN_ACT_EXPORT:
        s_export_frame=garden_board_presented();
        s_export_pending=1;
        break;
    case GARDEN_ACT_SAVE_SEED: storage_request(GARDEN_IO_SAVE_SEED); break;
    case GARDEN_ACT_LOAD_SEED: storage_request(GARDEN_IO_LOAD_SEED); break;
    case GARDEN_ACT_RESET:
        if(garden_io_busy())break;
        world_reset(&s_ctx);
        s_auto_accum_us=0;
        s_soil_dirty=1;
        habitat_seed_life(s_life,w->seed);
        storage_request(GARDEN_IO_SAVE);
        break;
    case GARDEN_ACT_LIFE_PERTURB:
        life_perturb(s_life,(uint16_t)((unsigned)act->arg0*s_life->grid/256U),
                    (uint16_t)((unsigned)act->arg1*s_life->grid/256U),
                    (uint8_t)(s_life->grid/22U),0.91f);
        s_soil_dirty=1;
        break;
    case GARDEN_ACT_LIFE_ERASE:
        life_erase(s_life,(uint16_t)((unsigned)act->arg0*s_life->grid/256U),
                   (uint16_t)((unsigned)act->arg1*s_life->grid/256U),8);
        s_soil_dirty=1;
        break;
    case GARDEN_ACT_LIFE_STEP:
        if(s_manual_life_steps<4U)s_manual_life_steps++;
        break;
    case GARDEN_ACT_LIFE_PRESET:
        life_set_preset(s_life, (uint8_t)((s_life->preset + 1U) % life_preset_count(s_life->mode)));
        habitat_seed_life(s_life, w->seed);
        break;
    case GARDEN_ACT_LIFE_MODE:
        s_lenia_pending=0;
        s_life->mode=(s_life->mode==LIFE_MODE_GRAY_SCOTT)?LIFE_MODE_LENIA:LIFE_MODE_GRAY_SCOTT;
        s_life->backend=s_life->mode==LIFE_MODE_LENIA?LIFE_BACKEND_FIXED:LIFE_BACKEND_VECTOR;
        s_life->preset=0;
        s_life->steps_per_frame=1;
        if(s_life->mode==LIFE_MODE_LENIA && s_life->grid>256)(void)life_resize(s_life,256);
        habitat_seed_life(s_life,w->seed);
        s_soil_dirty=1;
        break;
    case GARDEN_ACT_LIFE_SPEED:
        s_life->steps_per_frame=s_life->steps_per_frame>=4?1:(uint8_t)(s_life->steps_per_frame*2U);
        break;
    case GARDEN_ACT_LIFE_GRID:
        s_soil_dirty=1;
        (void)life_resize(s_life, (uint16_t)((s_life->grid == 128U) ? 256U : (s_life->grid == 256U ? 512U : 128U)));
        habitat_seed_life(s_life, w->seed);
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------------------- */
/* 主循环                                                                    */
/* ------------------------------------------------------------------------- */

static void validation_request(void)
{
    unsigned request=__atomic_exchange_n(&s_verify_request,0,__ATOMIC_ACQ_REL);
    if(!request)return;
    unsigned kind=request>>24,payload=request&0xffffffU;
    if(kind==VERIFY_BEGIN || kind==VERIFY_END || kind==VERIFY_GRID || kind==VERIFY_MODE)
        s_lenia_pending=0;
    if(kind==VERIFY_BEGIN){
        if(s_verify_active || s_showcase_active || garden_io_busy())goto rejected;
        size_t cells=(size_t)s_life->grid*s_life->grid;
        float *memory=malloc(2U*cells*sizeof(*memory));
        if(!memory)goto rejected;
        s_verify_backup.world=s_ctx.world;
        s_verify_backup.seed=(garden_seed_t){
            .seed=s_life->seed,.grid=s_life->grid,.mode=s_life->mode,
            .preset=s_life->preset,.steps=s_life->steps_per_frame
        };
        s_verify_backup.backend=s_life->backend;
        s_verify_backup.life_steps=s_life->step_count;
        s_verify_backup.view=s_ui.view;
        s_verify_backup.paused=s_life_paused;
        s_verify_backup.field=memory;
        memcpy(memory,s_life->a,cells*sizeof(*memory));
        memcpy(memory+cells,s_life->b,cells*sizeof(*memory));
        snprintf(s_verify_dir,sizeof(s_verify_dir),GARDEN_SD_ROOT "/verify-%lu",
                 (unsigned long)garden_board_us());
        s_verify_active=1;
        world_new_game(&s_ctx,20261124U);
        s_life->mode=LIFE_MODE_GRAY_SCOTT;
        s_life->preset=0;
        s_life->steps_per_frame=1;
        s_life->backend=LIFE_BACKEND_VECTOR;
        (void)life_resize(s_life,256);
        habitat_seed_life(s_life,s_ctx.world.seed);
        s_ui.view=GARDEN_VIEW_PLANT;
        s_ui.validation=1;
        s_life_paused=0;
        s_auto_accum_us=0;
        s_soil_dirty=1;
        im_shell_printf("VERIFY begin ready directory=%s\n",s_verify_dir);
        return;
    }
    if(!s_verify_active)goto rejected;
    if(kind==VERIFY_END){
        if(garden_io_busy())goto rejected;
        if(s_showcase_active)leave_showcase();
        s_ctx.world=s_verify_backup.world;
        world_rebuild(&s_ctx);
        s_ctx.ev_head=s_ctx.ev_count=0;
        s_life->mode=s_verify_backup.seed.mode;
        s_life->preset=s_verify_backup.seed.preset;
        s_life->steps_per_frame=s_verify_backup.seed.steps;
        s_life->backend=s_verify_backup.backend;
        s_life->seed=s_verify_backup.seed.seed;
        s_life->step_count=s_verify_backup.life_steps;
        (void)life_resize(s_life,s_verify_backup.seed.grid);
        size_t cells=(size_t)s_life->grid*s_life->grid;
        memcpy(s_life->a,s_verify_backup.field,cells*sizeof(float));
        memcpy(s_life->b,s_verify_backup.field+cells,cells*sizeof(float));
        free(s_verify_backup.field);
        s_verify_backup.field=NULL;
        s_ui.view=s_verify_backup.view;
        s_life_paused=s_verify_backup.paused;
        s_verify_active=0;
        s_ui.validation=0;
        s_auto_accum_us=0;
        s_soil_dirty=1;
        im_shell_printf("VERIFY end restored\n");
        return;
    }
    switch(kind){
    case VERIFY_SHOWCASE_HOURS:
        if(!s_showcase_active)goto rejected;
        for(unsigned i=0;i<payload;i++)garden_showcase_hour(&s_showcase);
        s_showcase_pattern_dirty=1;
        break;
    case VERIFY_TOUCH:
        if(garden_board_inject_touch(payload&511U,(payload>>9)&1023U,(payload>>19)&1U))goto rejected;
        break;
    case VERIFY_CARE:
        for(unsigned hour=0;hour<payload;hour++){
            for(uint8_t pot=0;pot<s_ctx.world.pot_slots;pot++){
                const plant_pot_t *plant=&s_ctx.world.pots[pot];
                const plant_crop_def_t *def=plant_crop_def(plant->crop);
                if(def && plant->moisture<def->comfort_low+25U)(void)world_water(&s_ctx,pot,180);
            }
            garden_advance(1);
        }
        break;
    case VERIFY_VIEW:
        s_ui.view=(uint8_t)payload;
        s_soil_dirty=1;
        break;
    case VERIFY_GRID:
        if(life_resize(s_life,(uint16_t)payload))goto rejected;
        habitat_seed_life(s_life,s_ctx.world.seed);
        s_soil_dirty=1;
        break;
    case VERIFY_MODE:
        if(s_life->mode!=payload)handle_action(&(garden_action_t){GARDEN_ACT_LIFE_MODE,0,0});
        break;
    case VERIFY_PRESET:
        if(payload>=life_preset_count(s_life->mode))goto rejected;
        life_set_preset(s_life,(uint8_t)payload);
        habitat_seed_life(s_life,s_ctx.world.seed);
        s_soil_dirty=1;
        break;
    case VERIFY_SAVE: storage_request(GARDEN_IO_SAVE); break;
    case VERIFY_LOAD: storage_request(GARDEN_IO_LOAD); break;
    case VERIFY_EXPORT: storage_request(GARDEN_IO_EXPORT); break;
    default: goto rejected;
    }
    im_shell_printf("VERIFY action=%u ok\n",kind);
    return;
rejected:
    im_shell_printf("VERIFY action=%u rejected\n",kind);
}

static void garden_main(void *arg)
{
    uint32_t last_log = 0;
    uint32_t prev_us;
    int scene_prepared=0, allow_life_step=1;
    uint32_t ui_refreshed_at=0;

    (void)arg;
    IM_LOGI("plant_life: app start version=%s", PLANT_LIFE_VERSION);

    if (life_init() != 0) {
        IM_LOGE("plant_life: life_init failed");
    }
    s_life = life_handle();
    if(!s_life || life_resize(s_life,256)!=0)return;
    s_life->steps_per_frame=1;
    s_life->backend=LIFE_BACKEND_VECTOR;

    if (garden_board_init() != 0) {
        IM_LOGE("plant_life: board init failed");
        return;
    }
    (void)garden_board_sd_prepare();
    if(garden_io_init()!=0)IM_LOGE("plant_life: storage worker unavailable");

    if (garden_store_load(&s_ctx.world) == 0) {
        world_rebuild(&s_ctx);
        IM_LOGI("plant_life: loaded save serial=%u day=%u",
                (unsigned)s_ctx.world.serial, (unsigned)s_ctx.world.day);
    } else {
        IM_LOGI("plant_life: no valid save, starting new game reason=%s",garden_store_last_error());
    }

    habitat_seed_life(s_life,s_ctx.world.seed);
    s_soil_dirty=1;
    snapshot();
    s_ui.view = GARDEN_VIEW_PLANT;
    garden_ui_create(&s_ui);
    garden_ui_refresh(&s_ui);
    garden_ui_draw_scene(s_life,&s_ctx.world.soil_field[s_ctx.world.active_pot]);
    garden_board_refresh();
    print_identity();
    s_running = 1;

    prev_us=garden_board_us();
    s_shown_life_steps=s_life->step_count;
    s_last_blit_us=prev_us;
    for(;;){
        uint32_t frame_start=garden_board_us();
        uint32_t now=frame_start;
        garden_action_t act;
        if(__atomic_load_n(&s_bench_state,__ATOMIC_ACQUIRE)){
            __atomic_store_n(&s_bench_state,2U,__ATOMIC_RELEASE);
            do{garden_board_sleep_ms(2);}while(__atomic_load_n(&s_bench_state,__ATOMIC_ACQUIRE));
            prev_us=garden_board_us();
            continue;
        }
        garden_board_tick();
        s_loop_us_last=garden_board_loop();
        storage_complete();
        unsigned job=__atomic_exchange_n(&s_shell_io,0,__ATOMIC_ACQ_REL);
        if(job)storage_request((garden_io_kind_t)job);
        validation_request();
        if(s_export_pending && !garden_board_busy() && garden_board_presented()!=s_export_frame){
            s_export_pending=0;
            storage_request(GARDEN_IO_EXPORT);
        }
        int ui_action=0;
        const int was_showcase=s_showcase_active;
        while(garden_ui_take_action(&act)){
            ui_action=1;
            garden_board_note_input();
            if(!handle_showcase(&act,now))handle_action(&act);
        }

        const uint32_t elapsed_us=now-prev_us;
        prev_us=now;
        if(s_showcase_active){
            refresh_showcase(now,was_showcase?elapsed_us:0U);
            s_touch_us=garden_board_touch_us();
            perf_record_frame(garden_board_us()-frame_start);
            garden_board_sleep_ms(2);
            continue;
        }
        if(s_ctx.world.auto_advance && !s_ctx.world.paused){
            s_auto_accum_us+=(was_showcase?0U:elapsed_us)*s_ctx.world.speed;
            while(s_auto_accum_us>=GARDEN_AUTO_US){
                s_auto_accum_us-=GARDEN_AUTO_US;
                garden_advance(1);
            }
        }

        world_event_t event;
        while(world_poll_event(&s_ctx,&event))
            snprintf(s_ui.notice,sizeof(s_ui.notice),"%s",event.text);
        if(ui_action || s_soil_dirty || garden_ui_needs_scene() ||
           s_ui.serial!=s_ctx.world.serial || now-ui_refreshed_at>=GARDEN_UI_POLL_US){
            snapshot();
            garden_ui_refresh(&s_ui);
            ui_refreshed_at=now;
        }
        if(now-s_last_blit_us>=GARDEN_PREPARE_AFTER_US)garden_ui_growth_tick(now);
        if(now-s_last_blit_us>=GARDEN_PREPARE_AFTER_US &&
           (s_soil_dirty || garden_ui_needs_scene() ||
            (s_ui.view!=GARDEN_VIEW_ROOT && !s_lenia_pending && s_shown_life_steps!=s_life->step_count))){
            /* Compose into scratch pixels while the panel owns the last submitted scanout. */
            uint32_t start=garden_board_us();
            if(garden_ui_draw_scene(s_life,&s_ctx.world.soil_field[s_ctx.world.active_pot])){
                s_shown_life_steps=s_life->step_count;
                scene_prepared=1;
                s_soil_dirty=0;
                s_blit_count++;
                s_render_us=garden_board_us()-start;
                s_life_render_us=s_render_us;
            }
        }
        now=garden_board_us();
        if(!garden_board_busy() && now-s_last_blit_us>=s_blit_period_us){
            s_last_blit_us=now;
            garden_board_refresh();
            if(scene_prepared){
                scene_prepared=0;
                allow_life_step=1;
            }
        }
        if(s_manual_life_steps || (allow_life_step && s_ui.view!=GARDEN_VIEW_ROOT && !s_life_paused &&
           now-s_last_life_us>=24000U)){
            uint32_t start=garden_board_us();
            int completed=0;
            if(s_life->mode==LIFE_MODE_LENIA){
                if(!s_lenia_pending)s_lenia_pending=s_manual_life_steps?1:s_life->steps_per_frame;
                completed=life_slice(s_life,24U,s_ctx.world.life_mod_light,s_ctx.world.life_mod_moisture);
                s_lenia_cpu_us+=garden_board_us()-start;
                if(completed){
                    s_life_step_us=s_lenia_cpu_us;
                    s_lenia_cpu_us=0;
                    if(completed<0 || s_manual_life_steps)s_lenia_pending=0;
                    else s_lenia_pending--;
                    if(s_lenia_pending)completed=0;
                }
            }else{
                uint8_t steps=s_manual_life_steps?1:s_life->steps_per_frame;
                life_step(s_life,steps,s_ctx.world.life_mod_light,s_ctx.world.life_mod_moisture);
                s_life_step_us=garden_board_us()-start;
                completed=1;
            }
            if(completed){
                s_life_us=s_life_step_us;
                if(s_manual_life_steps)s_manual_life_steps--;
                allow_life_step=0;
                s_last_life_us=now;
                if(completed<0)s_life_paused=1;
            }
        }
        s_touch_us=garden_board_touch_us();

        perf_record_frame(garden_board_us()-frame_start);
        if(garden_board_us()-last_log > GARDEN_FRAME_LOG_MS*1000U){
            last_log=garden_board_us();
            IM_LOGI("HABITAT present=%u failures=%u panel_us=%u compose_us=%u life_us=%u touch_us=%u",
                    garden_board_presented(),garden_board_present_errors(),garden_board_pan_us(),
                    (unsigned)s_render_us,(unsigned)s_life_step_us,(unsigned)s_touch_us);
        }
        garden_board_sleep_ms(2);
    }
}

/* ------------------------------------------------------------------------- */
/* shell 命令                                                                */
/* ------------------------------------------------------------------------- */

static void print_status(void)
{
    const world_t *w = &s_ctx.world;
    im_shell_printf("PLANTLIFE status ver=%s day=%u hour=%u coins=%u pots=%u active=%u\n",
                    PLANT_LIFE_VERSION, (unsigned)w->day, (unsigned)w->hour,
                    (unsigned)w->coins, (unsigned)w->pot_slots, (unsigned)w->active_pot);
    for (uint8_t i = 0; i < w->pot_slots; i++) {
        const plant_pot_t *p = &w->pots[i];
        const plant_crop_def_t *def = plant_crop_def(p->crop);
        im_shell_printf("  pot%u %s stage=%s moist=%u health=%u%% harvest=%u soil=%s\n",
                        (unsigned)i, def ? def->name : "--",
                        plant_pot_stage_name(p), (unsigned)p->moisture,
                        (unsigned)(p->health * 100.0f), (unsigned)p->harvest_units,
                        plant_soil_def(p->soil)->name);
    }
    im_shell_printf("  inv=%u orders=%u seeds basil=%u lettuce=%u tomato=%u\n",
                    (unsigned)w->inventory_count, (unsigned)w->order_count,
                    (unsigned)w->seeds[PLANT_CROP_BASIL],
                    (unsigned)w->seeds[PLANT_CROP_LETTUCE],
                    (unsigned)w->seeds[PLANT_CROP_TOMATO]);
    im_shell_printf("STATE day=%u hour=%u coins=%u slots=%u active=%u paused=%u speed=%u "
                    "stock=%u harvested=%u sold=%u drainage=%u test=%u\n",
                    (unsigned)w->day,w->hour,(unsigned)w->coins,w->pot_slots,w->active_pot,w->paused,w->speed,
                    w->inventory_count,w->total_harvested,w->total_sold,w->drainage_mask,s_verify_active);
    for(unsigned i=0;i<w->pot_slots;i++){
        plant_env_t env;
        world_env_for(w,(uint8_t)i,&env);
        const plant_pot_t *p=&w->pots[i];
        im_shell_printf("POT index=%u crop=%u alive=%u stage=%u water=%u units=%u quality=%u soil=%u shade=%u lamp=%u phase=%u\n",
            i,p->crop,p->alive,p->stage,p->moisture,p->harvest_units,plant_pot_quality(p),p->soil,env.shade,env.lamp_on,plant_pot_visible_stage(p));
    }
    for(unsigned i=0;i<w->order_count;i++){
        const world_order_t *o=&w->orders[i];
        im_shell_printf("ORDER index=%u crop=%u units=%u quality=%u bonus=%u end=%u\n",
            i,o->crop,o->units,o->min_quality,o->reward,(unsigned)o->deadline_day);
    }
    im_shell_printf("  life grid=%u preset=%u steps=%u backend=%u\n",
                    (unsigned)(s_life ? s_life->grid : 0),
                    (unsigned)(s_life ? s_life->preset : 0),
                    (unsigned)(s_life ? s_life->step_count : 0),
                    (unsigned)(s_life ? s_life->backend : 0));
}

static void bench_line(const char *line) { im_shell_printf("%s\n",line); }

static void run_bench(const char *mode)
{
    if(!s_running || garden_io_busy())return;
    __atomic_store_n(&s_bench_state,1U,__ATOMIC_RELEASE);
    while(__atomic_load_n(&s_bench_state,__ATOMIC_ACQUIRE)!=2U)garden_board_sleep_ms(2);
    garden_replay_t replay;
    im_shell_printf("PLANTLIFE bench begin mode=%s\n",mode);
    int rc=0;
    if(strcmp(mode,"replay")==0 || strcmp(mode,"full")==0){
        rc=garden_bench_replay(&replay,garden_board_us,strcmp(mode,"replay")==0?bench_line:NULL);
        if(!rc)im_shell_printf("REPLAY digest=%08x hours=720 days=%u events=%u coins=%u harvested=%u sold=%u "
            "hour_p50=%u hour_p95=%u hour_max=%u heap_sampled=%u\n",
            (unsigned)replay.digest,(unsigned)replay.day,(unsigned)replay.events,(unsigned)replay.coins,
            (unsigned)replay.harvest,(unsigned)replay.sold,(unsigned)replay.hour_p50,
            (unsigned)replay.hour_p95,(unsigned)replay.hour_max,(unsigned)garden_heap_free());
    }
    if(!rc && !strcmp(mode,"tnpu")){
#if defined(CONFIG_MIDDLEWARE_TNPU)
        rc=garden_tnpu_bench(bench_line,&s_tnpu);
#else
        rc=-1;
#endif
    }else if(!rc && strcmp(mode,"replay")){
        rc=garden_bench_life(s_life,garden_board_us,bench_line,strcmp(mode,"lenia")==0);
    }
    s_soil_dirty=1;
    __atomic_store_n(&s_bench_state,0U,__ATOMIC_RELEASE);
    im_shell_printf("PLANTLIFE bench end rc=%d\n",rc);
}

static int verify_frame(unsigned decimation)
{
    if(!s_verify_active || !decimation || decimation>2U || garden_io_busy())return -1;
    uint16_t *pixels=malloc((size_t)GARDEN_WIDTH*GARDEN_HEIGHT*sizeof(*pixels));
    if(!pixels)return -1;
    __atomic_store_n(&s_bench_state,1U,__ATOMIC_RELEASE);
    while(__atomic_load_n(&s_bench_state,__ATOMIC_ACQUIRE)!=2U || garden_board_busy())
        garden_board_sleep_ms(2);
    int rc=garden_board_capture(pixels);
    __atomic_store_n(&s_bench_state,0U,__ATOMIC_RELEASE);
    if(rc){free(pixels);return rc;}
    const unsigned width=GARDEN_WIDTH/decimation,height=GARDEN_HEIGHT/decimation;
    const char digits[]="0123456789abcdef";
    unsigned checksum=2166136261U;
    im_shell_printf("FRAME begin width=%u height=%u rgb=565\n",width,height);
    for(unsigned y=0;y<height;y++){
        const uint16_t *row=pixels+y*decimation*GARDEN_WIDTH;
        for(unsigned x=0;x<width;){
            unsigned start=x,last=x+64U<width?x+64U:width,at=0;
            char tokens[64U*6U+1U];
            while(x<last){
                unsigned color=row[x*decimation],length=1;
                while(x+length<last && row[(x+length)*decimation]==color)length++;
                tokens[at++]=digits[(length>>4)&15U];tokens[at++]=digits[length&15U];
                for(int shift=12;shift>=0;shift-=4)tokens[at++]=digits[(color>>shift)&15U];
                for(unsigned n=0;n<length;n++)checksum=(checksum^color)*16777619U;
                x+=length;
            }
            tokens[at]='\0';
            im_shell_printf("FRAME row=%u start=%u data=%s\n",y,start,tokens);
        }
    }
    im_shell_printf("FRAME end checksum=%08x\n",checksum);
    free(pixels);
    return 0;
}

static int verify_command(int argc,char **argv)
{
    if(argc<3 || !s_running)return -1;
    const char *cmd=argv[2];
    unsigned kind=0,payload=0,value=argc>=4?(unsigned)strtoul(argv[3],NULL,10):0;
    if(!strcmp(cmd,"frame"))return verify_frame(value?value:2U);
    if(!strcmp(cmd,"begin"))kind=VERIFY_BEGIN;
    else if(!strcmp(cmd,"end"))kind=VERIFY_END;
    else if(!strcmp(cmd,"save"))kind=VERIFY_SAVE;
    else if(!strcmp(cmd,"load"))kind=VERIFY_LOAD;
    else if(!strcmp(cmd,"export"))kind=VERIFY_EXPORT;
    else if(!strcmp(cmd,"care") && value>0 && value<=6){kind=VERIFY_CARE;payload=value;}
    else if(!strcmp(cmd,"showcase") && value>0 && value<=720){kind=VERIFY_SHOWCASE_HOURS;payload=value;}
    else if(!strcmp(cmd,"view") && argc>=4 && value<GARDEN_VIEW_COUNT){kind=VERIFY_VIEW;payload=value;}
    else if(!strcmp(cmd,"grid") && (value==128 || value==256 || value==512)){kind=VERIFY_GRID;payload=value;}
    else if(!strcmp(cmd,"mode") && argc>=4 && value<=LIFE_MODE_LENIA){kind=VERIFY_MODE;payload=value;}
    else if(!strcmp(cmd,"preset") && argc>=4 && value<=4){kind=VERIFY_PRESET;payload=value;}
    else if(!strcmp(cmd,"touch") && argc==6){
        unsigned y=(unsigned)strtoul(argv[4],NULL,10),down=(unsigned)strtoul(argv[5],NULL,10);
        if(value>=GARDEN_WIDTH || y>=GARDEN_HEIGHT || down>1)return -1;
        kind=VERIFY_TOUCH;
        payload=value|(y<<9)|(down<<19);
    }
    if(!kind)return -1;
    unsigned empty=0;
    if(!__atomic_compare_exchange_n(&s_verify_request,&empty,(kind<<24)|payload,0,
                                    __ATOMIC_RELEASE,__ATOMIC_RELAXED))return -1;
    return 0;
}

static int plant_life_cmd(int argc, char *argv[], void *user_ctx)
{
    const char *sub = (argc >= 2) ? argv[1] : "status";
    (void)user_ctx;

    if(!strcmp(sub,"verify"))return verify_command(argc,argv);
    if(strcmp(sub,"showcase")==0){
        habitat_view_t view;
        if(!s_showcase_active){
            im_shell_printf("SHOWCASE active=0\n");
            return 0;
        }
        garden_showcase_pose(&s_showcase,&view);
        im_shell_printf("SHOWCASE active=1 crop=%u phase=%u day=%u hour=%u plants=%u rotate=%u "
                        "speed=%u pattern=%u yaw_mdeg=%d canopy_x100=%u pattern_steps=%u fruit=%u "
                        "traits=%u vigor=%u\n",
                        s_showcase.pot.crop,view.stage,(unsigned)s_showcase.climate.day,
                        s_showcase.climate.hour,(unsigned)s_showcase.plants,s_showcase.rotate,
                        s_showcase.speed,s_showcase.pattern,(int)(view.yaw*1000.0f),
                        (unsigned)(view.canopy*100.0f),(unsigned)s_showcase_life.step_count,view.fruit,
                        (unsigned)view.traits_seed,plant_trait_vigor_permille(view.traits_seed));
    } else if (strcmp(sub, "panel")==0){
        im_shell_printf("PANEL hz=%u scans=%u submitted=%u errors=%u time_us=%u\n",
                        (unsigned)GARDEN_PANEL_HZ,garden_board_scan_count(),
                        garden_board_presented(),garden_board_present_errors(),(unsigned)garden_board_us());
    } else if (strcmp(sub, "genetics")==0){
        unsigned ok=0,failed=0;
        garden_board_entropy_counts(&ok,&failed);
        const world_t *world=&s_ctx.world;
        const uint32_t traits=s_showcase_active?s_showcase.traits_seed:world->traits_seed[world->active_pot];
        im_shell_printf("GENETICS hardware=%u failed=%u traits=%u vigor=%u resilience=%u yield=%u\n",
                        ok,failed,(unsigned)traits,plant_trait_vigor_permille(traits),
                        plant_trait_resilience_permille(traits),plant_trait_yield_permille(traits));
    } else if (strcmp(sub, "status") == 0) {
        print_status();
    } else if (strcmp(sub, "identity") == 0) {
        print_identity();
    } else if (strcmp(sub, "save") == 0 || strcmp(sub, "load") == 0) {
        unsigned job=strcmp(sub,"save")==0?GARDEN_IO_SAVE:GARDEN_IO_LOAD;
        __atomic_store_n(&s_shell_io,job,__ATOMIC_RELEASE);
        im_shell_printf("PLANTLIFE %s queued\n",sub);
    } else if (strcmp(sub, "perf") == 0) {
        im_shell_printf("PLANTLIFE perf frame=%uus p95=%uus sim=%uus render=%uus touch=%uus life=%uus steps=%u "
                        "bake_us=%u draw_us=%u panel_us=%u present=%u errors=%u touch_p95=%u touches=%u "
                        "frame_p95=%u heap=%u heap_min_sampled=%u\n",
                        (unsigned)s_ui.frame_us, (unsigned)s_ui.frame_us_p95,
                        (unsigned)s_sim_us, (unsigned)s_render_us, (unsigned)s_touch_us,
                        (unsigned)s_life_us, (unsigned)(s_life ? s_life->step_count : 0),
                        garden_ui_bake_us(), garden_board_refresh_us(), garden_board_pan_us(),
                        garden_board_presented(), garden_board_present_errors(),
                        (unsigned)s_ui.touch_p95,(unsigned)s_ui.touch_samples,(unsigned)s_ui.panel_frame_p95,
                        (unsigned)s_ui.heap_free,(unsigned)s_ui.heap_min);
#if defined(GARDEN_IMAGE_ACCEL)
    } else if (strcmp(sub, "accelbench")==0){
        if(!s_running || argc<3 || garden_io_busy())return -1;
        const unsigned count=argc>=4?(unsigned)strtoul(argv[3],NULL,10):12U;
        unsigned idle=0;
        if(!__atomic_compare_exchange_n(&s_bench_state,&idle,1U,0,__ATOMIC_ACQ_REL,__ATOMIC_RELAXED))
            return -1;
        while(__atomic_load_n(&s_bench_state,__ATOMIC_ACQUIRE)!=2U || garden_board_busy())
            garden_board_sleep_ms(2);
        const unsigned filters=argc>=5?(unsigned)strtoul(argv[4],NULL,10):32U;
        const int rc=garden_image_accel_bench(argv[2],count,filters,bench_line);
        __atomic_store_n(&s_bench_state,0U,__ATOMIC_RELEASE);
        return rc;
#endif
    } else if (strcmp(sub, "bench") == 0) {
        run_bench(argc>=3?argv[2]:"full");
    } else if (strcmp(sub, "life") == 0) {
        /* 切到生态视图并锁定步数，用于测真实帧率（不受人手操作影响）。 */
        s_ui.view = GARDEN_VIEW_LIFE;
        s_ctx.world.serial++;
        im_shell_printf("PLANTLIFE life view=life steps=%u grid=%u\n",
                        (unsigned)(s_life ? s_life->steps_per_frame : 0),
                        (unsigned)(s_life ? s_life->grid : 0));
    } else if (strcmp(sub, "view") == 0) {
        int view=argc>=3?atoi(argv[2]):0;
        if(view<0 || view>=GARDEN_VIEW_COUNT)return -1;
        s_ui.view=(uint8_t)view;
        s_ctx.world.serial++;
        im_shell_printf("PLANTLIFE view=%u\n", (unsigned)s_ui.view);
    } else if (strcmp(sub, "fps") == 0) {
        /* 统计成功提交给面板的帧数。 */
        uint32_t f0 = garden_board_presented();
        uint32_t t0 = garden_board_us();
        os_msleep(3000U);
        {
            uint32_t elapsed = garden_board_us() - t0;
            uint32_t frames = garden_board_presented() - f0;
            im_shell_printf("PLANTLIFE fps frames=%u elapsed_us=%u fps_x100=%u "
                            "blits=%u blit_period_us=%u frame_us=%u p95=%u "
                            "step_us=%u blit_us=%u lvgl_us=%u steps=%u grid=%u\n",
                            (unsigned)frames, (unsigned)elapsed,
                            (unsigned)((uint64_t)frames * 100000000U /
                                       (elapsed ? elapsed : 1U)),
                            (unsigned)s_blit_count, (unsigned)s_blit_period_us,
                            (unsigned)s_frame_hist[(s_frame_pos + PERF_WINDOW - 1U) % PERF_WINDOW],
                            (unsigned)perf_p95(),
                            (unsigned)s_life_step_us, (unsigned)s_life_render_us,
                            (unsigned)s_loop_us_last,
                            (unsigned)(s_life ? s_life->steps_per_frame : 0),
                            (unsigned)(s_life ? s_life->grid : 0));
        }
    } else if (strcmp(sub, "ui") == 0) {
        /* 界面自证：依次渲染三种视图 + 空盆/成熟植株，打印指纹与覆盖率。
         * 没有人眼截图时，这是「界面真的画出内容且随状态变化」的机器证据。 */
        {
            uint32_t cov = 0;
            uint32_t fp;
            plant_pot_t empty, grown;
            plant_env_t env;

            memset(&empty, 0, sizeof(empty));
            plant_pot_clear(&empty, PLANT_SOIL_NORMAL);
            plant_pot_sow(&grown, PLANT_CROP_BASIL, PLANT_SOIL_NORMAL);
            grown.growth = 84.0f;      /* 直接推到可采叶阶段 */
            grown.stage = 5;
            grown.harvest_units = 3;
            grown.health = 0.95f;
            grown.moisture = 650;
            env.day = 3;
            env.hour = 12;
            env.temp_c = plant_ambient_temp(3, 12);
            env.shade = 0;
            env.lamp_on = 0;

            garden_render_plant(&empty, &env, 0, 0);
            fp = garden_render_fingerprint(&cov);
            im_shell_printf("PLANTLIFE ui plant_empty fp=%08x coverage=%u\n",
                            (unsigned)fp, (unsigned)cov);

            garden_render_plant(&grown, &env, 650, 0);
            fp = garden_render_fingerprint(&cov);
            im_shell_printf("PLANTLIFE ui plant_grown fp=%08x coverage=%u\n",
                            (unsigned)fp, (unsigned)cov);

            garden_render_root(&grown, &env);
            fp = garden_render_fingerprint(&cov);
            im_shell_printf("PLANTLIFE ui root fp=%08x coverage=%u\n",
                            (unsigned)fp, (unsigned)cov);

            if (s_life != NULL) {
                life_render(s_life, 800);
                garden_render_life(s_life);
                fp = garden_render_life_fingerprint(&cov);
                im_shell_printf("PLANTLIFE ui life grid=%u fp=%08x coverage=%u poisoned=%u\n",
                                (unsigned)s_life->grid, (unsigned)fp, (unsigned)cov,
                                (unsigned)life_poisoned(s_life));
            }
            /* 恢复当前界面，避免自检把画面留在调试内容上。 */
            s_ctx.world.serial++;
        }
    } else if (strcmp(sub, "fullframe") == 0) {
        /* 绕过 LVGL，直接把整帧送到面板。
         *
         * 这条路径存在的意义：FULL 渲染模式下 LVGL 每次都用自己画的 draw_mem
         * 覆盖面板，外部缓冲的内容永远显示不出来（实测：填纯红后屏幕仍全黑）。
         * copy_native 是 SDK 提供的直送入口，用它能验证「缓冲 -> 屏幕」是否通，
         * 也是生态视图在有需要时的一条逃生通道。 */
        {
            uint8_t *buf = garden_render_buffer();
            uint8_t *fb;
            error_code_t rc;
            garden_render_plant(&s_ctx.world.pots[s_ctx.world.active_pot], NULL,
                                s_ctx.world.pots[s_ctx.world.active_pot].moisture, 0);
            if(!s_running)return -1;
            __atomic_store_n(&s_bench_state,1U,__ATOMIC_RELEASE);
            while(__atomic_load_n(&s_bench_state,__ATOMIC_ACQUIRE)!=2U || garden_board_busy())
                garden_board_sleep_ms(2);
            if (garden_board_snapshot_frame() != 0) {
                __atomic_store_n(&s_bench_state,0U,__ATOMIC_RELEASE);
                im_shell_printf("PLANTLIFE fullframe snapshot failed\n");
                return -1;
            }
            fb = garden_board_framebuffer();
            for (uint32_t y = 0; y < RENDER_H; y++) {
                memcpy(fb + ((size_t)(y + 136U) * GARDEN_WIDTH + 30U) * 4U,
                       buf + (size_t)y * RENDER_W * 4U, (size_t)RENDER_W * 4U);
            }
            rc = (error_code_t)garden_board_present();
            s_soil_dirty=1;
            __atomic_store_n(&s_bench_state,0U,__ATOMIC_RELEASE);
            im_shell_printf("PLANTLIFE fullframe rc=%d\n", (int)rc);
        }
    } else if (strcmp(sub, "fill") == 0) {
        /* 诊断：把渲染缓冲整块填成指定颜色，验证「缓冲 -> 屏幕」这条链路本身通不通。
         * 填红后如果屏幕还是黑的，问题在显示链路；红了就说明显示没问题，
         * 那么空白只能来自绘制内容本身。 */
        {
            uint32_t argb = (argc >= 3) ? (uint32_t)strtoul(argv[2], NULL, 0) : 0x00FF0000u;
            uint8_t *buf = garden_render_buffer();
            for (size_t i = 0; i < (size_t)RENDER_W * RENDER_H; i++) {
                buf[i * 4U + 0U] = (uint8_t)(argb & 0xFFu);          /* B */
                buf[i * 4U + 1U] = (uint8_t)((argb >> 8) & 0xFFu);   /* G */
                buf[i * 4U + 2U] = (uint8_t)((argb >> 16) & 0xFFu);  /* R */
                buf[i * 4U + 3U] = 0xFFu;                            /* A */
            }
            s_ctx.world.serial++;
            im_shell_printf("PLANTLIFE fill argb=%08x buf=%08x\n",
                            (unsigned)argb,
                            (unsigned)(uintptr_t)garden_render_buffer());
        }
    } else if (strcmp(sub, "rshot") == 0) {
        /* 直接转储渲染缓冲（不是屏幕），用于区分「没画出来」和「没显示出来」。 */
        {
            static const char ramp2[] = " .:-=+*#%@";
            const uint16_t cols = 60;
            const uint16_t rows = 27;
            const uint8_t *buf;
            const plant_crop_def_t *pd = plant_crop_def(s_ctx.world.pots[s_ctx.world.active_pot].crop);
            im_shell_printf("PLANTLIFE rshot crop=%s alive=%u moist=%u canopy=%u droop=%u\n",
                            pd ? pd->id : "none",
                            (unsigned)s_ctx.world.pots[s_ctx.world.active_pot].alive,
                            (unsigned)s_ctx.world.pots[s_ctx.world.active_pot].moisture,
                            (unsigned)plant_pot_canopy(&s_ctx.world.pots[s_ctx.world.active_pot]),
                            (unsigned)plant_pot_droop(&s_ctx.world.pots[s_ctx.world.active_pot]));
            garden_render_plant(&s_ctx.world.pots[s_ctx.world.active_pot], NULL,
                                s_ctx.world.pots[s_ctx.world.active_pot].moisture, 0);
            buf = garden_render_buffer();
            im_shell_printf("PLANTLIFE rshot buf=%08x\n", (unsigned)(uintptr_t)buf);
            for (uint16_t ry = 0; ry < rows; ry++) {
                char line[64];
                for (uint16_t rx = 0; rx < cols; rx++) {
                    uint16_t sx = (uint16_t)(rx * (RENDER_W / cols) + 3U);
                    uint16_t sy = (uint16_t)(ry * (RENDER_H / rows) + 6U);
                    const uint8_t *px = buf + ((size_t)sy * RENDER_W + sx) * 4U;
                    uint32_t lum = ((uint32_t)px[2] * 30U + (uint32_t)px[1] * 59U +
                                    (uint32_t)px[0] * 11U) / 100U;
                    line[rx] = ramp2[(lum * 9U) / 255U];
                }
                line[cols] = '\0';
                im_shell_printf("PLANTLIFE rshot %02u|%s|\n", (unsigned)ry, line);
            }
            im_shell_printf("PLANTLIFE rshot end\n");
            s_ctx.world.serial++;
        }
    } else if (strcmp(sub, "shot") == 0) {
        /* 把真实屏幕内容导成字符画：没有摄像头时，这是唯一能「看见」界面的办法。
         * 按 8x16 的块降采样到 60x53，用亮度阶梯映射成 ASCII。
         * 面板是双缓冲，帧序号可以用第三个参数指定（默认 0）。 */
        {
            static const char ramp[] = " .:-=+*#%@";
            const uint16_t cols = 60;
            const uint16_t rows = 53;
            uint32_t frame = (argc >= 3) ? (uint32_t)atoi(argv[2]) : garden_board_front_frame();
            garden_board_select_frame(frame);
            im_shell_printf("PLANTLIFE shot begin cols=%u rows=%u frame=%u/%u\n",
                            (unsigned)cols, (unsigned)rows, (unsigned)frame,
                            (unsigned)garden_board_frame_count());
            for (uint16_t ry = 0; ry < rows; ry++) {
                char line[64];
                for (uint16_t rx = 0; rx < cols; rx++) {
                    /* 每块 8x16，取中心像素代表整块。 */
                    uint16_t sx = (uint16_t)(rx * (GARDEN_WIDTH / cols) + 4U);
                    uint16_t sy = (uint16_t)(ry * (GARDEN_HEIGHT / rows) + 8U);
                    uint32_t argb = 0;
                    if (garden_board_read_pixel(sx, sy, &argb) != 0) {
                        line[rx] = '?';
                        continue;
                    }
                    {
                        uint32_t r = (argb >> 16) & 0xFFu;
                        uint32_t g = (argb >> 8) & 0xFFu;
                        uint32_t b = argb & 0xFFu;
                        uint32_t lum = (r * 30U + g * 59U + b * 11U) / 100U;
                        line[rx] = ramp[(lum * 9U) / 255U];
                    }
                }
                line[cols] = '\0';
                im_shell_printf("PLANTLIFE shot %02u|%s|\n", (unsigned)ry, line);
            }
            im_shell_printf("PLANTLIFE shot end\n");
        }
    } else if (strcmp(sub, "demo") == 0) {
        /* 一键摆出「三种作物并存 + 多盆」的展示状态，用于界面验证与演示。
         * 只在实板世界里操作，不动存档路径。 */
        {
            uint32_t saved_coins = s_ctx.world.coins;
            s_ctx.world.coins = 999;
            while (s_ctx.world.pot_slots < WORLD_MAX_POTS) {
                if (world_buy_pot(&s_ctx) != 0) {
                    break;
                }
            }
            s_ctx.world.seeds[PLANT_CROP_BASIL] = 3;
            s_ctx.world.seeds[PLANT_CROP_LETTUCE] = 3;
            s_ctx.world.seeds[PLANT_CROP_TOMATO] = 3;
            (void)world_sow(&s_ctx, 0, PLANT_CROP_BASIL);
            (void)world_sow(&s_ctx, 1, PLANT_CROP_LETTUCE);
            (void)world_sow(&s_ctx, 2, PLANT_CROP_TOMATO);
            (void)world_water(&s_ctx, 0, 220);
            (void)world_water(&s_ctx, 1, 220);
            (void)world_water(&s_ctx, 2, 220);
            /* 推进到三盆都进入中后期：浇够水，走 10 个游戏日。 */
            for (uint32_t h = 0; h < 24U * 10U; h++) {
                for (uint8_t p = 0; p < s_ctx.world.pot_slots; p++) {
                    if (s_ctx.world.pots[p].moisture < 520U) {
                        (void)world_water(&s_ctx, p, 220);
                    }
                }
                (void)world_advance_hours(&s_ctx, 1);
            }
            s_ctx.world.coins = saved_coins;
            s_ctx.world.paused = 1;
            s_ctx.world.auto_advance = 0;
            s_ctx.world.serial++;
            im_shell_printf("PLANTLIFE demo pots=%u basil=%s lettuce=%s tomato=%s\n",
                            (unsigned)s_ctx.world.pot_slots,
                            plant_pot_stage_name(&s_ctx.world.pots[0]),
                            plant_pot_stage_name(&s_ctx.world.pots[1]),
                            plant_pot_stage_name(&s_ctx.world.pots[2]));
        }
    } else if (strcmp(sub, "touch") == 0) {
        /* 触摸链路自检：读事件计数，静置 2 秒再读一次。
         * 手指按住屏时第二次读数会涨；没人碰时两者相等。 */
        {
            uint32_t c0 = garden_board_touch_events();
            int16_t x0 = 0, y0 = 0;
            uint32_t t0 = garden_board_us();
            int16_t x1 = 0, y1 = 0;
            garden_board_touch_last(&x0, &y0);
            os_msleep(2000U);
            {
                uint32_t c1 = garden_board_touch_events();
                garden_board_touch_last(&x1, &y1);
                im_shell_printf("PLANTLIFE touch events=%u delta=%u last=%d,%d->%d,%d "
                                "window_us=%u\n",
                                (unsigned)c1, (unsigned)(c1 - c0),
                                (int)x0, (int)y0, (int)x1, (int)y1,
                                (unsigned)(garden_board_us() - t0));
            }
        }
    } else if (strcmp(sub, "auto") == 0) {
        /* 打开自动推进 + 生态视图，用于长跑压力测试。 */
        s_ctx.world.auto_advance = 1;
        s_ctx.world.paused = 0;
        s_ctx.world.speed = 4;
        s_ui.view = GARDEN_VIEW_LIFE;
        s_ctx.world.serial++;
        im_shell_printf("PLANTLIFE auto on speed=4 view=life\n");
    } else if (strcmp(sub, "soak") == 0) {
        /* 长跑：连续 seconds 秒统计帧、堆、异常。 */
        {
            uint32_t seconds = (argc >= 3) ? (uint32_t)atoi(argv[2]) : 300U;
            uint32_t f0 = garden_board_presented();
            uint32_t t0 = garden_board_us();
            uint32_t t_start_day = s_ctx.world.day;
            while ((garden_board_us() - t0) < seconds * 1000000U) {
                os_msleep(1000U);
            }
            {
                uint32_t elapsed = garden_board_us() - t0;
                uint32_t frames = garden_board_presented() - f0;
                im_shell_printf("PLANTLIFE soak seconds=%u frames=%u fps_x100=%u "
                                "day_delta=%u heap_min=%u p95=%u blits=%u "
                                "poisoned=%u steps=%u\n",
                                (unsigned)seconds, (unsigned)frames,
                                (unsigned)((uint64_t)frames * 100000000U /
                                           (elapsed ? elapsed : 1U)),
                                (unsigned)(s_ctx.world.day - t_start_day),
                                (unsigned)s_heap_min, (unsigned)perf_p95(),
                                (unsigned)s_blit_count,
                                (unsigned)(s_life ? life_poisoned(s_life) : 0),
                                (unsigned)(s_life ? s_life->step_count : 0));
            }
        }
    } else if (strcmp(sub, "reset") == 0) {
        im_shell_printf("PLANTLIFE reset: select New Game on the save page\n");
        return -1;
    } else {
        im_shell_printf("usage: plant_life [status|identity|save|load|perf|bench|reset|"
                        "life|view N|fps|auto|soak N]\n");
        return -1;
    }
    return 0;
}

static const im_shell_command_t s_plant_life_cmd = {
    .name = "plant_life",
    .usage = "plant_life [status|identity|save|load|perf|bench|reset|life|view N|fps|ui|shot|rshot|demo|touch|auto|soak N]",
    .help = "Plant life box: world status, save/load, performance bench",
    .handler = plant_life_cmd,
    .user_ctx = NULL,
};

error_code_t im_shell_custom_commands_register(void)
{
    return im_shell_register_command(&s_plant_life_cmd);
}

int main(void)
{
    world_new_game(&s_ctx, 20261124u);
    /* 这一行是烧录验证的锚点：哈希必须与本次编译一致，否则板子跑的是旧镜像。 */
    IM_LOGI("plant_life: boot version=%s hash=%s", PLANT_LIFE_VERSION, PLANT_LIFE_HASH);
    return os_thread_create("garden_main", GARDEN_TASK_STACK, garden_main, NULL) ? 0 : -1;
}
