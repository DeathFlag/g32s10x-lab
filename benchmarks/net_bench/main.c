/**
 * @file main.c
 * @brief 以太网吞吐摸底入口。
 *
 * 服务端起来后常驻,PC 端反复跑 iperf 即可,不用复位。
 */

#include "netbench.h"

#include "im_log.h"
#include "im_time.h"

int main(void)
{
    error_code_t ret;

    ret = g32s10_net_bench_run();
    if (ret != IM_OK) {
        IM_LOGE("以太网吞吐摸底:启动失败 ret=%d", (int)ret);
    }

    IM_LOGI("以太网吞吐摸底:常驻中,PC 端可以反复打流,复位结束");

    for (;;) {
        sys_time_delay_ms(1000U);
    }

    return (int)ret;
}
