#ifndef ANIMA_TEXT_PAIR_H
#define ANIMA_TEXT_PAIR_H

#if defined(__riscv_xingenicaie)
#include <riscv_aie.h>
#include "im_time.h"
static uint64_t pair_clock(void){return sys_time_get_us();}
#else
/* The build-machine verifier supplies four-lane operations with the same order. */
#include <time.h>
static uint64_t pair_clock(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return (uint64_t)t.tv_sec*1000000+(uint64_t)t.tv_nsec/1000;
}
#endif

/* One inference worker owns the policy and measured shapes. Weights are still
 * streamed in their original BF16 format. Only the temporary FP32 panel changes. */
typedef struct {unsigned positions,depth,rows,mode;} TextPlan;
static TextPlan text_plans[24];
static unsigned next_text_plan,paired_matrices;
static int text_policy=ANIMA_TEXT_AUTO;

int anima_text_policy(int mode)
{
    int previous=text_policy;
    text_policy=mode;
    return previous;
}

unsigned anima_text_paired_matrices(void){return paired_matrices;}

static unsigned text_plan(unsigned positions,unsigned depth,unsigned rows)
{
    if(positions<2 || rows<TEXT_ROWS)return ANIMA_TEXT_STOCK;
    if(text_policy!=ANIMA_TEXT_AUTO)return (unsigned)text_policy;
    for(unsigned i=0;i<sizeof(text_plans)/sizeof(text_plans[0]);i++){
        const TextPlan *plan=text_plans+i;
        if(plan->positions==positions && plan->depth==depth && plan->rows==rows)return plan->mode;
    }
    return ANIMA_TEXT_AUTO;
}

static void paired_rows(const uint16_t *source,float *panel,const float *x,float *y,
                        unsigned positions,unsigned depth,unsigned rows,const float *offset)
{
    for(unsigned h=0;h<TEXT_ROWS;h+=4){
        float *strip=panel+(size_t)h*depth;
        for(unsigned k=0;k<depth;k++)for(unsigned j=0;j<4;j++)
            strip[(size_t)k*4+j]=expand_bf16(source[(size_t)(h+j)*depth+k]);
    }
    unsigned pos=0;
    for(;pos+1<positions;pos+=2){
        const float *first=x+(size_t)pos*depth,*second=first+depth;
        for(unsigned h=0;h<TEXT_ROWS;h+=4){
            const float *strip=panel+(size_t)h*depth;
            aie_vfloat32_t a={0},b={0};
            for(unsigned k=0;k<depth;k++){
                aie_vfloat32_t w;__builtin_memcpy(&w,strip+(size_t)k*4,sizeof(w));
                float va=first[k],vb=second[k];
                aie_vfloat32_t ga={va,va,va,va},gb={vb,vb,vb,vb};
                a=_aie_faddw(a,_aie_fmulw(ga,w));
                b=_aie_faddw(b,_aie_fmulw(gb,w));
            }
            aie_vfloat32_t bias;__builtin_memcpy(&bias,offset+h,sizeof(bias));
            a=_aie_faddw(a,bias);b=_aie_faddw(b,bias);
            float *dest=y+(size_t)pos*rows+h;
            __builtin_memcpy(dest,&a,sizeof(a));__builtin_memcpy(dest+rows,&b,sizeof(b));
        }
    }
    if(pos<positions){
        const float *last=x+(size_t)pos*depth;
        for(unsigned h=0;h<TEXT_ROWS;h+=4){
            const float *strip=panel+(size_t)h*depth;
            aie_vfloat32_t sum={0};
            for(unsigned k=0;k<depth;k++){
                aie_vfloat32_t w;__builtin_memcpy(&w,strip+(size_t)k*4,sizeof(w));
                float v=last[k];aie_vfloat32_t gain={v,v,v,v};
                sum=_aie_faddw(sum,_aie_fmulw(gain,w));
            }
            aie_vfloat32_t bias;__builtin_memcpy(&bias,offset+h,sizeof(bias));
            sum=_aie_faddw(sum,bias);
            __builtin_memcpy(y+(size_t)pos*rows+h,&sum,sizeof(sum));
        }
    }
}

static unsigned measure_rows(const uint16_t *source,float *panel,const float *x,float *y,
                             unsigned positions,unsigned depth,unsigned rows,const float *offset)
{
    size_t row_bytes=TEXT_ROWS*sizeof(float);
    float *reference=malloc((size_t)positions*row_bytes);
    unsigned mode=ANIMA_TEXT_STOCK,wins=0;
    uint64_t stock_us=0,pair_us=0;
    stock_rows(source,panel,x,y,TEXT_ROWS,positions,depth,rows,offset);
    if(reference){
        for(unsigned pos=0;pos<positions;pos++)
            memcpy(reference+(size_t)pos*TEXT_ROWS,y+(size_t)pos*rows,row_bytes);
        for(unsigned rep=0;rep<3;rep++){
            uint64_t elapsed[2]={0,0};
            for(unsigned seq=0;seq<2;seq++){
                unsigned paired=(rep+seq)&1U;
                uint64_t start=pair_clock();
                if(paired)paired_rows(source,panel,x,y,positions,depth,rows,offset);
                else stock_rows(source,panel,x,y,TEXT_ROWS,positions,depth,rows,offset);
                elapsed[paired]=pair_clock()-start;
                if(paired)for(unsigned pos=0;pos<positions;pos++)
                    if(memcmp(reference+(size_t)pos*TEXT_ROWS,y+(size_t)pos*rows,row_bytes)){
                        stock_rows(source,panel,x,y,TEXT_ROWS,positions,depth,rows,offset);
                        goto complete;
                    }
            }
            stock_us+=elapsed[0];pair_us+=elapsed[1];wins+=elapsed[1]<elapsed[0];
        }
        if(wins>=2 && pair_us*100<stock_us*99)mode=ANIMA_TEXT_PAIRED;
    }
complete:
    free(reference);
    unsigned slots=sizeof(text_plans)/sizeof(text_plans[0]);
    text_plans[next_text_plan]=(TextPlan){positions,depth,rows,mode};
    next_text_plan=(next_text_plan+1)%slots;
    return mode;
}
#endif
