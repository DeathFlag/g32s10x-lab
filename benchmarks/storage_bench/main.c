/**
 * @file main.c
 * @brief 存储读带宽摸底入口。
 *
 * 跑完打印结果后停在这里等复位重烧。
 */

#include "bench.h"

#include "im_log.h"
#include "im_time.h"

int main(void)
{
    error_code_t ret;

    ret = g32s10_storage_read_bench();

    IM_LOGI("存储读带宽摸底:结束 ret=%d,等待复位后重新烧写", (int)ret);

    for (;;) {
        sys_time_delay_ms(1000U);
    }

    return (int)ret;
}
