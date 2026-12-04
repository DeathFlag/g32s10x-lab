/**
 * @file main_spill.c
 * @brief 溢出流式路线：SmolLM2-135M 放不进 PSRAM，按层从 NAND 调页。
 *
 * 与 main.c（整装常驻）的区别只在权重来源：这里 NAND 只读头 + 按需读层，
 * 每生成一个 token 都要把所有层重新读一遍。
 *
 * 模型在 NAND 上的布局与整装路线相同（固件@0，模型@MODEL_OFFSET），所以
 * 两条路线的镜像构造流程一致。
 */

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
#include "spill.h"

/** @brief 模型在 NAND 上的起始偏移（与整装路线一致）。 */
#define MODEL_OFFSET (4U * 1024U * 1024U)

#define FLASH_PAGE (2048U)
#define FLASH_PAGES_PER_BLOCK (64U)

/** @brief 层窗口大小。每层约 1.6 MiB，这里给 8 MiB 装 4~5 层。 */
#define WINDOW_BYTES (8U * 1024U * 1024U)

/** @brief 行缓冲：放 token_embd 的一个 512 行块（512*324 = 162 KiB）。 */
#define ROWBUF_BYTES (256U * 1024U)

/** @brief flat 头缓冲。30 层 272 张量需要 64 + 272*56 = 15296 字节。 */
#define HEADER_BYTES (24U * 1024U)

static im_sfc_nand_t s_nand;
static uint8_t s_hdr[HEADER_BYTES] __attribute__((aligned(64)));
static uint8_t s_page[FLASH_PAGE] __attribute__((aligned(64)));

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

/**
 * @brief 流式引擎的 NAND 读回调。
 *
 * offset 是相对模型起点的，要加上 MODEL_OFFSET。逐页读，不跨页，
 * 目标必须 64 字节对齐（DMA 要求）。
 */
static int spill_nand_read(uint64_t offset, uint8_t *dst, uint32_t len)
{
    uint64_t abs;
    if (!dst || offset > UINT32_MAX - MODEL_OFFSET) return -1;
    abs = MODEL_OFFSET + offset;
    if (len > UINT32_MAX - abs) return -1;

    if (((uintptr_t)dst & 63U) != 0U) {
        IM_LOGE("SP|dst %08lx unaligned", (unsigned long)(uintptr_t)dst);
        return -1;
    }
    while (len > 0U) {
        uint32_t pos = (uint32_t)abs;
        uint32_t block = pos / (FLASH_PAGE * FLASH_PAGES_PER_BLOCK);
        uint32_t in_block = pos % (FLASH_PAGE * FLASH_PAGES_PER_BLOCK);
        uint32_t page = in_block / FLASH_PAGE;
        uint32_t col = in_block % FLASH_PAGE;
        uint32_t take = FLASH_PAGE - col;
        error_code_t ret;

        if (take > len) {
            take = len;
        }
        uint8_t *target = ((uintptr_t)dst & 63U) ? s_page : dst;
        ret = im_sfc_nand_read(&s_nand, block, page, col, target, take, 0U);
        if (ret != IM_OK) {
            IM_LOGE("SP|nand ret=%d blk=%lu pg=%lu col=%lu len=%lu",
                    (int)ret, (unsigned long)block, (unsigned long)page,
                    (unsigned long)col, (unsigned long)take);
            return -1;
        }
        if (target != dst) memcpy(dst, target, take);
        abs += take;
        dst += take;
        len -= take;
    }
    return 0;
}

/** @brief prompt 用纯文本，不用 chat 模板。
 *
 * "The capital of France is" -> [504, 3575, 282, 4649, 314]
 * 主机参考的黄金输出是 ' Paris.'（token 7042 然后 30）。
 * 用纯文本而不是 chat 模板，是因为 chat 模板的 special token 在 GGUF 里
 * 是普通词表项（<|im_start|> 编成 7 个 id），写死容易出错，而纯文本的
 * 5 个 id 一眼能核对。 */
static const uint32_t s_prompt[] = { 504U, 3575U, 282U, 4649U, 314U };

int main(void)
{
    error_code_t ret;
    uint64_t t0;

    IM_LOGI("SP|START|spill-streaming inference");

    ret = nand_open();
    if (ret != IM_OK) {
        IM_LOGE("SP|nand_open ret=%d", (int)ret);
        goto idle;
    }
    IM_LOGI("SP|nand ok chip=%s", s_nand.flash_info.name);

    /* 头只读一次，之后一直留在内存里。 */
    if (spill_nand_read(0U, s_hdr, HEADER_BYTES) != 0) {
        IM_LOGE("SP|header read failed");
        goto idle;
    }
    IM_LOGI("SP|magic=0x%08lx",
            (unsigned long)((uint32_t)s_hdr[0] | ((uint32_t)s_hdr[1] << 8) |
                            ((uint32_t)s_hdr[2] << 16) |
                            ((uint32_t)s_hdr[3] << 24)));

    t0 = sys_time_get_us();
    if (sp_init(spill_nand_read, s_hdr, HEADER_BYTES, WINDOW_BYTES,
                ROWBUF_BYTES) != 0) {
        IM_LOGE("SP|init failed");
        goto idle;
    }
    IM_LOGI("SP|init ok in %lums",
            (unsigned long)((sys_time_get_us() - t0) / 1000ULL));

    (void)sp_generate(s_prompt, sizeof(s_prompt) / sizeof(s_prompt[0]), 2U);
    IM_LOGI("SP|END");

idle:
    sp_deinit();
    for (;;) {
        sys_time_delay_ms(1000U);
    }
    return 0;
}
