/* Dedicated limit experiment. Raw media operations are read-only. The only
 * media write is a new O_EXCL temporary file, removed if and only if we own it. */
#include "chat_nand.h"
#include "im_sfc_device.h"
#include "im_sfc_nand.h"
#include "im_msc.h"
#include "im_msc_device.h"
#include "im_dfs_msc.h"
#include "im_time.h"
#include "im_log.h"
#include "dfs_posix.h"
/* FatFs DIR conflicts with DFS POSIX DIR; only use the scalar policy API. */
extern unsigned int ff_read_coalesce_set(unsigned int bytes);
#include <malloc.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#define LIMIT_BUF (1024U*1024U)
#define FILE_BYTES (32U*1024U*1024U)
#define TMP_PATH "/mscblk1p0/LLM7B5F.TMP"
/* Existing SDK diagnostic query: checks advertised card mode bits, no switch. */
extern error_code_t im_msc_device_test_mode_supported(uint32_t,im_msc_speed_mode_t,bool *);
static uint32_t hash_bytes(uint32_t h,const uint8_t *p,uint32_t n)
{for(uint32_t i=0;i<n;++i)h=(h^p[i])*16777619U;return h;}
static int nand_limit(uint8_t *buf,uint8_t *gold)
{
    im_sfc_nand_t *nand=im_sfc_device_nand_get(IM_SFC_DEVICE_ID_DEFAULT);
    const uint32_t base=0x1480000U+24576U;
    int pass=0,old=chat_nand_batch_mode(1);
    if(!nand)goto done;
    if(chat_nand_read_unprofiled(base,gold,LIMIT_BUF)!=IM_OK ||
       hash_bytes(2166136261U,gold,LIMIT_BUF)!=0x963db323U)goto done;
    const uint32_t offsets[]={0,1,63,64,2047,2048,131008,131071};
    for(unsigned i=0;i<8;++i) {
        chat_nand_batch_mode(1);
        if(chat_nand_read_unprofiled(base+offsets[i],gold,262143)!=IM_OK)goto done;
        chat_nand_batch_mode(2);memset(buf,0xa5,262144);
        if(chat_nand_read_unprofiled(base+offsets[i],buf,262143)!=IM_OK ||
           memcmp(buf,gold,262143) || buf[262143]!=0xa5)goto done;
    }
    chat_nand_batch_mode(1);
    if(chat_nand_read_unprofiled(base,gold,LIMIT_BUF)!=IM_OK)goto done;
    const unsigned order[]={1,2,2,1,3,3};
    for(unsigned k=0;k<6;++k) {
        unsigned mode=order[k];uint64_t elapsed=0;
        if(im_sfc_irq_mode_set(&nand->sfc,mode!=3)!=IM_OK)goto done;
        chat_nand_batch_mode(mode==3?1:mode);
        for(unsigned rep=0;rep<8;++rep) {
            memset(buf,0xa5,LIMIT_BUF);uint64_t start=sys_time_get_us();
            if(chat_nand_read_unprofiled(base,buf,LIMIT_BUF)!=IM_OK)goto done;
            elapsed+=sys_time_get_us()-start;
            if(memcmp(buf,gold,LIMIT_BUF))goto done;
        }
        IM_LOGI("LIMIT|nand|mode=%u|round=%u|bytes=%lu|us=%llu|PASS",mode,k,
            (unsigned long)(8*LIMIT_BUF),(unsigned long long)elapsed);
    }
    if(im_sfc_irq_mode_set(&nand->sfc,true)!=IM_OK)goto done;
    chat_nand_batch_mode(1);
    if(chat_nand_read_unprofiled(base,gold,2048)!=IM_OK)goto done;
    im_sfc_cdt_transfer_t t={0};t.execution.command_index=IM_SFC_NAND_CDT_READ_CACHE_QUAD;
    t.execution.data_enabled=true;t.execution.direction=HAL_SFC_DIRECTION_READ;
    t.execution.data_transfer.operation_mode=HAL_SFC_OPERATION_DMA;
    t.execution.data_transfer.transfer_length=2048;t.buffers.rx_buffer=buf;
    uint64_t elapsed=0;
    for(unsigned n=0;n<4096;++n) {
        memset(buf,0xa5,2048);uint64_t start=sys_time_get_us();
        if(im_sfc_cdt_transfer(&nand->sfc,&t,0)!=IM_OK)goto done;
        elapsed+=sys_time_get_us()-start;if(memcmp(buf,gold,2048))goto done;
    }
    IM_LOGI("LIMIT|nand_cache_only|bytes=8388608|us=%llu|PASS",(unsigned long long)elapsed);
    im_sfc_clock_timing_t timing={.hold_ns=nand->flash_info.t_hold,.setup_ns=nand->flash_info.t_setup,
        .deselect_ns=nand->flash_info.t_shsl_read>nand->flash_info.t_shsl_write?
          nand->flash_info.t_shsl_read:nand->flash_info.t_shsl_write,.sample_delay=9};
    uint32_t actual=0;
    if(im_sfc_clock_config(&nand->sfc,208000000U,&timing,&actual)!=IM_OK)goto done;
    IM_LOGI("LIMIT|nand_clock|requested_device=208000000|actual_device=%lu|external=%lu",
        (unsigned long)actual,(unsigned long)(actual/2));
    if(actual>208000000U)goto restore_clock;
    if(chat_nand_read_unprofiled(base,buf,LIMIT_BUF)!=IM_OK ||
       hash_bytes(2166136261U,buf,LIMIT_BUF)!=0x963db323U)goto restore_clock;
    pass=1;
restore_clock:
    if(im_sfc_clock_config(&nand->sfc,200000000U,&timing,&actual)!=IM_OK)pass=0;
done:
    if(nand && im_sfc_irq_mode_set(&nand->sfc,true)!=IM_OK)pass=0;
    chat_nand_batch_mode(old);
    IM_LOGI("LIMIT|nand|%s",pass?"PASS":"FAIL");return pass?0:-1;
}
static void unmount_card(void)
{
    for(unsigned i=0;i<4;++i){char path[24];snprintf(path,sizeof(path),"/mscblk1p%u",i);
        struct stat st;if(!stat(path,&st) && S_ISDIR(st.st_mode))
            (void)im_dfs_msc_unmount(path);
    }
}
static uint32_t temp_hash;
static int temp_owned;
static int make_temp(uint8_t *buf)
{
    struct statfs st;
    if(statfs("/mscblk1p0",&st) || (uint64_t)st.f_bsize*st.f_bfree<64U*1024U*1024U)return -1;
    int fd=open(TMP_PATH,O_WRONLY|O_CREAT|O_EXCL,0600);if(fd<0)return -1;
    temp_owned=1;int ret=0;uint32_t x=0x89abcdefU;temp_hash=2166136261U;
    for(uint32_t off=0;off<FILE_BYTES;off+=LIMIT_BUF) {
        for(uint32_t i=0;i<LIMIT_BUF;++i){x^=x<<13;x^=x>>17;x^=x<<5;buf[i]=(uint8_t)x;}
        temp_hash=hash_bytes(temp_hash,buf,LIMIT_BUF);
        if(write(fd,buf,LIMIT_BUF)!=(ssize_t)LIMIT_BUF){ret=-1;break;}
    }
    if(fsync(fd))ret=-1;
    if(close(fd))ret=-1;
    IM_LOGI("LIMIT|temp_created|bytes=%lu|fnv=%08lx|ret=%d",(unsigned long)FILE_BYTES,(unsigned long)temp_hash,ret);
    return ret;
}
static int files(unsigned mode,uint8_t *buf)
{
    const uint32_t sizes[]={32768,131072,1048576};
    const unsigned order[]={0,1048576,1048576,0};
    for(unsigned c=0;c<3;++c)for(unsigned rep=0;rep<4;++rep) {
        ff_read_coalesce_set(order[rep]);
        int fd=open(TMP_PATH,O_RDONLY);if(fd<0)return -1;
        uint32_t hash=2166136261U;uint64_t elapsed=0;int pass=1;
        for(uint32_t off=0;off<FILE_BYTES;off+=sizes[c]) {
            memset(buf,0xa5,sizes[c]);uint64_t start=sys_time_get_us();
            ssize_t n=read(fd,buf,sizes[c]);elapsed+=sys_time_get_us()-start;
            if(n!=(ssize_t)sizes[c]){IM_LOGW("LIMIT|file_read_error|dma=%u|chunk=%lu|off=%lu|got=%ld",mode,(unsigned long)sizes[c],(unsigned long)off,(long)n);pass=0;break;}
            hash=hash_bytes(hash,buf,sizes[c]);
        }
        if(close(fd))pass=0;
        if(hash!=temp_hash)pass=0;
        if(!pass)return -1;
        IM_LOGI("LIMIT|tf_file|dma=%u|chunk=%lu|round=%u|coalesce=%u|bytes=%lu|us=%llu|PASS",mode,
            (unsigned long)sizes[c],rep,order[rep],(unsigned long)FILE_BYTES,(unsigned long long)elapsed);
    }
    return 0;
}
static int tf_limit(uint8_t *buf)
{
    im_msc_card_info_t original,card;im_msc_io_state_t orig_io,io;
    im_msc_device_t *dev=im_msc_device_get(1);im_msc_io_claim_t *claim=NULL;
    bool changed=false;int pass=0,have_hash=0;uint32_t gold_hash=0;
    unsigned int old_coalesce=ff_read_coalesce_set(0);
    if(im_msc_card_info_get(dev,&original)!=IM_OK || original.block_size!=512 ||
       original.block_count<67584 || im_msc_device_io_state_get(1,&orig_io)!=IM_OK) {
        IM_LOGE("LIMIT|tf|FAIL|card");return -1;
    }
    for(unsigned m=IM_MSC_SPEED_SD_HS;m<=IM_MSC_SPEED_SD_DDR50;++m) {
        bool supported=false;int ret=im_msc_device_test_mode_supported(1,(im_msc_speed_mode_t)m,&supported);
        IM_LOGI("LIMIT|card_mode|mode=%u|supported=%u|ret=%d",m,supported,ret);
    }
    /* Exercise the public policy switch while DFS stays mounted. */
    if(im_msc_device_dma_mode_set(1,HAL_MSC_DMA_ADMA2_IRQ)!=IM_OK)goto done;
    if(make_temp(buf))goto done;
    const uint32_t chunks[]={65536,262144,1048576};
    const unsigned modes[]={2,1,0};
    for(unsigned mi=0;mi<3;++mi) {
        unsigned mode=modes[mi];
        unmount_card();
        if(im_msc_device_test_reconfigure(1,IM_MSC_SPEED_SD_HS,50000000,4,
            (hal_msc_dma_mode_t)mode,&changed)!=IM_OK)goto done;
        if(im_msc_device_io_state_get(1,&io)!=IM_OK)goto done;
        IM_LOGI("LIMIT|tf_bus|dma=%u|width=%u|hz=%lu|voltage=%u",mode,io.bus_width,
            (unsigned long)io.actual_frequency_hz,io.signal_voltage);
        if(im_msc_device_dma_mode_set(1,HAL_MSC_DMA_ADMA2_IRQ)!=IM_OK ||
           im_msc_device_dma_mode_set(1,(hal_msc_dma_mode_t)mode)!=IM_OK)goto done;
        if(files(mode,buf))goto done;
        unmount_card();dev=im_msc_device_get(1);
        if(im_msc_device_io_claim_acquire(dev,&claim)!=IM_OK)goto done;
        if(im_msc_io_claim_card_info_get(claim,&card)!=IM_OK ||
           memcmp(card.raw_cid,original.raw_cid,sizeof(card.raw_cid)))goto done;
        for(unsigned c=0;c<3;++c)for(unsigned rep=0;rep<2;++rep) {
            uint32_t hash=2166136261U;uint64_t elapsed=0;
            for(uint32_t off=0;off<FILE_BYTES;off+=chunks[c]) {
                uint32_t done_blocks=0;memset(buf,0xa5,chunks[c]);uint64_t start=sys_time_get_us();
                int ret=im_msc_io_claim_read(claim,2048U+off/512U,chunks[c]/512U,buf,&done_blocks);
                elapsed+=sys_time_get_us()-start;
                if(ret!=IM_OK || done_blocks!=chunks[c]/512U)goto done;
                hash=hash_bytes(hash,buf,chunks[c]);
            }
            if(have_hash && hash!=gold_hash)goto done;
            gold_hash=hash;have_hash=1;
            IM_LOGI("LIMIT|tf_raw|dma=%u|chunk=%lu|round=%u|bytes=%lu|us=%llu|fnv=%08lx|PASS",
                mode,(unsigned long)chunks[c],rep,(unsigned long)FILE_BYTES,
                (unsigned long long)elapsed,(unsigned long)hash);
        }
        int ret=im_msc_io_claim_release(claim);claim=NULL;if(ret!=IM_OK)goto done;
    }
    pass=1;
done:
    if(claim && im_msc_io_claim_release(claim)!=IM_OK)pass=0;
    unmount_card();
    if(im_msc_device_test_reconfigure(1,orig_io.speed_mode,orig_io.target_frequency_hz,
        orig_io.bus_width,HAL_MSC_DMA_PIO_POLL,&changed)!=IM_OK)pass=0;
    if(temp_owned){int ret=unlink(TMP_PATH);IM_LOGI("LIMIT|temp_cleanup|ret=%d",ret);if(ret)pass=0;else temp_owned=0;}
    ff_read_coalesce_set(old_coalesce);
#ifdef LLM_TF_DMA
    if(im_msc_device_dma_mode_set(1,HAL_MSC_DMA_ADMA2_IRQ)!=IM_OK)pass=0;
#endif
    IM_LOGI("LIMIT|tf|%s",pass?"PASS":"FAIL");return pass?0:-1;
}
void chat_storage_limit(void)
{
    uint8_t *buf=memalign(64,LIMIT_BUF),*gold=memalign(64,LIMIT_BUF);
    if(!buf || !gold){free(buf);free(gold);IM_LOGE("LIMIT|ALL|FAIL|oom");return;}
    int n=nand_limit(buf,gold);free(gold);
    int t=tf_limit(buf);free(buf);
    if(n==0 && t==0)IM_LOGI("LIMIT|ALL|PASS");
    else IM_LOGE("LIMIT|ALL|FAIL");
}
