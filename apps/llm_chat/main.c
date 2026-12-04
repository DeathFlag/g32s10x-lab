/**
 * @file main.c
 * @brief Boot the board into the conversation UI.
 *
 * Bring-up order matters and each line has a reason:
 *
 *   board_lcd_init        power and pinmux for the panel
 *   lcd_tft050 pins       panel driver needs its reset/power signals bound
 *   lv_port_disp_init     registers the panel with fb, calls fb_enable(),
 *                         turns LCD_3V3 on, allocates two ARGB8888 draw buffers
 *   board_touch_init      MUST come after fb_enable(): the GT9xx VDD is the
 *                         LCD_3V3 rail, so touching it earlier fails silently
 *   im_input_open("gt9xx")
 *   lv_init               once, before any object is created
 *
 * lv_port_indev_init is deliberately NOT used: it calls panel->ops->init again,
 * and board_touch_init already did that, so the controller would be
 * initialised twice.
 *
 * CCG:
 * 功能名: 对话固件启动
 * 生效条件: 板卡 G32S10 EVB + TFT050 屏 + GT9xx 触摸
 * 子功能: 面板/触摸/引擎/线程/界面 串联
 * 执行: 见 chat_main_thread
 * 验证方式: 串口 CHAT|ready + 屏幕出图文
 * 不适用条件: 无屏板卡
 */
#include "chat_task.h"
#include "chat_nand.h"
#ifdef LLM_STORAGE_LIMIT
void chat_storage_limit(void);
#endif
#ifdef LLM_FILE_STORAGE
#include "chat_tf.h"
#ifdef LLM_IO_BENCH
#include "chat_io_bench.h"
#endif
#endif
#ifdef LLM_TNPU_BACKEND
#include "llm_tnpu.h"
#endif

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "board_lcd.h"
#include "board_pins.h"
#include "board_touch.h"
#include "bsp_pinmux.h"
#include "chat_engine.h"
#include "chat_ui.h"
#include "im_error.h"
#include "im_input.h"
#include "im_log.h"
#include "im_time.h"
#include "im_touch.h"
#include "lcd_tft050_v30a05t.h"
#include "lv_port_disp.h"
#include "lv_port_panel.h"

/* FP32 peak benchmark; run once at boot to learn the real clock. */
int bench_run(void);
/* Pinyin lookup self-check; proves the digit mapping without a finger. */
int chat_py_selftest(void);
#include "lvgl.h"
#include "os/os.h"
#include "chat_py.h"
#include "chat_kb.h"
#include "llm_alloc.h"
#ifndef CHAT_BUILD_ID
#define CHAT_BUILD_ID "unversioned"
#endif

/* FreeRTOS's task.h defines several names that collide with this SDK's own
 * headers, so declare the one function used here instead of including it. */
extern unsigned long uxTaskGetStackHighWaterMark(void *xTask);

/* Thread stack size.
 *
 * 32 KiB worked but was trimmed to 12 KiB to fit beside a second thread; that
 * trim is what brought back Illegal-instruction faults at unrelated symbols
 * (lv_label_constructor, then xQueueGenericReset, then spin_unlock inside
 * hal_gpio_configure) on builds that previously ran fine. Those symbols have
 * nothing in common except depth, and the fault point moved between identical
 * flashes -- the signature of a stack that is too small rather than a bug in
 * any one callee.
 *
 * 24 KiB keeps the deepest LVGL paths (textarea + pinyin IME + keyboard
 * creation) inside the stack while leaving the task heap comfortable:
 * idle 1 KiB + timer 8 KiB + main 4 KiB + this 24 KiB + inference 10 KiB
 * is ~47 KiB of the 256 KiB FreeRTOS pool. */
#define CHAT_UI_STACK   (24U * 1024U)
#define CHAT_UI_PERIOD  5U

static im_input_handle_t *s_touch;
static int s_engine_idx;
static const chat_engine_t *s_engine;

/* The two engines, in the order the title-bar button cycles them. */
static const chat_engine_t *const k_engines[] = {
    &chat_engine_minimind,
    &chat_engine_smollm2,
};
static const uint64_t k_bases[] = {
    CHAT_MM_NAND_BASE,
    CHAT_SMOLLM2_NAND_BASE,
};

/** @brief Read the touch controller into LVGL's pointer state. */
static void touch_read(lv_indev_t *indev, lv_indev_data_t *data)
{
    im_input_event_t ev;
    static lv_indev_state_t held=LV_INDEV_STATE_RELEASED;
    static unsigned drained;

    (void)indev;

    if (s_touch == NULL) {
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }
    if (im_input_read(s_touch, &ev, 0U) != IM_OK) {
        data->state=held;
        drained=0;
        return;
    }
    if (im_touch_event_is_release(&ev)) {
        data->state = LV_INDEV_STATE_RELEASED;
    } else {
        data->state = LV_INDEV_STATE_PRESSED;
        data->point.x = ev.pos.x;
        data->point.y = ev.pos.y;
    }
    held=data->state;
    data->continue_reading=++drained<12;
    if(!data->continue_reading)drained=0;
}

static int start_engine(int idx)
{
    idx = (idx < 0) ? 0 : idx;
    if (idx >= (int)(sizeof(k_engines) / sizeof(k_engines[0]))) {
        idx = 0;
    }

    if (s_engine != NULL) {
        /* Order matters. The inference thread holds s_engine in its vtable and
         * may still be inside a feed() when the user presses the switch. Freeing
         * the weights underneath it corrupts the heap, so stop and wait for the
         * thread to leave the loop body before deinit. */
        if (chat_task_quiesce(30000U) != 0) {
            IM_LOGE("CHAT|switch cancelled: inference still active");
            return -1;
        }
        (void)chat_task_set_engine(NULL);
        s_engine->deinit();
        s_engine = NULL;
    }

    s_engine_idx = idx;
    if (llm_arena_used() != 0) {
        IM_LOGE("CHAT|model allocation leak: %lu bytes", (unsigned long)llm_arena_used());
        return -1;
    }
    s_engine = k_engines[idx];

    IM_LOGI("CHAT|init engine %s at 0x%lx", s_engine->name,
            (unsigned long)k_bases[idx]);
    if (s_engine->init(k_bases[idx], CHAT_CTX) != 0) {
        IM_LOGE("CHAT|engine init failed");
        s_engine->deinit();
        s_engine = NULL;
        return -1;
    }

    IM_LOGI("CHAT|engine ready %s arena_used=%lu peak=%lu", s_engine->name,
            (unsigned long)llm_arena_used(), (unsigned long)llm_arena_peak());
    return 0;
}

#ifdef CHAT_REVIEW_SELFTEST
static int review_turn(const char *name, const uint32_t *ids, uint32_t n,
                        uint32_t limit, const char *expected)
{
    char text[512] = {0};
    uint32_t start = sys_time_get_ms(), last = start;
    if (chat_task_new_conversation() != 0 ||
        chat_task_submit(ids, n, limit, NULL, 0) != 0) return 0;
    for (;;) {
        const chat_status_t *st = chat_task_status();
        const char *delta = chat_task_take_text();
        size_t have = strlen(text), add = strlen(delta);
        uint32_t now = sys_time_get_ms();
        if (have + add >= sizeof(text)) return 0;
        memcpy(text + have, delta, add + 1);
        if (st->state == CHAT_DONE) {
            int pass = strcmp(text, expected) == 0;
            IM_LOGI("REVIEW|%s|%s|text=%s|tokens=%lu|ms=%lu", name,
                    pass ? "PASS" : "FAIL", text, (unsigned long)st->tokens_out,
                    (unsigned long)(now - start));
            chat_ui_add_user(text);
            return pass;
        }
        if (st->state == CHAT_ERROR || st->state == CHAT_STOPPED || now-start > 180000U) {
            chat_task_stop();
            IM_LOGE("REVIEW|%s|FAIL|state=%d|err=%s",name,(int)st->state,st->err);
            return 0;
        }
        lv_tick_inc(now-last); last=now;
        lv_timer_handler(); os_msleep(10);
    }
}
static int review_chat(const char *name,const char *input,uint32_t limit,const char *expected,int reset,int history)
{
    char text[512]={0};uint32_t start=sys_time_get_ms(),last=start;
    if((reset && chat_task_new_conversation()!=0) || chat_task_submit_text(input,limit,NULL,0)!=0)return 0;
    for(;;) {
        const chat_status_t *st=chat_task_status();const char *delta=chat_task_take_text();
        size_t have=strlen(text),add=strlen(delta);uint32_t now=sys_time_get_ms();
        if(have+add>=sizeof(text))return 0;
        memcpy(text+have,delta,add+1);
        if(st->state==CHAT_DONE) {
            int pass=!strcmp(text,expected) && (!history || (st->turns==2 && st->reused>0));
            IM_LOGI("REVIEW|%s|%s|text=%s|prompt=%u|reused=%u|turns=%u|ms=%lu",name,pass?"PASS":"FAIL",text,(unsigned)st->prompt_tokens,(unsigned)st->reused,(unsigned)st->turns,(unsigned long)(now-start));
            return pass;
        }
        if(st->state==CHAT_ERROR || st->state==CHAT_STOPPED || now-start>600000U) {
            chat_task_stop();IM_LOGE("REVIEW|%s|FAIL|state=%d|err=%s",name,(int)st->state,st->err);return 0;
        }
        lv_tick_inc(now-last);last=now;lv_timer_handler();os_msleep(10);
    }
}
#ifdef LLM_NAND_BATCH
static int review_nand_batch(void)
{
#ifdef LLM_NAND_CHAIN
    const unsigned modes[]={1,2,2,1};
#else
    const unsigned modes[]={0,1,1,0};
#endif
    int pass=1,original;
#ifdef LLM_NAND_CHAIN
    original=2;
#else
    original=1;
#endif
    for(unsigned i=0;i<4 && pass;++i) {
        if(chat_task_quiesce(30000))return 0;
        chat_nand_batch_mode(modes[i]);uint32_t start=sys_time_get_ms();
        pass=review_chat(modes[i]==2?"nand-chain":modes[i]?"nand-batch-on":"nand-batch-off","hello",4,"hello there! how",1,0);
        if(chat_task_quiesce(30000))return 0;
        IM_LOGI("PERF|nand_batch|mode=%u|round=%u|ms=%lu",modes[i],i,
            (unsigned long)(sys_time_get_ms()-start));
    }
    chat_nand_batch_mode(original);
    IM_LOGI("REVIEW|nand_batch|%s",pass?"PASS":"FAIL");return pass;
}
#endif
static int review_stop(void)
{
    static const uint32_t ids[] = {1,659,1317,1581,959,345};
    uint32_t start = sys_time_get_ms(), last = start;
    int pass = 0;
    if (chat_task_new_conversation() != 0 || chat_task_submit(ids,6,20,NULL,0) != 0) return 0;
    while (sys_time_get_ms() - start < 30000U) {
        const chat_status_t *st = chat_task_status();
        (void)chat_task_take_text();
        if (st->state == CHAT_GENERATING && st->tokens_out > 0) {
            uint32_t stop_at = sys_time_get_ms();
            pass = chat_task_quiesce(30000U) == 0;
            st = chat_task_status();
            pass &= st->state == CHAT_STOPPED && st->tokens_out < 20;
            IM_LOGI("REVIEW|stop|%s|tokens=%lu|latency_ms=%lu",pass?"PASS":"FAIL",
                    (unsigned long)st->tokens_out,(unsigned long)(sys_time_get_ms()-stop_at));
            break;
        }
        if (st->state == CHAT_DONE || st->state == CHAT_ERROR) break;
        uint32_t now = sys_time_get_ms(); lv_tick_inc(now-last); last=now;
        lv_timer_handler(); os_msleep(10);
    }
    (void)chat_task_new_conversation();
    return pass;
}
static int review_smol_stop(void)
{
    uint32_t start=sys_time_get_ms(),last=start,requested=0;
    if(chat_task_new_conversation() || chat_task_submit_text("hello",20,NULL,0))return 0;
    for(;;) {
        uint32_t now=sys_time_get_ms();const chat_status_t *st=chat_task_status();
        (void)chat_task_take_text();
        if(!requested && now-start>=1000) {requested=now;chat_task_stop();}
        if(requested && st->state==CHAT_STOPPED) {
            int pass=st->tokens_out==0 && now-requested<2000;
            IM_LOGI("REVIEW|smol-stop|%s|latency_ms=%lu",pass?"PASS":"FAIL",(unsigned long)(now-requested));
            return pass;
        }
        if(st->state==CHAT_ERROR || now-start>10000) {IM_LOGE("REVIEW|smol-stop|FAIL");return 0;}
        lv_tick_inc(now-last);last=now;lv_timer_handler();os_msleep(10);
    }
}
#include "kernel_check.h"
#ifdef LLM_TNPU_PROBE
int chat_tnpu_probe(void);
#endif
#ifdef LLM_TNPU_NNA_PROBE
int chat_tnpu_nna_probe(void);
#endif
#ifdef LLM_STORAGE_PROBE
int chat_storage_probe(void);
#endif
#ifdef LLM_TNPU_BACKEND
#include "llm_tnpu.h"
static const char s_review_tnpu_prompt[]="My name is Alice. I live in a small village near the mountains. Every morning I walk to the river and read a book under a tree. Please remember the name I told you at the beginning. What is my name?";
static int review_tnpu_model(void)
{
    uint32_t counts[2]={0},jobs=0;
    char outputs[2][512]={{0}};int pass=0;
    for(unsigned mode=0;mode<2;++mode) {
        if(chat_task_quiesce(30000) || chat_task_new_conversation())goto done;
        chat_tnpu_review_cpu(mode==0);
        uint32_t before=chat_tnpu_review_jobs();
        uint32_t start=sys_time_get_ms(),last=start;
        if(chat_task_submit_text(s_review_tnpu_prompt,4,NULL,0))goto done;
        for(;;) {
            const chat_status_t *st=chat_task_status();
            const char *delta=chat_task_take_text();
            size_t have=strlen(outputs[mode]),add=strlen(delta);
            uint32_t now=sys_time_get_ms();
            if(have+add>=sizeof(outputs[mode]))goto done;
            memcpy(outputs[mode]+have,delta,add+1);
            if(st->state==CHAT_DONE) {
                counts[mode]=st->tokens_out;
                if(chat_task_quiesce(30000))goto done;
                jobs=chat_tnpu_review_jobs()-before;
                IM_LOGI("PERF|tnpu_model|engine=%s|backend=%s|prompt=%u|tokens=%u|jobs=%u|ms=%lu|text=%s",
                    s_engine->name,mode?"TNPU_auto":"AIE",(unsigned)st->prompt_tokens,(unsigned)counts[mode],(unsigned)jobs,
                    (unsigned long)(now-start),outputs[mode]);
                break;
            }
            if(st->state==CHAT_ERROR || st->state==CHAT_STOPPED || now-start>180000)goto done;
            lv_tick_inc(now-last);last=now;lv_timer_handler();os_msleep(10);
        }
    }
    pass=jobs>0 && counts[0]>0 && counts[0]==counts[1] && !strcmp(outputs[0],outputs[1]);
done:
    if(chat_task_quiesce(30000)==0)chat_tnpu_review_cpu(0);
    IM_LOGI("REVIEW|tnpu_model|%s|engine=%s|cpu_text_equal=%u|jobs=%u",pass?"PASS":"FAIL",s_engine->name,(unsigned)pass,(unsigned)jobs);
    return pass;
}
static int review_tnpu_cancel(void)
{
    int pass=0;uint32_t before=chat_tnpu_review_jobs(),requested=0,latency=0,jobs=0;
    uint32_t start=sys_time_get_ms(),last=start;
    if(chat_task_new_conversation() || chat_task_submit_text(s_review_tnpu_prompt,4,NULL,0))goto done;
    while(sys_time_get_ms()-start<30000) {
        const chat_status_t *st=chat_task_status();
        uint32_t now=sys_time_get_ms();(void)chat_task_take_text();
        jobs=chat_tnpu_review_jobs()-before;
        if(!requested && jobs>=8) {requested=now;chat_task_stop();}
        if(st->state==CHAT_STOPPED) {
            latency=now-requested;
            pass=requested && jobs>=8 && st->tokens_out==0 && latency<1000;
            break;
        }
        if(st->state==CHAT_DONE || st->state==CHAT_ERROR)break;
        lv_tick_inc(now-last);last=now;lv_timer_handler();os_msleep(10);
    }
done:
    if(chat_task_quiesce(30000) || chat_task_new_conversation())pass=0;
    IM_LOGI("REVIEW|tnpu_cancel|%s|jobs=%u|latency_ms=%u",pass?"PASS":"FAIL",(unsigned)jobs,(unsigned)latency);
    return pass;
}
#endif
#ifdef LLM_PREFETCH
#include "chat_prefetch.h"
static int review_prefetch(void)
{
    int pass=1;uint32_t async_jobs=0;
    for(unsigned mode=0;mode<2 && pass;++mode) {
        if(chat_task_quiesce(30000) || sp_prefetch_mode(mode))return 0;
        uint32_t before=chat_prefetch_jobs(),start=sys_time_get_ms();
        pass=review_chat(mode?"prefetch-async":"prefetch-sync","hello",4,"hello there! how",1,0);
        if(chat_task_quiesce(30000))return 0;
        uint32_t jobs=chat_prefetch_jobs()-before;
        IM_LOGI("PERF|prefetch|mode=%s|ms=%u|jobs=%u",mode?"async":"sync",
            (unsigned)(sys_time_get_ms()-start),(unsigned)jobs);
        if(mode) {async_jobs=jobs;pass &= jobs>0;} else pass &= jobs==0;
    }
    if(chat_task_quiesce(30000) || sp_prefetch_mode(1))pass=0;
    IM_LOGI("REVIEW|prefetch|%s|async_jobs=%u",pass?"PASS":"FAIL",(unsigned)async_jobs);
    return pass;
}
#ifdef LLM_WEIGHT_CACHE
static int review_weight_cache(void)
{
    int pass=1;uint64_t bytes[2]={0,0};
    for(unsigned mode=0;mode<2 && pass;++mode) {
        if(chat_task_quiesce(30000) || sp_cache_mode(mode)) {
            IM_LOGE("REVIEW|weight_cache|FAIL|setup");return 0;
        }
        uint64_t before=sp_io_bytes();uint32_t start=sys_time_get_ms();
        pass=review_chat(mode?"cache-on":"cache-off","hello",4,"hello there! how",1,0);
        if(chat_task_quiesce(30000))return 0;
        bytes[mode]=sp_io_bytes()-before;
        IM_LOGI("PERF|weight_cache|mode=%u|ms=%u|bytes=%llu|arena=%lu",mode,
                (unsigned)(sys_time_get_ms()-start),(unsigned long long)bytes[mode],
                (unsigned long)llm_arena_used());
    }
    if(chat_task_quiesce(30000) || sp_cache_mode(1))pass=0;
    pass &= bytes[1]>0 && bytes[1]<bytes[0];
    IM_LOGI("REVIEW|weight_cache|%s",pass?"PASS":"FAIL");return pass;
}
#endif
static int review_prefetch_cancel(void)
{
    uint32_t start=sys_time_get_ms(),last=start,requested=0,latency=0;int pass=0;
    if(chat_task_new_conversation() || chat_task_submit_text("hello",4,NULL,0))goto done;
    while(sys_time_get_ms()-start<15000) {
        uint32_t now=sys_time_get_ms();const chat_status_t *st=chat_task_status();
        (void)chat_task_take_text();
        if(!requested && chat_prefetch_running()) {requested=now;chat_task_stop();}
        if(st->state==CHAT_STOPPED) {
            latency=now-requested;
            pass=requested && !chat_prefetch_running() && st->tokens_out==0 && latency<1000;
            break;
        }
        if(st->state==CHAT_ERROR || st->state==CHAT_DONE)break;
        lv_tick_inc(now-last);last=now;lv_timer_handler();os_msleep(10);
    }
done:
    if(chat_task_quiesce(30000) || chat_task_new_conversation())pass=0;
    IM_LOGI("REVIEW|prefetch_cancel|%s|latency_ms=%u",pass?"PASS":"FAIL",(unsigned)latency);
    return pass;
}
#endif
#include "chat_touch_review.h"
static void review_selftest(void)
{
    static const uint32_t sp_ids[]={504,3575,282,4649,314};
    int pass=1;
    chat_py_reset();for(const char *p="64426";*p;++p)chat_py_push_digit(*p);
    pass=chat_py_candidate(0) && !strcmp(chat_py_candidate(0),"你好");
    IM_LOGI("REVIEW|pinyin|%s|phrase=ni hao",pass?"PASS":"FAIL");chat_py_reset();
    pass &= review_touch_queue();
    pass &= chat_kb_review_test();
#ifdef LLM_STORAGE_PROBE
    pass &= chat_storage_probe()==0;
#endif
#ifdef LLM_TNPU_PROBE
    pass &= chat_tnpu_probe()==0;
#endif
#ifdef LLM_TNPU_NNA_PROBE
    pass &= chat_tnpu_nna_probe()==0;
#endif
    pass &= chat_kernel_check()==0;
#ifdef LLM_TNPU_BACKEND
    extern int chat_tnpu_kernel_check(void);
    if(chat_tnpu_kernel_check()!=0) {
        IM_LOGI("REVIEW|ALL|FAIL|stage=tnpu_float");
        return;
    }
    /* Exercise the normal firmware's cold start on the inference worker,
     * rather than only reusing a service initialized by this UI self-test. */
    chat_tnpu_review_release();
#endif
#ifdef LLM_HARDWARE_ONLY
    IM_LOGI("REVIEW|HARDWARE|%s",pass?"PASS":"FAIL");
    return;
#endif
    pass &= review_chat("minimind","hello",20,"Hello! How can I assist you today?",1,0);
    pass &= review_chat("chinese","你好",20,"你好！你今天过得怎么样?",0,1);
    pass &= review_chat("name","My name is Alice.",20,"My name is Alice.",1,0);
    pass &= review_chat("history","What is my name?",20,"My name is Alice.",0,1);
#ifdef LLM_TNPU_BACKEND
    if(pass)pass &= review_tnpu_model();
    if(pass)pass &= review_tnpu_cancel();
#endif
    for(unsigned cycle=1;cycle<=3 && pass;++cycle) {
        if(start_engine(1)!=0 || chat_task_set_engine(s_engine)!=0)pass=0;
        else {
            pass &= review_turn("smollm2",sp_ids,5,2," Paris.");
            if(cycle==1) {pass &= review_smol_stop();pass &= review_chat("smol-chat","hello",4,"hello there! how",1,0);}
#ifdef LLM_PREFETCH
            if(cycle==1 && pass)pass &= review_prefetch();
#ifdef LLM_WEIGHT_CACHE
#ifdef LLM_NAND_BATCH
            if(cycle==1 && pass)pass &= review_nand_batch();
#endif
            if(cycle==1 && pass)pass &= review_weight_cache();
#endif
            if(cycle==1 && pass)pass &= review_prefetch_cancel();
#endif
#ifdef LLM_TNPU_BACKEND
            if(cycle==1 && pass)pass &= review_tnpu_model();
#endif
        }
        if(start_engine(0)!=0 || chat_task_set_engine(s_engine)!=0)pass=0;
        else pass &= review_chat("minimind-reinit","hello",4,"Hello!",1,0);
        IM_LOGI("REVIEW|cycle|%u|%s",cycle,pass?"PASS":"FAIL");
    }
    if(pass)pass &= review_stop();
    chat_ui_set_engine(s_engine?s_engine->name:"no engine");
    IM_LOGI("REVIEW|ALL|%s",pass?"PASS":"FAIL");
}

#endif

static void chat_main_thread(void *arg)
{
    const lcd_panel_t *panel = NULL;
    lv_indev_t *indev;
    uint32_t last_tick;
    int pending_action=0; /* 1 clear, 2 switch; wait without blocking LVGL */
    (void)arg;

    IM_LOGI("CHAT|START");
    if (llm_arena_init(20U * 1024U * 1024U) != 0) {
        IM_LOGE("CHAT|cannot reserve model arena");
        goto idle;
    }
    IM_LOGI("CHAT|model arena reserved 20 MiB");

    /* pinmux is already applied by main/core_v1/init.c before the app runs:
     * it calls bsp_pinmux_init() right after hal_cpm_init(). Calling it again
     * here returns a failure because the pins are already claimed, so this
     * deliberately does not. board_touch.h's "already muxed by board_pinmux.c"
     * refers to that init.c call. */

    /* --- panel ---
     *
     * Exactly two steps, and both are required:
     *
     *   lcd_tft050_v30a05t_set_pins()   binds reset/power before fb_enable();
     *                                   ALREADY_EXISTS is fine
     *   lv_port_disp_init(panel)        registers with the DPU, opens fb0,
     *                                   enables it, turns the backlight on
     *
     * Do NOT call board_lcd_init() here. It also calls fb_dpu_register(), and
     * that call is NOT idempotent: it returns IM_ERR_ALREADY_REGISTERED (9),
     * which lv_port_panel_init passes straight through, so display init dies
     * with "fb_dpu_register failed ret=9". Skipping set_pins instead leaves the
     * panel uninitialised. Both of those were observed on hardware. */
    panel = lcd_tft050_v30a05t_get_panel();
    if (panel == NULL) {
        IM_LOGE("CHAT|no panel descriptor");
        goto idle;
    }
    {
        const lcd_tft050_v30a05t_pin_config_t pins = {
            .rst = BOARD_LCD_RST,
            .pwr = BOARD_LCD_PWREN,
        };
        error_code_t pre = lcd_tft050_v30a05t_set_pins(&pins);

        if ((pre != IM_OK) && (pre != IM_ERR_ALREADY_EXISTS)) {
            IM_LOGE("CHAT|panel pin bind failed ret=%d", (int)pre);
            goto idle;
        }
    }

    lv_init();
    if (lv_port_disp_init(panel) != IM_OK) {
        IM_LOGE("CHAT|disp init failed");
        goto idle;
    }

    /* --- touch, only after the panel brought LCD_3V3 up ---
     *
     * Wrapped in a compile-time switch: with CHAT_NO_TOUCH the firmware brings
     * the display up alone. That isolates a fault in the touch bring-up from a
     * fault in the display bring-up, which is otherwise hard to tell apart
     * because both happen before the UI exists and both report as an
     * Illegal-instruction exception at an unrelated symbol. */
#if CHAT_NO_TOUCH
    IM_LOGW("CHAT|touch disabled by build");
#else
    IM_LOGI("CHAT|touch: calling board_touch_init");
    if (board_touch_init() != IM_OK) {
        IM_LOGW("CHAT|touch init failed, continuing without touch");
    } else {
        IM_LOGI("CHAT|touch: board_touch_init returned, opening input");
        s_touch = im_input_open(BOARD_TOUCH_INPUT_NAME);
        if (s_touch == NULL) {
            IM_LOGW("CHAT|touch open failed");
        } else {
            IM_LOGI("CHAT|touch: input handle %p", (void *)s_touch);
        }
    }
#endif

    indev = lv_indev_create();
    if (indev != NULL) {
        lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
        lv_indev_set_read_cb(indev, touch_read);
        lv_timer_set_period(lv_indev_get_read_timer(indev),8);
        lv_indev_set_display(indev, lv_display_get_default());
    }

    IM_LOGI("CHAT|panel ok %lux%lu touch=%s",
            (unsigned long)lv_display_get_horizontal_resolution(
                lv_display_get_default()),
            (unsigned long)lv_display_get_vertical_resolution(
                lv_display_get_default()),
            (s_touch != NULL) ? "yes" : "no");

#ifdef LLM_FILE_STORAGE
    chat_tf_init();
#endif

    /* --- engine + thread + ui --- */
    start_engine(0);
    if (chat_task_start(s_engine, CHAT_CTX) != 0) {
        IM_LOGE("CHAT|task start failed");
        goto idle;
    }
    chat_ui_create((s_engine != NULL) ? s_engine->name : "no engine");

    /* Learn the real FP32 peak before anything else competes for the CPU.
     *
     * The optimisation plan hinged on an assumed clock: 0.13 GFLOP/s measured
     * against an assumed 1 GHz ceiling reads as 15x headroom, and the opposite
     * conclusion if the clock is really 200 MHz. One benchmark run replaces that
     * guess with a number. */
#ifdef CHAT_DIAGNOSTICS
    (void)bench_run();
#endif

    /* Prove the pinyin lookup before anyone taps the glass. The keypad itself
     * needs a human, but a wrong digit-to-syllable mapping would silently offer
     * no candidates, and this turns that into a boot-time failure. */
    (void)chat_py_selftest();

    /* Report the UI thread's remaining stack.
     *
     * The thread has died at a random symbol more than once before, and the
     * cause was always the same: not enough stack. Guessing at the size wasted
     * several flash cycles, so measure it instead and print a number that makes
     * the headroom, or its absence, visible from serial alone.
     *
     * uxTaskGetStackHighWaterMark returns the smallest free amount ever seen,
     * in words, so this is the worst case rather than a momentary reading. */
    {
        uint32_t watermark = (uint32_t)uxTaskGetStackHighWaterMark(NULL);

        IM_LOGI("CHAT|ui stack headroom %lu bytes (of %lu)",
                (unsigned long)(watermark * sizeof(void *)),
                (unsigned long)CHAT_UI_STACK);
        if ((watermark * sizeof(void *)) < 2048U) {
            IM_LOGE("CHAT|ui stack nearly exhausted; raise CHAT_UI_STACK");
        }
    }

    /* Prove the CJK font actually has glyphs for real text.
     *
     * Asking the font directly is the only honest check: a screenshot is not
     * available, and "the render loop runs" says nothing about whether the
     * characters resolved. lv_font_get_glyph_dsc returns false when a codepoint
     * has no glyph, which is exactly the condition that draws a box.
     *
     * The probe string is the sentence the model produced on hardware plus the
     * UI labels, so a regression to boxes shows up in this line rather than
     * being discovered by eye. */
    {
        static const char probe[] =
            "在全球范围内拥有庞大影响的国家。清空对话发送";
        uint32_t total = 0U;
        uint32_t resolved = 0U;
        uint32_t empty_bitmaps = 0U;
        uint32_t ink_glyphs = 0U;
        const char *p = probe;
        lv_font_t *f = (lv_font_t *)lv_obj_get_style_text_font(
                            lv_screen_active(), LV_PART_MAIN);

        IM_LOGI("CHAT|font check begin font=%p", (void *)f);

        /* Decode UTF-8 to codepoints first. Passing the raw bytes to
         * lv_font_get_glyph_dsc queries three meaningless codepoints per hanzi
         * and reports almost everything missing -- which is exactly the wrong
         * answer, produced by a wrong question. */
        while (*p != '\0') {
            uint32_t cp;
            uint32_t len;
            unsigned char c = (unsigned char)*p;

            if (c < 0x80U) {
                cp = c;
                len = 1U;
            } else if ((c & 0xE0U) == 0xC0U) {
                cp = c & 0x1FU;
                len = 2U;
            } else if ((c & 0xF0U) == 0xE0U) {
                cp = c & 0x0FU;
                len = 3U;
            } else {
                cp = c & 0x07U;
                len = 4U;
            }
            {
                uint32_t i;
                for (i = 1U; i < len; i++) {
                    cp = (cp << 6) | (((unsigned char)p[i]) & 0x3FU);
                }
            }

            total++;
            {
                lv_font_glyph_dsc_t dsc;

                if (lv_font_get_glyph_dsc(f, &dsc, cp, 0)) {
                    resolved++;
                    /* Confirm the glyph has real pixels, not just a descriptor.
                     *
                     * This check exists because the previous version only asked
                     * whether a descriptor resolved, and that answered "22/22"
                     * while every hanzi drew as nothing on screen: the bitmap
                     * index had wrapped past uint16_t, so the descriptor was
                     * valid but pointed at unrelated bytes. Asking for the
                     * decoded bitmap and counting set pixels is the difference
                     * between "the font claims to have it" and "there is ink".
                     *
                     * A real draw_buf is required. lv_font_get_glyph_bitmap()
                     * force-clears req_raw_bitmap before dispatch, so it always
                     * decodes into draw_buf->data; passing NULL dereferences NULL
                     * and hangs the boot (observed at cp=0x5728 on hardware).
                     * Decoding is also the honest test: it is the same path the
                     * renderer takes, so a wrapped bitmap_index shows up as an
                     * empty or garbage result here rather than on the panel.
                     */
                    {
                        uint32_t bits = (uint32_t)dsc.box_w *
                                        (uint32_t)dsc.box_h;
                        uint32_t nonzero = 0U;
                        uint32_t k;
                        lv_draw_buf_t *db;

                        db = lv_draw_buf_create((uint32_t)dsc.box_w,
                                                (uint32_t)dsc.box_h,
                                                LV_COLOR_FORMAT_A8, 0);
                        if (db != NULL) {
                            const uint8_t *bmp =
                                (const uint8_t *)lv_font_get_glyph_bitmap(&dsc, db);

                            if (bmp != NULL) {
                                /* Decoded to A8: one byte per pixel. */
                                for (k = 0U; k < bits; k++) {
                                    if (bmp[k] != 0U) {
                                        nonzero++;
                                    }
                                }
                            }
                            lv_draw_buf_destroy(db);
                        }
                        if (nonzero == 0U) {
                            IM_LOGE("CHAT|glyph cp=0x%04lx resolved but drew "
                                    "nothing (w=%d h=%d)",
                                    (unsigned long)cp, (int)dsc.box_w,
                                    (int)dsc.box_h);
                            empty_bitmaps++;
                        } else {
                            ink_glyphs++;
                        }
                    }
                }
            }
            p += len;
        }
        IM_LOGI("CHAT|font glyphs %lu/%lu resolved, %lu with ink, %lu empty "
                "(font=%s)",
                (unsigned long)resolved, (unsigned long)total,
                (unsigned long)ink_glyphs, (unsigned long)empty_bitmaps,
                "lv_font_chat_sc_16");
        if (resolved != total) {
            IM_LOGE("CHAT|font is incomplete: %lu characters would draw as boxes",
                    (unsigned long)(total - resolved));
        }
        /* A resolved descriptor with no ink is worse than a missing one: it
         * renders as blank rather than a box, so the screen looks empty with no
         * clue why. This is the line that would have caught the bitmap_index
         * overflow that hid every hanzi. */
        if (empty_bitmaps != 0U) {
            IM_LOGE("CHAT|font has %lu glyphs with no pixels; text will be blank",
                    (unsigned long)empty_bitmaps);
        }
    }

    IM_LOGI("CHAT|BUILD|%s", CHAT_BUILD_ID);
    IM_LOGI("CHAT|ready");
#ifdef LLM_INSTALL_FACTORY_SHARD
    extern int chat_dual_install(void);
    if(chat_dual_install())IM_LOGE("INSTALL|shard|FAIL");
    else IM_LOGI("INSTALL|shard|PASS");
#endif
#ifdef LLM_STORAGE_LIMIT
    chat_storage_limit();
#endif
#ifdef LLM_IO_BENCH
    chat_io_bench();
#endif
#ifdef CHAT_REVIEW_SELFTEST
    review_selftest();
#endif

    /* Put one line of Chinese into the transcript at boot.
     *
     * Without this the transcript is empty, so a region-level pixel check of the
     * conversation area can only ever report "no bright pixels" -- which is the
     * correct answer for an empty widget and tells us nothing about whether
     * glyphs reach the panel. Writing a known string first makes the check
     * meaningful: zero bright pixels after this line means the text genuinely
     * failed to render, not that there was nothing to render.
     */
#ifdef CHAT_DIAGNOSTICS
    chat_ui_add_user("显示测试：在全球范围内拥有庞大影响的国家。");
#endif

    last_tick = sys_time_get_ms();
    {
        uint32_t last_beat = last_tick;
        uint32_t frames = 0U;

        for (;;) {
            uint32_t now = sys_time_get_ms();

            if (now != last_tick) {
                lv_tick_inc(now - last_tick);
                last_tick = now;
            }

            lv_timer_handler();
            frames++;
            chat_ui_tick();

            /* Heartbeat. Without it a black-but-alive screen and a rendering
             * screen look identical over serial, and "panel ok" only proves
             * bring-up. This line also samples the framebuffer the DPU scans
             * out: non-black pixels and distinct colours prove that pixels
             * actually reached the panel memory, which no bring-up log can.
             *
             * The sample is strided (not every pixel) so it costs microseconds
             * and cannot perturb the render loop it is measuring. */
#ifdef CHAT_DIAGNOSTICS
            if ((now - last_beat) >= 5000U) {
                const uint8_t *fb = lv_port_panel_get_mem();
                uint32_t bpf = lv_port_panel_get_bytes_per_frame();
                uint32_t px_sampled = 0U;
                uint32_t px_nonblack = 0U;
                uint32_t centre_rgb = 0U;
                uint32_t brightest_rgb = 0U;
                uint32_t luma_min = 255U;
                uint32_t luma_max = 0U;

                if ((fb != NULL) && (bpf >= 4U)) {
                    /* Sample every 256th pixel and track luma extremes as well
                     * as the count. Non-black alone only proves the background
                     * was painted; a screen carrying text and buttons must also
                     * show a wide luma spread, because glyphs are light on
                     * dark. Reporting min/max luma makes "rendered widgets"
                     * distinguishable from "filled with one colour". */
                    uint32_t step = 256U * 4U;
                    uint32_t i;
                    uint32_t mid = ((bpf / 4U) / 2U) * 4U;

                    for (i = 0U; (i + 4U) <= bpf; i += step) {
                        uint32_t p = (uint32_t)fb[i] | ((uint32_t)fb[i + 1] << 8)
                                     | ((uint32_t)fb[i + 2] << 16)
                                     | ((uint32_t)fb[i + 3] << 24);
                        uint32_t r = (p >> 16) & 0xFFU;
                        uint32_t g = (p >> 8) & 0xFFU;
                        uint32_t b = p & 0xFFU;
                        uint32_t luma = (r * 299U + g * 587U + b * 114U) / 1000U;

                        px_sampled++;
                        if ((p & 0x00FFFFFFU) != 0U) {
                            px_nonblack++;
                        }
                        if (luma < luma_min) {
                            luma_min = luma;
                        }
                        if (luma > luma_max) {
                            luma_max = luma;
                            brightest_rgb = p;
                        }
                    }
                    if ((mid + 4U) <= bpf) {
                        memcpy(&centre_rgb, fb + mid, 4U);
                    }

                    /* Count bright pixels inside the transcript region.
                     *
                     * The whole-screen scan samples every 256th pixel, which is
                     * far too sparse to tell "the panel is painted" from "the
                     * text is drawn". A hanzi at 16 px is roughly 200 pixels, so
                     * a region-level count over the transcript area is the only
                     * way to answer "is Chinese on the screen" from serial.
                     *
                     * Region: the transcript textarea, y from 58 to about 700,
                     * x from 18 to 462. Counting pixels lighter than the
                     * background surface (0x181C22, luma ~27) separates glyphs
                     * from the empty bubble. */
                    {
                        uint32_t row;
                        uint32_t col;
                        uint32_t bright = 0U;
                        uint32_t rows_n = 0U;
                        uint32_t cols_n = 0U;
                        uint32_t bpl_local = bpf / 854U;

                        for (row = 60U; (row < 640U) && (bpl_local != 0U); row += 2U) {
                            const uint8_t *line = fb + (uint32_t)row * bpl_local;

                            rows_n++;
                            for (col = 18U; col < 462U; col += 2U) {
                                uint32_t off = col * 4U;
                                uint32_t p2;
                                uint32_t l2;

                                p2 = (uint32_t)line[off] |
                                     ((uint32_t)line[off + 1] << 8) |
                                     ((uint32_t)line[off + 2] << 16);
                                l2 = (((p2 >> 16) & 0xFFU) * 299U +
                                      (((p2 >> 8) & 0xFFU) * 587U) +
                                      ((p2 & 0xFFU) * 114U)) / 1000U;
                                if (l2 > 120U) {
                                    bright++;
                                }
                                cols_n++;
                            }
                        }
                        IM_LOGI("CHAT|transcript bright=%lu of %lu px "
                                "(rows=%lu cols=%lu)",
                                (unsigned long)bright,
                                (unsigned long)cols_n,
                                (unsigned long)rows_n, (unsigned long)cols_n);
                    }
                }
                IM_LOGI("CHAT|alive frames=%lu sampled=%lu nonblack=%lu "
                        "luma=%lu..%lu bright=%08lx centre=%08lx",
                        (unsigned long)frames, (unsigned long)px_sampled,
                        (unsigned long)px_nonblack,
                        (unsigned long)luma_min, (unsigned long)luma_max,
                        (unsigned long)brightest_rgb,
                        (unsigned long)centre_rgb);
                last_beat = now;
            }

#else
            if (now - last_beat >= 5000U) {
                IM_LOGI("CHAT|alive frames=%lu", (unsigned long)frames);
                last_beat = now;
            }
#endif

        if(chat_ui_take_engine_request()) {pending_action=2;chat_task_stop();}
        if(chat_ui_take_clear_request() && pending_action!=2) {pending_action=1;chat_task_stop();}
        if(pending_action && chat_task_quiesce(0)==0) {
            if(pending_action==2) {
                int next=(s_engine_idx+1)%2;
                IM_LOGI("CHAT|switch engine -> %d",next);
                if(start_engine(next)==0)chat_ui_clear();
                chat_ui_set_engine(s_engine?s_engine->name:"no engine");
                if(s_engine)chat_task_set_engine(s_engine);
            } else if(chat_task_new_conversation()==0)chat_ui_clear();
            pending_action=0;
        }

            os_msleep(CHAT_UI_PERIOD);
        }
    }

idle:
    for (;;) {
        os_msleep(1000U);
    }
}

int main(void)
{
    thread_ptr_t th = os_thread_create("chat_ui", CHAT_UI_STACK,
                                       chat_main_thread, NULL);

    if (th == NULL) {
        IM_LOGE("CHAT|ui thread create failed");
        return -1;
    }
    return 0;
}
