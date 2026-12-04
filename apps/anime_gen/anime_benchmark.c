#include "anime_board.h"
#include "anime_ops.h"
#include "tnpu_base.h"
#include "licn_ifull_abi.h"
#include "im_include_bin.h"
#include "im_log.h"
#include <fcntl.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

IM_INCBIN(bench_native,ANIME_TNPU_DATA_DIR "/libtnpu_ops.so");
IM_INCBIN(bench_native_params,ANIME_TNPU_DATA_DIR "/uranus_kernel_final.dat");
unsigned anime_tnpu_jobs(void);
void anime_tnpu_stop_failed(void);

static int measure_layer(const char *component,const char *name,unsigned c,unsigned w,unsigned h,int disk)
{
    unsigned count=w*h*c;
    uint16_t *expected=malloc(count*2),*output=malloc(count*2);
    int rc=-1;
    if(!expected || !output)goto done;
    for(unsigned mode=0;mode<3;mode++){
        char path[128];
        snprintf(path,sizeof(path),ANIME_DIR "/%s.%s",component,mode==2?"tnq":"anq");
        AnimeModel model={.fd=-1};
        AnRun run;
        if(anime_model_open(&model,path))goto done;
        if(an_begin(&run,&model,ANIME_DIR "/bench.tmp",disk?0:4*1024*1024)){anime_model_close(&model);goto done;}
        run.scratch_capacity=count*4+2048;
        AnImage *x=an_new(&run,h,w,c);
        uint32_t state=1701;
        for(unsigned i=0;i<count;i++){
            state=1664525U*state+1013904223U;
            output[i]=anime_half(((int)(state>>16)-32768)/8192.f);
        }
        AnConvTime timing={0};
        if(x && !an_write(&run,x,0,count,output)){
            run.legacy_conv=mode==0;run.timing=&timing;
            unsigned jobs=anime_tnpu_jobs();
            if(!mode)an_legacy_profile(&timing);
            uint64_t start=an_conv_clock();
            AnImage *y=an_conv(&run,name,x,1,1,0);
            uint64_t elapsed=an_conv_clock()-start;
            an_legacy_profile(NULL);
            unsigned bad=0;
            if(!y || run.error || an_read(&run,y,0,count,output))bad=count;
            else if(!mode)memcpy(expected,output,count*2);
            else for(unsigned i=0;i<count;i++)bad+=expected[i]!=output[i];
            IM_LOGI("ANIME bench %s mode=%u values=%u diff=%u jobs=%u us=%lu model_read=%lu patches=%lu pack=%lu submit_wait=%lu accum=%lu write=%lu",
                    component,mode,count,bad,anime_tnpu_jobs()-jobs,(unsigned long)elapsed,(unsigned long)timing.read,
                    (unsigned long)timing.prepare,(unsigned long)timing.pack,(unsigned long)timing.device,
                    (unsigned long)timing.accumulate,(unsigned long)timing.write);
            rc=bad || !timing.jobs?-1:0;
        }else rc=-1;
        an_end(&run);anime_model_close(&model);
        if(rc)goto done;
    }
done:
    free(output);free(expected);return rc;
}

#define ALIGNED __attribute__((aligned(64)))
typedef struct {
    LicnKparam param ALIGNED;
    LicnWorkspace workspace ALIGNED;
    LicnTensor tensors[5] ALIGNED;
    LicnRoll roll ALIGNED;
    uint8_t settings[0x154] ALIGNED,serial[0x138] ALIGNED;
    int32_t done[16] ALIGNED;
    uint8_t input[65536] ALIGNED,output[65536+128] ALIGNED;
    uint8_t weights[36864] ALIGNED,bias[512] ALIGNED,gold[65536] ALIGNED;
} Native;

static int get(int fd,void *data,unsigned bytes)
{
    uint8_t *p=data;
    while(bytes){ssize_t n=read(fd,p,bytes);if(n<=0)return -1;bytes-=(unsigned)n;p+=n;}
    return 0;
}

static int native_bench(void)
{
    static const unsigned offsets[]={0xb0,0x130,0x1b0,0x230,0x404};
    int fd=open(ANIME_DIR "/native.apb",O_RDONLY),rc=-1;
    Native *s=memalign(64,sizeof(*s));
    unsigned base=0,good=0,wrong=0;
    uint64_t total=0;
    if(fd<0 || !s || bench_native_paramsSize<0x653)goto done;
    memset(s,0,sizeof(*s));
    if(get(fd,s->input,sizeof(s->input)) || get(fd,s->weights,sizeof(s->weights)) ||
       get(fd,s->bias,sizeof(s->bias)) || get(fd,s->gold,sizeof(s->gold)))goto done;
    const uint8_t *config=bench_native_paramsData;
    memcpy(s->settings,config+0x2b0,sizeof(s->settings));memcpy(s->serial,config+0x504,sizeof(s->serial));
    memcpy(&s->roll,config+0x484,sizeof(s->roll));
    void *buffers[]={s->input,s->output+64,s->weights,s->bias};
    unsigned sizes[]={65536,65536,36864,512};
    for(unsigned j=0;j<5;j++){
        LicnTensor *t=s->tensors+j;
        memcpy(t,config+offsets[j],sizeof(*t));memset(&t->mbo,0,sizeof(t->mbo));
        if(j<4){t->mbo.vaddr=t->mbo.paddr=(uintptr_t)buffers[j];t->mbo.align=64;t->mbo.size=sizes[j];}
    }
    s->param.inputs_num=s->param.outputs_num=1;s->param.resources_num=2;
    s->param.outputs[0]=128;s->param.resources[0]=256;s->param.resources[1]=384;s->param.cache_tensor=512;
    s->param.op_type=7;s->param.op_param=(uintptr_t)s->settings;s->param.rolling_info=(uintptr_t)&s->roll;
    s->workspace.static_root_vaddr=s->workspace.static_root_paddr=(uintptr_t)s->tensors;
    s->workspace.oram_root_vaddr=s->workspace.oram_root_paddr=0x15500000;
    if(tnpu_init() || !(base=tnpu_load("sote_native_fixture.so",bench_nativeData)))goto done;
    for(unsigned i=0;i<8;i++){
        unsigned id=0;
        memset(s->output,i+7,sizeof(s->output));s->done[0]=-1;
        uint64_t start=an_conv_clock();
        if(tnpu_submit(TNPU_JOB_BACKGROUND,base,(uintptr_t)&s->param,(uintptr_t)&s->workspace,
                       (uintptr_t)s->serial,(uintptr_t)s->done,&id))goto done;
        if(tnpu_wait(id,3500)){anime_tnpu_stop_failed();base=0;goto done;}
        total+=an_conv_clock()-start;
        if(s->done[0]!=1)goto done;
        for(unsigned j=0;j<65536;j++)wrong+=s->output[64+j]!=s->gold[j];
        for(unsigned j=0;j<64;j++)wrong+=s->output[j]!=i+7 || s->output[65600+j]!=i+7;
        if(wrong)goto done;
        good++;
    }
    rc=0;
done:
    IM_LOGI("ANIME bench native3x3 groups=%u values_per_group=65536 diff=%u total_us=%lu rc=%d",good,wrong,(unsigned long)total,rc);
    if(base)tnpu_unload(base);
    if(fd>=0)close(fd);
    free(s);return rc;
}

static int fused_layer(void)
{
    enum { W=128,H=129,C=128,N=W*H*C };
    uint16_t *gold=malloc((size_t)N*2),*chunk=malloc(4096*2);
    int rc=-1;
    if(!gold || !chunk)goto done;
    for(unsigned mode=0;mode<2;mode++){
        AnimeModel model;
        if(anime_model_open(&model,ANIME_DIR "/vae.tnq"))goto done;
        AnRun r;an_begin(&r,&model,ANIME_DIR "/bench.tmp",0);
        r.sote=mode;r.scratch_capacity=N*8+4096;
        AnImage *input=an_new(&r,H,W,C);
        uint32_t state=8821;
        for(unsigned at=0;input && !r.error && at<N;at+=4096){
            unsigned n=N-at<4096?N-at:4096;
            for(unsigned j=0;j<n;j++){
                state=1664525U*state+1013904223U;
                chunk[j]=an_half(((int)(state>>16)-32768)/9011.f);
            }
            an_write(&r,input,at,n,chunk);
        }
        uint64_t start=an_conv_clock();
        AnImage *y=an_norm_conv_take(&r,"decoder.up_blocks.3.resnets.2.norm2",
                    "decoder.up_blocks.3.resnets.2.conv2",an_keep(input),input,1.e-6f);
        uint64_t elapsed=an_conv_clock()-start;
        unsigned diff=0;
        for(unsigned at=0;y && !r.error && at<N;at+=4096){
            unsigned n=N-at<4096?N-at:4096;
            if(an_read(&r,y,at,n,chunk))break;
            if(!mode)memcpy(gold+at,chunk,n*2);
            else for(unsigned j=0;j<n;j++)diff+=gold[at+j]!=chunk[j];
        }
        rc=!y || r.error || diff?-1:0;
        IM_LOGI("ANIME bench fusion mode=%u values=%u diff=%u us=%lu read=%lu write=%lu rc=%d",
                mode,N,diff,(unsigned long)elapsed,(unsigned long)r.spill_reads,(unsigned long)r.spill_writes,rc);
        an_end(&r);anime_model_close(&model);if(rc)goto done;
    }
done:
    free(gold);free(chunk);return rc;
}

int anime_benchmark(void)
{
    if(measure_layer("unet","up_blocks.3.resnets.2.conv2",320,65,8,0))return -1;
    if(measure_layer("vae","decoder.up_blocks.3.resnets.2.conv2",128,257,2,1))return -1;
    if(native_bench())return -1;
    return fused_layer();
}
