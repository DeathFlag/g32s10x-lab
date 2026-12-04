/* NAND synchronous read/compute benchmark. The reordered case uses two RAM
 * buffers but each im_sfc_nand_read completes before compute starts. This
 * measures ordering overhead, not asynchronous DMA or hidden NAND tR.
 * Historical measurements in REPORT*.md are not evidence of overlap.
 */

#include "pipebench.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "board_sfc.h"
#include "im_error.h"
#include "im_log.h"
#include "im_sfc.h"
#include "im_sfc_device.h"
#include "im_sfc_nand.h"
#include "im_time.h"

#define PB_PAGE (2048U)
#define PB_PAGES_PER_BLOCK (64U)

/** @brief 测多少页。512 页 = 8 个块 = 1 MiB，够摊掉计时噪声。 */
#define PB_PAGES (512U)

/** @brief 起始块，避开固件区。 */
#define PB_START_BLOCK (600U)

static im_sfc_nand_t s_nand;
static float s_x[576];
static uint8_t s_page_a[PB_PAGE] __attribute__((aligned(64)));
static uint8_t s_page_b[PB_PAGE] __attribute__((aligned(64)));

/* ==========================================================================
 * Q4_0 计算内核（与 spill.c / mm.c 同一份逻辑）
 * ========================================================================== */

static float pb_fp16(uint16_t h)
{
    uint32_t sign = (uint32_t)(h & 0x8000U) << 16;
    uint32_t exp = (h >> 10) & 0x1FU;
    uint32_t mant = h & 0x03FFU;
    uint32_t bits;

    if (exp == 0U) {
        if (mant == 0U) {
            bits = sign;
        } else {
            exp = 127U - 15U + 1U;
            while ((mant & 0x0400U) == 0U) {
                mant <<= 1;
                exp--;
            }
            mant &= 0x03FFU;
            bits = sign | (exp << 23) | (mant << 13);
        }
    } else if (exp == 0x1FU) {
        bits = sign | 0x7F800000U | (mant << 13);
    } else {
        bits = sign | ((exp + (127U - 15U)) << 23) | (mant << 13);
    }
    {
        float out;
        memcpy(&out, &bits, sizeof(out));
        return out;
    }
}

/**
 * @brief 对一整页 Q4_0 权重算 gemv 的等价计算量。
 *
 * 一页 2048 B = 113 个 Q4_0 block（2048/18 = 113.7），每个 block 覆盖 32
 * 权重，共 3616 次乘加。这就是"读一页的时间能算多少活"的真实分母。
 *
 * 第一版只算了 3 行（972 字节中约 3 个 block），实测 29 µs，远低于真实
 * 的 50.9 µs/页，导致流水线看起来没有收益。改成整页算满。
 */
static float pb_compute_page(const uint8_t *page, const float *x,
                             uint32_t n_x)
{
    uint32_t nblk = PB_PAGE / 18U;
    float total = 0.0f;
    uint32_t b;

    if (!x || n_x < 32 || n_x % 32) return 0.0f;
    for (b = 0U; b < nblk; b++) {
        const uint8_t *blk = page + b * 18U;
        float d = pb_fp16((uint16_t)(blk[0] | ((uint16_t)blk[1] << 8)));
        const float *xa = x + (b % (n_x / 32U)) * 32U;
        float sum = 0.0f;
        uint32_t i;

        for (i = 0U; i < 16U; i++) {
            uint8_t q = blk[2U + i];

            sum += ((float)(int)(q & 0x0FU) - 8.0f) * d * xa[i];
            sum += ((float)(int)(q >> 4) - 8.0f) * d * xa[i + 16U];
        }
        total += sum;
    }
    return total;
}

/* ==========================================================================
 * NAND 打开
 * ========================================================================== */

static error_code_t pb_nand_open(void)
{
    im_sfc_nand_config_t config;
    im_sfc_device_config_t board_config;
    error_code_t ret;

    ret = board_sfc_register_devices();
    if (ret != IM_OK) {
        return ret;
    }
    ret = im_sfc_nand_config_default(&config);
    if (ret != IM_OK) {
        return ret;
    }
    ret = im_sfc_device_config_get(IM_SFC_DEVICE_ID_DEFAULT, &board_config);
    if (ret != IM_OK) {
        return ret;
    }
    config.sfc_config.device_config.sample_delay =
        board_config.board.sample_delay_init;
    config.sfc_config.device_config.ce_inactive_level =
        board_config.board.ce_inactive_level;
    config.sfc_config.device_config.hold_inactive_level =
        board_config.board.hold_inactive_level;
    config.sfc_config.device_config.wp_inactive_level =
        board_config.board.wp_inactive_level;

    return im_sfc_nand_init(&s_nand, &config);
}

/* Serial read, then compute. */
static uint64_t pb_serial(uint32_t n_pages, float *work, uint32_t nx,
                          uint64_t *read_us, uint64_t *comp_us)
{
    uint64_t t0 = sys_time_get_us();
    uint64_t r_acc = 0U;
    uint64_t c_acc = 0U;
    uint32_t i;

    for (i = 0U; i < n_pages; i++) {
        uint32_t blk = PB_START_BLOCK + i / PB_PAGES_PER_BLOCK;
        uint32_t pg = i % PB_PAGES_PER_BLOCK;
        uint64_t tr = sys_time_get_us();

        if (im_sfc_nand_read(&s_nand, blk, pg, 0U, s_page_a, PB_PAGE, 0U) != IM_OK) {
            IM_LOGE("PB|read failed; measurement aborted");
            return UINT64_MAX;
        }
        r_acc += sys_time_get_us() - tr;

        {
            uint64_t tc = sys_time_get_us();

            *work += pb_compute_page(s_page_a, s_x, nx);
            c_acc += sys_time_get_us() - tc;
        }
    }
    *read_us = r_acc;
    *comp_us = c_acc;
    return sys_time_get_us() - t0;
}

/* Prefetch order control: reads are synchronous and cannot overlap. */
static uint64_t pb_pipelined(uint32_t n_pages, float *work, uint32_t nx,
                             uint64_t *read_us, uint64_t *comp_us)
{
    uint64_t t0 = sys_time_get_us();
    uint64_t r_acc = 0U;
    uint64_t c_acc = 0U;
    uint8_t *bufs[2] = { s_page_a, s_page_b };
    uint32_t cur = 0U;
    uint32_t i;

    /* 预先读第 0 页。 */
    {
        uint64_t tr = sys_time_get_us();

        if (im_sfc_nand_read(&s_nand, PB_START_BLOCK, 0U, 0U, bufs[0],
                               PB_PAGE, 0U) != IM_OK) {
            IM_LOGE("PB|read failed; measurement aborted");
            return UINT64_MAX;
        }
        r_acc += sys_time_get_us() - tr;
    }

    for (i = 0U; i < n_pages; i++) {
        uint32_t next = i + 1U;

        /* 先发下一页的读（数据落到另一个缓冲）。 */
        if (next < n_pages) {
            uint32_t blk = PB_START_BLOCK + next / PB_PAGES_PER_BLOCK;
            uint32_t pg = next % PB_PAGES_PER_BLOCK;
            uint64_t tr = sys_time_get_us();

            if (im_sfc_nand_read(&s_nand, blk, pg, 0U, bufs[cur ^ 1U],
                                   PB_PAGE, 0U) != IM_OK) {
            IM_LOGE("PB|read failed; measurement aborted");
            return UINT64_MAX;
        }
            r_acc += sys_time_get_us() - tr;
        }

        /* 再算当前页。此时 NAND 已经空闲，而 CPU 在算 RAM 里的数据。 */
        {
            uint64_t tc = sys_time_get_us();

            *work += pb_compute_page(bufs[cur], s_x, nx);
            c_acc += sys_time_get_us() - tc;
        }
        cur ^= 1U;
    }
    *read_us = r_acc;
    *comp_us = c_acc;
    return sys_time_get_us() - t0;
}

/** @brief C：只读不算 —— 纯 NAND 带宽基线。 */
static uint64_t pb_read_only(uint32_t n_pages, uint64_t *read_us)
{
    uint64_t t0 = sys_time_get_us();
    uint64_t acc = 0U;
    uint32_t i;

    for (i = 0U; i < n_pages; i++) {
        uint32_t blk = PB_START_BLOCK + i / PB_PAGES_PER_BLOCK;
        uint32_t pg = i % PB_PAGES_PER_BLOCK;
        uint64_t tr = sys_time_get_us();

        if (im_sfc_nand_read(&s_nand, blk, pg, 0U, s_page_a, PB_PAGE, 0U) != IM_OK) {
            IM_LOGE("PB|read failed; measurement aborted");
            return UINT64_MAX;
        }
        acc += sys_time_get_us() - tr;
    }
    *read_us = acc;
    return sys_time_get_us() - t0;
}

/** @brief D：只算不读 —— 纯计算基线。 */
static uint64_t pb_compute_only(uint32_t n_pages, float *work, uint32_t nx,
                                uint64_t *comp_us)
{
    uint64_t t0 = sys_time_get_us();
    uint64_t acc = 0U;
    uint32_t i;

    for (i = 0U; i < n_pages; i++) {
        uint64_t tc = sys_time_get_us();

        *work += pb_compute_page(s_page_a, s_x, nx);
        acc += sys_time_get_us() - tc;
    }
    *comp_us = acc;
    return sys_time_get_us() - t0;
}

/* ==========================================================================
 * 入口
 * ========================================================================== */

/** @brief 计算用的输入向量（静态分配，避免堆碎片）。 */


void pipebench_run(void)
{
    error_code_t ret;
    float work = 0.0f;
    uint64_t us_serial, us_pipe, us_read, us_comp;
    uint64_t r_serial, c_serial, r_pipe, c_pipe, r_read, c_only;
    double mib_per_s;
    uint32_t i;

    for (i = 0U; i < (uint32_t)(sizeof(s_x) / sizeof(s_x[0])); i++) {
        s_x[i] = 0.001f * (float)(i % 97U);
    }

    IM_LOGI("PIPE|START|nand pipeline acceleration bench");

    ret = pb_nand_open();
    if (ret != IM_OK) {
        IM_LOGE("PIPE|nand open ret=%d", (int)ret);
        return;
    }
    IM_LOGI("PIPE|nand ok chip=%s start_block=%lu pages=%lu",
            s_nand.flash_info.name, (unsigned long)PB_START_BLOCK,
            (unsigned long)PB_PAGES);

    /* Consume all 113 complete Q4 blocks against the 576-element vector. */
    IM_LOGI("PIPE|warmup");
    work += pb_compute_page(s_page_a, s_x, 576U);

    /* --- 纯读 --- */
    us_read = pb_read_only(PB_PAGES, &r_read);
    if (us_read == UINT64_MAX) return;
    mib_per_s = (double)PB_PAGES * PB_PAGE * 1000000.0 /
                ((double)(r_read ? r_read : 1U) * 1048576.0);
    IM_LOGI("PIPE|READ_ONLY|%lu pages|%lums|%lu.%02lu MiB/s",
            (unsigned long)PB_PAGES, (unsigned long)(us_read / 1000ULL),
            (unsigned long)((uint64_t)(mib_per_s * 100.0) / 100ULL),
            (unsigned long)((uint64_t)(mib_per_s * 100.0) % 100ULL));

    /* --- 纯算 --- */
    us_comp = pb_compute_only(PB_PAGES, &work, 576U, &c_only);
    if (us_comp == UINT64_MAX) return;
    IM_LOGI("PIPE|COMPUTE_ONLY|%lu pages|%lums|%lu us/page",
            (unsigned long)PB_PAGES, (unsigned long)(us_comp / 1000ULL),
            (unsigned long)(c_only / PB_PAGES));

    /* --- 串行 --- */
    us_serial = pb_serial(PB_PAGES, &work, 576U, &r_serial, &c_serial);
    if (us_serial == UINT64_MAX) return;
    mib_per_s = (double)PB_PAGES * PB_PAGE * 1000000.0 /
                ((double)(us_serial ? us_serial : 1U) * 1048576.0);
    IM_LOGI("PIPE|SERIAL|%lums|read=%lums compute=%lums|%lu.%02lu MiB/s",
            (unsigned long)(us_serial / 1000ULL),
            (unsigned long)(r_serial / 1000ULL),
            (unsigned long)(c_serial / 1000ULL),
            (unsigned long)((uint64_t)(mib_per_s * 100.0) / 100ULL),
            (unsigned long)((uint64_t)(mib_per_s * 100.0) % 100ULL));

    /* --- 流水 --- */
    us_pipe = pb_pipelined(PB_PAGES, &work, 576U, &r_pipe, &c_pipe);
    if (us_pipe == UINT64_MAX) return;
    mib_per_s = (double)PB_PAGES * PB_PAGE * 1000000.0 /
                ((double)(us_pipe ? us_pipe : 1U) * 1048576.0);
    IM_LOGI("PIPE|REORDERED|%lums|read=%lums compute=%lums|%lu.%02lu MiB/s",
            (unsigned long)(us_pipe / 1000ULL),
            (unsigned long)(r_pipe / 1000ULL),
            (unsigned long)(c_pipe / 1000ULL),
            (unsigned long)((uint64_t)(mib_per_s * 100.0) / 100ULL),
            (unsigned long)((uint64_t)(mib_per_s * 100.0) % 100ULL));

    /* --- 收益 --- */
    if (us_pipe > 0U) {
        IM_LOGI("PIPE|GAIN|serial=%luus|pipe=%luus|speedup=%lu.%02lu",
                (unsigned long)us_serial, (unsigned long)us_pipe,
                (unsigned long)((us_serial * 100ULL) / us_pipe / 100ULL),
                (unsigned long)((us_serial * 100ULL) / us_pipe % 100ULL));
    }
    IM_LOGI("PIPE|work=%f", (double)work);
    IM_LOGI("PIPE|END");
}
