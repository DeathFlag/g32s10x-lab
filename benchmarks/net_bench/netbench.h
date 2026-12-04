/**
 * @file netbench.h
 * @brief 以太网吞吐摸底(为 diskinfer 串流方案做可行性标定)。
 *
 * 起一个 lwiperf 服务端(iperf2 兼容),PC 端用 iperf -c <板子IP> -i 1 -t 10
 * 打流,就能拿到板子的 TCP 接收/发送真实吞吐。
 */
#ifndef NETBENCH_H
#define NETBENCH_H

#include <stdint.h>

#include "im_error.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief lwiperf 服务端口。
 *
 * iperf2 里 iperf -c <ip> 默认连 5001,保持默认即可。
 */
#ifndef NETBENCH_PORT
#define NETBENCH_PORT 5001U
#endif

/**
 * @brief 以太网吞吐摸底入口。
 *
 * 板级 MAC/PHY 初始化 -> lwIP netif 起来 -> 等链路协商 -> 起 lwiperf
 * 服务端 -> 打印本机 IP 和 PC 端该敲的命令 -> 常驻。
 *
 * @return IM_OK 服务端已启动,其它错误码表示初始化失败。
 */
error_code_t g32s10_net_bench_run(void);

#ifdef __cplusplus
}
#endif

#endif /* NETBENCH_H */
