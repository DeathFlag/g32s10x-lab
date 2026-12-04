/**
 * @file netbench.c
 * @brief 以太网吞吐摸底实现。
 *
 * 设计要点:
 *
 * 1. **复用 SDK 自带的 lwiperf**。它是 iperf2 兼容的服务端,PC 端用
 *    标准 iperf 就能打流,不需要在板子上写测速逻辑,也不需要写 PC
 *    端配套程序。测出来的就是 TCP 层真实吞吐(含协议栈开销)。
 *
 * 2. **IP 用静态配置**。默认 10.5.4.111/24,和 SDK 的 eth example 一致。
 *    PC 端把网卡配成 10.5.4.x/24 直连即可,不需要 DHCP 服务器。
 *
 * 3. **等链路协商完成再起服务**。PHY 自协商要几百毫秒到几秒,没起来
 *    就起服务端会出现"能 ping 通但打流是 0"的假象。
 *
 * 4. **双向都测**。收模型走的是 PC -> 板子方向,这是关键数字。
 *
 * 5. **打印换算结论**。把吞吐换算成"每 token 传一遍模型"的时间。
 */

#include "netbench.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "board_mac.h"
#include "driver_console.h"
#include "im_net_eth_adapter.h"
#include "im_time.h"
#include "lwip/apps/lwiperf.h"

/**
 * @brief 典型 GGUF 体积,用于把吞吐换算成每 token 的下界时间。
 *
 * 串流方案下每个 token 都要把整个模型从 PC 再传一遍,
 * 所以这里的数字就是每 token 的网络下界。
 */
static const struct {
    const char *name;
    uint32_t mib;
} s_models[] = {
    { "SmolLM2-135M Q4", 90U  },
    { "Qwen2.5-0.5B Q4", 400U },
    { "Llama-3.2-1B Q4", 800U },
};

#define NETBENCH_MODEL_COUNT \
    (sizeof(s_models) / sizeof(s_models[0]))

/** @brief 带格式化的串口输出。 */
static void netbench_printf(const char *format, ...)
{
    char buffer[512];
    va_list args;
    int length;

    va_start(args, format);
    length = vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);

    if (length <= 0) {
        return;
    }
    if ((size_t)length >= sizeof(buffer)) {
        length = (int)sizeof(buffer) - 1;
    }

    (void)driver_console_write_buffer((const uint8_t *)buffer, (size_t)length);
}

/** @brief 链路速度枚举转文字。 */
static const char *netbench_speed_name(hal_mac_speed_t speed)
{
    switch (speed) {
    case HAL_MAC_SPEED_10M:
        return "10M";
    case HAL_MAC_SPEED_100M:
        return "100M";
    default:
        return "未知";
    }
}

/** @brief 把 host 字节序的 IPv4 打印成点分十进制。 */
static void netbench_print_ip(uint32_t addr)
{
    netbench_printf("%lu.%lu.%lu.%lu",
                    (unsigned long)((addr >> 24) & 0xFFU),
                    (unsigned long)((addr >> 16) & 0xFFU),
                    (unsigned long)((addr >> 8) & 0xFFU),
                    (unsigned long)(addr & 0xFFU));
}

/**
 * @brief 等待链路 up 且拿到 IP。
 *
 * @return true 表示就绪。
 */
static bool netbench_wait_link(uint32_t timeout_ms)
{
    uint32_t waited = 0U;
    const uint32_t step_ms = 100U;
    bool reported = false;

    while (waited < timeout_ms) {
        im_net_eth_link_info_t link;
        im_net_ipv4_addr_t ip;

        if (im_net_eth_link_state_get(&link) == IM_OK) {
            if (link.link_up && !reported) {
                netbench_printf("  链路 up: %s %s duplex\r\n",
                                netbench_speed_name(link.speed),
                                link.duplex == HAL_MAC_DUPLEX_FULL ?
                                    "全" : "半");
                reported = true;
            }

            if (link.link_up &&
                im_net_eth_ip_get(&ip) == IM_OK && ip.addr != 0U) {
                return true;
            }
        }

        sys_time_delay_ms(step_ms);
        waited += step_ms;
    }

    return false;
}

/** @brief 报告类型转中文。 */
static const char *netbench_report_name(enum lwiperf_report_type type)
{
    switch (type) {
    case LWIPERF_TCP_DONE_SERVER:
        return "服务端完成";
    case LWIPERF_TCP_DONE_CLIENT:
        return "客户端完成";
    case LWIPERF_TCP_ABORTED_LOCAL:
        return "本端中止";
    case LWIPERF_TCP_ABORTED_LOCAL_DATAERROR:
        return "数据校验错";
    case LWIPERF_TCP_ABORTED_LOCAL_TXERROR:
        return "发送错";
    case LWIPERF_TCP_ABORTED_REMOTE:
        return "对端中止";
    default:
        return "其它";
    }
}

/**
 * @brief lwiperf 报告回调:一次打流结束后进来。
 *
 * 注意签名里的 local_addr/local_port 在 server 模式下是板子自己,
 * remote_* 才是 PC 端。
 */
static void netbench_report(void *arg, enum lwiperf_report_type report_type,
                            const ip_addr_t *local_addr, u16_t local_port,
                            const ip_addr_t *remote_addr, u16_t remote_port,
                            u32_t bytes_transferred, u32_t ms_duration,
                            u32_t bandwidth_kbitpsec)
{
    (void)arg;
    (void)local_addr;
    (void)local_port;
    (void)remote_addr;
    (void)remote_port;

    /* kbit/s -> MiB/s: kbit/s = 1000 bit/s, MiB = 1024*1024 字节。 */
    {
        uint32_t mibps_x100 = (uint32_t)(((uint64_t)bandwidth_kbitpsec *
                                          1000000ULL) / 8ULL /
                                         (1024ULL * 1024ULL) * 100ULL /
                                         1000ULL);
        uint32_t sec_x100_smollm = 0U;

        if (mibps_x100 != 0U) {
            sec_x100_smollm = (uint32_t)((90ULL * 10000ULL) / mibps_x100);
        }

        netbench_printf("[iperf] %s: %llu KiB / %lu ms = %lu.%02lu MiB/s"
                        " (%lu kbit/s)\r\n",
                        netbench_report_name(report_type),
                        (unsigned long long)bytes_transferred,
                        (unsigned long)ms_duration,
                        (unsigned long)(mibps_x100 / 100U),
                        (unsigned long)(mibps_x100 % 100U),
                        (unsigned long)bandwidth_kbitpsec);

        if (mibps_x100 != 0U) {
            netbench_printf("        按此速率,90MiB 模型每 token 需 %lu.%02lu s\r\n",
                            (unsigned long)(sec_x100_smollm / 100U),
                            (unsigned long)(sec_x100_smollm % 100U));
        }
    }
}

error_code_t g32s10_net_bench_run(void)
{
    error_code_t status;
    im_net_ipv4_addr_t ip;
    im_net_eth_link_info_t link;
    void *session;
    uint32_t i;

    netbench_printf("\r\n===== 以太网吞吐摸底(lwiperf, iperf2 兼容) =====\r\n");

    status = board_mac_init();
    if (status != IM_OK) {
        netbench_printf("板级 MAC/PHY 初始化失败 status=%d\r\n", (int)status);
        return status;
    }
    netbench_printf("板级 MAC/PHY 初始化完成\r\n");

    status = im_net_eth_start();
    if (status != IM_OK) {
        netbench_printf("以太网启动失败 status=%d\r\n", (int)status);
        return status;
    }

    netbench_printf("等链路协商...\r\n");
    if (!netbench_wait_link(15000U)) {
        netbench_printf("15 秒内链路没起来或没拿到 IP。\r\n");
        netbench_printf("检查: 网线是否插好、对端是否自适应、PHY 是否上电、"
                        "IP 网段是否与 PC 一致\r\n");
        return IM_ERR_TIMEOUT;
    }

    if (im_net_eth_ip_get(&ip) == IM_OK) {
        netbench_printf("\r\n板子 IP: ");
        netbench_print_ip(ip.addr);
        netbench_printf("  掩码: ");
        netbench_print_ip(ip.netmask);
        netbench_printf("  网关: ");
        netbench_print_ip(ip.gateway);
        netbench_printf("\r\n");
    }

    if (im_net_eth_link_state_get(&link) == IM_OK) {
        netbench_printf("链路: %s %s duplex,流控=%d\r\n",
                        netbench_speed_name(link.speed),
                        link.duplex == HAL_MAC_DUPLEX_FULL ? "全" : "半",
                        (int)link.flow_control);
    }

    session = lwiperf_start_tcp_server_default(netbench_report, NULL);
    if (session == NULL) {
        netbench_printf("lwiperf 服务端启动失败(端口 %u 可能被占用)\r\n",
                        (unsigned int)NETBENCH_PORT);
        return IM_ERR_NO_MEMORY;
    }

    netbench_printf("\r\nlwiperf 服务端已启动(iperf2 协议,默认端口 5001)\r\n");
    netbench_printf("------------------------------------------------\r\n");
    netbench_printf("PC 端: 网卡配成同网段(如 10.5.4.100/24),然后\r\n");
    netbench_printf("\r\n");
    netbench_printf("  1) ping 通性:\r\n");
    netbench_printf("     ping <板子IP>\r\n");
    netbench_printf("\r\n");
    netbench_printf("  2) PC -> 板子(收模型走这个方向,最关键):\r\n");
    netbench_printf("     iperf -c <板子IP> -i 1 -t 10\r\n");
    netbench_printf("\r\n");
    netbench_printf("  3) 板子 -> PC:\r\n");
    netbench_printf("     iperf -c <板子IP> -i 1 -t 10 -R\r\n");
    netbench_printf("\r\n");
    netbench_printf("  4) 多流压满:\r\n");
    netbench_printf("     iperf -c <板子IP> -i 1 -t 10 -w 256K -P 2\r\n");
    netbench_printf("\r\n");
    netbench_printf("必须是 iperf2(不是 iperf3,协议不兼容)。\r\n");
    netbench_printf("------------------------------------------------\r\n");

    netbench_printf("\r\n参考换算(百兆理论 12.5 MB/s,实测常见 9~11 MiB/s):\r\n");
    for (i = 0U; i < NETBENCH_MODEL_COUNT; ++i) {
        uint32_t sec_slow_x100 = (uint32_t)(((uint64_t)s_models[i].mib *
                                             10000ULL) / 900ULL);
        uint32_t sec_fast_x100 = (uint32_t)(((uint64_t)s_models[i].mib *
                                             10000ULL) / 1100ULL);

        netbench_printf("  %-18s %4luMiB  ->  %lu.%02lu ~ %lu.%02lu s/token\r\n",
                        s_models[i].name,
                        (unsigned long)s_models[i].mib,
                        (unsigned long)(sec_slow_x100 / 100U),
                        (unsigned long)(sec_slow_x100 % 100U),
                        (unsigned long)(sec_fast_x100 / 100U),
                        (unsigned long)(sec_fast_x100 % 100U));
    }

    netbench_printf("\r\n注意: 串流下每个 token 都要重新传一遍模型。\r\n");
    netbench_printf("若实测远低于 9 MiB/s,先看上面的链路速率是不是掉到 10M。\r\n");

    return IM_OK;
}
