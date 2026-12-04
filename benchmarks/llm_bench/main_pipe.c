/**
 * @file main_pipe.c
 * @brief 流水线加速测试的 main。
 *
 * 与另两条路线互斥（由 CMakeLists 的 LLM_ROUTE 选择）。
 */

#include <stdint.h>

#include "im_log.h"
#include "im_time.h"
#include "pipebench.h"

int main(void)
{
    IM_LOGI("PIPE|main enter");
    pipebench_run();
    IM_LOGI("PIPE|main done");

    for (;;) {
        sys_time_delay_ms(1000U);
    }
    return 0;
}
