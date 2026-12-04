/* MiniMind resident adapter. The native model preserves the source GGUF
 * tensor formats and needs about 16.48 MiB of weights plus a 2 MiB KV cache. */
#include "chat_engine.h"

#include <stdint.h>

#include "chat_nand.h"
#include "chat_storage.h"
#ifndef CHAT_MM_FILE
#define CHAT_MM_FILE ""
#endif
static chat_storage s_storage;
#include "im_log.h"
#include "mm.h"
#include "chat_task.h"

/* Header buffer: 24 KiB covers 420 descriptors. Never shrink this to 8 KiB;
 * SmolLM2's 272 descriptors need 64 + 272*56 = 15,296 bytes and truncating the
 * table silently loses the last tensors. */
#define ENGINE_MM_HDR_BYTES (24U * 1024U)

static uint8_t s_hdr[ENGINE_MM_HDR_BYTES] __attribute__((aligned(64)));

static int mm_init(uint64_t nand_base, uint32_t ctx)
{
    uint8_t *s_flat;
    uint32_t total = 0U;
    error_code_t ret;

    mm_deinit();

    ret = chat_storage_open(&s_storage,nand_base,CHAT_SMOLLM2_NAND_BASE,CHAT_MM_FILE);
    if (ret != IM_OK) {
        IM_LOGE("MM|nand open failed ret=%d", (int)ret);
        goto fail;
    }

    ret = chat_storage_read(&s_storage,0,s_hdr,ENGINE_MM_HDR_BYTES);
    if (ret != IM_OK) {
        IM_LOGE("MM|header read failed ret=%d", (int)ret);
        goto fail;
    }
    if (chat_flat_size(s_hdr, ENGINE_MM_HDR_BYTES, &total) != 0 ||
        llm_store_limit(&s_storage.store,total) != 0) {
        goto fail;
    }
    IM_LOGI("MM|flat spans %lu bytes (%.2f MiB)", (unsigned long)total,
            (double)total / 1048576.0);

    s_flat = (uint8_t *)mm_alloc_flat(total);
    if (s_flat == NULL) {
        IM_LOGE("MM|flat alloc %lu failed", (unsigned long)total);
        goto fail;
    }

    ret = chat_storage_read(&s_storage,0,s_flat,total);
    if (ret != IM_OK) goto fail;

    if (mm_attach(total) != 0) {
        IM_LOGE("MM|attach failed");
        goto fail;
    }
    if (mm_alloc_workspace_public(ctx) != 0) {
        IM_LOGE("MM|workspace alloc failed");
        goto fail;
    }

    chat_storage_close(&s_storage); /* Resident weights no longer need the source. */
    mm_set_cancel_probe(chat_task_cancel_requested);
    return 0;
fail:
    chat_storage_close(&s_storage);
    mm_deinit();
    return -1;
}

static void mm_release(void)
{
    mm_deinit();
}

static int mm_feed_batch(const uint32_t *ids,uint32_t n,uint32_t pos0,uint32_t want,uint32_t *out)
{
    if(mm_prefill_batch(ids,n,pos0)!=0)return -1;
    if(want){*out=mm_project();if(*out>=6400)return -1;}
    return 0;
}

const chat_engine_t chat_engine_minimind = {
    "MiniMind-26M",
    2U,                 /* eos */
    6400U,              /* vocab */
    8U,                 /* layers */
    mm_init,
    mm_reset,
    mm_forward_step,
    mm_feed_batch,
    mm_release,
    64U,
};
