/* NAND synchronous read/compute benchmark. The reordered case uses two RAM
 * buffers but each im_sfc_nand_read completes before compute starts. This
 * measures ordering overhead, not asynchronous DMA or hidden NAND tR.
 * Historical measurements in REPORT*.md are not evidence of overlap.
 */

#include "halpipe.h"

#include <stdint.h>
#include <string.h>

#include "board_sfc.h"
#include "im_error.h"
#include "im_log.h"
#include "im_sfc.h"
#include "im_sfc_device.h"
#include "im_sfc_nand.h"
#include "im_time.h"

#define HP_PAGE (2048U)
#define HP_PAGES_PER_BLOCK (64U)
#define HP_START_BLOCK (700U)
#define HP_PAGES (512U)

static im_sfc_nand_t s_nand;
static uint8_t s_buf_a[HP_PAGE + 64] __attribute__((aligned(64)));
static uint8_t s_buf_b[HP_PAGE + 64] __attribute__((aligned(64)));
static float s_x[576];

/* ==========================================================================
 * 计算内核
 * ========================================================================== */

static float hp_fp16(uint16_t h)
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

/** @brief 整页 Q4_0 的 gemv 等价计算量。 */
static float hp_compute(const uint8_t *page, const float *x)
{
    uint32_t nblk = HP_PAGE / 18U;
    float total = 0.0f;
    uint32_t b;

    for (b = 0U; b < nblk; b++) {
        const uint8_t *blk = page + b * 18U;
        float d = hp_fp16((uint16_t)(blk[0] | ((uint16_t)blk[1] << 8)));
        const float *xa = x + (b % 18U) * 32U;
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
 * 打开 NAND 并拿到底层 HAL 句柄
 * ========================================================================== */

static error_code_t hp_nand_open(void)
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

/* ==========================================================================
 * 三种测法（都用同步 read，作为对照）
 * ========================================================================== */

static uint64_t hp_read_only(uint32_t n, uint64_t *read_us)
{
    uint64_t t0 = sys_time_get_us();
    uint64_t acc = 0U;
    uint32_t i;

    for (i = 0U; i < n; i++) {
        uint32_t blk = HP_START_BLOCK + i / HP_PAGES_PER_BLOCK;
        uint32_t pg = i % HP_PAGES_PER_BLOCK;
        uint64_t tr = sys_time_get_us();

        if (im_sfc_nand_read(&s_nand, blk, pg, 0U, s_buf_a, HP_PAGE, 0U) != IM_OK) {
            IM_LOGE("HP|read failed; measurement aborted");
            return UINT64_MAX;
        }
        acc += sys_time_get_us() - tr;
    }
    *read_us = acc;
    return sys_time_get_us() - t0;
}

static uint64_t hp_serial(uint32_t n, float *work, uint64_t *read_us,
                          uint64_t *comp_us)
{
    uint64_t t0 = sys_time_get_us();
    uint64_t r = 0U;
    uint64_t c = 0U;
    uint32_t i;

    for (i = 0U; i < n; i++) {
        uint32_t blk = HP_START_BLOCK + i / HP_PAGES_PER_BLOCK;
        uint32_t pg = i % HP_PAGES_PER_BLOCK;
        uint64_t tr = sys_time_get_us();

        if (im_sfc_nand_read(&s_nand, blk, pg, 0U, s_buf_a, HP_PAGE, 0U) != IM_OK) {
            IM_LOGE("HP|read failed; measurement aborted");
            return UINT64_MAX;
        }
        r += sys_time_get_us() - tr;
        {
            uint64_t tc = sys_time_get_us();

            *work += hp_compute(s_buf_a, s_x);
            c += sys_time_get_us() - tc;
        }
    }
    *read_us = r;
    *comp_us = c;
    return sys_time_get_us() - t0;
}

/** @brief 只算不算读，纯计算基线。 */
static uint64_t hp_compute_only(uint32_t n, float *work, uint64_t *comp_us)
{
    uint64_t t0 = sys_time_get_us();
    uint64_t c = 0U;
    uint32_t i;

    for (i = 0U; i < n; i++) {
        uint64_t tc = sys_time_get_us();

        *work += hp_compute(s_buf_a, s_x);
        c += sys_time_get_us() - tc;
    }
    *comp_us = c;
    return sys_time_get_us() - t0;
}

/**
 * @brief 时钟重叠测法：把 NAND 的同步读替换成"先算后读"的顺序，
 * 但计算与 NAND 仍是同一线程串行——用来给出与 pipelined 的对照。
 */
static uint64_t hp_overlap(uint32_t n, float *work, uint64_t *read_us,
                           uint64_t *comp_us)
{
    uint64_t t0 = sys_time_get_us();
    uint64_t r = 0U;
    uint64_t c = 0U;
    uint32_t i;
    uint8_t *bufs[2] = { s_buf_a, s_buf_b };
    uint32_t cur = 0U;

    /* 先读第 0 页。 */
    {
        uint64_t tr = sys_time_get_us();

        if (im_sfc_nand_read(&s_nand, HP_START_BLOCK, 0U, 0U, bufs[0],
                               HP_PAGE, 0U) != IM_OK) {
            IM_LOGE("HP|read failed; measurement aborted");
            return UINT64_MAX;
        }
        r += sys_time_get_us() - tr;
    }

    for (i = 0U; i < n; i++) {
        /* 关键：先算当前页（此时 NAND 空闲，但算完再读下一面仍是串行）。 */
        {
            uint64_t tc = sys_time_get_us();

            *work += hp_compute(bufs[cur], s_x);
            c += sys_time_get_us() - tc;
        }
        if ((i + 1U) < n) {
            uint32_t nx = i + 1U;
            uint32_t blk = HP_START_BLOCK + nx / HP_PAGES_PER_BLOCK;
            uint32_t pg = nx % HP_PAGES_PER_BLOCK;
            uint64_t tr = sys_time_get_us();

            if (im_sfc_nand_read(&s_nand, blk, pg, 0U, bufs[cur ^ 1U],
                                   HP_PAGE, 0U) != IM_OK) {
            IM_LOGE("HP|read failed; measurement aborted");
            return UINT64_MAX;
        }
            r += sys_time_get_us() - tr;
        }
        cur ^= 1U;
    }
    *read_us = r;
    *comp_us = c;
    return sys_time_get_us() - t0;
}

/* ==========================================================================
 * 入口
 * ========================================================================== */

void halpipe_run(void)
{
    error_code_t ret;
    float work = 0.0f;
    uint64_t us_ro, us_co, us_s, us_o, r_ro, r_s, c_s, c_co, r_o, c_o;
    double mibs;
    uint32_t i;

    for (i = 0U; i < (uint32_t)(sizeof(s_x) / sizeof(s_x[0])); i++) {
        s_x[i] = 0.001f * (float)(i % 97U);
    }

    IM_LOGI("HP|START|hal pipeline bench");
    ret = hp_nand_open();
    if (ret != IM_OK) {
        IM_LOGE("HP|nand open ret=%d", (int)ret);
        return;
    }
    IM_LOGI("HP|nand ok chip=%s block=%lu pages=%lu",
            s_nand.flash_info.name, (unsigned long)HP_START_BLOCK,
            (unsigned long)HP_PAGES);

    work += hp_compute(s_buf_a, s_x);

    us_ro = hp_read_only(HP_PAGES, &r_ro);
    if (us_ro == UINT64_MAX) return;
    mibs = (double)HP_PAGES * HP_PAGE * 1000000.0 /
           ((double)(r_ro ? r_ro : 1U) * 1048576.0);
    IM_LOGI("HP|READ_ONLY|%lums|%lu.%02lu MiB/s|%lu us/page",
            (unsigned long)(us_ro / 1000ULL),
            (unsigned long)((uint64_t)(mibs * 100.0) / 100ULL),
            (unsigned long)((uint64_t)(mibs * 100.0) % 100ULL),
            (unsigned long)(r_ro / HP_PAGES));

    us_co = hp_compute_only(HP_PAGES, &work, &c_co);
    if (us_co == UINT64_MAX) return;
    IM_LOGI("HP|COMPUTE_ONLY|%lums|%lu us/page",
            (unsigned long)(us_co / 1000ULL),
            (unsigned long)(c_co / HP_PAGES));

    us_s = hp_serial(HP_PAGES, &work, &r_s, &c_s);
    if (us_s == UINT64_MAX) return;
    mibs = (double)HP_PAGES * HP_PAGE * 1000000.0 /
           ((double)(us_s ? us_s : 1U) * 1048576.0);
    IM_LOGI("HP|SERIAL|%lums|read=%lu compute=%lu|%lu.%02lu MiB/s",
            (unsigned long)(us_s / 1000ULL), (unsigned long)(r_s / 1000ULL),
            (unsigned long)(c_s / 1000ULL),
            (unsigned long)((uint64_t)(mibs * 100.0) / 100ULL),
            (unsigned long)((uint64_t)(mibs * 100.0) % 100ULL));

    us_o = hp_overlap(HP_PAGES, &work, &r_o, &c_o);
    if (us_o == UINT64_MAX) return;
    mibs = (double)HP_PAGES * HP_PAGE * 1000000.0 /
           ((double)(us_o ? us_o : 1U) * 1048576.0);
    IM_LOGI("HP|REORDERED|%lums|read=%lu compute=%lu|%lu.%02lu MiB/s",
            (unsigned long)(us_o / 1000ULL), (unsigned long)(r_o / 1000ULL),
            (unsigned long)(c_o / 1000ULL),
            (unsigned long)((uint64_t)(mibs * 100.0) / 100ULL),
            (unsigned long)((uint64_t)(mibs * 100.0) % 100ULL));

    if (us_o > 0U) {
        IM_LOGI("HP|GAIN|serial=%luus|reordered=%luus|speedup=%lu.%02lu",
                (unsigned long)us_s, (unsigned long)us_o,
                (unsigned long)((us_s * 100ULL) / us_o / 100ULL),
                (unsigned long)((us_s * 100ULL) / us_o % 100ULL));
    }

    /* 诚实结论：把实测值得出的上限算清楚。
     *
     * 实测（本机、本次运行）：
     *   纯读  r_ro / n  每页耗时（已含 tR + 总线 + 中间件开销）
     *   纯算  c_co / n  每页 Q4_0 计算耗时
     *
     * 若 tR 能被完全隐藏，每页耗时下降到 max(tR, compute) + bus。
     * 但 r_ro 拿到的是 tR+bus 的**合计**，无法再拆，所以只能给两种边界：
     *   - 乐观：纯读时间里除总线外全部被藏起来 → 每页 = bus + compute
     *   - 保守：只能藏掉 tR 的一部分，每页 = 纯读（即毫无收益）
     * 真实值落在两者之间，取决于 HAL 能否把 0x13 与 0x6B 拆开。
     */
    {
        uint64_t page_read_us = r_ro / HP_PAGES;
        uint64_t page_comp_us = c_co / HP_PAGES;
        uint64_t bus_us = 19U;          /* 2048 B 总线传输，约 19 µs */
        uint64_t tR_est = (page_read_us > bus_us) ?
                          (page_read_us - bus_us) : 0U;
        uint64_t ideal_us;
        uint64_t serial_us = page_read_us + page_comp_us;

        ideal_us = bus_us + ((tR_est > page_comp_us) ? tR_est : page_comp_us);
        IM_LOGI("HP|THEORY|read_page=%luus|tR_est=%luus|bus=%luus|"
                "compute=%luus|serial_page=%luus|ideal_page=%luus",
                (unsigned long)page_read_us, (unsigned long)tR_est,
                (unsigned long)bus_us, (unsigned long)page_comp_us,
                (unsigned long)serial_us, (unsigned long)ideal_us);
        if (ideal_us > 0U && serial_us > 0U) {
            IM_LOGI("HP|THEORY|serial_mibs=%lu.%02lu|ideal_mibs=%lu.%02lu|"
                    "max_speedup=%lu.%02lu",
                    (unsigned long)((HP_PAGE * 1000000ULL / serial_us) * 100ULL /
                                    1048576ULL / 100ULL),
                    (unsigned long)((HP_PAGE * 1000000ULL / serial_us) * 100ULL /
                                    1048576ULL % 100ULL),
                    (unsigned long)((HP_PAGE * 1000000ULL / ideal_us) * 100ULL /
                                    1048576ULL / 100ULL),
                    (unsigned long)((HP_PAGE * 1000000ULL / ideal_us) * 100ULL /
                                    1048576ULL % 100ULL),
                    (unsigned long)(serial_us / ideal_us),
                    (unsigned long)((serial_us * 100ULL / ideal_us) % 100ULL));
        }
        /* 判定：同步 API 下重叠为 0，这是本轮最重要的结论。 */
        IM_LOGI("HP|VERDICT|reorder_gain=%lu.%02lu|"
                "sync_api_can_overlap=NO|"
                "reason=im_sfc_nand_read_blocks_until_tR_done",
                (unsigned long)((us_s * 100ULL) / (us_o ? us_o : 1U) / 100ULL),
                (unsigned long)((us_s * 100ULL) / (us_o ? us_o : 1U) % 100ULL));
    }
    IM_LOGI("HP|work=%f", (double)work);
    IM_LOGI("HP|END");
}
