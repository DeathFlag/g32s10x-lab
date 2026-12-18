/**
 * @file usb_display_osd.h
 * @brief 板端 OSD 叠加。
 *
 * OSD 画在 JPEGD 解码之后、提交图层之前的 NV12 Y 平面上，
 * 因此完全不占用 USB 带宽 —— PC 端不知道它的存在。
 */
#ifndef USB_DISPLAY_OSD_H
#define USB_DISPLAY_OSD_H

#include <stdint.h>
#include <stdbool.h>

/* 位置模式，直接对应主机下发的 0x31 命令值。 */
#define USB_DISPLAY_OSD_OFF        0U
#define USB_DISPLAY_OSD_TOP_LEFT   1U
#define USB_DISPLAY_OSD_TOP_RIGHT  2U
#define USB_DISPLAY_OSD_BOT_LEFT   3U
#define USB_DISPLAY_OSD_BOT_RIGHT  4U
#define USB_DISPLAY_OSD_MODE_MAX   4U

/** @brief 一帧的统计快照，由 usb_display.c 填好后传进来。 */
typedef struct {
    uint16_t width;
    uint16_t height;
    uint32_t fps_x10;    /**< 新数据成功提交率 x10，不是 LCD 实测刷新率。 */
    uint32_t kbps;       /**< 已接受图像载荷速率，十进制 kB/s。 */
    uint32_t cpu_x10;    /**< V1 RTOS 非空闲时间比例 x10，含中断归属误差。 */
    uint32_t ram_free_k; /**< 堆可用总量，KiB；不是最大连续可分配块。 */
    uint32_t uptime_s;   /**< 从服务启动到现在的秒数。 */
    bool rates_valid;
    bool cpu_valid;
    bool heap_valid;
    uint8_t  mode;       /**< USB_DISPLAY_OSD_* 。 */
    uint8_t  rotation;   /**< 屏幕旋转方向 0=0° 1=90° 2=180° 3=270°。 */
} usb_display_osd_info_t;

/**
 * @brief 把统计信息画进一帧 NV12 的 Y 平面。
 * @param y_plane  Y 平面首地址（帧缓冲起始处）。
 * @param stride   行字节数（= 对齐后的宽度）。
 * @param w,h      有效画面宽高。
 * @param info     统计快照，mode 为 OFF 时直接返回。
 * @note 只写 Y 平面，UV 保持不动，所以文字是灰度的。
 */
void usb_display_osd_draw(uint8_t *y_plane, uint32_t stride,
                          uint32_t w, uint32_t h,
                          const usb_display_osd_info_t *info);

/**
 * @brief 把统计信息画进一帧 YUYV (4:2:2 打包) 帧缓冲。
 */
void usb_display_osd_draw_yuyv(uint8_t *yuyv, uint32_t stride_bytes,
                               uint32_t w, uint32_t h,
                               const usb_display_osd_info_t *info);

/**
 * @brief 把统计信息画进一帧 RGB565 帧缓冲（保证 AUTO / RGB565 模式下 OSD 不消失）。
 */
void usb_display_osd_draw_rgb565(uint16_t *fb, uint32_t stride_bytes,
                                 uint32_t w, uint32_t h,
                                 const usb_display_osd_info_t *info);

#endif /* USB_DISPLAY_OSD_H */
