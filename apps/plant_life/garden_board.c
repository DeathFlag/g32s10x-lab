/**
 * @file garden_board.c
 * @brief 板级接入：TFT050 面板 + GT9xx 触摸 + SD 卡 + 单调时钟。
 *
 * 参照 app/anime_gen/board.c 的既有验证流程：
 *   lcd_tft050_v30a05t_set_pins -> DPU RGB565 -> lv_init ->
 *   board_touch_init -> im_input_open -> 自建 indev
 */
#include "garden_board.h"

#include "im_config.h"
#include "im_error.h"
#include "im_input.h"
#include "im_log.h"
#include "im_time.h"
#include "im_touch.h"
#include "lcd_tft050_v30a05t.h"
#include "fb_dpu.h"
#include "lvgl.h"
#include "os/os.h"

#if defined(CONFIG_DRIVER_DTRNG)
#include "hal_cpm.h"
#include "hal_dtrng.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#if defined(CONFIG_BSP_BOARD) || defined(CONFIG_BOARD_G32S107_EVB)
#include "board_pins.h"
#include "board_lcd.h"
#include "board_touch.h"
#endif

#if defined(CONFIG_MIDDLEWARE_MSC)
#include "board_msc.h"
#include "im_msc.h"
#include "im_msc_device.h"
#endif

static im_input_handle_t *s_touch;
static int s_sd_ready;
static uint32_t s_last_tick_us;
static unsigned s_entropy_reads, s_entropy_failures;
static uint32_t s_read_frame;
static uint32_t *s_diag_pixels;
static lcd_panel_t s_habitat_panel;
static fb_handle_t *s_fb;
static fb_info_t s_fb_info;
/* 触摸事件计数与最后一次坐标：用来在没有人手按键的情况下证明触摸链路通。 */
static volatile uint32_t s_touch_events;
static volatile int16_t s_touch_last_x;
static volatile int16_t s_touch_last_y;

static lv_display_t *s_display;
static uint8_t *s_direct[2];
static int s_pending=-1;
static int s_pan_fault;
static unsigned s_presented, s_present_fail, s_pan_us, s_input_us, s_touch_us;
static unsigned s_waiting_input_us, s_submitted_input_us;
enum { SAMPLE_COUNT=128 };
static unsigned s_touch_samples, s_frame_samples, s_last_present_us;
static unsigned s_touch_history[SAMPLE_COUNT], s_frame_history[SAMPLE_COUNT];
static struct {
    uint16_t x, y;
    uint8_t pressed, queued;
} synthetic;
static unsigned s_panel_slot, s_refresh_us;
static int s_panel_status;

static void display_worker(void *unused)
{
    (void)unused;
    for(;;){
        int frame=__atomic_load_n(&s_pending,__ATOMIC_ACQUIRE);
        if(frame<0){os_msleep(1U);continue;}
        if(__atomic_load_n(&s_pan_fault,__ATOMIC_ACQUIRE)){
            __atomic_store_n(&s_pending,-1,__ATOMIC_RELEASE);
            continue;
        }
        uint32_t start=garden_board_us();
        error_code_t rc=fb_pan_display(s_fb,(uint32_t)frame);
        __atomic_store_n(&s_pan_us,garden_board_us()-start,__ATOMIC_RELAXED);
        __atomic_store_n(&s_panel_status,(int)rc,__ATOMIC_RELAXED);
        if(rc==IM_OK){
            __atomic_store_n(&s_panel_slot,(unsigned)frame,__ATOMIC_RELAXED);
            unsigned now=garden_board_us();
            if(s_submitted_input_us){
                unsigned latency=now-s_submitted_input_us;
                unsigned count=__atomic_load_n(&s_touch_samples,__ATOMIC_RELAXED);
                __atomic_store_n(&s_touch_history[count%SAMPLE_COUNT],latency,__ATOMIC_RELAXED);
                __atomic_store_n(&s_touch_samples,count+1U,__ATOMIC_RELEASE);
                __atomic_store_n(&s_touch_us,latency,__ATOMIC_RELAXED);
            }
            if(s_last_present_us && now-s_last_present_us<250000U){
                unsigned count=__atomic_load_n(&s_frame_samples,__ATOMIC_RELAXED);
                __atomic_store_n(&s_frame_history[count%SAMPLE_COUNT],now-s_last_present_us,__ATOMIC_RELAXED);
                __atomic_store_n(&s_frame_samples,count+1U,__ATOMIC_RELEASE);
            }
            s_last_present_us=now;
            __atomic_add_fetch(&s_presented,1U,__ATOMIC_RELEASE);
            lv_display_flush_ready(s_display);
        }else{
            __atomic_store_n(&s_pan_fault,1,__ATOMIC_RELEASE);
            __atomic_add_fetch(&s_present_fail,1U,__ATOMIC_RELEASE);
        }
        __atomic_store_n(&s_pending,-1,__ATOMIC_RELEASE);
    }
}

static void display_flush(lv_display_t *display,const lv_area_t *area,uint8_t *pixels)
{
    (void)area;
    if(__atomic_load_n(&s_pan_fault,__ATOMIC_ACQUIRE)){
        __atomic_add_fetch(&s_present_fail,1U,__ATOMIC_RELAXED);
        return;
    }
    if(!lv_display_flush_is_last(display)){lv_display_flush_ready(display);return;}
    int frame=pixels==s_direct[0]?0:pixels==s_direct[1]?1:-1;
    if(frame<0 || __atomic_load_n(&s_pending,__ATOMIC_ACQUIRE)>=0){
        __atomic_add_fetch(&s_present_fail,1U,__ATOMIC_RELAXED);
        lv_display_flush_ready(display);
        return;
    }
    s_submitted_input_us=s_waiting_input_us;
    s_waiting_input_us=0;
    __atomic_store_n(&s_pending,frame,__ATOMIC_RELEASE);
}

static void display_wait(lv_display_t *display)
{
    (void)display;
    while(__atomic_load_n(&s_pending,__ATOMIC_ACQUIRE)>=0)os_msleep(1U);
}

unsigned garden_board_front_frame(void){return __atomic_load_n(&s_panel_slot,__ATOMIC_ACQUIRE);}
unsigned garden_board_presented(void){return __atomic_load_n(&s_presented,__ATOMIC_ACQUIRE);}
unsigned garden_board_scan_count(void)
{
    uint64_t count=0;
    if(s_fb)(void)fb_get_frame_end_count(s_fb,&count);
    return (unsigned)count;
}
unsigned garden_board_present_errors(void){return __atomic_load_n(&s_present_fail,__ATOMIC_RELAXED);}
unsigned garden_board_pan_us(void){return __atomic_load_n(&s_pan_us,__ATOMIC_RELAXED);}
void garden_board_note_input(void)
{
    if(s_input_us && !s_waiting_input_us)s_waiting_input_us=s_input_us;
}
unsigned garden_board_touch_us(void){return __atomic_load_n(&s_touch_us,__ATOMIC_RELAXED);}
static unsigned percentile95(unsigned *ring, unsigned total)
{
    unsigned values[SAMPLE_COUNT];
    unsigned count=total<SAMPLE_COUNT?total:SAMPLE_COUNT;
    for(unsigned i=0;i<count;i++){
        unsigned sample=__atomic_load_n(&ring[i],__ATOMIC_RELAXED);
        unsigned at=i;
        while(at && values[at-1U]>sample){values[at]=values[at-1U];at--;}
        values[at]=sample;
    }
    return count?values[(count*95U+99U)/100U-1U]:0;
}

void garden_board_touch_metrics(uint32_t *samples, uint32_t *p95, uint32_t *frame_p95)
{
    unsigned touches=__atomic_load_n(&s_touch_samples,__ATOMIC_ACQUIRE);
    unsigned frames=__atomic_load_n(&s_frame_samples,__ATOMIC_ACQUIRE);
    *samples=touches;
    *p95=percentile95(s_touch_history,touches);
    *frame_p95=percentile95(s_frame_history,frames);
}

int garden_board_busy(void){return __atomic_load_n(&s_pending,__ATOMIC_ACQUIRE)>=0;}
void garden_board_refresh(void)
{
    if(!s_display || garden_board_busy() ||
       __atomic_load_n(&s_pan_fault,__ATOMIC_ACQUIRE))return;
    unsigned previous=garden_board_front_frame();
    unsigned start=garden_board_us();
    lv_refr_now(s_display);
    if(garden_board_busy() || garden_board_front_frame()!=previous)
        s_refresh_us=garden_board_us()-start;
}
unsigned garden_board_refresh_us(void){return s_refresh_us;}
int garden_board_present_status(void){return __atomic_load_n(&s_panel_status,__ATOMIC_RELAXED);}

int garden_board_inject_touch(uint16_t x, uint16_t y, int pressed)
{
    if(x>=GARDEN_WIDTH || y>=GARDEN_HEIGHT || synthetic.queued)return -1;
    synthetic.x=x;
    synthetic.y=y;
    synthetic.pressed=pressed!=0;
    synthetic.queued=1;
    return 0;
}

/* 触摸读取：把 im_input 事件翻译成 LVGL 指针状态。 */
static void garden_touch_read(lv_indev_t *indev, lv_indev_data_t *data)
{
    static lv_indev_state_t held = LV_INDEV_STATE_RELEASED;
    static lv_point_t point;
    im_input_event_t ev;

    (void)indev;
    data->continue_reading = (s_touch && im_input_read(s_touch, &ev, 0U) == IM_OK)
                                 ? true
                                 : false;
    if(synthetic.queued && !data->continue_reading){
        point.x=synthetic.x;
        point.y=synthetic.y;
        held=synthetic.pressed?LV_INDEV_STATE_PRESSED:LV_INDEV_STATE_RELEASED;
        synthetic.queued=0;
        s_input_us=garden_board_us();
        s_touch_events++;
        s_touch_last_x=(int16_t)point.x;
        s_touch_last_y=(int16_t)point.y;
    }
    if (data->continue_reading) {
        held = im_touch_event_is_release(&ev) ? LV_INDEV_STATE_RELEASED
                                              : LV_INDEV_STATE_PRESSED;
        point.x = (int32_t)ev.pos.x;
        point.y = (int32_t)ev.pos.y;
        s_touch_events++;
        s_input_us=garden_board_us();
        s_touch_last_x = (int16_t)ev.pos.x;
        s_touch_last_y = (int16_t)ev.pos.y;
    }
    data->point = point;
    data->state = held;
}

int garden_board_init(void)
{
    const lcd_tft050_v30a05t_pin_config_t pins = {
        .rst = BOARD_LCD_RST,
        .pwr = BOARD_LCD_PWREN
    };

    lcd_tft050_v30a05t_set_pins(&pins);
    s_habitat_panel=*lcd_tft050_v30a05t_get_panel();
    s_habitat_panel.default_fb_format=FB_PIXEL_FORMAT_RGB565;
    error_code_t rc=fb_dpu_register(&s_habitat_panel);
    if(rc!=IM_OK && rc!=IM_ERR_ALREADY_REGISTERED)return -1;
    rc=fb_open("fb0",&s_fb);
    if(rc!=IM_OK)return -1;
    if(fb_enable(s_fb)!=IM_OK || fb_get_info(s_fb,&s_fb_info)!=IM_OK){
        IM_LOGE("GARDEN LCD init failed");
        (void)fb_close(s_fb);
        return -1;
    }
    const uint32_t stride=s_fb_info.bytes_per_line;
    const uint32_t bytes=s_fb_info.bytes_per_frame;
    s_direct[0]=s_fb_info.fb_mem;
    if(!s_direct[0] || s_fb_info.frame_count<2U || s_fb_info.format!=FB_PIXEL_FORMAT_RGB565 ||
       s_fb_info.width!=GARDEN_WIDTH || s_fb_info.height!=GARDEN_HEIGHT ||
       stride<GARDEN_WIDTH*2U || bytes<stride*GARDEN_HEIGHT){
        IM_LOGE("GARDEN invalid framebuffer format=%u stride=%u",(unsigned)s_fb_info.format,(unsigned)stride);
        (void)fb_close(s_fb);
        return -1;
    }
    s_direct[1]=s_direct[0]+bytes;
    if(board_lcd_backlight_set(true)!=IM_OK){(void)fb_close(s_fb);return -1;}
    lv_init();
    s_display=lv_display_create(GARDEN_WIDTH,GARDEN_HEIGHT);
    if(!s_display)return -1;
    lv_display_set_color_format(s_display,LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers_with_stride(s_display,s_direct[0],s_direct[1],bytes,stride,LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(s_display,display_flush);
    lv_display_set_flush_wait_cb(s_display,display_wait);
    /* LVGL 9 依赖：lv_display_create() 成功即创建该显示的 refr_timer；
     * lv_refr_now() 直接以该 timer 对象调用 lv_display_refr_timer()，
     * 不经过 timer_cb，因此不能删除定时器，否则手工刷新会失效。
     * lv_timer_pause(lv_timer_t *) 与 lv_timer_cb_t 签名一致：这里仅把
     * 自动刷新回调换成自暂停，使 LV_EVENT_REFR_REQUEST 在同轮唤醒
     * refr_timer 时只再次暂停而不会绕过 garden_board_refresh() 门禁。 */
    lv_timer_set_cb(lv_display_get_refr_timer(s_display), lv_timer_pause);
    if(!os_thread_create("habitat_lcd",6144,display_worker,NULL))return -1;
    IM_LOGI("GARDEN direct RGB565 stride=%u buffers=%u",(unsigned)stride,(unsigned)s_fb_info.frame_count);
    if (board_touch_init() == IM_OK) {
        s_touch = im_input_open(BOARD_TOUCH_INPUT_NAME);
    }
    {
        lv_indev_t *dev = lv_indev_create();
        lv_indev_set_type(dev, LV_INDEV_TYPE_POINTER);
        lv_indev_set_read_cb(dev, garden_touch_read);
        lv_timer_set_period(lv_indev_get_read_timer(dev), 12);
    }
    s_last_tick_us = (uint32_t)sys_time_get_us();
    IM_LOGI("GARDEN board ready %dx%d touch=%d",
            (int)lv_display_get_horizontal_resolution(NULL),
            (int)lv_display_get_vertical_resolution(NULL),
            s_touch ? 1 : 0);

    {
        struct stat st;
        /* SD 卡不会自己出现：必须先注册 MSC 控制器再启动，否则 /mscblk1p0
         * 永远不存在，存档会静默退化成「没有卡」。 */
#if defined(CONFIG_MIDDLEWARE_MSC)
        {
            error_code_t mret = board_msc_register_devices();
            if (mret == IM_OK) {
                mret = im_msc_device_start(1U);
            }
            IM_LOGI("GARDEN msc start=%d", (int)mret);
        }
#endif
        /* 卡枚举与文件系统挂载在另一个线程完成，给它一点时间。 */
        for (int i = 0; i < 20; i++) {
            if (stat("/mscblk1p0", &st) == 0) {
                break;
            }
            os_msleep(100U);
        }
        s_sd_ready = (stat("/mscblk1p0", &st) == 0) ? 1 : 0;
        IM_LOGI("GARDEN sd ready=%d", s_sd_ready);
    }
    return 0;
}

void garden_board_tick(void)
{
    uint32_t now = (uint32_t)sys_time_get_us();
    uint32_t delta = now - s_last_tick_us;
    uint32_t elapsed_ms=delta/1000U;
    s_last_tick_us+=elapsed_ms*1000U;
    lv_tick_inc(elapsed_ms);
}

uint32_t garden_board_loop(void)
{
    uint32_t start = (uint32_t)sys_time_get_us();
    lv_timer_pause(lv_display_get_refr_timer(s_display));
    (void)lv_timer_handler();
    return (uint32_t)sys_time_get_us() - start;
}

uint32_t garden_board_us(void)
{
    return (uint32_t)sys_time_get_us();
}

int garden_board_entropy(uint32_t *word)
{
    if(!word)return -IM_ERR_INVALID_PARAM;

    error_code_t result=IM_ERR_UNSUPPORTED;
#if defined(CONFIG_DRIVER_DTRNG)
    hal_dtrng_init_t init;
    uint32_t sample;
    result=hal_dtrng_init_config_default(&init);
    if(result==IM_OK)result=hal_cpm_clk_enable(HAL_CPM_ID_GATE_DTRNG);
    if(result==IM_OK){
        result=hal_dtrng_init(DTRNG,&init);
        if(result==IM_OK){
            /* The HAL's ready poll is bounded by HAL_DTRNG_TIMEOUT_US. */
            result=hal_dtrng_random_get(DTRNG,&sample);
            (void)hal_dtrng_deinit(DTRNG);
        }
        (void)hal_cpm_clk_disable(HAL_CPM_ID_GATE_DTRNG);
        if(result==IM_OK)*word=sample;
    }
#endif
    if(result==IM_OK)__atomic_add_fetch(&s_entropy_reads,1U,__ATOMIC_RELAXED);
    else __atomic_add_fetch(&s_entropy_failures,1U,__ATOMIC_RELAXED);
    return -(int)result;
}

void garden_board_entropy_counts(unsigned *success,unsigned *failure)
{
    *success=__atomic_load_n(&s_entropy_reads,__ATOMIC_RELAXED);
    *failure=__atomic_load_n(&s_entropy_failures,__ATOMIC_RELAXED);
}

void garden_board_sleep_ms(uint32_t ms)
{
    os_msleep(ms);
}

int garden_board_sd_ready(void)
{
    return s_sd_ready;
}

uint32_t garden_board_touch_events(void)
{
    return s_touch_events;
}

void garden_board_touch_last(int16_t *x, int16_t *y)
{
    if (x) *x = s_touch_last_x;
    if (y) *y = s_touch_last_y;
}

static uint32_t expand_pixel(uint16_t pixel)
{
    uint32_t r=(pixel>>11)&31U,g=(pixel>>5)&63U,b=pixel&31U;
    return 0xff000000U|((r<<3|r>>2)<<16)|((g<<2|g>>4)<<8)|(b<<3|b>>2);
}

static uint16_t *pixel_row(unsigned frame,unsigned y)
{
    uint8_t *base=s_fb_info.fb_mem;
    return (uint16_t *)(base+frame*s_fb_info.bytes_per_frame+y*s_fb_info.bytes_per_line);
}

int garden_board_capture(uint16_t *pixels)
{
    if (!pixels || !s_fb_info.fb_mem || !garden_board_presented()) return -1;
    unsigned frame = garden_board_front_frame();
    for (unsigned y = 0; y < GARDEN_HEIGHT; y++)
        memcpy(pixels + y * GARDEN_WIDTH, pixel_row(frame, y), GARDEN_WIDTH * sizeof(*pixels));
    return 0;
}

int garden_board_read_pixel(uint16_t x,uint16_t y,uint32_t *argb)
{
    if(!s_fb_info.fb_mem || !argb)return -1;
    if(x>=s_fb_info.width || y>=s_fb_info.height || s_read_frame>=s_fb_info.frame_count)return -2;
    *argb=expand_pixel(pixel_row(s_read_frame,y)[x]);
    return 0;
}

void garden_board_select_frame(uint32_t frame){s_read_frame=frame;}
uint32_t garden_board_frame_count(void){return s_fb_info.frame_count;}

/* The shell's one-shot diagnostic keeps its legacy ARGB8888 image format. */
uint8_t *garden_board_framebuffer(void){return (uint8_t *)s_diag_pixels;}

int garden_board_snapshot_frame(void)
{
    if(!s_fb_info.fb_mem || garden_board_busy())return -1;
    if(!s_diag_pixels)s_diag_pixels=malloc((size_t)GARDEN_WIDTH*GARDEN_HEIGHT*sizeof(*s_diag_pixels));
    if(!s_diag_pixels)return -1;
    unsigned frame=garden_board_front_frame();
    for(unsigned y=0;y<GARDEN_HEIGHT;y++){
        const uint16_t *row=pixel_row(frame,y);
        for(unsigned x=0;x<GARDEN_WIDTH;x++)s_diag_pixels[y*GARDEN_WIDTH+x]=expand_pixel(row[x]);
    }
    return 0;
}

int garden_board_present(void)
{
    if(!s_diag_pixels || garden_board_busy() ||
       __atomic_load_n(&s_pan_fault,__ATOMIC_ACQUIRE))return -1;
    unsigned frame=garden_board_front_frame()^1U;
    for(unsigned y=0;y<GARDEN_HEIGHT;y++){
        uint16_t *row=pixel_row(frame,y);
        for(unsigned x=0;x<GARDEN_WIDTH;x++){
            uint32_t argb=s_diag_pixels[y*GARDEN_WIDTH+x];
            row[x]=(uint16_t)(((argb>>8)&0xf800U)|((argb>>5)&0x07e0U)|((argb>>3)&31U));
        }
    }
    error_code_t rc=fb_pan_display(s_fb,frame);
    __atomic_store_n(&s_panel_status,(int)rc,__ATOMIC_RELAXED);
    if(rc==IM_OK)__atomic_store_n(&s_panel_slot,frame,__ATOMIC_RELEASE);
    else{
        __atomic_store_n(&s_pan_fault,1,__ATOMIC_RELEASE);
        __atomic_add_fetch(&s_present_fail,1U,__ATOMIC_RELEASE);
    }
    return (int)rc;
}

int garden_board_sd_prepare(void)
{
    if (!s_sd_ready) {
        return -1;
    }
    (void)mkdir(GARDEN_SD_ROOT, 0755);
    return 0;
}
