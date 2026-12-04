/* Boot-only, read-only media benchmarks. No write/erase/format APIs. */
#include "chat_io_bench.h"
#include "chat_nand.h"
#include "im_sfc.h"
#include "im_msc.h"
#include "im_msc_device.h"
#include "im_dfs_msc.h"
#include "im_time.h"
#include "im_log.h"
#include <malloc.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include "dfs_posix.h"

#define IO_BUFFER (256U*1024U)
static uint32_t fnv(uint32_t hash,const uint8_t *p,uint32_t n)
{for(uint32_t i=0;i<n;++i)hash=(hash^p[i])*16777619U;return hash;}

static int nand_bench(uint8_t *buf,uint8_t *gold)
{
    const uint32_t base=0x1480000U+24576U,bytes=1024U*1024U;
    const unsigned order[]={0,1,1,0,0,1};
    uint32_t expected[4],whole=2166136261U;
    int old=chat_nand_batch_mode(0),pass=0;
    for(unsigned j=0;j<4;++j) {
        if(chat_nand_read_unprofiled(base+j*IO_BUFFER,buf,IO_BUFFER)!=IM_OK)goto done;
        expected[j]=fnv(2166136261U,buf,IO_BUFFER);whole=fnv(whole,buf,IO_BUFFER);
    }
    IM_LOGI("IO|nand|gold_fnv=%08lx",(unsigned long)whole);
    if(whole!=0x963db323U)goto done;
    /* Exact byte comparison over boundaries, aligned and partial edges. */
    const uint32_t offsets[]={0,1,64,2047,2048,131008,131071};
    for(unsigned j=0;j<sizeof(offsets)/sizeof(offsets[0]);++j) {
        chat_nand_batch_mode(0);
        if(chat_nand_read_unprofiled(base+offsets[j],gold,IO_BUFFER-1)!=IM_OK)goto done;
        chat_nand_batch_mode(1);memset(buf,0xa5,IO_BUFFER);
        if(chat_nand_read_unprofiled(base+offsets[j],buf,IO_BUFFER-1)!=IM_OK ||
           memcmp(buf,gold,IO_BUFFER-1) || buf[IO_BUFFER-1]!=0xa5)goto done;
    }
    for(unsigned k=0;k<6;++k) {
        uint64_t elapsed=0;chat_nand_batch_mode(order[k]);
        for(unsigned r=0;r<8;++r)for(unsigned j=0;j<4;++j) {
            memset(buf,0xa5,IO_BUFFER);
            uint64_t t=sys_time_get_us();
            if(chat_nand_read_unprofiled(base+j*IO_BUFFER,buf,IO_BUFFER)!=IM_OK)goto done;
            elapsed+=sys_time_get_us()-t;
            if(fnv(2166136261U,buf,IO_BUFFER)!=expected[j])goto done;
        }
        IM_LOGI("IO|nand|batch=%u|round=%u|bytes=%lu|us=%llu|PASS",order[k],k,
            (unsigned long)(8*bytes),(unsigned long long)elapsed);
    }
    for(unsigned mode=0;mode<2;++mode) {
        chat_nand_batch_mode(mode);im_sfc_profile_enable(true);
        uint64_t t=sys_time_get_us();
        if(chat_nand_read_unprofiled(base,buf,IO_BUFFER)!=IM_OK)goto done;
        uint64_t elapsed=sys_time_get_us()-t;im_sfc_profile_t p;im_sfc_profile_get(&p);
        im_sfc_profile_enable(false);
        IM_LOGI("IO|sfc_profile|batch=%u|pages=%lu|wall=%llu|prepare=%llu|config=%llu|wait=%llu|finish=%llu|cache_pre_nested=%llu|cache_post_nested=%llu",
            mode,(unsigned long)p.transfers,(unsigned long long)elapsed,
            (unsigned long long)p.prepare_us,(unsigned long long)p.config_us,
            (unsigned long long)p.wait_us,(unsigned long long)p.finish_us,
            (unsigned long long)p.cache_pre_us,(unsigned long long)p.cache_post_us);
    }
    pass=1;
done:
    im_sfc_profile_enable(false);chat_nand_batch_mode(old);
    IM_LOGI("IO|nand|%s",pass?"PASS":"FAIL");return pass?0:-1;
}

static void unmount_tf(void)
{
    for(unsigned i=0;i<4;++i) {
        char path[24];snprintf(path,sizeof(path),"/mscblk1p%u",i);
        struct stat st;if(stat(path,&st)==0 && S_ISDIR(st.st_mode)) {
            error_code_t ret=im_dfs_msc_unmount(path);
            IM_LOGI("IO|tf_unmount|partition=%u|ret=%d",i,(int)ret);
        }
    }
}

/* Find one existing large file, without creating or changing any card file. */
static char tf_file[512];
static int find_large(const char *root,unsigned depth)
{
    DIR *dir=opendir(root);if(!dir)return 0;
    struct dirent *entry;int found=0;
    while(!found && (entry=readdir(dir))) {
        if(!strcmp(entry->d_name,".") || !strcmp(entry->d_name,".."))continue;
        char path[512];int n=snprintf(path,sizeof(path),"%s/%s",root,entry->d_name);
        if(n<0 || (unsigned)n>=sizeof(path))continue;
        struct stat st;if(stat(path,&st))continue;
        if(S_ISREG(st.st_mode) && st.st_size>=32*1024*1024) {
            strcpy(tf_file,path);found=1;
        } else if(depth && S_ISDIR(st.st_mode))found=find_large(path,depth-1);
    }
    closedir(dir);return found;
}
static int file_bench(unsigned mode,uint8_t *buf)
{
    static uint32_t gold;static int have_gold;
    const uint32_t bytes=32U*1024U*1024U,chunks[]={32768,131072,262144};
    if(!tf_file[0] && !find_large("/mscblk1p0",2)) {
        IM_LOGI("IO|tf_file|SKIP|no_existing_32MiB_file");return 0;
    }
    for(unsigned c=0;c<3;++c) {
        int fd=open(tf_file,O_RDONLY);if(fd<0)return -1;
        uint32_t hash=2166136261U;uint64_t elapsed=0;int pass=1;
        for(uint32_t off=0;off<bytes;off+=chunks[c]) {
            memset(buf,0xa5,chunks[c]);uint64_t start=sys_time_get_us();
            ssize_t n=read(fd,buf,chunks[c]);elapsed+=sys_time_get_us()-start;
            if(n!=(ssize_t)chunks[c]){pass=0;break;}
            hash=fnv(hash,buf,chunks[c]);
        }
        if(close(fd))pass=0;
        if(have_gold && gold!=hash)pass=0;
        if(!pass)return -1;
        gold=hash;have_gold=1;
        IM_LOGI("IO|tf_file|dma=%u|chunk=%lu|bytes=%lu|us=%llu|fnv=%08lx|PASS",
            mode,(unsigned long)chunks[c],(unsigned long)bytes,
            (unsigned long long)elapsed,(unsigned long)hash);
    }
    return 0;
}

static int tf_bench(uint8_t *buf)
{
    im_msc_card_info_t original,card;im_msc_io_state_t original_io,io;
    im_msc_io_claim_t *claim=NULL;bool changed=false;int pass=0;
    im_msc_device_t *device=im_msc_device_get(1U);
    error_code_t ret=im_msc_card_info_get(device,&original);
    if(ret==IM_ERR_NO_DEVICE){IM_LOGI("IO|tf|SKIP|absent");return 1;}
    if(ret!=IM_OK || original.block_size!=512 || original.block_count<67584U ||
       im_msc_device_io_state_get(1U,&original_io)!=IM_OK) {
        IM_LOGE("IO|tf|FAIL|card_info=%d",(int)ret);return -1;
    }
    IM_LOGI("IO|tf_card|blocks=%llu|cid=%08lx:%08lx:%08lx:%08lx|readonly=%u",
        (unsigned long long)original.block_count,(unsigned long)original.raw_cid[0],
        (unsigned long)original.raw_cid[1],(unsigned long)original.raw_cid[2],
        (unsigned long)original.raw_cid[3],original.read_only);
    const uint32_t chunks[]={4096,32768,131072,262144};
    const uint32_t bytes=32U*1024U*1024U;
    uint32_t gold=0;bool have_gold=false;
    for(unsigned mode=0;mode<3;++mode) {
        unmount_tf();
        ret=im_msc_device_test_reconfigure(1U,IM_MSC_SPEED_SD_HS,50000000U,4,
            (hal_msc_dma_mode_t)mode,&changed);
        if(ret!=IM_OK){IM_LOGE("IO|tf_mode|mode=%u|ret=%d",mode,(int)ret);goto done;}
        if(im_msc_device_io_state_get(1U,&io)!=IM_OK)goto done;
        IM_LOGI("IO|tf_bus|dma=%u|width=%u|speed=%u|hz=%lu|voltage=%u",mode,
            (unsigned)io.bus_width,(unsigned)io.speed_mode,
            (unsigned long)io.actual_frequency_hz,(unsigned)io.signal_voltage);
        if(file_bench(mode,buf)) {IM_LOGE("IO|tf_file|FAIL|dma=%u",mode);goto done;}
        unmount_tf();device=im_msc_device_get(1U);
        ret=im_msc_device_io_claim_acquire(device,&claim);
        if(ret!=IM_OK){IM_LOGE("IO|tf_claim|ret=%d",(int)ret);goto done;}
        if(im_msc_io_claim_card_info_get(claim,&card)!=IM_OK ||
           card.block_count!=original.block_count || card.block_size!=512 ||
           memcmp(card.raw_cid,original.raw_cid,sizeof(card.raw_cid)))goto done;
        for(unsigned c=0;c<4;++c)for(unsigned round=0;round<2;++round) {
            uint32_t hash=2166136261U,chunk=chunks[c];uint64_t elapsed=0,start=sys_time_get_us();
            for(uint32_t off=0;off<bytes;off+=chunk) {
                uint32_t completed=0;memset(buf,0xa5,chunk);
                uint64_t t=sys_time_get_us();
                ret=im_msc_io_claim_read(claim,2048U+off/512U,chunk/512U,buf,&completed);
                elapsed+=sys_time_get_us()-t;
                if(ret!=IM_OK || completed!=chunk/512U) {
                    IM_LOGE("IO|tf_read|mode=%u|off=%lu|ret=%d|blocks=%lu",mode,
                        (unsigned long)off,(int)ret,(unsigned long)completed);goto done;
                }
                hash=fnv(hash,buf,chunk);
            }
            uint64_t wall=sys_time_get_us()-start;
            if(have_gold && hash!=gold){IM_LOGE("IO|tf_hash|FAIL");goto done;}
            gold=hash;have_gold=true;
            IM_LOGI("IO|tf|dma=%u|chunk=%lu|round=%u|bytes=%lu|us=%llu|wall_us=%llu|fnv=%08lx|PASS",mode,
                (unsigned long)chunk,round,(unsigned long)bytes,(unsigned long long)elapsed,
                (unsigned long long)wall,(unsigned long)hash);
        }
        ret=im_msc_io_claim_release(claim);claim=NULL;if(ret!=IM_OK)goto done;
    }
    pass=1;
done:
    if(claim && im_msc_io_claim_release(claim)!=IM_OK)pass=0;
    unmount_tf();
    ret=im_msc_device_test_reconfigure(1U,original_io.speed_mode,original_io.target_frequency_hz,
        original_io.bus_width,HAL_MSC_DMA_PIO_POLL,&changed);
    if(ret!=IM_OK){IM_LOGE("IO|tf_restore|ret=%d",(int)ret);pass=0;}
    IM_LOGI("IO|tf|%s",pass?"PASS":"FAIL");return pass?0:-1;
}

void chat_io_bench(void)
{
    uint8_t *buf=memalign(64,IO_BUFFER),*gold=memalign(64,IO_BUFFER);
    if(!buf || !gold){IM_LOGE("IO|all|FAIL|oom");free(buf);free(gold);return;}
    IM_LOGI("IO|buffer|address=%08lx|bytes=%lu",(unsigned long)(uintptr_t)buf,(unsigned long)IO_BUFFER);
    int n=nand_bench(buf,gold),t=tf_bench(buf);
    free(buf);free(gold);
    IM_LOGI("IO|all|%s|nand=%d|tf=%d",n==0 && t==0?"PASS":"INCOMPLETE",n,t);
}
