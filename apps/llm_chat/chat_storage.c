#include "chat_storage.h"
#include "chat_nand.h"
#include "llm_profile.h"
#include "im_log.h"
#include <string.h>
#ifdef LLM_FILE_STORAGE
#include "chat_dual.h"
#include "chat_engine.h"
#include <stdlib.h>
#endif
static int nand_read(void *context,uint64_t off,uint8_t *dst,uint32_t n,uint32_t *got)
{
    chat_storage *s=context;
    if(chat_nand_read_unprofiled(s->nand_base+off,dst,n)!=IM_OK)return -1;
    *got=n;return 0;
}
int chat_storage_open(chat_storage *s,uint64_t base,uint64_t end,const char *path)
{
    if(!s)return LLM_STORE_STATE;
    chat_storage_close(s);
    if(path && *path) {
#ifdef LLM_FILE_STORAGE
        int ret=llm_file_open(&s->file,path);
        if(ret) {IM_LOGE("STORE|file open failed|path=%s|error=%d",path,ret);return ret;}
        s->store=s->file.store;
        IM_LOGI("STORE|file|path=%s|bytes=%llu",path,(unsigned long long)s->store.size);
        return 0;
#else
        IM_LOGE("STORE|file backend disabled");return LLM_STORE_STATE;
#endif
    }
    if(chat_nand_open()!=IM_OK)return LLM_STORE_IO;
    uint64_t capacity=chat_nand_capacity();
    if(!end)end=capacity;
    if(base>=end || end>capacity)return LLM_STORE_RANGE;
    s->nand_base=base;
#ifdef LLM_FILE_STORAGE
    if(base==CHAT_SMOLLM2_NAND_BASE) {
        int dual=chat_dual_open(s,end);
        if(dual)return dual>0?0:LLM_STORE_IO;
    }
#endif
    int ret=llm_store_bind(&s->store,nand_read,s,end-base);
    s->store.chunk_bytes=1024U*1024U; /* NAND already bounds each DMA to one page. */
    return ret;
}
int chat_storage_read_background(chat_storage *s,uint64_t off,uint8_t *dst,uint32_t n,int (*cancel)(void))
{
    if(!s)return LLM_STORE_STATE;
    int ret=llm_store_read(&s->store,off,dst,n,cancel);
    if(ret && ret!=LLM_STORE_CANCEL)IM_LOGE("STORE|read failed|offset=%llu|bytes=%u|error=%d",(unsigned long long)off,(unsigned)n,ret);
    return ret;
}
int chat_storage_read(chat_storage *s,uint64_t off,uint8_t *dst,uint32_t n)
{
    uint64_t start=LP_TIME();
    int ret=chat_storage_read_background(s,off,dst,n,NULL);
    LP_IO(start,n);return ret;
}
void chat_storage_close(chat_storage *s)
{
    if(!s)return;
#ifdef LLM_FILE_STORAGE
    (void)llm_file_close(&s->file);
    free(s->dual_scratch);
#endif
    memset(s,0,sizeof(*s));
}
