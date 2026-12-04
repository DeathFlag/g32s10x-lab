/**
 * @file main_hal.c
 * @brief tR 隐藏验证的 main。
 */

#include <stdint.h>

#include "halpipe.h"
#include "im_log.h"
#include "im_time.h"

int main(void)
{
    IM_LOGI("HP|main enter");
    halpipe_run();
    IM_LOGI("HP|main done");

    for (;;) {
        sys_time_delay_ms(1000U);
    }
    return 0;
}
