#include "llm_tnpu.h"
#include "flat_tnpu_aie.h"
#include "flat_matmul.h"
#include "tnpu_reference/licn_ifull_abi.h"
#include "tnpu_reference/linear_offsets.h"
#include "tnpu_base.h"
#include "im_include_bin.h"
#include "im_log.h"
#include "im_time.h"
#include "im_cache.h"
#include <malloc.h>
#include <stdlib.h>

IM_INCBIN(llm_tnpu_op,CHAT_TNPU_DATA_DIR "/linear.so");
IM_INCBIN(llm_tnpu_param,CHAT_TNPU_DATA_DIR "/uranus_kernel_final.dat");
#define LT_ALIGN __attribute__((aligned(64)))
#define LT_INPUTS 1536U
#ifndef LLM_TNPU_CHUNK
#define LLM_TNPU_CHUNK 512U
#endif
#if LLM_TNPU_CHUNK != 256 && LLM_TNPU_CHUNK != 512
#error Unsupported TNPU channel block
#endif
#define LT_CHUNK LLM_TNPU_CHUNK
#define LT_TOKENS 64U
#define LT_ROWS 32U
typedef struct {
    LicnKparam param LT_ALIGN;
    LicnWorkspace workspace LT_ALIGN;
    LicnTensor tensors[5] LT_ALIGN;
    LicnRoll roll LT_ALIGN;
    uint8_t op_param[0x154] LT_ALIGN;
    int32_t result[16] LT_ALIGN;
    uint16_t input[LT_CHUNK*LT_TOKENS] LT_ALIGN;
    uint8_t output_guard_before[64] LT_ALIGN;
    int32_t output[LT_TOKENS*LT_ROWS*2] LT_ALIGN;
    uint8_t output_guard_after[64] LT_ALIGN;
    uint8_t weights[LT_CHUNK*LT_ROWS*2] LT_ALIGN;
    int32_t bias[LT_ROWS*2*2] LT_ALIGN;
    float decoded[LT_CHUNK] LT_ALIGN;
    float xs[LT_TOKENS],ws[LT_ROWS];
    int32_t sums[LT_ROWS][2];
} LtState;
static LtState *s_lt;
static unsigned s_entry;
static int s_disabled;
#ifdef CHAT_REVIEW_SELFTEST
static uint32_t s_completed_jobs;
#endif
static struct {uint64_t pack_us,input_us,hardware_us,output_us,cache_us;uint32_t matrices,jobs,fallbacks;} s_stats;

static void lt_sync(void *p,size_t bytes)
{
    uint64_t start=sys_time_get_us();
    sys_cache_data_clean_invalidate_by_addr(p,bytes);
    s_stats.cache_us+=sys_time_get_us()-start;
}

void chat_tnpu_profile_reset(void) {memset(&s_stats,0,sizeof(s_stats));}
void chat_tnpu_profile_report(void)
{
    IM_LOGI("PROFILE_TNPU|matrices=%u|jobs=%u|pack_us=%lu|hardware_us=%lu|output_us=%lu|fallbacks=%u|input_us=%lu|cache_us=%lu",
        (unsigned)s_stats.matrices,(unsigned)s_stats.jobs,(unsigned long)s_stats.pack_us,
        (unsigned long)s_stats.hardware_us,(unsigned long)s_stats.output_us,(unsigned)s_stats.fallbacks,
        (unsigned long)s_stats.input_us,(unsigned long)s_stats.cache_us);
}
static void lt_data(LicnTensor *t,void *p,unsigned bytes)
{
    memset(&t->mbo,0,sizeof(t->mbo));t->mbo.vaddr=t->mbo.paddr=(uintptr_t)p;
    t->mbo.align=64;t->mbo.size=bytes;
}
static void lt_disable(void)
{
    tnpu_deinit();free(s_lt);s_lt=NULL;s_entry=0;s_disabled=1;
}
static int lt_init(void)
{
    if(s_lt)return 0;
    if(s_disabled)return -1;
    s_lt=memalign(64,sizeof(*s_lt));
    if(!s_lt)return -1;
    LtState *s=s_lt;memset(s,0,sizeof(*s));
    static const unsigned offsets[]={0xb0,0x130,0x1b0,0x230,0x404};
    if(llm_tnpu_paramSize<0x653) {free(s);s_lt=NULL;return -1;}
    for(unsigned i=0;i<5;++i)memcpy(&s->tensors[i],llm_tnpu_paramData+offsets[i],128);
    memcpy(s->op_param,llm_tnpu_paramData+0x2b0,sizeof(s->op_param));
    memset(s->op_param+0x88,0,24);
    uint32_t one=1;memcpy(s->op_param+0xa0,&one,4);memcpy(s->op_param+0xa4,&one,4);
    s->param.inputs_num=s->param.outputs_num=1;s->param.resources_num=2;
    s->param.outputs[0]=128;s->param.resources[0]=256;s->param.resources[1]=384;
    s->param.cache_tensor=512;s->param.op_param=(uintptr_t)s->op_param;
    s->param.rolling_info=(uintptr_t)&s->roll;s->param.op_type=7;
    s->workspace.static_root_vaddr=s->workspace.static_root_paddr=(uintptr_t)s->tensors;
    s->workspace.oram_root_vaddr=s->workspace.oram_root_paddr=0x15500000;
    lt_data(&s->tensors[0],s->input,sizeof(s->input));
    lt_data(&s->tensors[1],s->output,sizeof(s->output));
    lt_data(&s->tensors[2],s->weights,sizeof(s->weights));
    lt_data(&s->tensors[3],s->bias,sizeof(s->bias));
    memset(&s->tensors[4].mbo,0,sizeof(s->tensors[4].mbo));
    for(unsigned g=0;g<8;++g)for(unsigned c=0;c<8;++c)s->bias[g*16+8+c]=64;
    if(tnpu_init()) {lt_disable();return -1;}
    unsigned base=tnpu_load("llm_matmul.so",llm_tnpu_opData);
    if(!base) {lt_disable();return -1;}
    s_entry=base+LLM_TNPU_CONV4_OFFSET;
    /* The loader leaves host cache policy to its caller. Publish the exact
     * PT_LOAD span and our state, including immutable bias, without touching
     * unrelated model/UI/stack cache lines even on a cold worker-side start. */
    lt_sync((void *)(uintptr_t)base,LLM_TNPU_LOAD_BYTES);
    lt_sync(s,sizeof(*s));
    IM_LOGI("TNPU|backend|ready|staging_bytes=%u|weights=Q16_two_digits|activation=bounded_UINT16|accumulator=INT32",(unsigned)sizeof(*s));
    return 0;
}
static void lt_shape(LtState *s,unsigned in,unsigned rows,unsigned tokens)
{
    unsigned physical=(tokens+1)&~1U,out=rows*2;
    for(unsigned i=0;i<2;++i) {
        unsigned ch=i?out:in;
        s->tensors[i].dims[1]=ch/8;s->tensors[i].dims[2]=1;s->tensors[i].dims[3]=tokens;
        s->tensors[i].real_dims[1]=1;s->tensors[i].real_dims[2]=tokens;s->tensors[i].real_dims[3]=ch;
        s->tensors[i].data_type=i?2:5;
        s->tensors[i].mbo.size=physical*ch*(i?4:2);
    }
    s->tensors[2].dims[0]=out/8;s->tensors[2].dims[1]=in/8;
    s->tensors[2].dims[2]=s->tensors[2].dims[3]=1;
    s->tensors[2].real_dims[0]=out;s->tensors[2].real_dims[1]=in;
    s->tensors[2].real_dims[2]=s->tensors[2].real_dims[3]=1;
    s->tensors[2].mbo.size=in*out;
    s->tensors[3].dims[0]=s->tensors[3].real_dims[0]=out/8;s->tensors[3].mbo.size=out*8;
}
static int lt_matmul(uint32_t type,const uint8_t *w,const float *x,float *y,
                     uint32_t in,uint32_t out,uint32_t tokens,int (*cancel)(void))
{
    unsigned block=fq_block(type),bs=fq_size(type);
    if(!type || !block || !w || !x || !y || !in || in>LT_INPUTS || in%32 || in%block ||
       !out || tokens<8 || tokens>LT_TOKENS || s_disabled)return 1;
    if(cancel && cancel())return -1;
    if(lt_init()) {++s_stats.fallbacks;return 1;}
    LtState *s=s_lt;
    unsigned zero,physical=LT_TOKENS;
    size_t row_bytes=(size_t)fq_bytes(type,in);
    for(unsigned col=0;col<in;col+=LT_CHUNK) {
    unsigned span=in-col<LT_CHUNK?in-col:LT_CHUNK;
    uint64_t start=sys_time_get_us();
    if(ftpa_inputs_shape(s->input,x+col,span,in,tokens,LT_CHUNK,physical,s->xs,&zero))return 1;
    uint64_t input_us=sys_time_get_us()-start;
    s_stats.pack_us+=input_us;s_stats.input_us+=input_us;
    lt_sync(s->input,sizeof(s->input));
    for(unsigned row=0;row<out;row+=LT_ROWS) {
        if(cancel && cancel())return -1;
        unsigned count=out-row<LT_ROWS?out-row:LT_ROWS,padded=(count+3)&~3U;
        lt_shape(s,LT_CHUNK,padded,LT_TOKENS);
        start=sys_time_get_us();
        ftp_weight_zero(s->weights,LT_CHUNK*padded*2);
        memset(s->decoded+span,0,(LT_CHUNK-span)*sizeof(float));
        for(unsigned o=0;o<count;++o) {
            const uint8_t *p=w+(size_t)(row+o)*row_bytes;
            for(unsigned j=0;j<span;j+=block)
                fq_decode_block_fast(type,p+((col+j)/block)*bs,s->decoded+j);
            if(ftpa_weight_row(s->weights,LT_CHUNK,o,s->decoded,&s->ws[o],s->sums[o]))return 1;
        }
        s_stats.pack_us+=sys_time_get_us()-start;
        memset(s->output_guard_before,0xa5,64);memset(s->output_guard_after,0xa5,64);
        s->result[0]=-1;unsigned job=0;
        /* No UI or other task owns these cache lines. Do not flush the entire
         * model/UI/stack cache in the service's interrupt-disabled section. */
        lt_sync(s,offsetof(LtState,input));
        lt_sync(s->weights,LT_CHUNK*padded*2);
        lt_sync(s->output_guard_before,sizeof(s->output)+128);
        start=sys_time_get_us();
        int failed=tnpu_submit(TNPU_JOB_BACKGROUND|TNPU_JOB_KEEP_CACHE,s_entry,(uintptr_t)&s->param,
            (uintptr_t)&s->workspace,0,(uintptr_t)s->result,&job) ||
            tnpu_wait(job,2000);
        if(failed) {
            IM_LOGE("TNPU|backend submit/wait failed");
            lt_disable();++s_stats.fallbacks;return 1;
        }
        s_stats.hardware_us+=sys_time_get_us()-start;++s_stats.jobs;
#ifdef CHAT_REVIEW_SELFTEST
        __atomic_fetch_add(&s_completed_jobs,1,__ATOMIC_RELAXED);
#endif
        lt_sync(s->result,sizeof(s->result));
        lt_sync(s->output_guard_before,sizeof(s->output)+128);
        if(s->result[0]!=1) {
            IM_LOGE("TNPU|backend execution failed|result=%ld",(long)s->result[0]);
            lt_disable();++s_stats.fallbacks;return 1;
        }
        for(unsigned i=0;i<64;++i)
            if(s->output_guard_before[i]!=0xa5 || s->output_guard_after[i]!=0xa5) {
                IM_LOGE("TNPU|output guard changed");lt_disable();return 1;
            }
        if(cancel && cancel())return -1;
        start=sys_time_get_us();
        for(unsigned t=0;t<tokens;++t)for(unsigned o=0;o<count;++o) {
            unsigned ch=o*2,index=(ch/8)*physical*8+t*8+ch%8;
            int32_t lo=s->output[index]-(int32_t)zero*s->sums[o][0];
            int32_t hi=s->output[index+1]-(int32_t)zero*s->sums[o][1];
            float value=((float)lo+256.f*(float)hi)*s->xs[t]*s->ws[o];
            if(col)y[(size_t)t*out+row+o]+=value;
            else y[(size_t)t*out+row+o]=value;
        }
        s_stats.output_us+=sys_time_get_us()-start;
    }
    }
    ++s_stats.matrices;return 0;
}

#ifdef CHAT_REVIEW_SELFTEST
static int s_review_cpu;
void chat_tnpu_review_cpu(int cpu_only) {s_review_cpu=cpu_only;}
uint32_t chat_tnpu_review_jobs(void) {return __atomic_load_n(&s_completed_jobs,__ATOMIC_RELAXED);}
void chat_tnpu_review_release(void) {if(s_lt)lt_disable();s_disabled=0;}
#endif
int chat_tnpu_matmul(uint32_t type,const uint8_t *w,const float *x,float *y,
                     uint32_t in,uint32_t out,uint32_t tokens,int (*cancel)(void))
{
#ifdef CHAT_REVIEW_SELFTEST
    if(s_review_cpu)return 1;
#endif
    /* Fixed TNPU blocks have setup/padding costs. Measured short prompts and
     * narrow matrices are faster on AIE. Keep TNPU for wide, long prefill. */
    if(!w || !x || !y || in<1024 || in>LT_INPUTS || tokens<48 || tokens>128 || out<32)return 1;
    for(uint32_t at=0;at<tokens;at+=LT_TOKENS) {
        uint32_t n=tokens-at;if(n>LT_TOKENS)n=LT_TOKENS;
        const float *tile_x=x+(size_t)at*in;float *tile_y=y+(size_t)at*out;
        int ret=n<48?fq_matmul(type,w,tile_x,tile_y,in,out,n,cancel):
            lt_matmul(type,w,tile_x,tile_y,in,out,n,cancel);
        /* On hardware fallback the caller overwrites the entire matrix. */
        if(ret)return ret;
    }
    return 0;
}

static int lt_pack_check(void)
{
    enum {IN=1536,TOKENS=9,PHYSICAL=10,ROWS=8};
    float *x=malloc(IN*TOKENS*sizeof(float));
    uint8_t *a=malloc(IN*PHYSICAL*2),*b=malloc(IN*PHYSICAL*2);
    int pass=0;
    if(!x || !a || !b)goto done;
#if defined(__riscv_xingenicaie) && !defined(LLM_DISABLE_AIE)
    static const float ties[]={-3.5f,-2.5f,-1.5f,-0.5f,-0.f,0.f,0.5f,1.5f,
        2.5f,3.5f,127.5f,-128.5f,32639.f,-32639.f,0.49999f,-0.49999f};
    aie_vfloat32_t one={1,1,1,1};
    aie_vint32_t low={-32639,-32639,-32639,-32639},high={32639,32639,32639,32639};
    for(unsigned i=0;i<sizeof(ties)/sizeof(ties[0]);i+=4) {
        aie_vint32_t q=ftpa_quant4(ties+i,one,low,high);int32_t lanes[4];
        __builtin_memcpy(lanes,&q,16);
        for(unsigned j=0;j<4;++j)if(lanes[j]!=ftp_round(ties[i+j]))goto done;
    }
#endif
    for(unsigned i=0;i<IN*TOKENS;++i)x[i]=((int)(i*73%65521)-32760)/173.f;
    static const unsigned sizes[]={64,512,576,1536};
    for(unsigned k=0;k<4;++k) {
        unsigned n=sizes[k],za,zb;float sa[TOKENS],sb[TOKENS];
        if(ftp_inputs_strided((uint16_t *)a,x,n,IN,TOKENS,sa,&za) ||
           ftpa_inputs_strided((uint16_t *)b,x,n,IN,TOKENS,sb,&zb) || za!=zb ||
           memcmp(a,b,n*PHYSICAL*2) || memcmp(sa,sb,sizeof(sa)))goto done;
        ftp_weight_zero(a,n*ROWS*2);ftp_weight_zero(b,n*ROWS*2);
        for(unsigned o=0;o<ROWS;++o) {
            int32_t suma[2],sumb[2];float wa,wb;
            if(ftp_weight_row(a,n,o,x+o*IN,&wa,suma) ||
               ftpa_weight_row(b,n,o,x+o*IN,&wb,sumb) || wa!=wb ||
               memcmp(suma,sumb,sizeof(suma)))goto done;
        }
        if(memcmp(a,b,n*ROWS*2))goto done;
    }
    {unsigned z;float scales[TOKENS];int32_t sums[2];
    if(ftp_inputs_shape((uint16_t *)a,x,64,IN,TOKENS,512,16,scales,&z) ||
       ftpa_inputs_shape((uint16_t *)b,x,64,IN,TOKENS,512,16,scales,&z) ||
       memcmp(a,b,512*16*2))goto done;
    x[7]=NAN;if(!ftpa_weight_row(b,512,0,x,scales,sums))goto done;
    x[7]=INFINITY;if(!ftpa_inputs_strided((uint16_t *)b,x,512,IN,TOKENS,scales,&z))goto done;
    memset(x,0,IN*TOKENS*sizeof(float));
    if(ftp_inputs_strided((uint16_t *)a,x,512,IN,TOKENS,scales,&z) ||
       ftpa_inputs_strided((uint16_t *)b,x,512,IN,TOKENS,scales,&z) ||
       memcmp(a,b,512*PHYSICAL*2))goto done;
    }
    pass=1;
done:
    free(b);free(a);free(x);
    IM_LOGI("REVIEW|tnpu_aie_pack|%s|scalar_bytes=exact|shapes=4|ties=16|odd_tokens=9",pass?"PASS":"FAIL");
    return pass?0:-1;
}

int chat_tnpu_kernel_check(void)
{
    if(lt_pack_check())return -1;
    enum {IN=1536,OUT=128,TOKENS=128};
    uint8_t *raw=malloc(OUT*48*34);
    float *x=malloc(TOKENS*IN*sizeof(float)),*y=malloc(TOKENS*OUT*sizeof(float));
    float *gold=malloc(TOKENS*OUT*sizeof(float));int pass=0;
    if(!raw || !x || !y || !gold)goto done;
    for(unsigned i=0;i<TOKENS*IN;++i)x[i]=((int)(i*37%251)-125)/37.f;
    static const unsigned cases[][4]={{2,1536,32,64},{6,1536,32,64},
        {8,1536,32,64},{12,1536,32,64},{14,1536,32,64},
        {2,512,32,26},{2,512,128,26},{8,576,32,31},{2,1408,32,26},
        {2,512,32,8},{2,512,32,16},{2,512,128,64},
        {12,1536,32,65},{12,1536,32,76},{12,1536,32,128}};
    for(unsigned tt=0;tt<sizeof(cases)/sizeof(cases[0]);++tt) {
        unsigned type=cases[tt][0],in=cases[tt][1],out=cases[tt][2],nt=cases[tt][3];
        unsigned bs=fq_size(type),row=(unsigned)fq_bytes(type,in);
        IM_LOGI("RESEARCH|tnpu_float|start|type=%u|in=%u|out=%u|tokens=%u",type,in,out,nt);
        for(unsigned i=0;i<out*row;++i)raw[i]=(uint8_t)(i*73+tt*19);
        for(unsigned i=0;i<out*row;i+=bs) {
            unsigned h=type==14?208:0;raw[i+h]=37;raw[i+h+1]=0x28;
            if(type==12){raw[i+2]=31;raw[i+3]=0x24;}
        }
        uint64_t start=sys_time_get_us();
        if(fq_matmul(type,raw,x,gold,in,out,nt,NULL))goto done;
        uint32_t cpu=(uint32_t)(sys_time_get_us()-start);
        start=sys_time_get_us();
        if((nt>64?chat_tnpu_matmul(type,raw,x,y,in,out,nt,NULL):
            lt_matmul(type,raw,x,y,in,out,nt,NULL)))goto done;
        uint32_t npu=(uint32_t)(sys_time_get_us()-start);
        double errors=0,energy=0;float max_error=0,peak=0;
        for(unsigned i=0;i<nt*out;++i) {
            if(!isfinite(y[i]))goto done;
            float err=fabsf(y[i]-gold[i]);if(err>max_error)max_error=err;
            if(fabsf(gold[i])>peak)peak=fabsf(gold[i]);
            errors+=(double)err*err;energy+=(double)gold[i]*gold[i];
        }
        double relative=sqrt(errors/(energy+1e-30));
        IM_LOGI("PERF|tnpu_float|type=%u|in=%u|out=%u|tokens=%u|cpu_us=%u|tnpu_us=%u|nrmse=%f|max_abs=%f",type,in,out,nt,(unsigned)cpu,(unsigned)npu,relative,(double)max_error);
        chat_tnpu_profile_report();
        if(relative>0.001 || max_error>0.001f*(1+peak))goto done;
    }
    pass=1;
done:
    if(!pass && s_lt)lt_disable();
    free(gold);free(y);free(x);free(raw);
    IM_LOGI("REVIEW|tnpu_float|%s|native_types=5|cases=15|rounding=Q16_weights_bounded_UINT16_inputs",pass?"PASS":"FAIL");
    return pass?0:-1;
}
