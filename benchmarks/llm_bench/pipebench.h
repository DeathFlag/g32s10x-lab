/**
 * @file pipebench.h
 * @brief NAND 流水线加速验证入口。
 */
#ifndef PIPEBENCH_H
#define PIPEBENCH_H

#ifdef __cplusplus
extern "C" {
#endif

/** @brief 跑完整的流水线对比测试，结果以 PIPE| 前缀打到串口。 */
void pipebench_run(void);

#ifdef __cplusplus
}
#endif

#endif /* PIPEBENCH_H */
