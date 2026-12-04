/* SmolLM2 native GGUF quantization, paged from NAND. A 3 MiB layer window
 * fits the largest preserved layer (2,596,608 bytes); the 256-token KV cache
 * stays in the 20 MiB shared model arena. Matrix formats are not requantized. */
#include "chat_engine.h"

#include <stdint.h>

#include "chat_nand.h"
#include "chat_storage.h"
#ifdef LLM_PREFETCH
#include "chat_prefetch.h"
#endif
#ifndef CHAT_SP_FILE
#define CHAT_SP_FILE ""
#endif
static chat_storage s_storage;
#include "im_log.h"
#include "spill.h"
#include "chat_task.h"

/* SmolLM2 has 272 descriptors needing 64 + 272*56 = 15,296 bytes. 24 KiB
 * leaves room and matches the resident adapter, so one constant is enough. */
#define ENGINE_SP_HDR_BYTES (24U * 1024U)
#ifndef CHAT_PAGED_BATCH
#define CHAT_PAGED_BATCH 64U
#endif
#if CHAT_PAGED_BATCH != 64 && CHAT_PAGED_BATCH != 128
#error Unsupported paged prompt batch
#endif

#define ENGINE_SP_WINDOW_BYTES (3U * 1024U * 1024U)
/* Projection chunk size is derived from the actual tensor's row byte size. */
#define ENGINE_SP_ROW_BYTES (256U * 1024U)

static uint8_t s_hdr[ENGINE_SP_HDR_BYTES] __attribute__((aligned(64)));


/** @brief NAND read callback handed to sp_init; offsets are model-relative. */
static int sp_nand_read(uint64_t offset, uint8_t *dst, uint32_t len)
{
    int ret = chat_storage_read(&s_storage,offset,dst,len);

    return (ret == IM_OK) ? 0 : -1;
}

static int sp_engine_init(uint64_t nand_base, uint32_t ctx)
{
    uint32_t total = 0U;
    error_code_t ret;

    sp_deinit();

    ret = chat_storage_open(&s_storage,nand_base,0,CHAT_SP_FILE);
    if (ret != IM_OK) {
        IM_LOGE("SP|nand open failed ret=%d", (int)ret);
        goto fail;
    }

    ret = chat_storage_read(&s_storage,0,s_hdr,ENGINE_SP_HDR_BYTES);
    if (ret != IM_OK) {
        IM_LOGE("SP|header read failed ret=%d", (int)ret);
        goto fail;
    }
    if (chat_flat_size(s_hdr, ENGINE_SP_HDR_BYTES, &total) != 0 ||
        llm_store_limit(&s_storage.store,total) != 0) {
        goto fail;
    } else {
        IM_LOGI("SP|flat spans %lu bytes (%.2f MiB)", (unsigned long)total,
                (double)total / 1048576.0);
    }

    if (sp_init(sp_nand_read, s_hdr, ENGINE_SP_HDR_BYTES,
                ENGINE_SP_WINDOW_BYTES, ENGINE_SP_ROW_BYTES) != 0) {
        IM_LOGE("SP|sp_init failed");
        goto fail;
    }
    if (sp_alloc_workspace(ctx) != 0) {
        IM_LOGE("SP|workspace alloc failed");
        goto fail;
    }
#ifdef LLM_PREFETCH
    sp_prefetch_ops ops;
    if(chat_prefetch_bind(&s_storage,&ops) || sp_prefetch_enable(&ops)) {
        chat_prefetch_unbind();IM_LOGW("SP|prefetch unavailable, synchronous reads retained");
    }
#endif

#ifdef LLM_WEIGHT_CACHE
    if(sp_cache_enable(5U*1024U*1024U))
        IM_LOGW("SP|weight cache unavailable, streaming retained");
#endif
    /* Model initialization runs while the old chat is stopped; bind its
     * cancellation flag only after synchronous cache population completes. */
    sp_set_cancel_probe(chat_task_cancel_requested);
    return 0;
fail:
    sp_deinit();
#ifdef LLM_PREFETCH
    chat_prefetch_unbind();
#endif
    chat_storage_close(&s_storage);
    return -1;
}

static void sp_release(void)
{
    sp_deinit();
#ifdef LLM_PREFETCH
    chat_prefetch_unbind();
#endif
    chat_storage_close(&s_storage);
}

/**
 * @brief Adapter for the batch prefill path.
 *
 * Wraps sp_prefill_batch so its uint32_t sentinel becomes the interface's
 * -1, keeping the failure convention identical to feed().
 */
static int sp_feed_batch(const uint32_t *ids, uint32_t n, uint32_t pos0,
                         uint32_t want,uint32_t *out)
{
    if(sp_prefill_batch(ids,n,pos0)!=0)return -1;
    if(want){*out=sp_project();if(*out>=49152)return -1;}
    return 0;
}

const chat_engine_t chat_engine_smollm2 = {
    "SmolLM2-135M",
    2U,                 /* eos = <|im_end|> */
    49152U,             /* vocab */
    30U,                /* layers */
    sp_engine_init,
    sp_reset,
    sp_forward_step,
    sp_feed_batch,
    sp_release,
    CHAT_PAGED_BATCH,
};
