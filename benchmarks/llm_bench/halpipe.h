/**
 * @file halpipe.h
 * @brief NAND tR 隐藏验证入口。
 */
#ifndef HALPIPE_H
#define HALPIPE_H

#ifdef __cplusplus
extern "C" {
#endif

/** @brief 跑完整的读/算重叠对比测试，结果以 HP| 前缀打到串口。 */
void halpipe_run(void);

#ifdef __cplusplus
}
#endif

#endif /* HALPIPE_H */
