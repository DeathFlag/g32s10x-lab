/**
 * @file runbench.h
 * @brief G32S10 上跑纯 C 大模型的两项前置实测。
 *
 * 1. 板载 SPI NAND(F35SQA001G, 1Gbit=128MiB) 的裸页读带宽。
 *    模型权重放哪里、每 token 要多久，全由这一个数字决定。
 *
 * 2. APS256 PSRAM 的上半区(0x81000000-0x82000000)能不能真的用。
 *    链接窗口已经被 SPL 放开到 32MiB，但"放开"不等于"可用"。
 *
 * 两项都是只读/自毁式测试：NAND 只读不写不擦，PSRAM 写的是自己 malloc 到的缓冲区。
 */
#ifndef RUNBENCH_H
#define RUNBENCH_H

#include <stdint.h>

#include "im_error.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 跑完全部实测。
 *
 * 先测 PSRAM(不依赖任何外部状态)，再测 NAND。任一项失败都不影响另一项。
 *
 * @return IM_OK 全部跑完(单项失败只在结果里体现)，其它表示连入口都没跑到。
 */
error_code_t g32s10_llm_bench_run(void);

#ifdef __cplusplus
}
#endif

#endif /* RUNBENCH_H */
