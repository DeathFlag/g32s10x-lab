/**
 * @file usb_display_touch.c
 * @brief GT9xx 触摸 -> USB HID vendor 报表上报。
 *
 * 报文格式（6 字节，与 PC 端 usb_display_host.py 对应）：
 *   [0] flags    bit0=按下
 *   [1] mode     0=指针模式，1=滚轮模式
 *   [2] wheel    有符号步进（mode=1 时有效）
 *   [3..4] x     小端，0..32767，按面板宽度归一化
 *   [5..6] y     小端，0..32767，按面板高度归一化
 *
 * 注意：上面标注的下标是「剥离 report ID 之后」的布局，实际 6 字节是
 *   [flags][mode][x_lo][x_hi][y_lo][y_hi]，滚轮模式下 [2] 被解释为步进。
 *
 * 旧协议由 PC 反算，标准 HID 仅在输入路由中旋转一次，
 * 同时把主机下发的旋转角记在核心状态里便于排查。
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "im_config.h"
#include "im_error.h"
#include "im_log.h"
#include "im_time.h"
#include "os/os.h"

#include "usb_display.h"
#include "usb_display_hub.h"
#include "usb_display_input.h"
#include "usb_display_uac_compat.h"
#include USB_DISPLAY_UAC_HEADER

#if defined(CONFIG_DEVICE_TOUCH_GT9XX)

#include "board_touch.h"
#include "im_input.h"

#define USB_DISPLAY_TOUCH_STACK_BYTES   6144U
#define USB_DISPLAY_TOUCH_POLL_MS       5U
#define USB_DISPLAY_TOUCH_REPORT_PERIOD_MS 8U
/* At most 300 ms are deferred by the edge detector. Store the same reports
 * the HID path would have sent at its normal 8 ms cadence. */
#define USB_DISPLAY_EDGE_REPORTS 40U

static thread_ptr_t s_touch_thread;
static volatile bool s_touch_stop;
static volatile bool s_touch_running;
static uint16_t s_panel_w = 1U;
static uint16_t s_panel_h = 1U;

static uint16_t usb_display_norm(int32_t value, uint16_t extent)
{
    int32_t clamped;
    uint32_t span;

    if (extent <= 1U) {
        return 0U;
    }
    span = (uint32_t)(extent - 1U);
    clamped = (value < 0) ? 0 : value;
    if ((uint32_t)clamped > span) {
        clamped = (int32_t)span;
    }
    return (uint16_t)(((uint32_t)clamped * USB_DISPLAY_HID_LOGICAL_MAX) / span);
}

static void usb_display_touch_report(bool pressed, int32_t x, int32_t y)
{
    uint8_t report[USB_DISPLAY_HID_REPORT_LEN];
    uint16_t nx = usb_display_norm(x, s_panel_w);
    uint16_t ny = usb_display_norm(y, s_panel_h);

    report[0] = pressed ? 0x01U : 0x00U;
    report[1] = 0x00U;                       /* 指针模式 */
    report[2] = (uint8_t)(nx & 0xFFU);
    report[3] = (uint8_t)((nx >> 8) & 0xFFU);
    report[4] = (uint8_t)(ny & 0xFFU);
    report[5] = (uint8_t)((ny >> 8) & 0xFFU);

    hub_input_panel(report);
}

static void usb_display_touch_thread(void *data)
{
    im_input_handle_t *handle;
    im_input_event_t ev;
    bool last_pressed = false;
    int32_t last_x = 0;
    int32_t last_y = 0;
    uint32_t last_sent_ms = 0U;
    int32_t sent_x=0,sent_y=0;
    uint32_t sample_at=0;
    struct { int32_t x,y; } deferred[USB_DISPLAY_EDGE_REPORTS];
    unsigned queued=0;
    uint32_t deferred_at=0;

    (void)data;

    handle = im_input_open(BOARD_TOUCH_INPUT_NAME);
    if (handle == NULL) {
        IM_LOGE("usb_display: cannot open touch device %s", BOARD_TOUCH_INPUT_NAME);
        s_touch_running = false;
        return;
    }
    IM_LOGI("usb_display: touch ready");

    while (!s_touch_stop) {
        error_code_t ret = im_input_read(handle, &ev, USB_DISPLAY_TOUCH_POLL_MS);

        hub_input_tick();
        bool sample=ret==IM_OK;
        if (sample && ev.id!=0U) continue;
        if (!sample && !queued) continue;
        bool pressed=!sample||(ev.pos.x>=0&&ev.pos.y>=0);
        if(sample&&pressed){last_x=ev.pos.x;last_y=ev.pos.y;sample_at=sys_time_get_ms();}
        if(!sample && sys_time_get_ms()-sample_at>=1500U){queued=0;continue;}

        usb_hub_touch_route_t route=usb_hub_route_touch(pressed,last_x,last_y);
        uint32_t now=sys_time_get_ms();
        if(route==USB_HUB_TOUCH_WAIT){
            if(sample&&queued<USB_DISPLAY_EDGE_REPORTS&&
               (!queued||(uint32_t)(now-deferred_at)>=USB_DISPLAY_TOUCH_REPORT_PERIOD_MS)){
                deferred[queued].x=last_x;
                deferred[queued++].y=last_y;
                deferred_at=now;
            }
            continue;
        }
        if(route==USB_HUB_TOUCH_LOCAL){
            queued=0;
            if (last_pressed) {
                usb_display_touch_report(false, last_x, last_y);
                last_pressed = false;
            }
            continue;
        }

        if(queued){
            if(gadget_hid_get_connect_status()>0){
                for(unsigned i=0;i<queued;i++)
                    usb_display_touch_report(true,deferred[i].x,deferred[i].y);
                last_pressed=true;
                sent_x=deferred[queued-1].x;sent_y=deferred[queued-1].y;
                last_sent_ms=deferred_at;
            }
            queued=0;
        }
        if(!pressed){
            if(last_pressed){
                /* Include the final sub-period movement before the lift. */
                if(last_x!=sent_x||last_y!=sent_y)usb_display_touch_report(true,last_x,last_y);
                usb_display_touch_report(false,last_x,last_y);
            }
            last_pressed=false;
            continue;
        }
        if (gadget_hid_get_connect_status() <= 0) {
            continue;                        /* 主机没在听，别往端点里塞 */
        }

        /*
         * 按下/抬起立即上报；移动按 8 ms 节流，避免把 HID 端点灌满
         * （每个报表 6 字节，USB 每帧最多一个中断传输）。
         */
        if (!last_pressed) {
            usb_display_touch_report(true, last_x, last_y);
            last_pressed = true;
            sent_x=last_x;sent_y=last_y;last_sent_ms=now;
        } else {
            if (sample&&(now-last_sent_ms)>=USB_DISPLAY_TOUCH_REPORT_PERIOD_MS) {
                usb_display_touch_report(true, last_x, last_y);
                sent_x=last_x;sent_y=last_y;last_sent_ms=now;
            }
        }
    }

    if (last_pressed) {
        usb_display_touch_report(false, last_x, last_y);
    }
    (void)im_input_close(handle);
    s_touch_running = false;
    IM_LOGI("usb_display: touch thread exit");
}

error_code_t usb_display_touch_start(void)
{
    error_code_t ret;

    if (s_touch_running) {
        return IM_OK;
    }

    ret = board_touch_init();
    if (ret != IM_OK) {
        IM_LOGW("usb_display: board_touch_init failed ret=%d (no touch)", (int)ret);
        return ret;
    }

    s_touch_stop = false;
    s_touch_running = true;
    s_touch_thread = os_thread_create("usb_disp_tp",
                                      USB_DISPLAY_TOUCH_STACK_BYTES,
                                      usb_display_touch_thread,
                                      NULL);
    if (s_touch_thread == NULL) {
        IM_LOGE("usb_display: touch thread create failed");
        s_touch_running = false;
        board_touch_deinit();
        return IM_ERR_NO_MEMORY;
    }

    return IM_OK;
}

void usb_display_touch_stop(void)
{
    if (!s_touch_running) {
        return;
    }

    s_touch_stop = true;
    if (s_touch_thread != NULL) {
        (void)os_thread_join(s_touch_thread, NULL);
        s_touch_thread = NULL;
    }
    board_touch_deinit();
}

void usb_display_touch_set_panel(uint16_t w, uint16_t h)
{
    if ((w != 0U) && (h != 0U)) {
        s_panel_w = w;
        s_panel_h = h;
    }
}

#else  /* !CONFIG_DEVICE_TOUCH_GT9XX */

error_code_t usb_display_touch_start(void)
{
    return IM_OK;
}

void usb_display_touch_stop(void)
{
}

void usb_display_touch_set_panel(uint16_t w, uint16_t h)
{
    (void)w;
    (void)h;
}

#endif
