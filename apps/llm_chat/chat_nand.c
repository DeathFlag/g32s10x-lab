/**
 * @file chat_nand.c
 * @brief Shared NAND open and linear read for the chat firmware.
 *
 * CCG:
 * 功能名: 共享 NAND 打开与线性读
 * 生效条件: 先 chat_nand_open
 * 子功能: 打开设备 / 逐页线性读 / 平坦模型尺寸推算
 * 执行: 见 chat_nand_read 与 chat_flat_size
 * 验证方式: 真机 magic=0x31424733 与加载字节数一致
 * 不适用条件: 写入
 */
#include "chat_nand.h"
#include "llm_profile.h"
#include "flat_model.h"
#include <string.h>

#include <stdint.h>

#include "board_sfc.h"
#include "im_error.h"
#include "im_log.h"
#include "im_sfc.h"
#include "im_sfc_device.h"
#include "im_sfc_nand.h"

#ifdef CONFIG_DFS
/* Filesystem startup already owns this controller. Borrow its public handle. */
static im_sfc_nand_t *s_nand;
#else
static im_sfc_nand_t s_owned_nand;
static im_sfc_nand_t *s_nand=&s_owned_nand;
#endif
static int s_open;
#ifdef LLM_NAND_CHAIN
static int s_batch=2;
#elif defined(LLM_NAND_BATCH)
static int s_batch=1;
#else
static int s_batch;
#endif
/* Quiescent diagnostic switch; no storage worker may be in flight. */
int chat_nand_batch_mode(int mode) {if(mode<0 || mode>2)return -1;int old=s_batch;s_batch=mode;return old;}

static void chat_nand_abort_open(void)
{
#ifndef CONFIG_DFS
    (void)im_sfc_nand_deinit(s_nand);
#endif
    s_open=0;
}
#ifdef LLM_NAND_ECC_CHECK
static int s_foresee_ecc;
/* Use the public, already-installed read-only GET FEATURE CDT command.
 * Called only while the chat storage owner is quiescent or doing this read. */
static error_code_t chat_nand_feature(uint8_t address,uint8_t *value)
{
    im_sfc_cdt_transfer_t transfer={0};
    transfer.execution.command_index=IM_SFC_NAND_CDT_GET_FEATURE;
    transfer.execution.data_enabled=true;
    transfer.execution.direction=HAL_SFC_DIRECTION_READ;
    transfer.execution.status_address0=address;
    transfer.execution.data_transfer.operation_mode=HAL_SFC_OPERATION_CPU;
    transfer.execution.data_transfer.transfer_length=1;
    transfer.buffers.rx_buffer=value;
    return im_sfc_cdt_transfer(&s_nand->sfc,&transfer,0);
}

static error_code_t chat_nand_ecc_check(void)
{
    uint32_t status=0;
    error_code_t ret=hal_sfc_get_device0_status(&s_nand->sfc.hal_handle,&status);
    if(ret!=IM_OK)return ret;
#ifdef LLM_NAND_ECC_VERIFY
    uint8_t feature=0;
    ret=chat_nand_feature(0xc0,&feature);
    if(ret!=IM_OK)return ret;
    if((status&0x31U)!=(feature&0x31U)) {
        IM_LOGE("NAND|ECC latch mismatch|latched=%02lx|feature=%02x",(unsigned long)status,feature);
        return IM_ERR_IO;
    }
#endif
    /* F35SQA001G status [5:4]: 0 clean, 1 corrected, 2/3 uncorrectable.
     * OIP must already be clear after the driver read completion. */
    return (status&1U) || (status&0x30U)>=0x20U ? IM_ERR_IO : IM_OK;
}
#endif
#if defined(LLM_STORAGE_PROBE) && defined(CONFIG_DFS)
#error Storage calibration requires exclusive controller ownership, not DFS
#endif
#ifdef LLM_STORAGE_PROBE
static int s_probe_poll;
static uint32_t s_probe_clock=100000000U;
#endif
static uint8_t s_page[CHAT_NAND_PAGE] __attribute__((aligned(64)));
#ifndef LLM_NAND_DEVICE_HZ
#define LLM_NAND_DEVICE_HZ 100000000U
#endif
#ifndef LLM_NAND_SAMPLE_DELAY
#define LLM_NAND_SAMPLE_DELAY 9U
#endif

/** @brief 头区最多容纳的描述符数（24 KiB / 56）。 */
#define CHAT_MAX_DESC 420U

error_code_t chat_nand_open(void)
{
#ifndef CONFIG_DFS
    im_sfc_nand_config_t config;
    im_sfc_device_config_t board_config;
#endif
    error_code_t ret;

    if (s_open) {
        return IM_OK;
    }

    ret = board_sfc_register_devices();
    if (ret != IM_OK) {
        return ret;
    }
#ifdef CONFIG_DFS
    ret=im_sfc_device_start(IM_SFC_DEVICE_ID_DEFAULT);
    if(ret!=IM_OK)return ret;
    s_nand=im_sfc_device_nand_get(IM_SFC_DEVICE_ID_DEFAULT);
    if(!s_nand)return IM_ERR_INVALID_STATE;
    IM_LOGI("NAND|source=shared_sdk");
#else
    ret = im_sfc_nand_config_default(&config);
    if (ret != IM_OK) {
        return ret;
    }
#ifdef LLM_STORAGE_PROBE
    config.sfc_config.use_irq=!s_probe_poll;
    config.clock_rate_hz=s_probe_clock;
#endif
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

    ret = im_sfc_nand_init(s_nand, &config);
#endif
#ifdef LLM_NAND_ECC_CHECK
    s_foresee_ecc=0;
    if(ret==IM_OK && s_nand->chip_id==0xcd7171U) {
        uint8_t feature=0;
        ret=chat_nand_feature(0xb0,&feature);
        if(ret==IM_OK && !(feature&0x10U))ret=IM_ERR_INVALID_STATE;
        if(ret!=IM_OK) {chat_nand_abort_open();return ret;}
        s_foresee_ecc=1;
        IM_LOGI("NAND|ECC|enabled|feature_b0=%02x|status=hardware_latch",feature);
    }
#endif
#if LLM_NAND_DEVICE_HZ != 100000000 && !defined(LLM_STORAGE_PROBE)
    if(ret==IM_OK && s_nand->chip_id==0xcd7171U && s_nand->quad_enabled) {
        /* Device clock / 2 is the NAND SCLK. The generic NAND clock helper
         * caps the device clock at 104 MHz, so configure the known board's
         * verified rate through the public SFC timing API after safe init. */
        uint32_t actual=0;
        im_sfc_clock_timing_t timing={
            .hold_ns=s_nand->flash_info.t_hold,.setup_ns=s_nand->flash_info.t_setup,
            .deselect_ns=s_nand->flash_info.t_shsl_read>s_nand->flash_info.t_shsl_write?
                s_nand->flash_info.t_shsl_read:s_nand->flash_info.t_shsl_write,
            .sample_delay=LLM_NAND_SAMPLE_DELAY};
        ret=im_sfc_clock_config(&s_nand->sfc,LLM_NAND_DEVICE_HZ,&timing,&actual);
        if(ret==IM_OK && actual>208000000U)ret=IM_ERR_INVALID_PARAM;
        if(ret!=IM_OK) {chat_nand_abort_open();return ret;}
        IM_LOGI("NAND|device_hz=%lu|sclk_hz=%lu|delay=%u",
            (unsigned long)actual,(unsigned long)(actual/2),LLM_NAND_SAMPLE_DELAY);
    }
#endif
    if (ret == IM_OK) {
        s_open = 1;
    }
    return ret;
}

#ifdef LLM_STORAGE_PROBE
#include <malloc.h>
#include <stdlib.h>
#include "im_time.h"
/* No engine worker may be reading while this acceptance probe runs. The test
 * reopens the controller between policies and always restores the defaults. */
int chat_storage_probe(void)
{
    const uint32_t bytes=1024U*1024U,chunk=65536U,base=0x1480000U+24576U;
    uint8_t *gold=memalign(64,bytes),*buf=memalign(64,chunk);
    int pass=0;
    uint32_t hash=2166136261U;
    if(!gold || !buf)goto out;
    if(chat_nand_read(base,gold,bytes)!=IM_OK)goto out;
    for(uint32_t i=0;i<bytes;++i)hash=(hash^gold[i])*16777619U;
    IM_LOGI("STORAGE|chip=%s|id=%lx|quad=%u|ecc_mask=%u|gold_fnv=%08lx",
        s_nand->flash_info.name,(unsigned long)s_nand->chip_id,
        s_nand->quad_enabled,s_nand->flash_info.ecc_layout.status.mask,(unsigned long)hash);
    if(hash!=0x963db323U)goto out; /* Independent PC hash of the installed model. */
    for(unsigned mode=0;mode<3;++mode) {
        if(im_sfc_nand_deinit(s_nand)!=IM_OK)goto out;
        s_open=0;s_probe_poll=mode!=0;s_probe_clock=mode==2?50000000U:100000000U;
        if(chat_nand_open()!=IM_OK)goto out;
        uint64_t total=0;
        for(unsigned repeat=0;repeat<3;++repeat)for(uint32_t off=0;off<bytes;off+=chunk) {
            memset(buf,0xa5,chunk);
            uint64_t start=sys_time_get_us();
            if(chat_nand_read(base+off,buf,chunk)!=IM_OK)goto out;
            total+=sys_time_get_us()-start;
            if(memcmp(buf,gold+off,chunk))goto out;
        }
        IM_LOGI("PERF|storage|irq=%u|clock_request=%lu|bytes=%lu|us=%lu|PASS",
            !s_probe_poll,(unsigned long)s_probe_clock,(unsigned long)(3*bytes),(unsigned long)total);
    }
    /* G32S10 SFC device clock is twice the external SCLK. Stay at or below
     * 100 MHz external on this 104 MHz-rated part. Probe only; no default
     * policy change until repeated read and full inference validation. */
    for(unsigned freq=0;freq<2;++freq)for(unsigned delay=4;delay<=14;delay+=2) {
        uint32_t actual=0;
        uint64_t total=0;
        int match=1;
        if(im_sfc_nand_deinit(s_nand)!=IM_OK)goto out;
        s_open=0;s_probe_poll=0;s_probe_clock=100000000U;
        if(chat_nand_open()!=IM_OK)goto out;
        im_sfc_clock_timing_t timing={
            .hold_ns=s_nand->flash_info.t_hold,.setup_ns=s_nand->flash_info.t_setup,
            .deselect_ns=s_nand->flash_info.t_shsl_read,.sample_delay=delay};
        uint32_t requested=freq?200000000U:150000000U;
        if(im_sfc_clock_config(&s_nand->sfc,requested,&timing,&actual)!=IM_OK || actual>208000000U)goto out;
        for(uint32_t off=0;off<bytes;off+=chunk) {
            uint64_t start=sys_time_get_us();
            error_code_t ret=chat_nand_read(base+off,buf,chunk);
            total+=sys_time_get_us()-start;
            if(ret!=IM_OK || memcmp(buf,gold+off,chunk)) {match=0;break;}
        }
        IM_LOGI("PERF|storage_calibrate|device_hz=%lu|sclk_hz=%lu|delay=%u|us=%lu|match=%u",
            (unsigned long)actual,(unsigned long)(actual/2),delay,(unsigned long)total,match);
    }
    pass=1;
out:
    if(s_open) {
        if(im_sfc_nand_deinit(s_nand)!=IM_OK)pass=0;
        else s_open=0;
    }
    s_probe_poll=0;s_probe_clock=100000000U;
    if(chat_nand_open()!=IM_OK)pass=0;
    free(buf);free(gold);
    IM_LOGI("REVIEW|storage|%s",pass?"PASS":"FAIL");
    return pass?0:-1;
}
#endif

uint64_t chat_nand_capacity(void)
{
    return s_open?(uint64_t)s_nand->flash_info.page_size*
        s_nand->flash_info.pages_per_block*s_nand->flash_info.block_count:0;
}

static error_code_t chat_nand_read_impl(uint64_t abs_offset, uint8_t *dst, uint32_t length)
{
    if (!dst || abs_offset > UINT32_MAX || length > UINT32_MAX - abs_offset ||
        ((uintptr_t)dst & 63U) != 0U) {
        IM_LOGE("NAND|dst %08lx not 64-byte aligned",
                (unsigned long)(uintptr_t)dst);
        return IM_ERR_INVALID_PARAM;
    }
    if (!s_open) {
        return IM_ERR_INVALID_STATE;
    }

    while (length > 0U) {
#if defined(LLM_NAND_BATCH) || defined(LLM_IO_BENCH)
        if(s_batch && s_foresee_ecc && s_nand->quad_enabled && !(abs_offset%CHAT_NAND_PAGE) &&
           !((uintptr_t)dst&63U) && length>=CHAT_NAND_PAGE) {
            uint32_t n=length>32768U?32768U:length-(length%CHAT_NAND_PAGE);
            error_code_t ret=s_batch==2?im_sfc_nand_read_pages_chain(s_nand,abs_offset,dst,n):
                im_sfc_nand_read_pages(s_nand,abs_offset,dst,n);
            if(ret!=IM_OK)return ret;
            abs_offset+=n;dst+=n;length-=n;continue;
        }
#endif
        uint32_t off32 = (uint32_t)abs_offset;
        uint32_t block = off32 / (CHAT_NAND_PAGE * CHAT_NAND_PAGES_BLOCK);
        uint32_t in_block = off32 % (CHAT_NAND_PAGE * CHAT_NAND_PAGES_BLOCK);
        uint32_t page = in_block / CHAT_NAND_PAGE;
        uint32_t col = in_block % CHAT_NAND_PAGE;
        uint32_t take = CHAT_NAND_PAGE - col;
        error_code_t ret;

        if (take > length) {
            take = length;
        }

        uint8_t *target = ((uintptr_t)dst & 63U) ? s_page : dst;
        ret = im_sfc_nand_read(s_nand, block, page, col, target, take, 0U);
#ifdef LLM_NAND_ECC_CHECK
        if(ret==IM_OK && s_foresee_ecc)ret=chat_nand_ecc_check();
#endif
        if (ret != IM_OK) {
            IM_LOGE("NAND|read off=%lu blk=%lu pg=%lu col=%lu len=%lu ret=%d",
                    (unsigned long)abs_offset, (unsigned long)block,
                    (unsigned long)page, (unsigned long)col,
                    (unsigned long)take, (int)ret);
            return ret;
        }
        /* A partial first page can leave subsequent destinations unaligned. */
        if (target != dst) memcpy(dst, target, take);
        abs_offset += take;
        dst += take;
        length -= take;
    }
    return IM_OK;
}

int chat_flat_size(const uint8_t *hdr, uint32_t hdr_len, uint32_t *out_size)
{
    if (!out_size) return -1;
    return flat_validate(hdr, hdr_len, CHAT_MAX_DESC, 0, out_size);
}

error_code_t chat_nand_read_unprofiled(uint64_t offset,uint8_t *dst,uint32_t n)
{return chat_nand_read_impl(offset,dst,n);}

error_code_t chat_nand_read(uint64_t offset,uint8_t *dst,uint32_t n)
{
    uint64_t start=LP_TIME();
    error_code_t ret=chat_nand_read_impl(offset,dst,n);
    LP_IO(start,n);return ret;
}
