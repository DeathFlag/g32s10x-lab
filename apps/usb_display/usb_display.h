/**
 * @file usb_display.h
 * @brief G32S10/G32S107 USB 副屏应用：厂商 bulk 协议 + DPU 直出。
 *
 * 协议与 PC 端 tools/usb_display_host.py 一致：
 *   [AF 20 cmd val]                命令
 *   [AF 67 off3 len3 data...]      原始帧数据（offset/len 各 3 字节大端）
 *   [AF 66]                        翻页（提交一帧）
 *
 * 当 COLOR_FORMAT 设为 MJPEG(3) 时，[AF 67] 承载的是完整 JPEG 码流，
 * 板端在收到 [AF 66] 时用 JPEGD 解码成 NV12 再上屏。
 *
 * AUTO(4) 复用 RAW/PAN，并为每个新帧增加下列起始报文。多字节字段为大端。
 *   [AF 68 format seq32]                    format = RGB565(1) 或 MJPEG(3)
 *   [AF 69 x16 y16 w16 h16 base32 seq32]     物理面板坐标，局部 RGB565
 * 矩形的数据为紧密排列的 RGB565 行，从 RAW offset 0 开始。面积必须小于
 * 面板的 20%，base 必须等于最近接收的 RGB565 序号，seq = base + 1（模 2^32）。
 * AUTO 的 RGB565 分片顺序传输，PAN 前必须收齐。空 PAN 为保活。
 * HID 80 48 44 01 47 32 公布 AUTO 能力。
 */
#ifndef USB_DISPLAY_H
#define USB_DISPLAY_H

#include <stdbool.h>
#include <stdint.h>

#include "im_error.h"

/**
 * USB 设备标识。
 *
 * PID 必须用 0xAD13：这台 PC 上已经装好了旧版副屏项目留下的 WinUSB 驱动
 * （oem178/oem180/oem181.inf，libwdi 生成，匹配 USB\VID_A108&PID_AD13&MI_00）。
 * 沿用同一个 PID 可以让 Windows 直接把厂商接口绑到 WinUSB，无需再装任何驱动。
 * 换 PID 就会掉回 CM_PROB_FAILED_INSTALL。
 */
#define USB_DISPLAY_VID                 0xA108U
#define USB_DISPLAY_PID                 0xAD13U

/* ---- 应用层协议 ---- */
#define USB_DISPLAY_PKT_HEAD            0xAFU
#define USB_DISPLAY_TYPE_CMD            0x20U
#define USB_DISPLAY_TYPE_RAW            0x67U
#define USB_DISPLAY_TYPE_PAN            0x66U
#define USB_DISPLAY_TYPE_FRAME          0x68U
#define USB_DISPLAY_TYPE_RECT           0x69U

#define USB_DISPLAY_CMD_COLOR_FORMAT    0x00U
#define USB_DISPLAY_CMD_WIDTH_HIGH      0x01U
#define USB_DISPLAY_CMD_WIDTH_LOW       0x02U
#define USB_DISPLAY_CMD_HEIGHT_HIGH     0x03U
#define USB_DISPLAY_CMD_HEIGHT_LOW      0x04U
#define USB_DISPLAY_CMD_BLANK_MODE      0x1FU
#define USB_DISPLAY_CMD_TOUCH_ROTATE    0x30U
/**
 * 板端 OSD 开关 + 位置。val:
 *   0 = 关
 *   1 = 左上   2 = 右上   3 = 左下   4 = 右下
 * OSD 由板端自己画在解码后的 NV12 上，不占用 USB 带宽。
 */
#define USB_DISPLAY_CMD_OSD             0x31U

#define USB_DISPLAY_FMT_RGB565          1U
#define USB_DISPLAY_FMT_XRGB8888        2U
/**
 * MJPEG：raw 通道承载完整 JPEG 码流，板端用 JPEGD 硬件解码成 NV12 直送 DPU。
 * NV12 一帧只有 RGB565 的 3/8 大小，USB 占用从 22 MB/s 降到 3 MB/s。
 */
#define USB_DISPLAY_FMT_MJPEG           3U
#define USB_DISPLAY_FMT_AUTO            4U

#define USB_DISPLAY_RECT_MAX_AREA_PCT  20U

#define USB_DISPLAY_BLANK_ON            1U
#define USB_DISPLAY_BLANK_POWERDOWN     2U

/** HID 触摸报文长度（不含 report ID）。 */
#define USB_DISPLAY_HID_REPORT_LEN      6U
/** HID 逻辑坐标上限，与旧固件一致。 */
#define USB_DISPLAY_HID_LOGICAL_MAX     32767U

/**
 * @brief 初始化内部互斥锁。
 * @note 必须在 FreeRTOS 调度器启动之后、任何 usb_display_start() 之前调用一次。
 */
void usb_display_core_init(void);

/**
 * @brief 启动 USB 副屏服务。
 * @return IM_OK 或错误码。
 * @note 线程上下文调用。重复调用是幂等的。
 */
error_code_t usb_display_start(void);

/**
 * @brief 停止 USB 副屏服务并释放全部资源。
 * @return IM_OK 或错误码。
 */
error_code_t usb_display_stop(void);

/** @brief 服务是否在运行。 */
bool usb_display_is_running(void);

/** @brief 通过 shell 打印运行状态与统计。 */
void usb_display_print_status(void);
void usb_display_perf_poll(void);
void usb_display_print_perf(void);

/**
 * @brief 告诉触摸模块面板分辨率（用于把坐标归一化到 0..32767）。
 * @note 由核心在打开帧缓冲后调用，触摸线程启动前必须已设置。
 */
void usb_display_touch_set_panel(uint16_t w, uint16_t h);

/**
 * @brief 读取主机下发的坐标旋转角（0/90/180/270）。
 * @note 触摸模块用它计算上报方向，与 PC 端 --rotate 对应。
 */
uint8_t usb_display_get_touch_rotate(void);

/**
 * @brief 设置板端 OSD 模式。
 * @param mode 0=关，1=左上，2=右上，3=左下，4=右下。
 * @return IM_OK 或 IM_ERR_INVALID_PARAM。
 */
error_code_t usb_display_set_osd(uint8_t mode);

/** @brief 读取当前 OSD 模式。 */
uint8_t usb_display_get_osd(void);

#endif /* USB_DISPLAY_H */
