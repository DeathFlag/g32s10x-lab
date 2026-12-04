/**
 * @file bench.c
 * @brief Measure the board's real FP32 peak, instead of assuming a clock.
 *
 * The GEMV model reported 0.13 GFLOP/s effective against an assumed 1 GHz
 * clock. Whether that means "15x headroom" or "already at the wall" depends
 * entirely on the real clock, so measure it rather than argue about it.
 *
 * Two loops, both sinked through a volatile so the optimiser cannot delete them:
 *   1. eight independent FMA chains  -> peak FP32 throughput
 *   2. Q4_0 nibble unpack + MAC      -> what a GEMV inner loop can reach
 *
 * The ratio (2)/(1) is the dequantisation tax: the number that says whether to
 * optimise the nibble unpack or the memory access.
 *
 * CCG:
 * 功能名: FP32 峰值与 Q4 反量化基准
 * 生效条件: 主循环已启动，串口可用
 * 子功能: peak_fma / q4_unpack
 * 执行: main 启动时调用 bench_run()
 * 验证方式: 串口出现两行 BENCH|，据此算出真实 GFLOP/s 与时钟
 * 不适用条件: 仅用于诊断，不参与对话路径
 */
#include <stdint.h>
#include <stdio.h>

#include "im_log.h"
#include "im_time.h"

#define BENCH_ITERS   (200000U)
#define BENCH_BLOCKS  (200000U)

static volatile float s_sink;

/**
 * @brief Peak FP32: eight independent accumulator chains.
 *
 * Eight chains, not one: a single chain measures add latency rather than
 * throughput. Eight keeps the FPU pipeline busy, which is what a GEMV can
 * actually approach.
 */
static void bench_peak(void)
{
    float a0 = 1.0f;
    float a1 = 1.0f, a2 = 1.0f, a3 = 1.0f;
    float a4 = 1.0f, a5 = 1.0f, a6 = 1.0f, a7 = 1.0f;
    const float b = 1.000001f;
    const float c = 0.0000001f;
    uint32_t i;
    uint64_t t0 = sys_time_get_us();
    uint64_t dt;

    for (i = 0U; i < BENCH_ITERS; i++) {
        a0 = a0 * b + c;
        a1 = a1 * b + c;
        a2 = a2 * b + c;
        a3 = a3 * b + c;
        a4 = a4 * b + c;
        a5 = a5 * b + c;
        a6 = a6 * b + c;
        a7 = a7 * b + c;
    }
    dt = sys_time_get_us() - t0;

    s_sink = a0 + a1 + a2 + a3 + a4 + a5 + a6 + a7;
    {
        double flops = 8.0 * (double)BENCH_ITERS * 2.0;

        IM_LOGI("BENCH|peak_fma iters=%lu dt=%lu us -> %.3f GFLOP/s",
                (unsigned long)BENCH_ITERS, (unsigned long)dt,
                (dt != 0U) ? (flops / ((double)dt * 1e-6) / 1e9) : 0.0);
    }
}

/**
 * @brief Q4_0 unpack+MAC, mirroring sp_gemv's inner block loop.
 *
 * Synthetic weights keep this pure arithmetic: same nibble extraction, same
 * scale multiply, same two-accumulator pattern. Landing well below peak here
 * means the unpack is the tax.
 */
static void bench_q4(void)
{
    static uint8_t block[18];
    float x[32];
    float sum = 0.0f;
    uint32_t i;
    uint64_t t0;
    uint64_t dt;

    for (i = 0U; i < 32U; i++) {
        x[i] = (float)i * 0.001f;
    }
    block[0] = 0x00U;
    block[1] = 0x3CU;
    for (i = 2U; i < 18U; i++) {
        block[i] = (uint8_t)(i * 7U);
    }

    t0 = sys_time_get_us();
    for (i = 0U; i < BENCH_BLOCKS; i++) {
        float d = 0.01f;
        uint32_t k;

        for (k = 0U; k < 16U; k++) {
            uint8_t q = block[2U + k];

            sum += ((float)(int)(q & 0x0FU) - 8.0f) * d * x[k];
            sum += ((float)(int)(q >> 4) - 8.0f) * d * x[k + 16U];
        }
    }
    dt = sys_time_get_us() - t0;

    s_sink = sum;
    {
        double flops = (double)BENCH_BLOCKS * 32.0 * 2.0;

        IM_LOGI("BENCH|q4_unpack blocks=%lu dt=%lu us -> %.3f GFLOP/s",
                (unsigned long)BENCH_BLOCKS, (unsigned long)dt,
                (dt != 0U) ? (flops / ((double)dt * 1e-6) / 1e9) : 0.0);
    }
}

/* The misa CSR probe was REMOVED after it crashed the board.
 *
 * Attempting to read misa raised "Illegal instruction mcause=0x00000002
 * mepc=0x8005bfcc" at 0.42 s, so this core does not implement that CSR. The trap
 * fired before the UI existed, which is why the screen never came up.
 *
 * That result is still useful: it rules out reading the ISA string from
 * hardware, and it means any future ISA feature detection must go through a
 * trap handler rather than a bare csrr.
 */

int bench_run(void)
{
    IM_LOGI("BENCH|start");
    bench_peak();
    bench_q4();
    IM_LOGI("BENCH|done");
    return 0;
}
