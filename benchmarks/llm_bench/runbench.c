/**
 * @file bench.c
 * @brief G32S10 跑纯 C 大模型的两项前置实测：板载 NAND 带宽 + PSRAM 上半区。
 *
 * 为什么是这两项：
 *
 * 1. **NAND 带宽决定"流式推理"这条路成不成立。** diskinfer 的思路是
 *    权重一个字节都不常驻内存，每生成一个 token 把所有张量从文件顺序读一遍。
 *    于是每 token 时间 = 模型大小 / 顺序读带宽 + 计算时间。带宽是分母，
 *    算不出来就不知道这条路 4 秒一个 token 还是 40 秒一个 token。
 *
 * 2. **PSRAM 上半区决定"整装推理"这条路成不成立。** 链接窗口已经被 SPL
 *    放开到 32MiB(0x80000000-0x82000000)，但"放开"只是 SPL 不再拦，
 *    不代表物理上真的有一整块能读能写、不镜像、不丢位的 16MiB。
 *
 * 两条测试都**不写 NAND、不擦 NAND、不动分区表**，只读。跑完停在原地。
 *
 * 全部输出以 `BENCH|` 开头，方便从串口日志里直接 grep 出结构化结果。
 */

#include "runbench.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "board_sfc.h"
#include "im_cache.h"
#include "im_error.h"
#include "im_log.h"
#include "im_sfc.h"
#include "im_sfc_device.h"
#include "im_sfc_nand.h"
#include "im_time.h"
#include "newlib_port.h"

/* ==========================================================================
 * 常量
 * ========================================================================== */

#define MIB (1024U * 1024U)
#define KIB (1024U)

/*: PSRAM 测试想申请的上限。32MiB 窗口减去镜像/BSS 之后能拿到的最大值。
 *  第一轮给 28MiB，只覆盖到 0x81C2C140；这里提到 30MiB，让覆盖范围逼近
 *  0x82000000 的窗口顶端，才算是把整个上半区验完。 */
#define PSRAM_WANT_BYTES (31U * MIB)

/*: 申请不到就逐步减半，低于这个值认为测试无意义。 */
#define PSRAM_MIN_BYTES  (2U * MIB)

/*: 上半区的起点。低于它是已验证过的 16MiB，高于它才是这次要验的。 */
#define PSRAM_UPPER_BASE (0x81000000UL)

/*: 分区域统计错误，每 1MiB 一段，能直接看出哪一段坏了。 */
#define PSRAM_REGION_BYTES (1U * MIB)

/*: NAND 只读扫描的起始块与块数。块 0 是参数区，跳过；
 *  从 512 块(64MiB)开始扫 64 块(8MiB)，远离参数区与分区表。 */
#define NAND_START_BLOCK  (512U)
#define NAND_SCAN_BLOCKS  (64U)

/*: 同一页按不同长度读，用来把 tR(页读时间) 和总线时间拆开。 */
static const uint32_t s_nand_lens[] = { 512U, 1024U, 2048U };

#define NAND_LEN_COUNT (sizeof(s_nand_lens) / sizeof(s_nand_lens[0]))

/*: GGUF 体积档位，把带宽换算成"每 token 全量读一遍"的时间下界。 */
static const struct {
    const char *name;
    uint32_t mib;
} s_models[] = {
    { "MiniMind-26M Q4   ",  14U },
    { "TinyStories-33M Q4",  18U },
    { "SmolLM2-135M Q4   ",  90U },
    { "Qwen2.5-0.5B Q4   ", 400U },
    { "Llama-3.2-1B Q4   ", 800U },
};

#define MODEL_COUNT (sizeof(s_models) / sizeof(s_models[0]))

/* ==========================================================================
 * 链接脚本符号
 * ========================================================================== */

extern uint8_t __bss_start[];
extern uint8_t __bss_end[];
extern uint8_t _user_heap_start[];
extern uint8_t _user_heap_end[];

/* ==========================================================================
 * 小工具
 * ========================================================================== */

/** @brief 每秒字节数换算成 KiB/s，us 为 0 时返回 0。 */
static uint32_t bench_kib_per_s(uint64_t bytes, uint64_t us)
{
    if (us == 0U) {
        return 0U;
    }

    return (uint32_t)((bytes * 1000000ULL) / (KIB * us));
}

/** @brief KiB/s 转成 x100 的 MiB/s，避免在嵌入式里用浮点打印。 */
static uint32_t bench_mib_x100(uint32_t kib_per_s)
{
    return (uint32_t)(((uint64_t)kib_per_s * 100ULL) / 1024ULL);
}

/** @brief 按 "整数.两位小数" 打印 MiB/s。 */
#define MIB_FMT(v) ((unsigned int)((v) / 100U)), ((unsigned int)((v) % 100U))

/** @brief 给定 MiB 数与 KiB/s，算出整秒数(四舍五入，最小 0)。 */
static uint32_t bench_seconds_for(uint32_t mib, uint32_t kib_per_s)
{
    if (kib_per_s == 0U) {
        return 0xFFFFFFFFU;
    }

    return (uint32_t)(((uint64_t)mib * KIB + (kib_per_s / 2U)) / kib_per_s);
}

/**
 * @brief 与地址相关的 32 位图案。
 *
 * 用地址参与运算，是为了让"写高位、低位被改"这种镜像别名情况必然暴露：
 * 如果 0x81xxxxxx 实际落在 0x80xxxxxx，低位读回来的值就与自己的地址对不上。
 */
static uint32_t bench_pattern(uint32_t addr, uint32_t seed)
{
    uint32_t v = addr ^ (addr >> 7) ^ seed;

    v *= 2654435761UL;
    v ^= v >> 13;
    v *= 2246822519UL;
    v ^= v >> 16;

    return v;
}

/* ==========================================================================
 * 第一项：PSRAM 上半区
 * ========================================================================== */

/** @brief PSRAM 测试的汇总结果。 */
typedef struct {
    bool     allocated;
    uint8_t *base;
    uint32_t bytes;
    uint32_t covers_upper;      /**< 覆盖到的上半区字节数。 */
    uint32_t bad_regions;       /**< 出错的 1MiB 段数。 */
    uint32_t first_bad_addr;
    uint32_t write_kib_s;
    uint32_t read_kib_s;
    bool     seam_ok;
} psram_result_t;

/** @brief 按地址写入图案，测量写带宽。 */
static uint32_t psram_fill(uint8_t *base, uint32_t bytes, uint32_t seed)
{
    uint64_t t0;
    uint32_t i;

    t0 = sys_time_get_us();
    for (i = 0U; i < bytes; i += 4U) {
        volatile uint32_t *p = (volatile uint32_t *)(void *)(base + i);

        *p = bench_pattern((uint32_t)(uintptr_t)(base + i), seed);
    }

    return bench_kib_per_s(bytes, sys_time_get_us() - t0);
}

/**
 * @brief 回读校验并测量读带宽。
 *
 * 同时按 1MiB 分段统计错误数，出错段的起始地址就是坏区的位置。
 */
static uint32_t psram_verify(const uint8_t *base, uint32_t bytes, uint32_t seed,
                             uint32_t *bad_regions, uint32_t *first_bad_addr)
{
    uint64_t t0;
    uint32_t i;
    uint32_t bad = 0U;
    uint32_t regions = 0U;
    bool in_bad_region = false;
    uint32_t first_bad = 0U;
    bool have_first = false;

    t0 = sys_time_get_us();
    for (i = 0U; i < bytes; i += 4U) {
        uint32_t addr = (uint32_t)(uintptr_t)(base + i);
        uint32_t want = bench_pattern(addr, seed);
        volatile uint32_t *p = (volatile uint32_t *)(void *)(base + i);
        uint32_t got = *p;
        bool bad_now = (got != want);

        if (bad_now) {
            bad++;
            if (!have_first) {
                first_bad = addr;
                have_first = true;
            }
        }
        /* 每 1MiB 段只要有过一个错误就计一次，用于定位坏在哪一段。 */
        if ((i % PSRAM_REGION_BYTES) == 0U) {
            if (in_bad_region) {
                regions++;
            }
            in_bad_region = false;
        }
        if (bad_now) {
            in_bad_region = true;
        }
    }
    if (in_bad_region) {
        regions++;
    }

    *bad_regions = regions;
    *first_bad_addr = first_bad;

    return bench_kib_per_s(bytes, sys_time_get_us() - t0);
}

/**
 * @brief 在 0x81000000 接缝两侧做一次走 1 测试。
 *
 * 上半区若被镜像到下半区，接缝处会先坏——这比整块扫描更早给出信号。
 */
static bool psram_seam_probe(uint8_t *base, uint32_t bytes)
{
    uintptr_t lo = (uintptr_t)base;
    uintptr_t hi = lo + bytes;
    uint32_t offsets[8];
    uint32_t values[8];
    uint32_t i;

    if (lo >= PSRAM_UPPER_BASE || hi <= PSRAM_UPPER_BASE) {
        return false;   /* 缓冲区没跨过接缝，这一项不适用。 */
    }

    /* 接缝前 16 字节与接缝处各取 4 个字。两组的地址不同，所以写进去的
     * 值也不同；若上半区被镜像到下半区，回读就会对不上。 */
    for (i = 0U; i < 4U; i++) {
        uintptr_t below = PSRAM_UPPER_BASE - 16U + (i * 4U);
        uintptr_t above = PSRAM_UPPER_BASE + (i * 4U);

        if (below < lo || above + 4U > hi) {
            return false;
        }
        offsets[i] = (uint32_t)(below - lo);
        offsets[i + 4U] = (uint32_t)(above - lo);
    }
    for (i = 0U; i < 8U; i++) {
        values[i] = 0xA5A50000UL + (i * 0x00010101UL);
        *(volatile uint32_t *)(base + offsets[i]) = values[i];
    }
    for (i = 0U; i < 8U; i++) {
        if (*(volatile uint32_t *)(base + offsets[i]) != values[i]) {
            return false;
        }
    }

    return true;
}

/** @brief 申请缓冲区，从 want 一路减半直到成功。 */
static uint8_t *psram_alloc(uint32_t *bytes_out)
{
    uint32_t want = PSRAM_WANT_BYTES;
    newlib_heap_info_t info;

    if (newlib_heap_get_info(&info)) {
        IM_LOGI("BENCH|PSRAM|heap capacity=%uKiB free=%uKiB used=%uKiB",
                (unsigned int)(info.capacity_bytes / KIB),
                (unsigned int)(info.free_bytes / KIB),
                (unsigned int)(info.used_bytes / KIB));
        /* 留 128KiB 余量给日志/栈等后续分配，不让 malloc 把堆吃干净。 */
        if (info.free_bytes > (256U * KIB) &&
            (info.free_bytes - (128U * KIB)) < want) {
            want = (uint32_t)(info.free_bytes - (128U * KIB));
        }
    }

    while (want >= PSRAM_MIN_BYTES) {
        uint8_t *buf = (uint8_t *)malloc(want);

        if (buf != NULL) {
            *bytes_out = want;
            return buf;
        }
        IM_LOGI("BENCH|PSRAM|alloc %uKiB failed, retry smaller",
                (unsigned int)(want / KIB));
        want /= 2U;
    }

    *bytes_out = 0U;
    return NULL;
}

/** @brief 跑 PSRAM 测试。 */
static void psram_run(psram_result_t *out)
{
    uint8_t *base;
    uint32_t bytes = 0U;
    uintptr_t lo;
    uintptr_t hi;

    memset(out, 0, sizeof(*out));

    IM_LOGI("BENCH|PSRAM|begin");
    IM_LOGI("BENCH|PSRAM|link bss=%08lx..%08lx heap=%08lx..%08lx",
            (unsigned long)(uintptr_t)__bss_start,
            (unsigned long)(uintptr_t)__bss_end,
            (unsigned long)(uintptr_t)_user_heap_start,
            (unsigned long)(uintptr_t)_user_heap_end);

    base = psram_alloc(&bytes);
    if (base == NULL) {
        IM_LOGE("BENCH|PSRAM|alloc failed entirely");
        return;
    }

    lo = (uintptr_t)base;
    hi = lo + bytes;
    out->allocated = true;
    out->base = base;
    out->bytes = bytes;
    out->covers_upper = (hi > PSRAM_UPPER_BASE) ?
                        (uint32_t)(hi - (lo > PSRAM_UPPER_BASE ? lo
                                                               : PSRAM_UPPER_BASE)) : 0U;

    IM_LOGI("BENCH|PSRAM|buffer %08lx..%08lx size=%uKiB upper_covered=%uKiB",
            (unsigned long)lo, (unsigned long)hi,
            (unsigned int)(bytes / KIB),
            (unsigned int)(out->covers_upper / KIB));
    IM_LOGI("BENCH|PSRAM|window %s",
            (hi > PSRAM_UPPER_BASE) ? "CROSSES 0x81000000"
                                    : "stays in lower 16MiB only");

    out->write_kib_s = psram_fill(base, bytes, 0x1234U);
    out->read_kib_s = psram_verify(base, bytes, 0x1234U,
                                   &out->bad_regions, &out->first_bad_addr);
    out->seam_ok = psram_seam_probe(base, bytes);

    IM_LOGI("BENCH|PSRAM|write %u.%02u MiB/s read %u.%02u MiB/s",
            MIB_FMT(bench_mib_x100(out->write_kib_s)),
            MIB_FMT(bench_mib_x100(out->read_kib_s)));
    IM_LOGI("BENCH|PSRAM|verify bad_regions=%u first_bad=%08lx",
            (unsigned int)out->bad_regions,
            (unsigned long)out->first_bad_addr);

    free(base);
    out->base = NULL;
}

/* ==========================================================================
 * 第二项：板载 SPI NAND 裸页读带宽
 * ========================================================================== */

/** @brief NAND 设备对象，BSS 里一块，整个进程只初始化一次。 */
static im_sfc_nand_t s_nand;

/** @brief 单页读缓冲，按 cache line 对齐，避免中间件做 bounce。 */
static uint32_t s_page_buf[4096U / 4U] __attribute__((aligned(64)));

/** @brief 第二块缓冲，用于同一页读两次做一致性比对。 */
static uint32_t s_page_buf2[4096U / 4U] __attribute__((aligned(64)));

/** @brief 初始化 NAND 中间件。 */
static error_code_t nand_open(void)
{
    im_sfc_nand_config_t config;
    im_sfc_device_config_t board_config;
    error_code_t ret;

    ret = board_sfc_register_devices();
    if (ret != IM_OK) {
        IM_LOGE("BENCH|NAND|board_sfc_register_devices ret=%d", (int)ret);
        return ret;
    }

    ret = im_sfc_nand_config_default(&config);
    if (ret != IM_OK) {
        IM_LOGE("BENCH|NAND|config_default ret=%d", (int)ret);
        return ret;
    }

    /* 采样延时与引脚空闲电平取自 BSP 注册的板级描述；CE 时序由中间件
     * 在匹配到芯片后按晶圆表重新推导。 */
    ret = im_sfc_device_config_get(IM_SFC_DEVICE_ID_DEFAULT, &board_config);
    if (ret != IM_OK) {
        IM_LOGE("BENCH|NAND|device_config_get ret=%d", (int)ret);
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

    ret = im_sfc_nand_init(&s_nand, &config);
    if (ret != IM_OK) {
        IM_LOGE("BENCH|NAND|im_sfc_nand_init ret=%d", (int)ret);
        return ret;
    }

    IM_LOGI("BENCH|NAND|chip name=%s id=%06lx quad=%u",
            s_nand.flash_info.name,
            (unsigned long)s_nand.chip_id,
            (unsigned int)(s_nand.quad_enabled ? 1U : 0U));
    IM_LOGI("BENCH|NAND|geometry page=%u spare=%u pages_per_block=%u blocks=%u",
            (unsigned int)s_nand.flash_info.page_size,
            (unsigned int)s_nand.flash_info.spare_size,
            (unsigned int)s_nand.flash_info.pages_per_block,
            (unsigned int)s_nand.flash_info.block_count);

    return IM_OK;
}

/**
 * @brief 按给定读长度顺序扫一遍，返回 KiB/s。
 *
 * @param blocks  扫多少块
 * @param length  每页读多少字节
 * @param cmp     是否同页读两次做一致性比对
 */
static uint32_t nand_scan(uint32_t blocks, uint32_t length, bool cmp)
{
    const im_sfc_nand_flash_info_t *fi = &s_nand.flash_info;
    uint64_t t0;
    uint64_t elapsed;
    uint64_t total = 0U;
    uint32_t block_index;
    uint32_t page;
    uint32_t mismatches = 0U;

    t0 = sys_time_get_us();
    for (block_index = 0U; block_index < blocks; block_index++) {
        uint32_t block = NAND_START_BLOCK + block_index;

        for (page = 0U; page < fi->pages_per_block; page++) {
            error_code_t ret = im_sfc_nand_read(&s_nand, block, page, 0U,
                                                (uint8_t *)s_page_buf, length, 0U);

            if (ret != IM_OK) {
                IM_LOGE("BENCH|NAND|read block=%u page=%u ret=%d",
                        (unsigned int)block, (unsigned int)page, (int)ret);
                return 0U;
            }
            if (cmp) {
                ret = im_sfc_nand_read(&s_nand, block, page, 0U,
                                       (uint8_t *)s_page_buf2, length, 0U);
                if (ret != IM_OK) {
                    IM_LOGE("BENCH|NAND|reread block=%u page=%u ret=%d",
                            (unsigned int)block, (unsigned int)page, (int)ret);
                    return 0U;
                }
                if (memcmp(s_page_buf, s_page_buf2, length) != 0) {
                    mismatches++;
                }
            }
            total += length;
        }
    }
    elapsed = sys_time_get_us() - t0;

    if (cmp && mismatches != 0U) {
        IM_LOGE("BENCH|NAND|inconsistent pages=%u", (unsigned int)mismatches);
    }

    IM_LOGI("BENCH|NAND|scan len=%u blocks=%u bytes=%luKiB us=%lu",
            (unsigned int)length, (unsigned int)blocks,
            (unsigned long)(total / KIB), (unsigned long)elapsed);

    return bench_kib_per_s(total, elapsed);
}

/** @brief 跑 NAND 测试。 */
static void nand_run(void)
{
    uint32_t kib_s[NAND_LEN_COUNT];
    uint32_t best_kib_s = 0U;
    uint32_t i;

    IM_LOGI("BENCH|NAND|begin");

    if (nand_open() != IM_OK) {
        IM_LOGE("BENCH|NAND|open failed");
        return;
    }

    /* 先用小样本做一次一致性检查，确认读通路稳定。 */
    (void)nand_scan(2U, s_nand.flash_info.page_size, true);

    for (i = 0U; i < NAND_LEN_COUNT; i++) {
        uint32_t len = s_nand_lens[i];

        if (len > s_nand.flash_info.page_size) {
            len = s_nand.flash_info.page_size;
        }
        kib_s[i] = nand_scan(NAND_SCAN_BLOCKS, len, false);
        IM_LOGI("BENCH|NAND|len=%u -> %u.%02u MiB/s",
                (unsigned int)s_nand_lens[i],
                MIB_FMT(bench_mib_x100(kib_s[i])));
        if (kib_s[i] > best_kib_s) {
            best_kib_s = kib_s[i];
        }
    }

    /* 用同一批页、不同读长度，把"每页固定开销(tR)"和"每字节总线时间"拆开。
     * 线性拟合：T_page = tR + len * per_byte。用最小与最大两档即可解出。
     *
     * us_lo / us_hi 是**全部页合计**的微秒数，所以斜率要再除以页数才回到
     * 单页口径——第一版漏了这一步，算出的 per_byte 大了 4096 倍。 */
    if (NAND_LEN_COUNT >= 2U && kib_s[0] != 0U &&
        kib_s[NAND_LEN_COUNT - 1U] != 0U) {
        const im_sfc_nand_flash_info_t *fi = &s_nand.flash_info;
        uint64_t pages_total = (uint64_t)NAND_SCAN_BLOCKS * fi->pages_per_block;
        uint32_t len_lo = s_nand_lens[0];
        uint32_t len_hi = s_nand_lens[NAND_LEN_COUNT - 1U];
        uint64_t us_lo = (uint64_t)pages_total * len_lo * 1000000ULL / kib_s[0] / KIB;
        uint64_t us_hi = (uint64_t)pages_total * len_hi * 1000000ULL /
                         kib_s[NAND_LEN_COUNT - 1U] / KIB;

        if (us_hi > us_lo && len_hi > len_lo && pages_total != 0U) {
            /* 每页每字节的纳秒数，单位已归一到单页。 */
            uint64_t per_byte_ns = ((us_hi - us_lo) * 1000ULL) /
                                   (pages_total * (uint64_t)(len_hi - len_lo));
            uint64_t len_lo_ns = per_byte_ns * len_lo;
            uint64_t t_r_ns = ((us_lo * 1000ULL / pages_total) > len_lo_ns) ?
                              (us_lo * 1000ULL / pages_total) - len_lo_ns : 0U;
            /* 总线天花板：每字节时间取倒数，单位 MiB/s。 */
            uint32_t ceiling_kib_s = (per_byte_ns == 0U) ? 0U :
                                     (uint32_t)(1000000000ULL / (per_byte_ns * KIB));

            IM_LOGI("BENCH|NAND|split per_page_us=%lu per_byte_ns=%lu tR_ns=%lu",
                    (unsigned long)(us_lo / pages_total),
                    (unsigned long)per_byte_ns, (unsigned long)t_r_ns);
            IM_LOGI("BENCH|NAND|bus_ceiling=%u.%02u MiB/s (tR excluded)",
                    MIB_FMT(bench_mib_x100(ceiling_kib_s)));
        }
    }

    IM_LOGI("BENCH|NAND|best %u.%02u MiB/s",
            MIB_FMT(bench_mib_x100(best_kib_s)));

    for (i = 0U; i < MODEL_COUNT; i++) {
        uint32_t secs = bench_seconds_for(s_models[i].mib, best_kib_s);

        if (secs == 0xFFFFFFFFU) {
            IM_LOGE("BENCH|NAND|model %s %uMiB -> n/a",
                    s_models[i].name, (unsigned int)s_models[i].mib);
        } else {
            IM_LOGI("BENCH|NAND|model %s %uMiB -> %u s/token",
                    s_models[i].name, (unsigned int)s_models[i].mib,
                    (unsigned int)secs);
        }
    }
}

/* ==========================================================================
 * 入口
 * ========================================================================== */

error_code_t g32s10_llm_bench_run(void)
{
    psram_result_t psram;

    IM_LOGI("BENCH|START|g32s10 llm feasibility bench");

    /* PSRAM 先跑：它只依赖堆，不碰任何外部器件，即使 NAND 初始化失败也
     * 能给出结论。 */
    psram_run(&psram);

    if (psram.allocated) {
        IM_LOGI("BENCH|PSRAM|VERDICT upper=%s bytes_ok=%s",
                (psram.covers_upper > 0U) ? "covered" : "not_reached",
                (psram.bad_regions == 0U) ? "PASS" : "FAIL");
    } else {
        IM_LOGE("BENCH|PSRAM|VERDICT alloc=FAIL");
    }

    nand_run();

    IM_LOGI("BENCH|END");
    return IM_OK;
}
