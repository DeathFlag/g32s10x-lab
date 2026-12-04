/**
 * @file bench.h
 * @brief 存储顺序读带宽摸底(为 diskinfer 移植做可行性标定)。
 *
 * 只做只读测量:用 MSC 裸块接口顺序读介质,测出 MB/s。
 * 不挂载文件系统、不写介质、不需要对卡做任何格式化。
 */
#ifndef BENCH_H
#define BENCH_H

#include <stdint.h>

#include "im_error.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 顺序读缓冲区大小。
 *
 * 这里也是单次读取的最大块,默认 256KiB。缓冲区放 BSS(PSRAM),
 * 不占 FreeRTOS 堆。
 */
#ifndef BENCH_BUF_BYTES
#define BENCH_BUF_BYTES (256U * 1024U)
#endif

/**
 * @brief 每个档位重复轮数,取最快一轮,避开首次读卡的开销。
 */
#ifndef BENCH_ITERATIONS
#define BENCH_ITERATIONS 3U
#endif

/**
 * @brief 每个档位扫过的总字节数(默认 16MiB)。
 *
 * 太小会被起停开销污染,太大则上板等待很久。16MiB 在
 * 20MB/s 上约 0.8 秒,在 2MB/s 上约 8 秒。
 */
#ifndef BENCH_SCAN_BYTES
#define BENCH_SCAN_BYTES (16U * 1024U * 1024U)
#endif

/** @brief 参与扫描的控制器数量,G32S10 有 MSC0/MSC1。 */
#ifndef BENCH_CONTROLLERS
#define BENCH_CONTROLLERS 2U
#endif

/**
 * @brief 带宽摸底入口。
 *
 * 打印各控制器卡信息后,对每个可用介质按 4/16/32/64/128/256KiB
 * 的块大小做顺序读,给出实测 MB/s,并按典型 GGUF 体积换算出
 * "每 token 一次全量读"的时间下界。
 *
 * @return IM_OK 至少测到一个介质,其它错误码表示全部失败。
 */
error_code_t g32s10_storage_read_bench(void);

#ifdef __cplusplus
}
#endif

#endif /* BENCH_H */
