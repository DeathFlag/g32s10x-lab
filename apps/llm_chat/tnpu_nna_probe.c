/* Bounded real INT8 convolution test from the newer SDK's eval_stress case.
 * Uses its unmodified operator, packed parameters and golden output. This is
 * a hardware acceptance test; it does not change the LLM's quantization. */
#include "tnpu_base.h"
#include "im_include_bin.h"
#include "im_log.h"
#include "im_time.h"
#include "tnpu_reference/licn_ifull_abi.h"
#include <malloc.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

IM_INCBIN(nna_input, CHAT_TNPU_DATA_DIR "/if0.dat");
IM_INCBIN(nna_output, CHAT_TNPU_DATA_DIR "/of0.dat");
IM_INCBIN(nna_weight, CHAT_TNPU_DATA_DIR "/pack_res0.dat");
IM_INCBIN(nna_bias, CHAT_TNPU_DATA_DIR "/pack_res1.dat");
IM_INCBIN(nna_param, CHAT_TNPU_DATA_DIR "/uranus_kernel_final.dat");
IM_INCBIN(nna_op, CHAT_TNPU_DATA_DIR "/libtnpu_ops.so");
#ifdef LLM_TNPU_GENERIC_PROBE
#include "tnpu_reference/linear_offsets.h"
IM_INCBIN(nna_generic, CHAT_TNPU_DATA_DIR "/linear.so");
#endif

#define NNA_ALIGN __attribute__((aligned(64)))
#define NNA_BYTES 65536U
#define NNA_JOBS 1000U
#define NNA_CODE_BYTES 0x8f8U
typedef struct {
    LicnKparam param NNA_ALIGN;
    LicnWorkspace workspace NNA_ALIGN;
    LicnTensor tensors[5] NNA_ALIGN;
    LicnRoll rolling NNA_ALIGN;
    uint8_t op_param[0x154] NNA_ALIGN;
    uint8_t serial[0x138] NNA_ALIGN;
    int32_t result[16] NNA_ALIGN;
    uint8_t input[64*1536] NNA_ALIGN;
    uint8_t output[NNA_BYTES+128] NNA_ALIGN;
    uint8_t weights[1536*128] NNA_ALIGN;
    uint8_t bias[1024] NNA_ALIGN;
} NnaProbe;

static void nna_set_data(LicnTensor *t,void *p,uint32_t bytes)
{
    memset(&t->mbo,0,sizeof(t->mbo));
    t->mbo.vaddr=t->mbo.paddr=(uintptr_t)p;
    t->mbo.size=bytes;t->mbo.align=64;
}

#if defined(LLM_TNPU_LINEAR_PROBE) || defined(LLM_TNPU_GENERIC_PROBE)
static uint32_t nna_random(uint32_t *state)
{
    uint32_t x=*state;x^=x<<13;x^=x>>17;x^=x<<5;return *state=x;
}

/* Independently check custom 1024x64 by 64x64 linear products against scalar
 * integer C. T=64 establishes one accumulator unit per output code, zero 128. */
static int nna_linear_check(NnaProbe *s,unsigned int base,unsigned pixels,unsigned kernel,
                            unsigned inputs,unsigned outputs,int output32)
{
    int8_t *weights=malloc(inputs*outputs);
    if(!weights)return -1;
    int pass=0;
    unsigned physical_pixels=(pixels+1)&~1U;
    unsigned output_bytes=physical_pixels*outputs*(output32?4:1);
    uint32_t random=0x9125abcdU;
    uint64_t total=0;
    unsigned int job;
    int32_t *bt=(int32_t *)(void *)s->bias;
    for(unsigned g=0;g<outputs/8;++g)for(unsigned c=0;c<8;++c) {
        bt[g*16+c]=0;bt[g*16+8+c]=64;
    }
    for(unsigned test=0;test<8;++test) {
        for(unsigned i=0;i<sizeof(s->weights);++i)s->weights[i]=(i/32)&1?0x88:0;
        for(unsigned o=0;o<outputs;++o)for(unsigned i=0;i<inputs;++i) {
            int value=test==0?1:test==1?-1:test==2?0:
                test==7?(int)(nna_random(&random)%16)-8:(int)(nna_random(&random)%3)-1;
            weights[o*inputs+i]=(int8_t)value;
            unsigned q=(unsigned)(value+128),lane=(o%8)*8+i%8;
            unsigned offset=(((o/8)*(inputs/8)+i/8)*kernel+kernel/2)*64+lane/2,shift=(lane&1)*4;
            s->weights[offset]=(uint8_t)((s->weights[offset]&~(15U<<shift))|((q&15U)<<shift));
            s->weights[offset+32]=(uint8_t)((s->weights[offset+32]&~(15U<<shift))|((q>>4)<<shift));
        }
        for(unsigned i=0;i<sizeof(s->input);++i)
            s->input[i]=test<3?1:(uint8_t)(nna_random(&random)>>(test==7?30:31));
        memset(s->output,0xa5,sizeof(s->output));s->result[0]=-1;
        uint64_t start=sys_time_get_us();
        if(tnpu_submit(TNPU_JOB_BACKGROUND,base,(uintptr_t)&s->param,
            (uintptr_t)&s->workspace,(uintptr_t)s->serial,(uintptr_t)s->result,&job) ||
            tnpu_wait(job,2000) || s->result[0]!=1)goto done;
        total+=sys_time_get_us()-start;
        for(unsigned pixel=0;pixel<pixels;++pixel)for(unsigned o=0;o<outputs;++o) {
            int expected=output32?0:128;
            for(unsigned i=0;i<inputs;++i)
                expected+=(int)weights[o*inputs+i]*s->input[(i/8)*physical_pixels*8+pixel*8+i%8];
            if(!output32) {
                if(expected<0)expected=0;
                if(expected>255)expected=255;
            }
            unsigned index=(o/8)*physical_pixels*8+pixel*8+o%8;
            int got;
            if(output32)memcpy(&got,s->output+64+index*4,4);
            else got=s->output[64+index];
            if(got!=expected) {
                IM_LOGI("REVIEW|tnpu_linear|FAIL|case=%u|pixel=%u|out=%u|got=%d|expected=%d|output32=%d",test,pixel,o,got,expected,output32);
                goto done;
            }
        }
        for(unsigned i=0;i<64;++i)if(s->output[i]!=0xa5)goto done;
        for(unsigned i=64+output_bytes;i<sizeof(s->output);++i)if(s->output[i]!=0xa5)goto done;
    }
    IM_LOGI("REVIEW|tnpu_linear|PASS|cases=8|values=%u|reference=scalar_integer|llm_backend=not_connected",pixels*outputs*8);
    IM_LOGI("PERF|tnpu_linear|tokens=%u|in=%u|out=%u|kernel=%u|output32=%d|jobs=8|us=%lu|useful_mac_per_job=%u",pixels,inputs,outputs,kernel,output32,(unsigned long)total,pixels*inputs*outputs);
    pass=1;
done:
    free(weights);return pass?0:-1;
}
#endif

#ifdef LLM_TNPU_LINEAR_PROBE
/* Controlled basis experiments: keep every descriptor/address/shape fixed;
 * vary only bounded data arrays. Numeric interpretation is reported for host
 * analysis and is not treated as a validated LLM kernel. */
static int nna_linear_experiment(NnaProbe *s,unsigned int base)
{
    static const uint32_t scales[]={1,64,256,4096,16384,65536};
    static const uint8_t values[]={0,1,2,16,64,127,128,255};
    unsigned int job;
    for(unsigned i=0;i<sizeof(s->weights);++i)s->weights[i]=(i/32)&1?0x88:0;
    /* N/M/H/W/S/O/I nibble packing: center kernel, output 0, input 0. */
    s->weights[4*64]=1;
    for(unsigned k=0;k<sizeof(scales)/sizeof(scales[0]);++k) {
        int32_t *bt=(int32_t *)(void *)s->bias;
        for(unsigned group=0;group<8;++group)for(unsigned c=0;c<8;++c) {
            bt[group*16+c]=0;bt[group*16+8+c]=(int32_t)scales[k];
        }
        unsigned observed[8];
        for(unsigned v=0;v<8;++v) {
            memset(s->input,values[v],sizeof(s->input));
            memset(s->output,0xa5,sizeof(s->output));
            memset(s->result,0,sizeof(s->result));s->result[0]=-1;
            if(tnpu_submit(TNPU_JOB_BACKGROUND,base,(uintptr_t)&s->param,
                (uintptr_t)&s->workspace,(uintptr_t)s->serial,(uintptr_t)s->result,&job) ||
                tnpu_wait(job,2000) || s->result[0]!=1)return -1;
            for(unsigned i=0;i<64;++i)
                if(s->output[i]!=0xa5 || s->output[64+NNA_BYTES+i]!=0xa5)return -1;
            observed[v]=s->output[64+(16*32+16)*8];
        }
        IM_LOGI("RESEARCH|tnpu_basis|T=%lu|x=0,1,2,16,64,127,128,255|y=%u,%u,%u,%u,%u,%u,%u,%u|other=%u",
            (unsigned long)scales[k],observed[0],observed[1],observed[2],observed[3],
            observed[4],observed[5],observed[6],observed[7],s->output[64+(16*32+16)*8+1]);
    }
    /* Identify the exact lane permutation by driving each input channel with
     * its channel index + 1. A single +1 weight identifies both endpoints. */
    for(unsigned ic=0;ic<64;++ic)for(unsigned pixel=0;pixel<1024;++pixel)
        s->input[(ic/8)*8192+pixel*8+ic%8]=(uint8_t)(ic+1);
    int32_t *bt=(int32_t *)(void *)s->bias;
    for(unsigned group=0;group<8;++group)for(unsigned c=0;c<8;++c) {
        bt[group*16+c]=0;bt[group*16+8+c]=64;
    }
    unsigned mapping[64];
    for(unsigned n=0;n<64;++n) {
        for(unsigned i=0;i<sizeof(s->weights);++i)s->weights[i]=(i/32)&1?0x88:0;
        s->weights[4*64+n/2]=(uint8_t)(1U<<((n&1)*4));
        memset(s->output,0xa5,sizeof(s->output));s->result[0]=-1;
        if(tnpu_submit(TNPU_JOB_BACKGROUND,base,(uintptr_t)&s->param,
            (uintptr_t)&s->workspace,(uintptr_t)s->serial,(uintptr_t)s->result,&job) ||
            tnpu_wait(job,2000) || s->result[0]!=1)return -1;
        mapping[n]=0xffffffffU;
        for(unsigned oc=0;oc<64;++oc) {
            unsigned y=s->output[64+(oc/8)*8192+(16*32+16)*8+oc%8];
            if(y!=128) {
                if(mapping[n]!=0xffffffffU || y<129 || y>192)return -1;
                mapping[n]=oc*64+y-129;
            }
        }
    }
    for(unsigned n=0;n<64;n+=8)
        IM_LOGI("RESEARCH|tnpu_lane|n=%u|oc64_ic=%u,%u,%u,%u,%u,%u,%u,%u",n,
            mapping[n],mapping[n+1],mapping[n+2],mapping[n+3],mapping[n+4],mapping[n+5],mapping[n+6],mapping[n+7]);
    static const unsigned packets[]={0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,63,64,71,72,73,80,143,144,575};
    for(unsigned p=0;p<sizeof(packets)/sizeof(packets[0]);++p) {
        unsigned found=64,observed[3]={0};
        for(unsigned i=0;i<sizeof(s->weights);++i)s->weights[i]=(i/32)&1?0x88:0;
        s->weights[packets[p]*64]=1;
        for(unsigned mode=0;mode<3;++mode) {
            for(unsigned ic=0;ic<64;++ic)for(unsigned pixel=0;pixel<1024;++pixel)
                s->input[(ic/8)*8192+pixel*8+ic%8]=(uint8_t)(mode==0?ic+1:mode==1?pixel%32:pixel/32);
            memset(s->output,0xa5,sizeof(s->output));s->result[0]=-1;
            if(tnpu_submit(TNPU_JOB_BACKGROUND,base,(uintptr_t)&s->param,
                (uintptr_t)&s->workspace,(uintptr_t)s->serial,(uintptr_t)s->result,&job) ||
                tnpu_wait(job,2000) || s->result[0]!=1)return -1;
            for(unsigned oc=0;oc<64;++oc) {
                unsigned y=s->output[64+(oc/8)*8192+(16*32+16)*8+oc%8];
                if(y!=128) {
                    if((mode && found!=oc) || (!mode && found!=64))return -1;
                    found=oc;observed[mode]=y;
                }
            }
        }
        IM_LOGI("RESEARCH|tnpu_packet|p=%u|oc=%u|ic=%d|dx=%d|dy=%d",packets[p],found,
            (int)observed[0]-129,(int)observed[1]-144,(int)observed[2]-144);
    }
    return 0;
}
#endif

#ifdef LLM_TNPU_GENERIC_PROBE
/* INT32 mode returns the raw unsigned-input accumulator. Apply the input
 * zero-point correction explicitly with defined modulo-32 arithmetic. */
static int nna_precision_check(NnaProbe *s,unsigned base)
{
    int16_t *w=malloc(4096*sizeof(*w)),*x=malloc(4096*sizeof(*x));
    int pass=0;
    if(!w || !x)goto done;
    uint32_t random=0x7715abcdU;
    for(unsigned mode=0;mode<4;++mode) {
        unsigned ib=(mode&1)?16:8,wb=(mode&2)?16:8;
        unsigned input_zero=1U<<(ib-1),weight_zero=1U<<(wb-1);
        int32_t offset=-(int32_t)input_zero;
        memcpy(s->op_param+4,&offset,4);
        s->tensors[0].data_type=ib==16?5:9;
        s->tensors[2].data_type=wb==16?5:9;
        s->tensors[2].dims[4]=wb/4;
        s->tensors[0].mbo.size=4096*(ib/8);
        s->tensors[2].mbo.size=4096*(wb/8);
        uint64_t elapsed=0;
        IM_LOGI("RESEARCH|tnpu_precision|start|input_bits=%u|weight_bits=%u|offset=%ld",ib,wb,(long)offset);
        for(unsigned test=0;test<8;++test) {
            memset(s->weights,0,sizeof(s->weights));
            for(unsigned o=0;o<64;++o)for(unsigned i=0;i<64;++i) {
                int value=test==0?1:test==1?-1:test==2?0:
                    (int)(nna_random(&random)%(wb==16?8191:255))-(wb==16?4095:127);
                w[o*64+i]=(int16_t)value;
                unsigned q=(unsigned)(value+(int)weight_zero),lane=(o%8)*8+i%8;
                unsigned packet=(o/8)*8+i/8,shift=(lane&1)*4;
                for(unsigned plane=0;plane<wb/4;++plane) {
                    unsigned at=packet*(wb/4)*32+plane*32+lane/2;
                    s->weights[at]|=(uint8_t)(((q>>(plane*4))&15U)<<shift);
                }
            }
            for(unsigned p=0;p<64;++p)for(unsigned i=0;i<64;++i) {
                int value=test<3?1:(int)(nna_random(&random)%(ib==16?2047:255))-(ib==16?1023:127);
                x[p*64+i]=(int16_t)value;
                uint16_t q=(uint16_t)(value+(int)input_zero);
                unsigned at=(i/8)*512+p*8+i%8;
                if(ib==16)memcpy(s->input+at*2,&q,2);
                else s->input[at]=(uint8_t)q;
            }
            memset(s->output,0xa5,sizeof(s->output));s->result[0]=-1;
            unsigned job;
            uint64_t start=sys_time_get_us();
            if(tnpu_submit(TNPU_JOB_BACKGROUND,base,(uintptr_t)&s->param,
                (uintptr_t)&s->workspace,(uintptr_t)s->serial,(uintptr_t)s->result,&job) ||
                tnpu_wait(job,2000) || s->result[0]!=1)goto done;
            elapsed+=sys_time_get_us()-start;
            for(unsigned p=0;p<64;++p)for(unsigned o=0;o<64;++o) {
                int32_t expected=0,got,weight_sum=0;
                for(unsigned i=0;i<64;++i) {
                    expected+=(int32_t)x[p*64+i]*w[o*64+i];
                    weight_sum+=w[o*64+i];
                }
                unsigned at=(o/8)*512+p*8+o%8;
                memcpy(&got,s->output+64+at*4,4);
                uint32_t corrected=(uint32_t)got-input_zero*(uint32_t)weight_sum;
                if(corrected!=(uint32_t)expected) {
                    IM_LOGI("REVIEW|tnpu_precision|FAIL|input_bits=%u|weight_bits=%u|case=%u|pixel=%u|out=%u|raw=%ld|corrected=%ld|expected=%ld",ib,wb,test,p,o,(long)got,(long)(int32_t)corrected,(long)expected);
                    goto done;
                }
            }
            for(unsigned i=0;i<64;++i)if(s->output[i]!=0xa5)goto done;
            for(unsigned i=64+4096*4;i<sizeof(s->output);++i)if(s->output[i]!=0xa5)goto done;
        }
        IM_LOGI("REVIEW|tnpu_precision|PASS|input_bits=%u|weight_bits=%u|output_bits=32|cases=8|values=32768|us=%lu",ib,wb,(unsigned long)elapsed);
    }
    pass=1;
done:
    free(x);free(w);return pass?0:-1;
}
#endif

int chat_tnpu_nna_probe(void)
{
    static const uint32_t offsets[5]={0xb0,0x130,0x1b0,0x230,0x404};
    NnaProbe *s=NULL;
    unsigned int base=0,job=0,completed=0;
    int pass=0;
    uint64_t total=0,min=UINT64_MAX,max=0,start,init_us=0;
    if(nna_inputSize!=NNA_BYTES || nna_outputSize!=NNA_BYTES ||
       nna_weightSize!=36864 || nna_biasSize!=512 || nna_paramSize<0x653 ||
       nna_opSize<0x1000+NNA_CODE_BYTES ||
       memcmp(nna_paramData+0x64c,"6675da9",7))goto done;
    s=memalign(64,sizeof(*s));if(!s)goto done;
    memset(s,0,sizeof(*s));
    memcpy(s->op_param,nna_paramData+0x2b0,sizeof(s->op_param));
    memcpy(s->serial,nna_paramData+0x504,sizeof(s->serial));
    memcpy(&s->rolling,nna_paramData+0x484,sizeof(s->rolling));
    for(unsigned i=0;i<5;++i) {
        memcpy(&s->tensors[i],nna_paramData+offsets[i],sizeof(LicnTensor));
        memset(&s->tensors[i].mbo,0,sizeof(LicnMbo));
    }
    s->param.inputs_num=s->param.outputs_num=1;s->param.resources_num=2;
    s->param.outputs[0]=sizeof(LicnTensor);
    s->param.resources[0]=2*sizeof(LicnTensor);
    s->param.resources[1]=3*sizeof(LicnTensor);
    s->param.op_param=(uintptr_t)s->op_param;
    s->param.cache_tensor=4*sizeof(LicnTensor);
    s->param.rolling_info=(uintptr_t)&s->rolling;s->param.op_type=7;
    s->workspace.static_root_vaddr=s->workspace.static_root_paddr=(uintptr_t)s->tensors;
    s->workspace.oram_root_vaddr=s->workspace.oram_root_paddr=0x15500000U;
    nna_set_data(&s->tensors[0],s->input,sizeof(s->input));
    nna_set_data(&s->tensors[1],s->output+64,NNA_BYTES);
    nna_set_data(&s->tensors[2],s->weights,sizeof(s->weights));
    nna_set_data(&s->tensors[3],s->bias,sizeof(s->bias));
    memcpy(s->input,nna_inputData,nna_inputSize);
    memcpy(s->weights,nna_weightData,nna_weightSize);
    memcpy(s->bias,nna_biasData,nna_biasSize);
    start=sys_time_get_us();
    if(tnpu_init())goto done;
    /* ELF dynsym: licn_ifull_2_2_1_1_1_1_0 has st_value=0, size=0x8f8;
     * no undefined imports, DT_NEEDED entries or relocations. */
    base=tnpu_load("llm_licn_ifull.so",nna_opData);
    if(!base || memcmp((const void *)(uintptr_t)base,nna_opData+0x1000,NNA_CODE_BYTES))goto done;
    init_us=sys_time_get_us()-start;
    for(unsigned r=0;r<NNA_JOBS;++r) {
        memset(s->output,0xa5,sizeof(s->output));
        memset(s->output+64,(r&1)?0x55:0xaa,NNA_BYTES);
        memset(s->result,0,sizeof(s->result));s->result[0]=-1;
        start=sys_time_get_us();
        if(tnpu_submit(TNPU_JOB_BACKGROUND,base,(uintptr_t)&s->param,
            (uintptr_t)&s->workspace,(uintptr_t)s->serial,(uintptr_t)s->result,&job) ||
           tnpu_wait(job,2000))goto done;
        uint64_t elapsed=sys_time_get_us()-start;
        total+=elapsed;if(elapsed<min)min=elapsed;if(elapsed>max)max=elapsed;
        if(s->result[0]!=1 || memcmp(s->output+64,nna_outputData,NNA_BYTES))goto done;
        for(unsigned k=0;k<64;++k)
            if(s->output[k]!=0xa5 || s->output[64+NNA_BYTES+k]!=0xa5)goto done;
        if(memcmp((const void *)(uintptr_t)base,nna_opData+0x1000,NNA_CODE_BYTES))goto done;
        ++completed;
    }
    if(memcmp(s->input,nna_inputData,nna_inputSize) ||
       memcmp(s->weights,nna_weightData,nna_weightSize) ||
       memcmp(s->bias,nna_biasData,nna_biasSize))goto done;
#ifdef LLM_TNPU_LINEAR_PROBE
    if(nna_linear_experiment(s,base))goto done;
    if(nna_linear_check(s,base,1024,9,64,64,0))goto done;
#endif
#ifdef LLM_TNPU_GENERIC_PROBE
    {
        unsigned generic=tnpu_load("llm_generic.so",nna_genericData);
        if(!generic)goto done;
        memset(s->op_param+0x88,0,24); /* top/bottom/left/right/front/back */
        uint32_t one=1;
        memcpy(s->op_param+0xa0,&one,4);memcpy(s->op_param+0xa4,&one,4);
        static const unsigned shapes[][4]={
            {64,64,64,0},{1,64,64,0},{2,64,64,0},{8,64,64,0},
            {64,512,64,0},{64,576,64,0},{64,1536,64,0},{64,1536,128,0},
            {1,512,64,0},{1,1536,64,0},{64,64,64,1}};
        for(unsigned shape=0;shape<sizeof(shapes)/sizeof(shapes[0]);++shape) {
            unsigned pixels=shapes[shape][0],inputs=shapes[shape][1],outputs=shapes[shape][2];
            unsigned physical_pixels=(pixels+1)&~1U,output32=shapes[shape][3];
            for(unsigned i=0;i<2;++i) {
                unsigned channels=i?outputs:inputs;
                s->tensors[i].dims[1]=channels/8;s->tensors[i].dims[2]=1;s->tensors[i].dims[3]=pixels;
                s->tensors[i].real_dims[1]=1;s->tensors[i].real_dims[2]=pixels;s->tensors[i].real_dims[3]=channels;
                s->tensors[i].data_type=(i && output32)?2:9;
                s->tensors[i].mbo.size=physical_pixels*channels*((i && output32)?4:1);
            }
            s->tensors[2].dims[0]=outputs/8;s->tensors[2].dims[1]=inputs/8;
            s->tensors[2].dims[2]=s->tensors[2].dims[3]=1;
            s->tensors[2].real_dims[0]=outputs;s->tensors[2].real_dims[1]=inputs;
            s->tensors[2].real_dims[2]=s->tensors[2].real_dims[3]=1;
            s->tensors[2].mbo.size=inputs*outputs;
            s->tensors[3].dims[0]=s->tensors[3].real_dims[0]=outputs/8;
            s->tensors[3].mbo.size=outputs*8;
            IM_LOGI("RESEARCH|tnpu_generic|pointwise4_start|tokens=%u|in=%u|out=%u|output32=%u",pixels,inputs,outputs,output32);
            if(nna_linear_check(s,generic+LLM_TNPU_CONV4_OFFSET,pixels,1,inputs,outputs,output32))goto done;
        }
        if(nna_precision_check(s,generic+LLM_TNPU_CONV4_OFFSET))goto done;
        IM_LOGI("REVIEW|tnpu_generic|PASS|shapes=11|precisions=4");
    }
#endif
    pass=1;
done:
    /* tnpu_wait completion alone does not prove success; both the operator
     * result word and every golden output byte are checked above. */
    tnpu_deinit();
    free(s);
    IM_LOGI("REVIEW|tnpu_conv|%s|jobs=%u|golden_bytes=%u|llm_backend=not_connected",
        pass?"PASS":"FAIL",completed,NNA_BYTES);
    IM_LOGI("PERF|tnpu_conv|shape=32x32x64x64x3x3|init_us=%lu|jobs=%u|total_us=%lu|min_us=%lu|max_us=%lu|dense_mac_per_job=37748736",
        (unsigned long)init_us,completed,(unsigned long)total,
        (unsigned long)(completed?min:0),(unsigned long)max);
    return pass?0:-1;
}
