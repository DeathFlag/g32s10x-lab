/**
 * @file main.c
 * @brief G32S107 EVB USB 副屏应用入口。
 *
 * 启动后自动拉起副屏服务，之后可以在串口 shell 里用 usb_display 命令控制：
 *
 *   usb_display start    启动（已启动则无动作）
 *   usb_display stop     停止并释放资源
 *   usb_display restart  先停后起（换线/异常后重新枚举）
 *   usb_display status   打印帧率、收包统计、连接状态
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "im_config.h"
#include "im_error.h"
#include "im_log.h"
#include "im_shell.h"
#include "im_time.h"
#include "os/os.h"

#include "usb_display.h"
#include "usb_display_library.h"
#include "usb_display_hub.h"
#include "ui/hub_theme.h"
#ifdef HUB_BENCH
#include "usb_display_bench.h"
#endif

#define USB_DISPLAY_AUTOSTART_DELAY_MS  800U

static int usb_display_cmd(int argc, char *argv[], void *user_ctx)
{
    const char *sub;
    error_code_t ret;

    (void)user_ctx;

    sub = (argc >= 2) ? argv[1] : "status";

#ifdef HUB_LOCAL_MUSIC
    if (!strcmp(sub, "music"))
        return hub_library_command(argc-2,argv+2);
#endif
    if (strcmp(sub, "start") == 0) {
        ret = usb_display_start();
        im_shell_printf("usb_display start: %s (%d)\r\n",
                        (ret == IM_OK) ? "ok" : "failed", (int)ret);
    } else if (strcmp(sub, "stop") == 0) {
        ret = usb_display_stop();
        im_shell_printf("usb_display stop: %s (%d)\r\n",
                        (ret == IM_OK) ? "ok" : "failed", (int)ret);
    } else if (strcmp(sub, "restart") == 0) {
        (void)usb_display_stop();
        os_msleep(200U);
        ret = usb_display_start();
        im_shell_printf("usb_display restart: %s (%d)\r\n",
                        (ret == IM_OK) ? "ok" : "failed", (int)ret);
    } else if (strcmp(sub, "osd") == 0) {
        const char *v = (argc >= 3) ? argv[2] : "on";
        uint8_t mode;

        if (strcmp(v, "off") == 0) {
            mode = 0U;
        } else if (strcmp(v, "on") == 0) {
            mode = 1U;
        } else {
            mode = (uint8_t)atoi(v);
        }
        ret = usb_display_set_osd(mode);
        im_shell_printf("usb_display osd: mode=%u %s (%d)\r\n",
                        (unsigned)mode, (ret == IM_OK) ? "ok" : "failed", (int)ret);
    } else if (strcmp(sub, "perf") == 0) {
        usb_display_print_perf();
    } else if (strcmp(sub, "rt") == 0) {
        return hub_theme_shell_cmd(argc - 2, argv + 2);
#ifdef HUB_BENCH
    } else if (strcmp(sub, "bench") == 0) {
        return usb_display_bench_command(argc - 2, argv + 2);
#endif
    } else if (strcmp(sub, "theme") == 0) {
        const char *id = (argc >= 3) ? argv[2] : "toggle";
        bool ok = usb_hub_set_theme(id);
        im_shell_printf("usb_display theme: %s %s\r\n", id, ok ? "ok" : "failed");
        if (!ok) return -1;
    } else if (strcmp(sub, "orb") == 0) {
        const char *v = (argc >= 3) ? argv[2] : "toggle";
        int mode = strcmp(v, "on") == 0 ? 0 : strcmp(v, "off") == 0 ? 1 : 2;
        bool ok = usb_hub_set_orb(mode);
        im_shell_printf("usb_display orb: %s %s\r\n", v, ok ? "ok" : "failed");
        if (!ok) return -1;
    } else if (strcmp(sub, "status") == 0) {
        usb_display_print_status();
        usb_hub_print_status();
    } else {
        im_shell_printf("usage: usb_display [start|stop|restart|status|perf|osd on|off|0-4|theme anchor|steampunk|toggle|orb on|off|toggle]\r\n");
        return -1;
    }

    return 0;
}

static const im_shell_command_t s_usb_display_cmd = {
    .name    = "usb_display",
    .usage   = "usb_display [start|stop|restart|status|perf|osd 0-4]",
    .help    = "USB secondary display service control",
    .handler = usb_display_cmd,
    .user_ctx = NULL,
};

/* shell 提供的自定义命令挂载点，在 im_shell_init() 期间调用。 */
error_code_t im_shell_custom_commands_register(void)
{
    return im_shell_register_command(&s_usb_display_cmd);
}

int main(void)
{
    error_code_t ret;

    IM_LOGI("usb_display: app start");

    usb_display_core_init();
#ifdef HUB_LOCAL_MUSIC
    /* The radio ROM upload can stall interrupts for longer than a DMA period.
     * Finish it before bias ramp and USB enumeration. No implicit association. */
    hub_library_start();
#endif

    /* 等 USB / 面板供电稳定，再拉起 gadget。 */
    os_msleep(USB_DISPLAY_AUTOSTART_DELAY_MS);

    ret = usb_display_start();
    if (ret != IM_OK) {
        IM_LOGE("usb_display: autostart failed ret=%d, run usb_display start manually",
                (int)ret);
    } else {
        IM_LOGI("usb_display: autostart done, waiting for host frames");
    }

    for (;;) {
        os_msleep(1000U);
        usb_display_perf_poll();
    }

    return 0;
}
