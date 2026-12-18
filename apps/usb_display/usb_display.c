/**
 * @file usb_display.c
 * @brief USB 副屏核心：gadget 初始化、协议解析、帧缓冲直出、触摸上报调度。
 *
 * 数据通路：
 *   PC --bulk OUT--> display gadget --> 解析 AF 协议 --> 外部帧缓冲(RGB565/XRGB8888)
 *                                                    --> fb_pan_display() --> DPU --> DSI --> 屏
 *   GT9xx --> input 事件 --> HID vendor report --bulk IN--> PC
 *
 * 帧缓冲由 fb_set_config() 注册为外部图层。
 * 480×854 的 RGB565 帧占 819840 字节，ARGB8888 帧占 1639680 字节。
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "im_config.h"
#include "im_error.h"
#include "im_log.h"
#include "im_time.h"
#include "im_cache.h"
#include "fb.h"
#include "hal_dpu.h"
#include "os/os.h"
#include "usb/usb.h"
#include "usb_display_uac_compat.h"
#include USB_DISPLAY_UAC_HEADER
#include "im_shell.h"

#include "usb_display.h"
#include "usb_display_frame.h"
#include "usb_display_osd.h"
#include "usb_display_perf.h"
#include "usb_display_hub.h"
#include "usb_display_input.h"
#include "ui/hub_theme.h"
#include "usb_display_audio.h"
#include "newlib_port.h"
#ifdef HUB_BENCH
#include "usb_display_bench.h"
#endif

#include "FreeRTOS.h"
#include "task.h"
#include "portable.h"
#include "semphr.h"

#if defined(CONFIG_MIDDLEWARE_JPEGD)
#include "im_jpegd.h"
#endif

#if defined(CONFIG_DEVICE_LCD_TFT050_V30A05T)
#include "board_lcd.h"
#endif

/* EDID / 私有描述符，定义在 usb_display_blobs.c。 */
extern const struct display_edid g_usb_display_edid;
extern const struct display_specific_des g_usb_display_vendor_des;

/* 触摸服务，定义在 usb_display_touch.c。 */
error_code_t usb_display_touch_start(void);
void usb_display_touch_stop(void);

#define USB_DISPLAY_RX_STACK_BYTES      12288U
#define USB_DISPLAY_MEDIA_STACK_BYTES   12288U
#define USB_DISPLAY_RX_TIMEOUT_MS       20U
#define USB_DISPLAY_RX_BATCH_MAX        16U
#define USB_DISPLAY_MAX_BPP             4U

/* 三缓冲：见 ctx 里的说明 */
#define USB_DISPLAY_BUF_COUNT   3U

/* MJPEG 压缩流单帧上限。480x854 q85 4:2:0 实测约 60 KB，留足余量。 */
#define USB_DISPLAY_JPEG_MAX_BYTES      (512U * 1024U)
/* JPEGD NV12 输出的 MCU 对齐单位（见 hal_jpegd_calc_frame_geometry）。 */
#define USB_DISPLAY_JPEGD_ALIGN_W       16U
#define USB_DISPLAY_JPEGD_ALIGN_H       16U

typedef struct {
    uint8_t *data;
    uint32_t size;
    uint32_t sequence;
    uint64_t pan_us;
} usb_display_jpeg_slot_t;

typedef enum {
    MEDIA_NONE,
    MEDIA_COMMAND,
    MEDIA_MUSIC,
    MEDIA_RAW_PAN,
    MEDIA_RECOVER,
    MEDIA_BEGIN_RGB,
    MEDIA_KEEP,
    MEDIA_RECT_PAN
} usb_display_media_call_t;

typedef struct {
    usb_display_media_call_t type;
    const uint8_t *packet;
    uint32_t length;
    uint64_t pan_us;
} usb_display_media_op_t;

typedef struct {
    volatile bool running;
    volatile bool stop;

    thread_ptr_t rx_thread;
    thread_ptr_t media_thread;
    StaticSemaphore_t wake_storage;
    StaticSemaphore_t done_storage;
    SemaphoreHandle_t media_wake;
    SemaphoreHandle_t media_done;
    usb_display_media_op_t media_op;
    error_code_t media_result;
    bool media_stop;
    volatile bool media_busy;
    volatile bool video_fence_required;
    /* One RX publisher. Only synchronous BLANK_ON can open a generation.
     * RX can latch a stop while the media owner is decoding. */
    volatile bool video_open, stop_pending;
    uint32_t video_generation, opened_ms;
    bool committed;

    fb_handle_t *fb;
    fb_info_t fb_info;

    /* 三缓冲。为什么两块不够：
     *
     * hal_dpu_commit_frame() 写的是 FRM_CFG_ADDR = "下一个要处理的描述符"，
     * 硬件在帧边界才切换，所以提交那一刻 DPU 仍在扫旧那块。
     * 两缓冲时 present() 提交完立刻交换 back/front，PC 马上开始写"新 back"
     * —— 而那块正是 DPU 还在扫的。于是当前帧后半段被覆写 -> 水平撕裂。
     *
     * 当前驱动在 fb_pan_display 中等待上一帧 display-end 后提交。
     * 三缓冲本身不提供扫描完成的保证；提交成功也不是本帧扫描完成。 */
    uint8_t *fb_buf[USB_DISPLAY_BUF_COUNT];
    uint8_t  write_idx;      /* 当前正在接收 PC 数据的那块 */
    int8_t   video_scan_idx; /* Keep last submitted video pinned during home. */
    uint32_t fb_buf_cap;     /* 单块容量 */
    uint32_t fb_buf_used;    /* 单块有效字节 */
    uint32_t stride;         /* 行字节 */
    bool     frame_has_data; /* 本帧是否收到过 raw 数据 */

    /* Two RX slots (assembly and latest complete PAN) and one private
     * JPEGD input block exchange pointers under a short critical section.
     * A partial generation cannot overwrite a queued complete JPEG. */
    uint8_t *jpeg_assembly;
    usb_display_jpeg_slot_t jpeg_pending;
    uint8_t *jpeg_decode;
    usb_display_coverage_t jpeg_coverage;
    uint8_t jpeg_map[USB_DISPLAY_JPEG_MAX_BYTES / 8U];
    bool jpeg_bad;
    uint8_t frame_format;
    bool frame_invalid;
    uint32_t rgb_received;
    usb_display_rect_t rect;
    uint32_t frame_sequence, base_sequence;
    uint32_t latest_rgb_sequence;
    bool latest_rgb_valid;
    uint8_t *rgb_base; /* CPU-only undimmed desktop pixels for AUTO rectangles. */
    usb_display_rgb_slot_t rgb_slots[USB_DISPLAY_BUF_COUNT];
    uint32_t nv12_stride;      /* = 对齐后的宽度 */
    uint32_t nv12_uv_offset;   /* UV 平面相对 Y 的偏移 */
    uint32_t nv12_total;       /* 一帧 NV12 总字节 */
    uint32_t yuyv_stride;      /* YUYV 行字节数 = 对齐后宽度 * 2 */
    uint32_t yuyv_total;       /* 一帧 YUYV 总字节 */
    bool     last_jpeg_422;    /* 最近一帧成功解码的 JPEG 是否为 4:2:2 YUYV */
    bool     jpegd_inited;

    uint16_t panel_w;
    uint16_t panel_h;

    uint32_t format;
    uint32_t req_w;
    uint32_t req_h;
    uint8_t  w_hi;
    uint8_t  h_hi;
    uint16_t touch_rotate;
    bool     cfg_ready;
    bool     backlight_on;

    uint64_t frame_first_us;
    TaskHandle_t idle_task;
} usb_display_ctx_t;

static usb_display_ctx_t s_ud;
static struct mutex s_ud_lock;
/* DWC2 is board-scoped. stop() unregisters the gadget only. Keep our
 * successful core init across service restarts, serialized by s_ud_lock. */
static bool s_usb_core_ready;

/* OSD 模式单独存一份：s_ud 在 start() 里会被 memset 清空，
 * 但用户显然希望 restart 之后 OSD 还开着。 */
static volatile uint8_t s_osd_mode = USB_DISPLAY_OSD_OFF;

static bool usb_display_is_mjpeg(void)
{
    return s_ud.format == USB_DISPLAY_FMT_MJPEG;
}

static uint32_t usb_display_align_up(uint32_t v, uint32_t a)
{
    return ((v + a - 1U) / a) * a;
}

static uint32_t usb_display_bpp(uint32_t format)
{
    return (format == USB_DISPLAY_FMT_XRGB8888) ? 4U : 2U;
}

static fb_pixel_format_t usb_display_fb_format(uint32_t format)
{
    if (format == USB_DISPLAY_FMT_MJPEG) {
        return FB_PIXEL_FORMAT_NV12;
    }
    return (format == USB_DISPLAY_FMT_XRGB8888) ? FB_PIXEL_FORMAT_ARGB8888
                                                : FB_PIXEL_FORMAT_RGB565;
}

static const char *usb_display_format_name(uint32_t format)
{
    switch (format) {
    case USB_DISPLAY_FMT_XRGB8888:
        return "xrgb8888";
    case USB_DISPLAY_FMT_MJPEG:
        return "mjpeg";
    case USB_DISPLAY_FMT_AUTO:
        return "auto";
    default:
        return "rgb565";
    }
}

/* ---------- 显示 ---------- */

static void usb_display_backlight(bool on)
{
#if defined(CONFIG_DEVICE_LCD_TFT050_V30A05T)
    error_code_t ret = board_lcd_backlight_set(on);
    if (ret != IM_OK) {
        IM_LOGW("usb_display: backlight %s failed ret=%d", on ? "on" : "off", (int)ret);
        return;
    }
#endif
    s_ud.backlight_on = on;
}

/**
 * @brief 按当前 format/宽高注册外部图层并清屏。
 *
 * 只接受与面板原生分辨率完全一致的尺寸：fb 中间件不支持缩放，
 * 尺寸不符时由 PC 端负责 --keep-aspect / --rotate 预处理。
 */
static void usb_display_buf_free(void)
{
    uint32_t i;

    for (i = 0U; i < USB_DISPLAY_BUF_COUNT; i++) {
        if (s_ud.fb_buf[i] != NULL) {
            sys_cache_free(s_ud.fb_buf[i]);
            s_ud.fb_buf[i] = NULL;
        }
    }
    s_ud.fb_buf_cap = 0U;
    s_ud.fb_buf_used = 0U;
}

/**
 * @brief 按当前格式/尺寸重新分配 3 块显示缓冲。
 *
 * 先全部分配成功，再释放旧的。反过来做（先 free 再 malloc）会在切换格式
 * 时把 DPU 正在扫描的缓冲释放掉 —— use-after-free，表现为花屏或死机。
 */
static error_code_t usb_display_buf_reserve(uint32_t need)
{
    uint8_t *fresh[USB_DISPLAY_BUF_COUNT];
    uint32_t i;

    for (i = 0U; i < USB_DISPLAY_BUF_COUNT; i++) {
        fresh[i] = (uint8_t *)sys_cache_aligned_malloc(need);
        if (fresh[i] == NULL) {
            usb_perf_add(UP_ALLOC_ERROR, 1U);
            IM_LOGE("usb_display: buf[%u] alloc failed %u bytes", (unsigned)i, (unsigned)need);
            while (i > 0U) {
                i--;
                sys_cache_free(fresh[i]);
            }
            return IM_ERR_NO_MEMORY;
        }
        memset(fresh[i], 0, need);
    }

    usb_display_buf_free();

    for (i = 0U; i < USB_DISPLAY_BUF_COUNT; i++) {
        s_ud.fb_buf[i] = fresh[i];
    }
    s_ud.fb_buf_cap = need;
    IM_LOGI("usb_display: %u x %u bytes = %u KB (triple buffered)",
            (unsigned)USB_DISPLAY_BUF_COUNT, (unsigned)need,
            (unsigned)(need * USB_DISPLAY_BUF_COUNT / 1024U));
    return IM_OK;
}

/* This is called only by the ordered configuration path. The three blocks
 * are distinct and remain allocated until both threads have joined. */
#if defined(CONFIG_MIDDLEWARE_JPEGD)
static error_code_t usb_display_jpeg_buf_ensure(void)
{
    if (s_ud.jpeg_assembly != NULL) {
        return IM_OK;
    }

    uint8_t *blocks[3];
    for (unsigned i = 0; i < 3U; i++) {
        blocks[i] = sys_cache_aligned_malloc(USB_DISPLAY_JPEG_MAX_BYTES);
        if (blocks[i] == NULL) {
            while (i > 0U) sys_cache_free(blocks[--i]);
            usb_perf_add(UP_ALLOC_ERROR, 1U);
            IM_LOGE("usb_display: JPEG buffer allocation failed");
            return IM_ERR_NO_MEMORY;
        }
    }
    s_ud.jpeg_assembly = blocks[0];
    s_ud.jpeg_pending.data = blocks[1];
    s_ud.jpeg_decode = blocks[2];
    return IM_OK;
}
#endif

static void usb_display_jpeg_buf_free(void)
{
    if (s_ud.jpeg_assembly != NULL) {
        sys_cache_free(s_ud.jpeg_assembly);
        sys_cache_free(s_ud.jpeg_pending.data);
        sys_cache_free(s_ud.jpeg_decode);
        s_ud.jpeg_assembly = NULL;
        s_ud.jpeg_pending = (usb_display_jpeg_slot_t){0};
        s_ud.jpeg_decode = NULL;
    }
}

static void usb_display_reset_assembly(void)
{
    s_ud.frame_has_data = false;
    s_ud.jpeg_coverage = (usb_display_coverage_t){0};
    s_ud.jpeg_bad = false;
    s_ud.rgb_received = 0U;
    s_ud.frame_format = 0U;
    s_ud.frame_invalid = false;
    s_ud.rect = (usb_display_rect_t){0};
    s_ud.frame_sequence = s_ud.base_sequence = 0U;
}

/* Media worker only. RX owns partial bytes and resets its cursor before the
 * next parse/start. Never recycle in-flight buffers from a USB callback. */
static void usb_display_retire(void)
{
    os_enter_critical();
    s_ud.video_open = false;
    s_ud.jpeg_pending.size = 0U;
    os_exit_critical();
    s_ud.committed = s_ud.latest_rgb_valid = false;
    s_ud.latest_rgb_sequence = 0U;
    memset(s_ud.rgb_slots, 0, sizeof(s_ud.rgb_slots));
    usb_hub_stream_stop();
    /* Keep the video scan pin until prepare_config has fenced both pans. */
    s_ud.video_fence_required = true;
}

static bool usb_display_live(void)
{
    if (!s_ud.video_open || s_ud.stop_pending) return false;
    struct std_hid_status link = gadget_std_hid_status();
    if (!link.enabled || link.suspended || link.generation != s_ud.video_generation) return false;
    if (!s_ud.committed) return (uint32_t)(sys_time_get_ms() - s_ud.opened_ms) < 2500U;
    return usb_hub_video_live() && !usb_hub_video_expired();
}

static void usb_display_watchdog(void)
{
    if (s_ud.video_open && !usb_display_live()) usb_display_retire();
}

static error_code_t usb_display_recover_scanout(void)
{
    if (!s_ud.video_fence_required) return IM_OK;
    error_code_t ret = usb_hub_prepare_config();
    if (ret == IM_OK) {
        s_ud.video_scan_idx = -1;
        s_ud.latest_rgb_valid = false;
        memset(s_ud.rgb_slots, 0, sizeof(s_ud.rgb_slots));
        s_ud.video_fence_required = false;
    }
    return ret;
}

static error_code_t usb_display_apply_config(void)
{
    uint32_t stride;
    uint32_t need;
    error_code_t ret;
    uint32_t i;

    if ((s_ud.req_w != s_ud.panel_w) || (s_ud.req_h != s_ud.panel_h)) {
        usb_perf_add(UP_REJECT, 1U);
        IM_LOGW("usb_display: reject %ux%u, panel is %ux%u (use --width/--height on PC)",
                (unsigned)s_ud.req_w, (unsigned)s_ud.req_h,
                (unsigned)s_ud.panel_w, (unsigned)s_ud.panel_h);
        return IM_ERR_UNSUPPORTED;
    }

    /* Retire the old video planes on live scanout before clearing/freeing them.
     * fb_disable/fb_enable also power-cycle the LCD and restart MIPI DSI: this
     * is not a buffer fence and can leave a black panel despite successful DPU
     * submissions. Keep the working panel/link alive for format changes. */
    ret = usb_hub_prepare_config();
    if (ret != IM_OK) {
        IM_LOGW("usb_display: retire video buffers failed ret=%d", (int)ret);
        return ret;
    }
    s_ud.video_scan_idx = -1;
    s_ud.latest_rgb_valid = false;
    memset(s_ud.rgb_slots, 0, sizeof(s_ud.rgb_slots));
    s_ud.video_fence_required = false;

    if (usb_display_is_mjpeg() || s_ud.format == USB_DISPLAY_FMT_AUTO) {
#if defined(CONFIG_MIDDLEWARE_JPEGD)
        /* JPEGD 会把宽高按 MCU 边界向上对齐：
         *   4:2:0 NV12: 16x16 对齐 -> 480x864，Y=414720，UV 紧随其后，总计 622080 B
         *   4:2:2 YUYV: 16x8  对齐 -> 480x856，stride=960，总计 821760 B
         * 缓冲按两者较大值分配，每帧根据 SOF0 采样因子自动选择硬件通路。 */
        uint32_t aw = usb_display_align_up(s_ud.req_w, USB_DISPLAY_JPEGD_ALIGN_W);
        uint32_t ah = usb_display_align_up(s_ud.req_h, USB_DISPLAY_JPEGD_ALIGN_H);
        uint32_t yuyv_ah = usb_display_align_up(s_ud.req_h, 8U);

        stride = aw;
        s_ud.nv12_stride    = aw;
        s_ud.nv12_uv_offset = aw * ah;
        s_ud.nv12_total     = aw * ah * 3U / 2U;
        s_ud.yuyv_stride    = aw * 2U;
        s_ud.yuyv_total     = s_ud.yuyv_stride * yuyv_ah;
        need = (s_ud.yuyv_total > s_ud.nv12_total) ? s_ud.yuyv_total : s_ud.nv12_total;
        if (s_ud.format == USB_DISPLAY_FMT_AUTO) {
            stride = s_ud.req_w * 2U;
            uint32_t rgb_bytes = stride * s_ud.req_h;
            if (rgb_bytes > need) need = rgb_bytes;
            if (s_ud.rgb_base == NULL) {
                s_ud.rgb_base = sys_cache_aligned_malloc(rgb_bytes);
                if (s_ud.rgb_base == NULL) {
                    usb_perf_add(UP_ALLOC_ERROR, 1U);
                    return IM_ERR_NO_MEMORY;
                }
            }
        }

        ret = usb_display_jpeg_buf_ensure();
        if (ret != IM_OK) {
            usb_perf_add(UP_REJECT, 1U);
            return ret;
        }

        if (!s_ud.jpegd_inited) {
            ret = im_jpegd_init(0U);
            if (ret != IM_OK) {
                IM_LOGE("usb_display: im_jpegd_init failed ret=%d", (int)ret);
                usb_perf_add(UP_REJECT, 1U);
                return ret;
            }
            s_ud.jpegd_inited = true;
            IM_LOGI("usb_display: JPEGD ready");
        }
#else
        usb_perf_add(UP_REJECT, 1U);
        IM_LOGE("usb_display: MJPEG requested but CONFIG_MIDDLEWARE_JPEGD is off");
        return IM_ERR_UNSUPPORTED;
#endif
    } else {
        uint32_t bpp = usb_display_bpp(s_ud.format);
        stride = s_ud.req_w * bpp;
        need = stride * s_ud.req_h;
    }

    /* 容量不够就重分配（格式/尺寸变化时才发生） */
    if (need > s_ud.fb_buf_cap) {
        ret = usb_display_buf_reserve(need);
        if (ret != IM_OK) {
            usb_perf_add(UP_REJECT, 1U);
            return ret;
        }
    }

    s_ud.stride = stride;
    s_ud.fb_buf_used = need;

    /* 参数变了：全部清黑，保证下一帧是完整重绘 */
    for (i = 0U; i < USB_DISPLAY_BUF_COUNT; i++) {
        memset(s_ud.fb_buf[i], 0, need);
    }
    s_ud.write_idx = 0U;
    usb_display_reset_assembly();

    s_ud.cfg_ready = true;
    IM_LOGI("usb_display: %ux%u fmt=%s stride=%u",
            (unsigned)s_ud.req_w, (unsigned)s_ud.req_h,
            usb_display_format_name(s_ud.format), (unsigned)stride);
    return IM_OK;
}

#if defined(CONFIG_MIDDLEWARE_JPEGD)
/**
 * @brief 快速扫描 JPEG SOF0 头，识别是否为 4:2:2 (Y=2x1, Cb=1x1, Cr=1x1) 码流。
 *        识别到 4:2:2 走硬件 YUYV -> DPU YUV422 通路；其余走原有 4:2:0 NV12 通路。
 */
static bool usb_display_jpeg_is_422(const uint8_t *jpeg, uint32_t size)
{
    uint32_t pos = 2U;

    if ((jpeg == NULL) || (size < 20U) || (jpeg[0] != 0xFFU) || (jpeg[1] != 0xD8U)) {
        return false;
    }

    while (pos + 4U <= size) {
        while ((pos < size) && (jpeg[pos] != 0xFFU)) {
            pos++;
        }
        while ((pos < size) && (jpeg[pos] == 0xFFU)) {
            pos++;
        }
        if (pos >= size) {
            break;
        }
        uint8_t marker = jpeg[pos++];
        if ((marker == 0xD9U) || (marker == 0xDAU)) {
            break;
        }
        if ((marker == 0x00U) || (marker == 0x01U) ||
            ((marker >= 0xD0U) && (marker <= 0xD8U))) {
            continue;
        }
        if (pos + 2U > size) {
            break;
        }
        uint32_t seg_len = ((uint32_t)jpeg[pos] << 8) | jpeg[pos + 1U];
        if ((seg_len < 2U) || (pos + seg_len > size)) {
            break;
        }
        if ((marker == 0xC0U) || (marker == 0xC1U)) {
            if ((seg_len >= 17U) && (jpeg[pos + 7U] == 3U)) {
                uint8_t hv0 = jpeg[pos + 9U];
                uint8_t hv1 = jpeg[pos + 12U];
                uint8_t hv2 = jpeg[pos + 15U];
                return (hv0 == 0x21U) && (hv1 == 0x11U) && (hv2 == 0x11U);
            }
            return false;
        }
        pos += seg_len;
    }
    return false;
}

/**
 * @brief 把工作线程独占的码流解码到当前写缓冲（4:2:2 -> YUYV 或 4:2:0 -> NV12）。
 * @return IM_OK 表示 fb_buf[write_idx] 已是有效 YUV 帧。
 */
static error_code_t usb_display_decode_mjpeg(const uint8_t *jpeg, uint32_t size, bool *out_yuyv)
{
    im_jpegd_job_t job;
    im_jpegd_frame_t frame;
    error_code_t ret;
    bool is_422 = usb_display_jpeg_is_422(jpeg, size);
    uint32_t expected_size = is_422 ? s_ud.yuyv_total : s_ud.nv12_total;

    im_jpegd_job_struct_init(&job);
    job.out_format = is_422 ? HAL_JPEGD_PIX_FMT_YUYV : HAL_JPEGD_PIX_FMT_NV12;

    memset(&frame, 0, sizeof(frame));
    frame.jpeg_addr    = jpeg;
    frame.jpeg_size    = size;
    frame.dst_y_addr   = s_ud.fb_buf[s_ud.write_idx];
    frame.dst_uv_addr  = NULL;              /* 连续布局：YUYV 单平面 / NV12 UV 紧跟 Y */
    frame.dst_buf_size = expected_size;

    ret = im_jpegd_decode(&job, &frame);
    if (ret == IM_OK && (frame.width != s_ud.req_w || frame.height != s_ud.req_h ||
                        frame.output_size != expected_size)) {
        ret = IM_ERR_INVALID_PARAM;
    }
    if (ret != IM_OK) {
        usb_perf_add(UP_DECODE_ERROR, 1U);
        return ret;
    }

    s_ud.last_jpeg_422 = is_422;
    if (out_yuyv != NULL) {
        *out_yuyv = is_422;
    }
    usb_perf_add(UP_DECODED, 1U);
    return IM_OK;
}
#endif /* CONFIG_MIDDLEWARE_JPEGD */

static bool usb_display_present_impl(const uint8_t *jpeg, uint32_t jpeg_size, uint64_t pan_us,
                                     uint32_t sequence, bool patch)
{
    fb_layer_config_t cfg;
    error_code_t ret;
    bool hidden;

    if (usb_display_recover_scanout() != IM_OK) {
        usb_perf_add(UP_SUBMIT_ERROR, 1U);
        return false;
    }

    /* 把刚写完那块配成外部图层并提交。
     * fb_dpu_pan_display 内部会 clean cache；描述符由硬件在帧边界锁存。 */
    memset(&cfg, 0, sizeof(cfg));
    cfg.source = FB_LAYER_SOURCE_MEMORY;
    uint32_t format = jpeg != NULL ? USB_DISPLAY_FMT_MJPEG :
                      s_ud.format == USB_DISPLAY_FMT_AUTO ? USB_DISPLAY_FMT_RGB565 : s_ud.format;
    cfg.format = usb_display_fb_format(format);
    cfg.width  = (uint16_t)s_ud.req_w;
    cfg.height = (uint16_t)s_ud.req_h;
    cfg.xpos   = 0U;
    cfg.ypos   = 0U;

    if (format == USB_DISPLAY_FMT_MJPEG) {
#if defined(CONFIG_MIDDLEWARE_JPEGD)
        bool is_yuyv = false;
        s_ud.rgb_slots[s_ud.write_idx].valid = false;
        /* 先把码流解开：4:2:2 走硬件 YUYV 打包直出，4:2:0 走 NV12 双平面直出。 */
        uint64_t decode_start = sys_time_get_us();
        ret = usb_display_decode_mjpeg(jpeg, jpeg_size, &is_yuyv);
        usb_perf_record(UP_DECODE, sys_time_get_us() - decode_start);
        if (ret != IM_OK) return false;
        if (is_yuyv) {
            cfg.format           = FB_PIXEL_FORMAT_YUV422;
            cfg.rgb.addr         = s_ud.fb_buf[s_ud.write_idx];
            cfg.rgb.stride_bytes = s_ud.yuyv_stride;
        } else {
            cfg.format          = FB_PIXEL_FORMAT_NV12;
            cfg.y.addr          = s_ud.fb_buf[s_ud.write_idx];
            cfg.y.stride_bytes  = s_ud.nv12_stride;
            cfg.uv.addr         = s_ud.fb_buf[s_ud.write_idx] + s_ud.nv12_uv_offset;
            cfg.uv.stride_bytes = s_ud.nv12_stride;
        }

        /* OSD 直接烧在刚解出来的帧缓冲上：不占 USB 带宽，
         * 也不用主机配合，开关由 0x31 命令控制。 */
        uint8_t osd_mode = usb_display_get_osd();
        if (osd_mode != USB_DISPLAY_OSD_OFF) {
            usb_display_osd_info_t osd;
            usb_perf_osd_t metrics;
            uint64_t osd_start = sys_time_get_us();
            usb_perf_osd(&metrics);
            osd.width = (uint16_t)s_ud.req_w;
            osd.height = (uint16_t)s_ud.req_h;
            osd.fps_x10 = metrics.submit_fps_x10;
            osd.kbps = metrics.payload_bytes_s / 1000U;
            osd.cpu_x10 = metrics.cpu_busy_x10;
            osd.ram_free_k = metrics.heap_free / 1024U;
            osd.uptime_s = metrics.uptime_s;
            osd.rates_valid = metrics.rates_valid;
            osd.cpu_valid = metrics.cpu_valid;
            osd.heap_valid = metrics.heap_valid;
            osd.mode     = osd_mode;
            osd.rotation = usb_hub_get_rotation();

            if (is_yuyv) {
                usb_display_osd_draw_yuyv(s_ud.fb_buf[s_ud.write_idx],
                                          s_ud.yuyv_stride,
                                          s_ud.req_w, s_ud.req_h, &osd);
            } else {
                usb_display_osd_draw(s_ud.fb_buf[s_ud.write_idx],
                                     s_ud.nv12_stride,
                                     s_ud.req_w, s_ud.req_h, &osd);
            }
            usb_perf_record(UP_OSD, sys_time_get_us() - osd_start);
        }
#else
        (void)jpeg;
        (void)jpeg_size;
        return false;
#endif
    } else {
        cfg.rgb.addr         = s_ud.fb_buf[s_ud.write_idx];
        cfg.rgb.stride_bytes = s_ud.stride;
        if (s_ud.format == USB_DISPLAY_FMT_AUTO && !patch) {
            s_ud.latest_rgb_valid = false;
            memset(s_ud.rgb_slots, 0, sizeof(s_ud.rgb_slots));
            memcpy(s_ud.rgb_base, cfg.rgb.addr, s_ud.stride * s_ud.req_h);
        }
    }

    /* Home owns scanout, while video is still received and decoded into its
     * own ring. The touch thread never submits frames. */
    if (s_ud.format == USB_DISPLAY_FMT_AUTO && format == USB_DISPLAY_FMT_RGB565) {
        hidden = usb_hub_video_rgb(&cfg, (const uint16_t *)s_ud.rgb_base,
                                   &s_ud.rgb_slots[s_ud.write_idx], patch);
    } else {
        hidden = usb_hub_video(&cfg);
    }
    if (format == USB_DISPLAY_FMT_RGB565) {
        uint8_t osd_mode = usb_display_get_osd();
        if (osd_mode != USB_DISPLAY_OSD_OFF) {
            usb_display_osd_info_t osd;
            usb_perf_osd_t metrics;
            uint64_t osd_start = sys_time_get_us();
            usb_perf_osd(&metrics);
            osd.width = (uint16_t)s_ud.req_w;
            osd.height = (uint16_t)s_ud.req_h;
            osd.fps_x10 = metrics.submit_fps_x10;
            osd.kbps = metrics.payload_bytes_s / 1000U;
            osd.cpu_x10 = metrics.cpu_busy_x10;
            osd.ram_free_k = metrics.heap_free / 1024U;
            osd.uptime_s = metrics.uptime_s;
            osd.rates_valid = metrics.rates_valid;
            osd.cpu_valid = metrics.cpu_valid;
            osd.heap_valid = metrics.heap_valid;
            osd.mode = osd_mode;
            osd.rotation = usb_hub_get_rotation();
            usb_display_osd_draw_rgb565((uint16_t *)cfg.rgb.addr,
                                        cfg.rgb.stride_bytes,
                                        s_ud.req_w, s_ud.req_h, &osd);
            /* Force next AUTO partial rect on this slot to refresh from clean rgb_base. */
            if (s_ud.format == USB_DISPLAY_FMT_AUTO) {
                s_ud.rgb_slots[s_ud.write_idx].valid = false;
            }
            usb_perf_record(UP_OSD, sys_time_get_us() - osd_start);
        }
    }
    /* The link may have disappeared during JPEGD or composition. */
    if (!usb_display_live()) return false;
    if (!hidden) {
        uint64_t submit_start = sys_time_get_us();
        ret = fb_set_config(s_ud.fb, &cfg);
        if (ret == IM_OK) ret = fb_enable_config(s_ud.fb);
        if (ret == IM_OK) {
            ret = fb_pan_display(s_ud.fb, 0U);
            /* A failed pan can already have armed a descriptor. Retire it
             * onto the UI ring before writing this video buffer again. */
            if (ret != IM_OK) s_ud.video_fence_required = true;
        }
        uint64_t submitted = sys_time_get_us();
        usb_perf_record(UP_SUBMIT, submitted - submit_start);
        if (ret != IM_OK) {
            usb_perf_add(UP_SUBMIT_ERROR, 1U);
            IM_LOGW("usb_display: submit failed ret=%d", (int)ret);
            return false;
        }
        usb_perf_record(UP_PAN_TO_SUBMIT, submitted - pan_us);
    }

    if (!usb_display_live()) {
        if (!hidden) s_ud.video_fence_required = true;
        return false;
    }
    usb_hub_accept_video(&cfg, hidden);
    s_ud.committed = true;
    s_ud.latest_rgb_valid = s_ud.format == USB_DISPLAY_FMT_AUTO && format == USB_DISPLAY_FMT_RGB565;
    if (s_ud.latest_rgb_valid) {
        s_ud.latest_rgb_sequence = sequence;
    }
    int8_t previous_scan = s_ud.video_scan_idx;
    if (!hidden) s_ud.video_scan_idx = (int8_t)s_ud.write_idx;
    s_ud.write_idx = (uint8_t)((s_ud.write_idx + 1U) % USB_DISPLAY_BUF_COUNT);
    /* A home-page handoff can leave the ring out of cyclic order. Keep the
     * previous scanout immutable for one more pan while also pinning the
     * new submission. While hidden, the same pin survives multiple decodes. */
    if ((int8_t)s_ud.write_idx == previous_scan) {
        s_ud.write_idx = (uint8_t)((s_ud.write_idx + 1U) % USB_DISPLAY_BUF_COUNT);
    }
    if (!s_ud.backlight_on) {
        usb_display_backlight(true);
    }

    if (!hidden) {
        usb_perf_add(UP_SUBMITTED, 1U);
        usb_perf_add(format == USB_DISPLAY_FMT_MJPEG ? UP_MJPEG_SUBMITTED : UP_RGB_SUBMITTED, 1U);
#ifdef HUB_BENCH
        usb_display_bench_video(&cfg, sequence, patch);
#endif
    }
    return true;
}

/* RX is the only publisher. Its request stays alive until the worker
 * acknowledges it. All previously published JPEGs run first. */
static error_code_t usb_display_media_call(usb_display_media_call_t type, const uint8_t *packet,
                                           uint32_t length, uint64_t pan_us)
{
    os_enter_critical();
    s_ud.media_op = (usb_display_media_op_t){type, packet, length, pan_us};
    os_exit_critical();
    xSemaphoreGive(s_ud.media_wake);
    (void)xSemaphoreTake(s_ud.media_done, portMAX_DELAY);
    return s_ud.media_result;
}

static bool usb_display_receiving_jpeg(void)
{
    return usb_display_is_mjpeg() || s_ud.frame_format == USB_DISPLAY_FMT_MJPEG;
}

static void usb_display_present(void)
{
    uint64_t pan_us = sys_time_get_us();
    usb_perf_add(UP_PRESENT_REQUESTS, 1U);
    if (!s_ud.cfg_ready) {
        usb_perf_add(UP_REJECT, 1U);
    } else if (s_ud.frame_invalid) {
        usb_perf_add(UP_REJECT, 1U);
    } else if (!s_ud.frame_has_data && !s_ud.jpeg_bad) {
        if (!s_ud.frame_format) usb_display_media_call(MEDIA_KEEP, NULL, 0U, pan_us);
        usb_perf_add(UP_REPEATS, 1U);
    } else if (!usb_display_receiving_jpeg()) {
        if (s_ud.format == USB_DISPLAY_FMT_AUTO &&
            (s_ud.rgb_received != (s_ud.rect.width != 0U ?
                 (uint32_t)s_ud.rect.width * s_ud.rect.height * 2U : s_ud.stride * s_ud.req_h))) {
            usb_perf_add(UP_BAD_PACKET, 1U);
        } else {
            usb_perf_record(UP_ASSEMBLY, pan_us - s_ud.frame_first_us);
            usb_display_media_call(s_ud.rect.width != 0U ? MEDIA_RECT_PAN : MEDIA_RAW_PAN,
                                   NULL, 0U, pan_us);
        }
    } else if (!s_ud.jpeg_bad && usb_display_covered(&s_ud.jpeg_coverage, s_ud.jpeg_map) &&
               usb_display_jpeg_complete(s_ud.jpeg_assembly, s_ud.jpeg_coverage.end)) {
        usb_perf_record(UP_ASSEMBLY, pan_us - s_ud.frame_first_us);
        os_enter_critical();
        if (!s_ud.video_open) {
            os_exit_critical();
            usb_display_reset_assembly();
            return;
        }
        usb_display_jpeg_slot_t old = s_ud.jpeg_pending;
        s_ud.jpeg_pending = (usb_display_jpeg_slot_t){s_ud.jpeg_assembly, s_ud.jpeg_coverage.end,
                                                     s_ud.frame_sequence, pan_us};
        s_ud.jpeg_assembly = old.data;
        os_exit_critical();
        if (old.size != 0U) usb_perf_add(UP_SUPERSEDED, 1U);
        usb_perf_add(UP_JPEG_QUEUED, 1U);
        xSemaphoreGive(s_ud.media_wake);
    } else {
        usb_perf_add(UP_DECODE_ERROR, 1U);
    }
    usb_display_reset_assembly();
}

static uint16_t usb_display_read_be16(const uint8_t *bytes)
{
    return ((uint16_t)bytes[0] << 8) | bytes[1];
}

static uint32_t usb_display_read_be32(const uint8_t *bytes)
{
    return ((uint32_t)usb_display_read_be16(bytes) << 16) | usb_display_read_be16(bytes + 2);
}

static void usb_display_begin_frame(const uint8_t *pkt, uint32_t len)
{
    if (!s_ud.cfg_ready || s_ud.format != USB_DISPLAY_FMT_AUTO) {
        usb_perf_add(UP_REJECT, 1U);
        return;
    }
    usb_display_reset_assembly();
    if (pkt[1] == USB_DISPLAY_TYPE_RECT) {
        if (len != 18U) goto bad_header;
        usb_display_rect_t rect = {usb_display_read_be16(pkt + 2), usb_display_read_be16(pkt + 4),
                                   usb_display_read_be16(pkt + 6), usb_display_read_be16(pkt + 8)};
        if (!usb_display_rect_valid(&rect, s_ud.req_w, s_ud.req_h, USB_DISPLAY_RECT_MAX_AREA_PCT) ||
            (uint32_t)rect.width * rect.height * 2U > USB_DISPLAY_JPEG_MAX_BYTES)
            goto bad_header;
        s_ud.frame_format = USB_DISPLAY_FMT_RGB565;
        s_ud.base_sequence = usb_display_read_be32(pkt + 10);
        s_ud.frame_sequence = usb_display_read_be32(pkt + 14);
        if (s_ud.frame_sequence != s_ud.base_sequence + 1U) goto bad_header;
        s_ud.rect = rect;
    } else {
        if (len != 7U || (pkt[2] != USB_DISPLAY_FMT_MJPEG && pkt[2] != USB_DISPLAY_FMT_RGB565))
            goto bad_header;
        s_ud.frame_format = pkt[2];
        s_ud.frame_sequence = usb_display_read_be32(pkt + 3);
        if (s_ud.frame_format == USB_DISPLAY_FMT_RGB565 &&
            usb_display_media_call(MEDIA_BEGIN_RGB, NULL, 0U, 0U) != IM_OK) {
            s_ud.frame_invalid = true;
        }
    }
    return;

bad_header:
    s_ud.frame_invalid = true;
    usb_perf_add(UP_BAD_PACKET, 1U);
}

/* ---------- 协议 ---------- */

static void usb_display_handle_cmd(uint8_t cmd, uint8_t val)
{
    usb_perf_add(UP_COMMANDS, 1U);

    switch (cmd) {
    case 0x32: case 0x33: case 0x34: case 0x35: case 0x36:
        usb_hub_command(cmd, val);
        break;
    case USB_DISPLAY_CMD_COLOR_FORMAT:
        if ((val != USB_DISPLAY_FMT_RGB565) && (val != USB_DISPLAY_FMT_XRGB8888) &&
            (val != USB_DISPLAY_FMT_MJPEG) && (val != USB_DISPLAY_FMT_AUTO)) {
            IM_LOGW("usb_display: bad color format 0x%02x", (unsigned)val);
            return;
        }
        usb_display_reset_assembly();
        if (s_ud.format != val) s_ud.cfg_ready = false;
        s_ud.format = val;
        break;

    case USB_DISPLAY_CMD_WIDTH_HIGH:
        usb_display_reset_assembly();
        s_ud.cfg_ready = false;
        s_ud.w_hi = val;
        break;

    case USB_DISPLAY_CMD_WIDTH_LOW:
        usb_display_reset_assembly();
        s_ud.cfg_ready = false;
        s_ud.req_w = ((uint32_t)s_ud.w_hi << 8) | val;
        break;

    case USB_DISPLAY_CMD_HEIGHT_HIGH:
        usb_display_reset_assembly();
        s_ud.cfg_ready = false;
        s_ud.h_hi = val;
        break;

    case USB_DISPLAY_CMD_HEIGHT_LOW:
        usb_display_reset_assembly();
        s_ud.req_h = ((uint32_t)s_ud.h_hi << 8) | val;
        /* 宽高齐了，按新参数重建图层。 */
        if (usb_display_apply_config() != IM_OK) {
            s_ud.cfg_ready = false;
        }
        break;

    case USB_DISPLAY_CMD_TOUCH_ROTATE:
        s_ud.touch_rotate = (uint16_t)((val & 0x03U) * 90U);
        IM_LOGI("usb_display: touch rotate = %u", (unsigned)s_ud.touch_rotate);
        break;

    case USB_DISPLAY_CMD_OSD:
        if (usb_display_set_osd(val) != IM_OK) {
            IM_LOGW("usb_display: bad osd mode 0x%02x", (unsigned)val);
        }
        break;

    case USB_DISPLAY_CMD_BLANK_MODE:
        if (val == USB_DISPLAY_BLANK_POWERDOWN) {
            usb_display_reset_assembly();
            usb_display_retire();
            s_ud.stop_pending = false;
        } else if (val == USB_DISPLAY_BLANK_ON) {
            struct std_hid_status link = gadget_std_hid_status();
            if (!s_ud.cfg_ready || !link.enabled || link.suspended) break;
            usb_display_reset_assembly();
            if (!s_ud.video_open) {
                s_ud.video_generation = link.generation;
                s_ud.opened_ms = sys_time_get_ms();
                s_ud.video_open = true;
            }
            usb_hub_stream_start();
            usb_display_backlight(true);
        } else {
            IM_LOGW("usb_display: bad blank mode 0x%02x", (unsigned)val);
        }
        break;

    default:
        IM_LOGW("usb_display: bad cmd 0x%02x = 0x%02x", (unsigned)cmd, (unsigned)val);
        break;
    }
}

static void usb_display_handle_raw(const uint8_t *pkt, uint32_t len)
{
    uint32_t offset;
    uint32_t data_len;
    uint64_t copy_start;

    if (len < 8U) {
        if (usb_display_receiving_jpeg()) s_ud.jpeg_bad = true;
        if (s_ud.format == USB_DISPLAY_FMT_AUTO) s_ud.frame_invalid = true;
        usb_perf_add(UP_BAD_PACKET, 1U);
        IM_LOGW("usb_display: raw hdr short %u", (unsigned)len);
        return;
    }

    offset   = ((uint32_t)pkt[2] << 16) | ((uint32_t)pkt[3] << 8) | pkt[4];
    data_len = ((uint32_t)pkt[5] << 16) | ((uint32_t)pkt[6] << 8) | pkt[7];

    if ((data_len + 8U) > len) {
        if (usb_display_receiving_jpeg()) s_ud.jpeg_bad = true;
        if (s_ud.format == USB_DISPLAY_FMT_AUTO) s_ud.frame_invalid = true;
        usb_perf_add(UP_BAD_PACKET, 1U);
        IM_LOGW("usb_display: raw len bad pkt=%u hdr=%u", (unsigned)len, (unsigned)data_len);
        return;
    }
    if (!s_ud.cfg_ready) {
        usb_perf_add(UP_REJECT, 1U);
        return;
    }
    if (data_len == 0U) {
        return; /* Empty packets are not new frames. */
    }
    if (s_ud.format == USB_DISPLAY_FMT_AUTO && (s_ud.frame_invalid || s_ud.frame_format == 0U)) {
        usb_perf_add(UP_REJECT, 1U);
        return;
    }
    if (usb_display_receiving_jpeg()) {
        if ((s_ud.jpeg_assembly == NULL) ||
            ((offset + data_len) > USB_DISPLAY_JPEG_MAX_BYTES)) {
            s_ud.jpeg_bad = true;
            usb_perf_add(UP_BAD_PACKET, 1U);
            IM_LOGW("usb_display: jpeg out of range off=%u len=%u",
                    (unsigned)offset, (unsigned)data_len);
            return;
        }

        copy_start = sys_time_get_us();
        if (!s_ud.frame_has_data) {
            s_ud.frame_first_us = copy_start;
        }
        memcpy(s_ud.jpeg_assembly + offset, pkt + 8, data_len);
        usb_display_cover(&s_ud.jpeg_coverage, s_ud.jpeg_map, sizeof(s_ud.jpeg_map),
                          offset, offset + data_len);
        usb_perf_record(UP_COPY, sys_time_get_us() - copy_start);
        s_ud.frame_has_data = true;
        usb_perf_add(UP_RAW_PACKETS, 1U);
        usb_perf_add(UP_PAYLOAD_BYTES, data_len);
        return;
    }

    bool mixed = s_ud.format == USB_DISPLAY_FMT_AUTO;
    bool rect = mixed && s_ud.rect.width != 0U;
    uint32_t limit = rect ? (uint32_t)s_ud.rect.width * s_ud.rect.height * 2U :
                         mixed ? s_ud.stride * s_ud.req_h : s_ud.fb_buf_used;
    if (offset + data_len > limit ||
        (mixed && offset > s_ud.rgb_received)) {
        if (mixed) s_ud.frame_invalid = true;
        usb_perf_add(UP_BAD_PACKET, 1U);
        IM_LOGW("usb_display: raw out of range off=%u len=%u used=%u",
                (unsigned)offset, (unsigned)data_len, (unsigned)s_ud.fb_buf_used);
        return;
    }

    if (!rect && s_ud.video_fence_required) {
        usb_display_media_call(MEDIA_RECOVER, NULL, 0U, 0U);
        if (s_ud.video_fence_required) {
            usb_perf_add(UP_REJECT, 1U);
            return;
        }
    }
    copy_start = sys_time_get_us();
    if (!s_ud.frame_has_data) {
        s_ud.frame_first_us = copy_start;
    }
    uint8_t *destination = rect ? s_ud.jpeg_assembly : s_ud.fb_buf[s_ud.write_idx];
    memcpy(destination + offset, pkt + 8, data_len);
    if (mixed && offset + data_len > s_ud.rgb_received) {
        s_ud.rgb_received = offset + data_len;
    }
    usb_perf_record(UP_COPY, sys_time_get_us() - copy_start);
    s_ud.frame_has_data = true;
    usb_perf_add(UP_RAW_PACKETS, 1U);
    usb_perf_add(UP_PAYLOAD_BYTES, data_len);
}

static void usb_display_parse(const uint8_t *pkt, uint32_t len)
{
    if (len == 0U) {
        return;
    }
    if (pkt[0] != USB_DISPLAY_PKT_HEAD) {
        usb_perf_add(UP_BAD_PACKET, 1U);
        return;
    }
    if (len < 2U) {
        usb_perf_add(UP_BAD_PACKET, 1U);
        return;
    }

    /* An AF RAW write whose size is a multiple of the USB max packet
     * can share one gadget request with the following short AF write.
     * Keep accepting padding on legacy RAW packets. */
    while (len >= 2U && pkt[0] == USB_DISPLAY_PKT_HEAD) {
        uint32_t consumed;
        if (!s_ud.video_open) {
            usb_display_reset_assembly();
            if (pkt[1] != USB_DISPLAY_TYPE_CMD && pkt[1] != HUB_MUSIC_TYPE) return;
        }
        switch (pkt[1]) {
        case HUB_MUSIC_TYPE:
            usb_display_media_call(MEDIA_MUSIC, pkt, len, 0U);
            return;
        case USB_DISPLAY_TYPE_CMD:
            if (len >= 4U) {
                if (pkt[2] == USB_DISPLAY_CMD_BLANK_MODE && pkt[3] == USB_DISPLAY_BLANK_POWERDOWN)
                    s_ud.stop_pending = true;
                usb_display_media_call(MEDIA_COMMAND, pkt, 4U, 0U);
            } else {
                usb_perf_add(UP_BAD_PACKET, 1U);
            }
            return;
        case USB_DISPLAY_TYPE_FRAME:
        case USB_DISPLAY_TYPE_RECT:
            usb_display_begin_frame(pkt, len);
            return;
        case USB_DISPLAY_TYPE_RAW:
            consumed = len >= 8U ?
                8U + (((uint32_t)pkt[5] << 16) | ((uint32_t)pkt[6] << 8) | pkt[7]) : len;
            usb_display_handle_raw(pkt, len);
            if (consumed >= len) return;
            pkt += consumed;
            len -= consumed;
            break;
        case USB_DISPLAY_TYPE_PAN:
            if (len == 2U) usb_display_present();
            else usb_perf_add(UP_BAD_PACKET, 1U);
            return;
        default:
            usb_perf_add(UP_BAD_PACKET, 1U);
            IM_LOGW("usb_display: bad pkt type 0x%02x", (unsigned)pkt[1]);
            return;
        }
    }
}

static void usb_display_process_batch(struct display_buffer *batch,unsigned count)
{
    usb_perf_add(UP_RX_BATCHES,1U);
    for(unsigned i=0;i<count;i++){
        const uint8_t *p=batch[i].buf;uint32_t len=batch[i].actual;
        if(!s_ud.stop&&p&&len){
            usb_perf_add(UP_RX_PACKETS,1U);usb_perf_add(UP_USB_BYTES,len);
            if (s_ud.media_busy) {
                usb_perf_add(UP_RX_OVERLAP_PACKETS, 1U);
                usb_perf_add(UP_RX_OVERLAP_BYTES, len);
            }
            usb_display_parse(p,len);
        }
        /* Return every borrowed request exactly once, also during shutdown. */
        if(gadget_display_put_buffer(&batch[i])!=0)usb_perf_add(UP_PUT_ERROR,1U);
    }
}

/* ---------- Media and USB workers ---------- */

/* Animated local themes may request a shorter USB wait so their frames
 * can reach the next DPU scan boundary even when USB video is idle. */

static bool usb_display_media_frame(const uint8_t *jpeg, uint32_t size, uint64_t pan_us,
                                     uint32_t sequence, bool patch)
{
    s_ud.media_busy = true;
    uint64_t start = sys_time_get_us();
    usb_perf_record(UP_MEDIA_QUEUE, start - pan_us);
    bool accepted = usb_display_present_impl(jpeg, size, pan_us, sequence, patch);
    usb_perf_record(UP_PRESENT, sys_time_get_us() - start);
    s_ud.media_busy = false;
    return accepted;
}

static void usb_display_media_rect(uint64_t pan_us)
{
    if (usb_display_recover_scanout() != IM_OK || !s_ud.latest_rgb_valid ||
        s_ud.latest_rgb_sequence != s_ud.base_sequence) {
        usb_perf_add(UP_RECT_REJECT, 1U);
        return;
    }
    s_ud.latest_rgb_valid = false;
    usb_display_blit_rect(s_ud.rgb_base, s_ud.stride, s_ud.jpeg_assembly, &s_ud.rect);
    for (unsigned i = 0; i < USB_DISPLAY_BUF_COUNT; i++) {
        usb_display_add_damage(&s_ud.rgb_slots[i].damage, s_ud.rect);
    }
    if (usb_display_media_frame(NULL, 0U, pan_us, s_ud.frame_sequence, true))
        usb_perf_add(UP_RECT_APPLIED, 1U);
}

static void usb_display_media_tick(void)
{
    bool failed;
    usb_display_watchdog();
    hub_input_tick();
    usb_hub_tick();
    const void *restored = usb_hub_take_restored_video(&failed);
    if (failed) s_ud.video_fence_required = true;
    if (restored != NULL) {
        for (unsigned i = 0; i < USB_DISPLAY_BUF_COUNT; i++) {
            if (restored == s_ud.fb_buf[i]) s_ud.video_scan_idx = (int8_t)i;
        }
    }
}

static void usb_display_media_worker(void *data)
{
    (void)data;
    for (;;) {
        usb_display_watchdog();
        usb_display_jpeg_slot_t job = {0};
        usb_display_media_op_t op = {0};
        os_enter_critical();
        if (s_ud.media_stop) {
            os_exit_critical();
            return;
        }
        if (s_ud.jpeg_pending.size != 0U) {
            job = s_ud.jpeg_pending;
            s_ud.jpeg_pending = (usb_display_jpeg_slot_t){.data = s_ud.jpeg_decode};
            s_ud.jpeg_decode = job.data;
        } else {
            op = s_ud.media_op;
            s_ud.media_op.type = MEDIA_NONE;
        }
        os_exit_critical();

        if (job.size != 0U) usb_display_media_frame(job.data, job.size, job.pan_us, job.sequence, false);
        if (op.type != MEDIA_NONE) s_ud.media_result = IM_OK;
        switch (op.type) {
        case MEDIA_COMMAND:
            usb_display_handle_cmd(op.packet[2], op.packet[3]);
            break;
        case MEDIA_MUSIC:
            usb_hub_music_packet(op.packet, op.length);
            break;
        case MEDIA_KEEP:
            if (usb_display_live()) usb_hub_note_video();
            break;
        case MEDIA_RAW_PAN:
            if (!usb_display_live()) break;
            usb_display_media_frame(NULL, 0U, op.pan_us, s_ud.frame_sequence, false);
            break;
        case MEDIA_RECT_PAN:
            if (!usb_display_live()) break;
            usb_display_media_rect(op.pan_us);
            break;
        case MEDIA_BEGIN_RGB:
            if (!usb_display_live()) {s_ud.media_result = IM_ERR_NOT_READY; break;}
            s_ud.media_result = usb_display_recover_scanout();
            s_ud.rgb_slots[s_ud.write_idx].valid = false;
            break;
        case MEDIA_RECOVER:
            s_ud.media_result = usb_display_recover_scanout();
            break;
        case MEDIA_NONE:
            break;
        }
        if (op.type != MEDIA_NONE) xSemaphoreGive(s_ud.media_done);
        usb_display_media_tick();
        if (job.size == 0U && op.type == MEDIA_NONE) {
            bool motion = hub_theme_has_live_motion() || usb_hub_music_has_live_motion();
            TickType_t wait = pdMS_TO_TICKS(motion ? 2U : USB_DISPLAY_RX_TIMEOUT_MS);
            (void)xSemaphoreTake(s_ud.media_wake, wait ? wait : 1U);
        }
    }
}

static void usb_display_rx_thread(void *data)
{
    struct display_buffer batch[USB_DISPLAY_RX_BATCH_MAX];
    int ret;

    (void)data;

    IM_LOGI("usb_display: rx thread up");

    while (!s_ud.stop) {
        memset(batch, 0, sizeof(batch));
        uint64_t wait_start = sys_time_get_us();
        ret = gadget_display_get_buffer(&batch[0], USB_DISPLAY_RX_TIMEOUT_MS);
        usb_perf_record(UP_RX_WAIT, sys_time_get_us() - wait_start);
        if (ret != 0) {
            usb_perf_add(UP_RX_NO_BUFFER, 1U);
            /* A disconnected gadget may return immediately. */
            os_msleep(2U);
            continue;
        }

        /* Drain what is ready NOW; never wait to fill a batch. Holding these
         * requests keeps their contents stable until the ordered pass below.
         * The bound prevents a busy sender from starving UI/other work. */
        unsigned count=1U;
        while(count<USB_DISPLAY_RX_BATCH_MAX){
            wait_start=sys_time_get_us();
            ret=gadget_display_get_buffer(&batch[count],0U);
            usb_perf_record(UP_RX_WAIT,sys_time_get_us()-wait_start);
            /* Empty nonblocking probe ends the batch, not a receive timeout. */
            if(ret!=0)break;
            count++;
        }
        usb_display_process_batch(batch,count);
    }

    IM_LOGI("usb_display: rx thread exit");
}

/* ---------- gadget ---------- */

/* 触摸上报用：vendor page 0xFF00，6 字节输入报表，不带 report ID。
 * Windows hidapi 会自动在前面补 0x00，正好与 PC 端脚本的剥离逻辑对应。 */
static const uint8_t s_touch_report_des[] = {
    0x06, 0x00, 0xFF,   /* USAGE_PAGE (Vendor Defined Page 1) */
    0x09, 0x01,         /* USAGE (Vendor Usage 1)             */
    0xA1, 0x01,         /* COLLECTION (Application)           */
    0x15, 0x00,         /*   LOGICAL_MINIMUM (0)              */
    0x26, 0xFF, 0x00,   /*   LOGICAL_MAXIMUM (255)            */
    0x75, 0x08,         /*   REPORT_SIZE (8)                  */
    0x95, USB_DISPLAY_HID_REPORT_LEN,
                        /*   REPORT_COUNT                     */
    0x09, 0x01,         /*   USAGE (Vendor Usage 1)           */
    0x81, 0x02,         /*   INPUT (Data,Var,Abs)             */
    0x09, 0x02,         /*   USAGE (host control)              */
    0x91, 0x02,         /*   OUTPUT: six-byte atomic HID OUT   */
    0xC0                /* END_COLLECTION                     */
};

static struct hid_report_descriptor s_touch_hid_report = {
    .subclass           = 0U,
    .protocol           = 0U,
    .report_length      = USB_DISPLAY_HID_REPORT_LEN,
    .report_desc_length = sizeof(s_touch_report_des),
    .report_desc        = s_touch_report_des,
};

static void usb_display_display_connect(int connect)
{
    IM_LOGI("usb_display: host connect %d", connect);
}

static struct display_params s_display_params = {
    .connect_cb = usb_display_display_connect,
};

static struct hid_params s_hid_params = {
    .des        = {
        .subclass           = 0U,
        .protocol           = 0U,
        .report_length      = USB_DISPLAY_HID_REPORT_LEN,
        .report_desc_length = 0U,
        .report_desc        = NULL,
    },
    .connect_cb = usb_display_display_connect,
    .request_cb = NULL,
    .standard_input = true,
};

static const struct gadget_id s_gadget_id = {
    .vendor_id  = USB_DISPLAY_VID,
    .product_id = USB_DISPLAY_PID,
};

/* ---------- 生命周期 ---------- */

bool usb_display_is_running(void)
{
    return s_ud.running;
}

uint16_t usb_display_get_touch_rotate(void)
{
    return s_ud.touch_rotate;
}

error_code_t usb_display_set_osd(uint8_t mode)
{
    if (mode > USB_DISPLAY_OSD_MODE_MAX) {
        return IM_ERR_INVALID_PARAM;
    }
    s_osd_mode = mode;
    IM_LOGI("usb_display: osd mode = %u", (unsigned)mode);
    return IM_OK;
}

uint8_t usb_display_get_osd(void)
{
    return s_osd_mode;
}

static error_code_t usb_display_fb_open(void)
{
    error_code_t ret;

    ret = fb_open(CONFIG_MIDDLEWARE_FB_DPU_NAME, &s_ud.fb);
    if (ret != IM_OK) {
        IM_LOGE("usb_display: fb_open failed ret=%d", (int)ret);
        return ret;
    }

    ret = fb_get_info(s_ud.fb, &s_ud.fb_info);
    if (ret != IM_OK) {
        IM_LOGE("usb_display: fb_get_info failed ret=%d", (int)ret);
        (void)fb_close(s_ud.fb);
        s_ud.fb = NULL;
        return ret;
    }

    s_ud.panel_w = s_ud.fb_info.width;
    s_ud.panel_h = s_ud.fb_info.height;
    usb_display_touch_set_panel(s_ud.panel_w, s_ud.panel_h);
    IM_LOGI("usb_display: panel %ux%u",
            (unsigned)s_ud.panel_w, (unsigned)s_ud.panel_h);

    ret = fb_enable(s_ud.fb);
    if (ret != IM_OK) {
        IM_LOGE("usb_display: fb_enable failed ret=%d", (int)ret);
        (void)fb_close(s_ud.fb);
        s_ud.fb = NULL;
        return ret;
    }

    /* JFIF JPEG 使用全量程 BT.601 (Y 0..255, Cb/Cr 0..255)。
     * SDK 默认 DPU CSC 系数为 Limited-Range 增益 1.164 且 sub_y=0，会导致高光 Y>=219 裁切、
     * 中间调偏白 +16.4%。此处改配为精确 JFIF Full-Range BT.601，零性能开销还原全动态色彩。 */
    {
        static const hal_dpu_csc_config_t s_jfif_full_range_csc = {
            .mult_y  = 0x400U, /* 1.00000 * 1024 */
            .mult_rv = 0x59CU, /* 1.40200 * 1024 */
            .mult_gu = 0x160U, /* 0.34414 * 1024 */
            .mult_gv = 0x2DBU, /* 0.71414 * 1024 */
            .mult_bu = 0x717U, /* 1.77200 * 1024 */
            .sub_y   = 0x00U,  /* full-range black = 0 */
            .sub_uv  = 0x80U,  /* chroma centered on 128 */
        };
        error_code_t csc_ret = hal_dpu_config_csc(DPU, &s_jfif_full_range_csc);
        if (csc_ret == IM_OK) {
            IM_LOGI("usb_display: DPU CSC = JFIF Full-Range BT.601");
        } else {
            IM_LOGW("usb_display: DPU CSC config failed ret=%d", (int)csc_ret);
        }
    }

    /* 缓冲不在这里分配：尺寸/格式要等 PC 发来配置才知道，
     * 由 usb_display_apply_config() 惰性分配（三块）。 */
    for (uint32_t i = 0U; i < USB_DISPLAY_BUF_COUNT; i++) {
        s_ud.fb_buf[i] = NULL;
    }
    s_ud.fb_buf_cap = 0U;
    s_ud.fb_buf_used = 0U;
    s_ud.stride = 0U;
    s_ud.write_idx = 0U;
    s_ud.video_scan_idx = -1;
    s_ud.frame_has_data = false;

    s_ud.format = USB_DISPLAY_FMT_RGB565;
    s_ud.req_w = s_ud.panel_w;
    s_ud.req_h = s_ud.panel_h;
    s_ud.cfg_ready = false;

    return IM_OK;
}

static void usb_display_fb_close(void)
{
    if (s_ud.fb != NULL) {
        (void)fb_disable(s_ud.fb);
        usb_hub_stop();
        (void)fb_close(s_ud.fb);
        s_ud.fb = NULL;
    }
    usb_display_buf_free();
    usb_display_jpeg_buf_free();
    if (s_ud.rgb_base != NULL) {
        sys_cache_free(s_ud.rgb_base);
        s_ud.rgb_base = NULL;
    }
#if defined(CONFIG_MIDDLEWARE_JPEGD)
    if (s_ud.jpegd_inited) {
        (void)im_jpegd_deinit();
        s_ud.jpegd_inited = false;
    }
#endif
    s_ud.stride = 0U;
    s_ud.frame_has_data = false;
    s_ud.cfg_ready = false;
}

static void usb_display_media_stop(void)
{
    if (s_ud.media_thread != NULL) {
        os_enter_critical();
        s_ud.media_stop = true;
        os_exit_critical();
        xSemaphoreGive(s_ud.media_wake);
        (void)os_thread_join(s_ud.media_thread, NULL);
        s_ud.media_thread = NULL;
    }
    vSemaphoreDelete(s_ud.media_done);
    vSemaphoreDelete(s_ud.media_wake);
}

error_code_t usb_display_start(void)
{
    error_code_t ret;
    int usb_ret;

    os_mutex_lock(&s_ud_lock);

    if (s_ud.running) {
        os_mutex_unlock(&s_ud_lock);
        return IM_OK;
    }

    memset(&s_ud, 0, sizeof(s_ud));
    s_ud.touch_rotate = 0U;
    s_ud.idle_task = xTaskGetIdleTaskHandle();
    TaskStatus_t idle_status;
    taskENTER_CRITICAL();
    vTaskGetInfo(s_ud.idle_task, &idle_status, pdFALSE, eInvalid);
    usb_perf_init(sys_time_get_us(), idle_status.ulRunTimeCounter);
    taskEXIT_CRITICAL();

#if defined(CONFIG_DEVICE_LCD_TFT050_V30A05T)
    ret = board_lcd_init();
    if (ret != IM_OK) {
        IM_LOGE("usb_display: board_lcd_init failed ret=%d", (int)ret);
        os_mutex_unlock(&s_ud_lock);
        return ret;
    }
#endif

    ret = usb_display_fb_open();
    if (ret != IM_OK) {
        os_mutex_unlock(&s_ud_lock);
        return ret;
    }

    IM_LOGI("display startup: panel enabled, starting render worker");
    ret = usb_hub_start(s_ud.fb, s_ud.panel_w, s_ud.panel_h);
    if (ret != IM_OK) {
        usb_display_fb_close();
        os_mutex_unlock(&s_ud_lock);
        return ret;
    }

    IM_LOGI("display startup: render buffers ready, starting USB core");
    usb_ret = s_usb_core_ready ? 0 : usb_core_init();
    if (usb_ret != 0) {
        IM_LOGE("usb_display: usb_core_init failed %d", usb_ret);
        usb_display_fb_close();
        os_mutex_unlock(&s_ud_lock);
        return IM_ERR_NOT_READY;
    }

    s_usb_core_ready = true;
    IM_LOGI("display startup: USB core ready, starting audio worker");
    s_display_params.edid = g_usb_display_edid;
    s_display_params.des  = g_usb_display_vendor_des;
    s_hid_params.des      = s_touch_hid_report;

    ret = usb_display_audio_start();
    if (ret != IM_OK) {
        IM_LOGE("usb_display: audio worker create failed ret=%d", (int)ret);
        usb_display_fb_close();
        os_mutex_unlock(&s_ud_lock);
        return ret;
    }

    /* Finish the analog bias ramp before Windows can send its first sound.
     * A failed audio device must not indefinitely block the display gadget. */
    if (!usb_display_audio_wait_ready(750U)) {
        IM_LOGW("usb_display: audio startup not ready; continuing USB enumeration");
    }
    usb_ret = gadget_display_audio_hid_init(&s_gadget_id,
                                            &s_display_params,
                                            usb_display_audio_params(),
                                            &s_hid_params);
    if (usb_ret != 0) {
        IM_LOGE("usb_display: gadget init failed %d", usb_ret);
        usb_display_audio_stop();
        usb_display_fb_close();
        os_mutex_unlock(&s_ud_lock);
        return IM_ERR_NOT_READY;
    }

    s_ud.media_wake = xSemaphoreCreateBinaryStatic(&s_ud.wake_storage);
    s_ud.media_done = xSemaphoreCreateBinaryStatic(&s_ud.done_storage);
    s_ud.media_thread = os_thread_create("usb_disp_media", USB_DISPLAY_MEDIA_STACK_BYTES,
                                         usb_display_media_worker, NULL);
    if (s_ud.media_thread != NULL) {
        s_ud.rx_thread = os_thread_create("usb_disp_rx", USB_DISPLAY_RX_STACK_BYTES,
                                          usb_display_rx_thread, NULL);
    }
    if (s_ud.rx_thread == NULL) {
        IM_LOGE("usb_display: media/RX thread create failed");
        usb_display_media_stop();
        usb_display_audio_stop();
        gadget_display_audio_hid_cleanup();
        usb_display_fb_close();
        os_mutex_unlock(&s_ud_lock);
        return IM_ERR_NO_MEMORY;
    }

    (void)usb_display_touch_start();

    s_ud.running = true;
    IM_LOGI("usb_display: started %04x:%04x", USB_DISPLAY_VID, USB_DISPLAY_PID);

    os_mutex_unlock(&s_ud_lock);
    return IM_OK;
}

error_code_t usb_display_stop(void)
{
    os_mutex_lock(&s_ud_lock);

    if (!s_ud.running) {
        os_mutex_unlock(&s_ud_lock);
        return IM_OK;
    }

    usb_display_touch_stop();

    s_ud.stop = true;
    if (s_ud.rx_thread != NULL) {
        (void)os_thread_join(s_ud.rx_thread, NULL);
        s_ud.rx_thread = NULL;
    }

    usb_display_media_stop();
    usb_display_audio_stop();
    gadget_display_audio_hid_cleanup();
    usb_display_backlight(false);
    usb_display_fb_close();

    s_ud.running = false;
    IM_LOGI("usb_display: stopped");

    os_mutex_unlock(&s_ud_lock);
    return IM_OK;
}

/* Main's existing 1 Hz loop samples even when USB receives no frames. */
void usb_display_perf_poll(void)
{
    TaskStatus_t idle;
    newlib_heap_info_t hi;
    usb_perf_heap_t heap = {0};
    uint64_t begin;

    os_mutex_lock(&s_ud_lock);
    if (!s_ud.running) {
        os_mutex_unlock(&s_ud_lock);
        return;
    }
    begin = sys_time_get_us();
    heap.valid = newlib_heap_get_info(&hi);
    if (heap.valid) {
        heap.capacity = (uint32_t)hi.capacity_bytes;
        heap.free_bytes = (uint32_t)hi.free_bytes;
        heap.reusable = (uint32_t)hi.reusable_bytes;
        heap.uncommitted = (uint32_t)hi.uncommitted_bytes;
    }
    /* Running here means idle has switched out and its runtime is committed.
     * No stack scan. Timestamp and runtime counter share the same us clock. */
    taskENTER_CRITICAL();
    vTaskGetInfo(s_ud.idle_task, &idle, pdFALSE, eInvalid);
    usb_perf_sample(sys_time_get_us(), idle.ulRunTimeCounter, &heap);
    taskEXIT_CRITICAL();
    usb_perf_sample_cost(sys_time_get_us() - begin);
    os_mutex_unlock(&s_ud_lock);
}

void usb_display_print_perf(void)
{
    usb_perf_snapshot_t p;
    usb_perf_snapshot(&p);
    im_shell_printf("PERF {\"schema\":1,\"session\":%u,\"seq\":%u,"
                    "\"running\":%u,\"at_us\":%llu,\"window_us\":%llu,",
                    (unsigned)p.session, (unsigned)p.sequence, (unsigned)s_ud.running,
                    (unsigned long long)p.at_us, (unsigned long long)p.window_us);
    /* Each printf stays below the SDK shell's 256-byte output buffer. */
    im_shell_printf("\"age_us\":%llu,\"sample_cost_us\":%llu,"
                    "\"rates_valid\":%u,\"submit_fps_x10\":%u,\"payload_bytes_s\":%u,"
                    "\"cpu_valid\":%u,\"v1_busy_x10\":%u,",
                    (unsigned long long)(sys_time_get_us() - p.at_us),
                    (unsigned long long)p.sample_cost_us,
                    (unsigned)p.osd.rates_valid, (unsigned)p.osd.submit_fps_x10,
                    (unsigned)p.osd.payload_bytes_s, (unsigned)p.osd.cpu_valid,
                    (unsigned)p.osd.cpu_busy_x10);
    im_shell_printf("\"heap_valid\":%u,\"heap_capacity\":%u,\"heap_free\":%u,"
                    "\"heap_reusable\":%u,\"heap_uncommitted\":%u,\"heap_min_sampled\":%u,"
                    "\"counters\":{", (unsigned)p.heap.valid,
                    (unsigned)p.heap.capacity, (unsigned)p.heap.free_bytes,
                    (unsigned)p.heap.reusable, (unsigned)p.heap.uncommitted,
                    (unsigned)p.heap_min_sampled);
    for (unsigned i = 0; i < UP_COUNTER_COUNT; ++i) {
        im_shell_printf("%s\"%s\":%llu", i ? "," : "", usb_perf_counter_names[i],
                        (unsigned long long)p.counters[i]);
    }
    im_shell_printf("},\"timing_window_us\":{");
    for (unsigned i = 0; i < UP_STAGE_COUNT; ++i) {
        im_shell_printf("%s\"%s\":[%llu,%llu,%llu]", i ? "," : "", usb_perf_stage_names[i],
                        (unsigned long long)p.timing[i].count,
                        (unsigned long long)p.timing[i].sum_us,
                        (unsigned long long)p.timing[i].max_us);
    }
    im_shell_printf("}}\r\n");
}

void usb_display_print_status(void)
{
    usb_perf_snapshot_t p;
    usb_perf_snapshot(&p);
    im_shell_printf("usb_display: running=%u sample=%u age_ms=%llu\r\n",
                    (unsigned)s_ud.running, (unsigned)p.sequence,
                    (unsigned long long)((sys_time_get_us() - p.at_us) / 1000U));
    im_shell_printf("  panel=%ux%u input=%ux%u fmt=%s jpeg=%s connect=%d osd=%u touch_rotate=%u\r\n",
                    (unsigned)s_ud.panel_w, (unsigned)s_ud.panel_h,
                    (unsigned)s_ud.req_w, (unsigned)s_ud.req_h,
                    usb_display_format_name(s_ud.format),
                    s_ud.last_jpeg_422 ? "422/yuyv" : "420/nv12",
                    gadget_display_get_connect_status(),
                    (unsigned)usb_display_get_osd(), (unsigned)s_ud.touch_rotate);
    if (!p.osd.rates_valid) {
        im_shell_printf("  performance: waiting for first sample\r\n");
        return;
    }
    im_shell_printf("  submit_fps=%u.%u payload_Bps=%u submitted=%llu repeat=%llu\r\n",
                    (unsigned)(p.osd.submit_fps_x10 / 10U),
                    (unsigned)(p.osd.submit_fps_x10 % 10U),
                    (unsigned)p.osd.payload_bytes_s,
                    (unsigned long long)p.counters[UP_SUBMITTED],
                    (unsigned long long)p.counters[UP_REPEATS]);
    if (p.osd.cpu_valid) {
        im_shell_printf("  V1_nonidle=%u.%u%% (RTOS accounting, includes IRQ attribution)\r\n",
                        (unsigned)(p.osd.cpu_busy_x10 / 10U), (unsigned)(p.osd.cpu_busy_x10 % 10U));
    } else {
        im_shell_printf("  V1_nonidle=n/a\r\n");
    }
    if (p.heap.valid) {
        im_shell_printf("  heap_free=%u / %u B min_sampled=%u B sample_cost=%llu us\r\n",
                        (unsigned)p.heap.free_bytes, (unsigned)p.heap.capacity,
                        (unsigned)p.heap_min_sampled, (unsigned long long)p.sample_cost_us);
    } else {
        im_shell_printf("  heap=n/a\r\n");
    }
    for (unsigned i = 0; i < UP_STAGE_COUNT; ++i) {
        if (p.timing[i].count != 0U) {
            im_shell_printf("  %s: n=%llu avg=%llu max=%llu us (wall time)\r\n",
                            usb_perf_stage_names[i], (unsigned long long)p.timing[i].count,
                            (unsigned long long)(p.timing[i].sum_us / p.timing[i].count),
                            (unsigned long long)p.timing[i].max_us);
        } else {
            im_shell_printf("  %s: n=0 avg=n/a max=n/a\r\n", usb_perf_stage_names[i]);
        }
    }
    im_shell_printf("  bad=%llu reject=%llu decode_err=%llu submit_err=%llu alloc_err=%llu\r\n",
                    (unsigned long long)p.counters[UP_BAD_PACKET],
                    (unsigned long long)p.counters[UP_REJECT],
                    (unsigned long long)p.counters[UP_DECODE_ERROR],
                    (unsigned long long)p.counters[UP_SUBMIT_ERROR],
                    (unsigned long long)p.counters[UP_ALLOC_ERROR]);
    im_shell_printf("  batches=%llu jpeg_queued=%llu superseded=%llu overlap_packets=%llu overlap_bytes=%llu\r\n",
                    (unsigned long long)p.counters[UP_RX_BATCHES],
                    (unsigned long long)p.counters[UP_JPEG_QUEUED],
                    (unsigned long long)p.counters[UP_SUPERSEDED],
                    (unsigned long long)p.counters[UP_RX_OVERLAP_PACKETS],
                    (unsigned long long)p.counters[UP_RX_OVERLAP_BYTES]);
    im_shell_printf("  usb_display perf -> JSON; LCD FPS / end-to-end latency: unmeasured\r\n");
    usb_display_audio_print_status();
    hub_input_status();
}

/* 互斥锁必须在调度器启动后、任何 start/stop 之前初始化一次。 */
void usb_display_core_init(void)
{
    os_mutex_init(&s_ud_lock);
}
