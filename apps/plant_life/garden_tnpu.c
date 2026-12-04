#include "garden_tnpu.h"

#include "garden_board.h"
#include "im_cache.h"
#include "im_include_bin.h"
#include "tnpu_base.h"
#include "licn_ifull_abi.h"
#include "linear_offsets.h"
#include "life_aie.h"
#include "life_lenia.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

IM_INCBIN(garden_linear,GARDEN_TNPU_REFERENCE "/linear.so");
IM_INCBIN(garden_config,GARDEN_TNPU_REFERENCE "/uranus_kernel_final.dat");

enum { POSITIONS=64, OUTPUTS=8, DEPTH=512, MAX_TAPS=729 };
#define ALIGNED __attribute__((aligned(64)))

static struct {
    LicnKparam param ALIGNED;
    LicnWorkspace workspace ALIGNED;
    LicnTensor tensors[5] ALIGNED;
    LicnRoll roll ALIGNED;
    uint8_t config[0x154] ALIGNED;
    int32_t done[16] ALIGNED;
    int32_t bias[16] ALIGNED;
    int32_t output[POSITIONS*OUTPUTS] ALIGNED;
    uint8_t input[POSITIONS*DEPTH] ALIGNED;
    uint8_t weights[OUTPUTS*DEPTH] ALIGNED;
} device ALIGNED;
static unsigned entry;

typedef struct { int8_t x,y,q; } tap_t;

static void sync_buffer(void *memory,unsigned bytes)
{
    sys_cache_data_clean_invalidate_by_addr(memory,bytes);
}

static void bind(LicnTensor *tensor,void *memory,unsigned bytes)
{
    memset(&tensor->mbo,0,sizeof(tensor->mbo));
    tensor->mbo.vaddr=tensor->mbo.paddr=(uintptr_t)memory;
    tensor->mbo.align=64;
    tensor->mbo.size=bytes;
}

static int initialize(void)
{
    if(garden_configSize<0x653 || tnpu_init())return -1;
    memset(&device,0,sizeof(device));
    const unsigned offsets[]={0xb0,0x130,0x1b0,0x230,0x404};
    for(unsigned i=0;i<5;i++)
        memcpy(&device.tensors[i],garden_configData+offsets[i],sizeof(device.tensors[i]));
    memcpy(device.config,garden_configData+0x2b0,sizeof(device.config));
    memset(device.config+0x88,0,24);
    int32_t one=1,zero=-128;
    memcpy(device.config+4,&zero,4);
    memcpy(device.config+0xa0,&one,4);
    memcpy(device.config+0xa4,&one,4);
    device.param.inputs_num=device.param.outputs_num=1;
    device.param.resources_num=2;
    device.param.outputs[0]=128;
    device.param.resources[0]=256;
    device.param.resources[1]=384;
    device.param.cache_tensor=512;
    device.param.op_type=7;
    device.param.op_param=(uintptr_t)&device.config;
    device.param.rolling_info=(uintptr_t)&device.roll;
    device.workspace.static_root_vaddr=device.workspace.static_root_paddr=(uintptr_t)&device.tensors;
    device.workspace.oram_root_vaddr=device.workspace.oram_root_paddr=0x15500000U;
    bind(&device.tensors[0],device.input,sizeof(device.input));
    bind(&device.tensors[1],device.output,sizeof(device.output));
    bind(&device.tensors[2],device.weights,sizeof(device.weights));
    bind(&device.tensors[3],device.bias,sizeof(device.bias));
    memset(&device.tensors[4].mbo,0,sizeof(device.tensors[4].mbo));
    for(unsigned i=8;i<16;i++)device.bias[i]=64;
    unsigned base=tnpu_load("garden_linear.so",garden_linearData);
    if(!base) {
        tnpu_deinit();
        return -1;
    }
    entry=base+LLM_TNPU_CONV4_OFFSET;
    sync_buffer((void *)(uintptr_t)base,LLM_TNPU_LOAD_BYTES);
    sync_buffer(&device,sizeof(device));
    return 0;
}

static int32_t set_weights(const tap_t *taps,unsigned count,unsigned depth)
{
    int32_t correction=0;
    for(unsigned row=0;row<OUTPUTS;row++){
        for(unsigned j=0;j<depth;j+=2){
            int a=row==0 && j<count?taps[j].q:0;
            int b=row==0 && j+1U<count?taps[j+1U].q:0;
            correction+=128*(a+b);
            unsigned u=(unsigned)(a+128),v=(unsigned)(b+128);
            unsigned pos=(j/8U)*64U+row*4U+(j%8U)/2U;
            device.weights[pos]=(uint8_t)((u&15U)|(v<<4));
            device.weights[pos+32U]=(uint8_t)((u>>4)|(v&240U));
        }
    }
    return correction;
}

static void configure(unsigned depth)
{
    for(unsigned i=0;i<2;i++){
        LicnTensor *tensor=&device.tensors[i];
        unsigned channels=i?OUTPUTS:depth;
        tensor->dims[1]=channels/8U;
        tensor->dims[2]=POSITIONS/8U;
        tensor->dims[3]=8;
        tensor->real_dims[1]=POSITIONS/8U;
        tensor->real_dims[2]=8;
        tensor->real_dims[3]=channels;
        tensor->data_type=i?2:9;
        tensor->mbo.size=POSITIONS*channels*(i?4U:1U);
    }
    LicnTensor *w=&device.tensors[2],*b=&device.tensors[3];
    w->dims[0]=OUTPUTS/8U;w->dims[1]=depth/8U;
    w->dims[2]=w->dims[3]=1;w->dims[4]=2;
    w->real_dims[0]=OUTPUTS;w->real_dims[1]=depth;w->real_dims[2]=w->real_dims[3]=1;
    w->data_type=9;w->mbo.size=depth*OUTPUTS;
    b->dims[0]=b->real_dims[0]=OUTPUTS/8U;b->mbo.size=OUTPUTS*8U;
}

static int run(unsigned depth,garden_tnpu_stats_t *stats)
{
    unsigned id=0;
    uint32_t start=garden_board_us();
    device.done[0]=-1;
    sync_buffer(device.done,sizeof(device.done));
    sync_buffer(device.input,POSITIONS*depth);
    sync_buffer(device.tensors,sizeof(device.tensors));
    stats->cache_us+=garden_board_us()-start;
    start=garden_board_us();
    int rc=tnpu_submit(TNPU_JOB_BACKGROUND|TNPU_JOB_KEEP_CACHE,entry,(uintptr_t)&device.param,
                       (uintptr_t)&device.workspace,0,(uintptr_t)device.done,&id);
    stats->submit_us+=garden_board_us()-start;
    if(rc)return -1;
    start=garden_board_us();
    rc=tnpu_wait(id,3500);
    stats->wait_us+=garden_board_us()-start;
    if(rc)return -1;
    start=garden_board_us();
    sys_cache_data_invalidate_by_addr(device.done,sizeof(device.done));
    sys_cache_data_invalidate_by_addr(device.output,sizeof(device.output));
    stats->cache_us+=garden_board_us()-start;
    if(device.done[0]!=1)return -1;
    stats->jobs++;
    return 0;
}

static int convolution(const uint8_t *field,unsigned n,const tap_t *taps,unsigned count,
                       int32_t *out,garden_tnpu_stats_t *stats)
{
    const unsigned mask=n-1U;
    for(unsigned batch=0;batch<count;batch+=DEPTH){
        unsigned active=count-batch<DEPTH?count-batch:DEPTH;
        unsigned width=(active+63U)&~63U;
        uint32_t start=garden_board_us();
        int32_t correction=set_weights(taps+batch,active,width);
        configure(width);
        stats->pack_us+=garden_board_us()-start;
        start=garden_board_us();
        sync_buffer(device.weights,width*OUTPUTS);
        stats->cache_us+=garden_board_us()-start;
        for(unsigned base=0;base<n*n;base+=POSITIONS){
            start=garden_board_us();
            for(unsigned ch=0;ch<width;ch+=8){
                for(unsigned p=0;p<POSITIONS;p++){
                    uint8_t *input=device.input+(ch/8U*POSITIONS+p)*8U;
                    unsigned x=(base+p)&mask,y=(base+p)/n;
                    for(unsigned j=0;j<8;j++){
                        unsigned k=ch+j;
                        if(k<active){
                            const tap_t *tap=&taps[batch+k];
                            input[j]=(uint8_t)(128U+field[((y+tap->y)&mask)*n+((x+tap->x)&mask)]);
                        }else input[j]=128;
                    }
                }
            }
            stats->pack_us+=garden_board_us()-start;
            if(run(width,stats))return -1;
            start=garden_board_us();
            for(unsigned p=0;p<POSITIONS;p++)out[base+p]+=device.output[p*OUTPUTS]-correction;
            stats->update_us+=garden_board_us()-start;
        }
    }
    return 0;
}

static int small_test(void)
{
    uint8_t field[64];
    const tap_t taps[]={{0,0,7},{1,0,11},{0,-2,-9},{-1,1,23},{2,2,-13}};
    int32_t out[64]={0};
    garden_tnpu_stats_t stats={0};
    for(unsigned i=0;i<64;i++)field[i]=(uint8_t)((i*17U+3U)&127U);
    if(convolution(field,8,taps,sizeof(taps)/sizeof(*taps),out,&stats))return -1;
    for(unsigned i=0;i<64;i++){
        int32_t reference=0;
        for(unsigned k=0;k<sizeof(taps)/sizeof(*taps);k++)
            reference+=field[(((i/8U)+taps[k].y)&7U)*8U+(((i%8U)+taps[k].x)&7U)]*taps[k].q;
        if(reference!=out[i])return -2;
    }
    return 0;
}

static int lenia_test(unsigned n,unsigned radius,void (*log)(const char *),garden_tnpu_stats_t *stats)
{
    float *field=malloc(n*n*sizeof(float));
    uint8_t *quantized=malloc(n*n);
    int32_t *out=calloc(n*n,sizeof(int32_t));
    if(!field||!quantized||!out){free(field);free(quantized);free(out);return -1;}
    uint32_t seed=20261124U;
    for(unsigned i=0;i<n*n;i++){
        seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;
        field[i]=(seed&65535U)/65535.0f;
    }
    const float *kernel=life_lenia_weights(radius);
    unsigned side=2U*radius+1U,taps_count=0;
    tap_t taps[MAX_TAPS];
    memset(stats,0,sizeof(*stats));
    uint32_t start=garden_board_us();
    float max_weight=0.0f;
    for(unsigned i=0;i<side*side;i++)max_weight=fmaxf(max_weight,kernel[i]);
    float weight_scale=max_weight/127.0f;
    for(int y=-(int)radius;y<=(int)radius;y++){
        for(int x=-(int)radius;x<=(int)radius;x++){
            unsigned i=(unsigned)(y+(int)radius)*side+(unsigned)(x+(int)radius);
            int q=(int)(kernel[i]/weight_scale+0.5f);
            if(q)taps[taps_count++]=(tap_t){(int8_t)x,(int8_t)y,(int8_t)q};
        }
    }
    for(unsigned i=0;i<n*n;i++)quantized[i]=(uint8_t)(field[i]*127.0f+0.5f);
    stats->quant_us=garden_board_us()-start;
    int rc=convolution(quantized,n,taps,taps_count,out,stats);
    if(rc){free(field);free(quantized);free(out);return rc;}
    uint32_t aie_us=0;
    float max_error=0.0f;
    double squares=0.0;
    uint32_t checksum=2166136261U;
    for(unsigned y=0;y<n;y++){
        float reference[LIFE_MAX_GRID];
        start=garden_board_us();
        life_lenia_vector_row(field,n,y,radius,kernel,reference);
        aie_us+=garden_board_us()-start;
        start=garden_board_us();
        for(unsigned x=0;x<n;x++){
            float potential=out[y*n+x]*(weight_scale/127.0f);
            float error=potential-reference[x];
            max_error=fmaxf(max_error,fabsf(error));
            squares+=(double)error*error;
            float diff=(potential-0.15f)/0.015f;
            float next=field[y*n+x]+0.10f*(2.0f*expf(-0.5f*diff*diff)-1.0f);
            unsigned quant=(unsigned)(fminf(fmaxf(next,0.0f),1.0f)*65535.0f);
            checksum=(checksum^quant)*16777619U;
        }
        stats->update_us+=garden_board_us()-start;
    }
    char line[350];
    snprintf(line,sizeof(line),"TNPU lenia grid=%u radius=%u taps=%u jobs=%u quant_us=%u pack_us=%u "
            "cache_us=%u submit_us=%u wait_us=%u update_us=%u aie_float_us=%u max_ppm=%u rmse_ppm=%u result=%08x",
            n,radius,taps_count,(unsigned)stats->jobs,(unsigned)stats->quant_us,(unsigned)stats->pack_us,
            (unsigned)stats->cache_us,(unsigned)stats->submit_us,(unsigned)stats->wait_us,
            (unsigned)stats->update_us,(unsigned)aie_us,(unsigned)(max_error*1e6f),
            (unsigned)(sqrt(squares/(n*n))*1e6),(unsigned)checksum);
    log(line);
    free(field);free(quantized);free(out);
    return 0;
}

int garden_tnpu_bench(void (*log)(const char *line),garden_tnpu_stats_t *last)
{
    if(initialize())return -1;
    int rc=small_test();
    if(!rc)log("TNPU small grid=8 result=exact");
    if(!rc)rc=lenia_test(128,9,log,last);
    if(!rc)rc=lenia_test(256,13,log,last);
    tnpu_deinit();
    return rc;
}
