/**
 * @file main.c
 * @brief 整装常驻路线：从板载 NAND 读入 flat 模型，跑前向，串口吐 token。
 *
 * 流程：
 *   1. 初始化 NAND 中间件
 *   2. 只读文件头（8 KiB）拿张量总长，算出需要多少内存
 *   3. 整块读到堆上（13.89 MiB，PSRAM）
 *   4. 解析、分配工作区、跑前向
 *
 * 模型放在 NAND 的 uboot 分区后面（偏移 MODEL_OFFSET），避开固件本身。
 */

#include "mm.h"
#include "flat_model.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "board_sfc.h"
#include "im_error.h"
#include "im_log.h"
#include "im_sfc.h"
#include "im_sfc_device.h"
#include "im_sfc_nand.h"
#include "im_time.h"

/** @brief 模型在 NAND 上的起始偏移。
 *
 * uboot 分区是 0x0..0x77E0000，固件才 168 KiB。这里放在 4 MiB 处，远离
 * 固件和坏块标记，也留足余量。 */
#define MODEL_OFFSET (4U * 1024U * 1024U)

/** @brief NAND 几何。 */
#define FLASH_PAGE (2048U)
#define FLASH_PAGES_PER_BLOCK (64U)

static im_sfc_nand_t s_nand;

/** @brief 读缓冲：整页读，一页 2 KiB。 */
static uint8_t s_page[FLASH_PAGE] __attribute__((aligned(64)));

/**
 * @brief 文件头缓冲。
 *
 * 必须独立于 s_page：拿 s_page 当线性读的目标会变成 memcpy 自我重叠，
 * 行为未定义。第一版就是这么卡死的。
 */
static uint8_t s_hdr[FLASH_PAGE * 4U] __attribute__((aligned(64)));

/** @brief 打开 NAND。 */
static error_code_t nand_open(void)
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

/* Page-bounded DMA reads; bounce after an unaligned first-page length. */
static error_code_t nand_read_linear(uint32_t offset, uint8_t *dst, uint32_t length)
{
    if (!dst || length > UINT32_MAX - offset || ((uintptr_t)dst & 63U) != 0U) {
        IM_LOGE("MM|dst %08lx not 64-byte aligned", (unsigned long)(uintptr_t)dst);
        return IM_ERR_INVALID_PARAM;
    }

    while (length > 0U) {
        uint32_t block = offset / (FLASH_PAGE * FLASH_PAGES_PER_BLOCK);
        uint32_t in_block = offset % (FLASH_PAGE * FLASH_PAGES_PER_BLOCK);
        uint32_t page = in_block / FLASH_PAGE;
        uint32_t col = in_block % FLASH_PAGE;
        uint32_t take = FLASH_PAGE - col;
        error_code_t ret;

        if (take > length) {
            take = length;
        }

        uint8_t *target = ((uintptr_t)dst & 63U) ? s_page : dst;
        ret = im_sfc_nand_read(&s_nand, block, page, col, target, take, 0U);
        if (ret != IM_OK) {
            IM_LOGE("MM|nand read off=%lu blk=%lu pg=%lu col=%lu len=%lu ret=%d",
                    (unsigned long)offset, (unsigned long)block,
                    (unsigned long)page, (unsigned long)col,
                    (unsigned long)take, (int)ret);
            return ret;
        }
        if (target != dst) memcpy(dst, target, take);
        offset += take;
        dst += take;
        length -= take;
    }
    return IM_OK;
}

/** @brief prompt：BOS + "法国首都是" 的 token id（主机侧实测值）。 */
static const uint32_t s_prompt[] = { 1U, 659U, 1317U, 1581U, 959U, 345U };

int main(void)
{
    uint8_t *flat;
    uint32_t total;
    error_code_t ret;
    uint64_t t0;

    IM_LOGI("MM|START|mm inference from nand");

    ret = nand_open();
    if (ret != IM_OK) {
        IM_LOGE("MM|nand_open ret=%d", (int)ret);
        goto idle;
    }
    IM_LOGI("MM|nand ok chip=%s", s_nand.flash_info.name);

    /* 先读 8 KiB 文件头：magic、张量数、每个张量的偏移与长度都在里面。
     * 目标缓冲必须 64 字节对齐（DMA），且不能是 s_page（会自拷贝）。 */
    ret = nand_read_linear(MODEL_OFFSET, s_hdr, FLASH_PAGE * 4U);
    if (ret != IM_OK) {
        IM_LOGE("MM|read header failed ret=%d", (int)ret);
        goto idle;
    }

    if (flat_validate(s_hdr, sizeof(s_hdr), 96U, 0U, &total) != 0 ||
        total > UINT32_MAX - MODEL_OFFSET) {
        IM_LOGE("MM|invalid flat model header");
        goto idle;
    }

    IM_LOGI("MM|allocating %lu bytes", (unsigned long)total);
    flat = (uint8_t *)mm_alloc_flat(total);
    if (flat == NULL) {
        IM_LOGE("MM|alloc %lu bytes failed", (unsigned long)total);
        goto idle;
    }
    IM_LOGI("MM|alloc ok at %08lx", (unsigned long)(uintptr_t)flat);

    t0 = sys_time_get_us();
    ret = nand_read_linear(MODEL_OFFSET, flat, total);
    if (ret != IM_OK) {
        IM_LOGE("MM|load model failed ret=%d", (int)ret);
        goto idle;
    }
    {
        uint64_t elapsed = sys_time_get_us() - t0;
        if (!elapsed) elapsed = 1;
        uint64_t rate = (uint64_t)total * 100000000ULL / (elapsed * 1048576ULL);
        IM_LOGI("MM|loaded %lu bytes in %lums (%lu.%02lu MiB/s)",
                (unsigned long)total, (unsigned long)(elapsed / 1000ULL),
                (unsigned long)(rate / 100ULL), (unsigned long)(rate % 100ULL));
    }

    if (mm_attach(total) != 0) {
        IM_LOGE("MM|attach failed");
        goto idle;
    }

    IM_LOGI("MM|running prompt (%lu tokens) + 8 gen",
            (unsigned long)(sizeof(s_prompt) / sizeof(s_prompt[0])));
    (void)mm_generate(s_prompt, sizeof(s_prompt) / sizeof(s_prompt[0]), 8U);
    IM_LOGI("MM|END");

idle:
    mm_deinit();
    for (;;) {
        sys_time_delay_ms(1000U);
    }
    return 0;
}
