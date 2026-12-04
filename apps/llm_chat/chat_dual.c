/* Read a native flat stream from alternate 64 KiB stripes and a TF-only tail.
 * This module has one caller at a time under the model storage ownership rules.
 * The file worker never touches NAND or the engine and is drained on every read. */
#include "chat_dual.h"
#include "chat_nand.h"
#include "im_log.h"
#include "os/os.h"
#include <malloc.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define STRIPE 65536U
#define HEADER 4096U
#define NAND_END 0x7780000U

static semaphore_t start,done;
static int worker_ready;
struct transfer {
    chat_storage *s;
    uint32_t off,bytes;
    uint8_t *dst;
};
static struct transfer pending;
static int file_result;

static uint32_t word(const uint8_t *p)
{return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}

uint32_t chat_dual_crc32(uint32_t crc,const uint8_t *p,uint32_t n)
{
    static const uint32_t tbl[16]={0,0x1db71064,0x3b6e20c8,0x26d930ac,0x76dc4190,0x6b6b51f4,0x4db26158,0x5005713c,
        0xedb88320,0xf00f9344,0xd6d6a3e8,0xcb61b38c,0x9b64c2b0,0x86d3d2d4,0xa00ae278,0xbdbdf21c};
    crc=~crc;
    while(n--) {crc^=*p++;crc=(crc>>4)^tbl[crc&15];crc=(crc>>4)^tbl[crc&15];}
    return ~crc;
}

/* Unaligned stripe boundaries cannot share a cache line across live DMAs.
 * In that case the two lanes run serially and NAND uses aligned staging. */
static int read_lane(const struct transfer *t,int tf)
{
    chat_storage *s=t->s;
    uint32_t limit=s->dual_pairs*2*STRIPE,off=t->off,left=t->bytes;
    uint8_t *dst=t->dst;
    while(left) {
        uint32_t index=off/STRIPE,within=off%STRIPE;
        int is_tf=off>=limit || (index&1);
        uint32_t n=off>=limit?left:STRIPE-within;
        if(n>left)n=left;
        if(is_tf==tf) {
            uint32_t packed=(index/2)*STRIPE+within;
            if(tf) {
                uint32_t pos=off>=limit?off-limit/2:packed;
                if(llm_store_read(&s->file.store,HEADER+(uint64_t)pos,dst,n,NULL))return -1;
            } else {
                uint64_t pos=s->nand_base+(s->dual_packed?HEADER+packed:off);
                uint8_t *to=((uintptr_t)dst&63)?s->dual_scratch:dst;
                if(chat_nand_read_unprofiled(pos,to,n)!=IM_OK)return -1;
                if(to!=dst)memcpy(dst,to,n);
            }
        }
        off+=n;dst+=n;left-=n;
    }
    return 0;
}
static void file_worker(void *unused)
{
    (void)unused;
    for(;;) {
        os_semaphore_wait(&start);
        file_result=read_lane(&pending,1);
        os_semaphore_post(&done);
    }
}
static int init_worker(void)
{
    if(worker_ready)return 0;
    if(os_semaphore_init(&start,0))return -1;
    if(os_semaphore_init(&done,0)){os_semaphore_uninit(&start);return -1;}
    thread_ptr_t th=os_thread_create("weight-tf",8192,file_worker,NULL);
    if(!th){os_semaphore_uninit(&done);os_semaphore_uninit(&start);return -1;}
    os_thread_set_priority(th,OS_priority_normal);worker_ready=1;return 0;
}
static int dual_read(void *ctx,uint64_t off,uint8_t *dst,uint32_t n,uint32_t *got)
{
    chat_storage *s=ctx;
    struct transfer t={s,(uint32_t)off,n,dst};
    uint32_t split=s->dual_pairs*2*STRIPE;
    int rc;
    if(off>=split || n<=STRIPE-off%STRIPE)
        rc=read_lane(&t,off>=split || ((off/STRIPE)&1));
    else if((((uintptr_t)dst-off)&63)!=0 || ((uintptr_t)dst&63)!=0)
        rc=read_lane(&t,0) || read_lane(&t,1);
    else {
        pending=t;os_semaphore_post(&start);
        rc=read_lane(&t,0);os_semaphore_wait(&done);
        if(file_result)rc=-1;
    }
    if(rc)return -1;
    *got=n;return 0;
}
static int verify_pair(chat_storage *s,uint32_t nand_crc,uint32_t tf_crc)
{
    uint8_t *buf=s->dual_scratch;
    if(s->dual_packed && (chat_nand_read_unprofiled(s->nand_base,buf,64) || memcmp(buf,"LLMNAND1",8)))return -1;
    uint32_t crc=0;
    for(uint32_t i=0;i<s->dual_pairs;i++) {
        uint32_t pos=s->dual_packed?HEADER+i*STRIPE:2*i*STRIPE;
        if(chat_nand_read_unprofiled(s->nand_base+pos,buf,STRIPE)!=IM_OK)return -1;
        crc=chat_dual_crc32(crc,buf,STRIPE);
    }
    if(crc!=nand_crc)return -1;
    crc=0;
    for(uint64_t off=HEADER;off<s->file.store.size;) {
        uint32_t n=s->file.store.size-off<STRIPE?(uint32_t)(s->file.store.size-off):STRIPE;
        if(llm_store_read(&s->file.store,off,buf,n,NULL))return -1;
        crc=chat_dual_crc32(crc,buf,n);off+=n;
    }
    return crc==tf_crc?0:-1;
}
int chat_dual_open(chat_storage *s,uint64_t nand_end)
{
    struct stat st;
    if(stat(CHAT_DUAL_PATH,&st))return 0; /* Optional card/file; try native NAND. */
    uint8_t hdr[32];
    if(llm_file_open(&s->file,CHAT_DUAL_PATH) || llm_store_read(&s->file.store,0,hdr,sizeof(hdr),NULL) ||
       memcmp(hdr,"LLMSHD1",8) || word(hdr+28)!=chat_dual_crc32(0,hdr,28))goto fail;
    uint32_t size=word(hdr+8),pairs=word(hdr+12),packed=word(hdr+16);
    if(!pairs || size>0x7fffffffU || pairs>size/(2*STRIPE) || packed>1)goto fail;
    uint32_t nb=pairs*STRIPE;
    uint64_t end=s->nand_base+(packed?HEADER+nb:2*nb);
    if(end>NAND_END || end>nand_end || s->file.store.size!=(uint64_t)HEADER+size-nb)goto fail;
    s->dual_pairs=pairs;s->dual_packed=packed;
    s->dual_scratch=memalign(64,STRIPE);
    if(!s->dual_scratch || verify_pair(s,word(hdr+20),word(hdr+24)) || init_worker())goto fail;
    if(llm_store_bind(&s->store,dual_read,s,size))goto fail;
    s->store.chunk_bytes=1024U*1024;
    IM_LOGI("STORE|dual|bytes=%lu|nand=%lu|packed=%u",(unsigned long)size,(unsigned long)nb,(unsigned)packed);
    return 1;
fail:
    chat_storage_close(s);IM_LOGE("STORE|invalid or unreadable dual model");return -1;
}
