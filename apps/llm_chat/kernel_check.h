/* Runs only in the board review build (also executable on the host). */
#ifndef CHAT_KERNEL_CHECK_H
#define CHAT_KERNEL_CHECK_H
#include "flat_matmul.h"
#include "im_time.h"
#include "im_log.h"
#include <math.h>
#include <stdlib.h>
static int chat_wide_kernel_check(void)
{
    enum {WIDTH=1536,ROWS=32,TOKENS=64};
    uint8_t *raw=malloc(ROWS*48*34);
    float *x=malloc(TOKENS*WIDTH*sizeof(float));
    float *y=malloc(TOKENS*ROWS*sizeof(float));
    const uint32_t types[]={2,6,8,12,14};
    int ret=-1;
    if(!raw || !x || !y)goto done;
    for(unsigned i=0;i<TOKENS*WIDTH;++i)x[i]=((int)(i%29)-14)/29.0f;
    for(unsigned tt=0;tt<5;++tt) {
        uint32_t type=types[tt],bs=fq_size(type),row=(uint32_t)fq_bytes(type,WIDTH);
        for(unsigned i=0;i<ROWS*row;++i)raw[i]=(uint8_t)(i*37+11);
        for(unsigned off=0;off<ROWS*row;off+=bs) {
            unsigned h=type==14?208:0;raw[off+h]=0;raw[off+h+1]=0x28;
            if(type==12){raw[off+2]=0;raw[off+3]=0x24;}
        }
        uint64_t start=sys_time_get_us();
        for(unsigned repeat=0;repeat<8;++repeat)
            if(fq_matmul(type,raw,x,y,WIDTH,ROWS,TOKENS,0))goto done;
        uint32_t us=(uint32_t)(sys_time_get_us()-start);
        /* Match the four-lane reduction independently with scalar unpacking.
         * Volatile products prevent scalar FMA contraction in the reference. */
        for(unsigned t=0;t<TOKENS;++t)for(unsigned o=0;o<ROWS;++o) {
            float acc[4]={0},w[256];uint32_t block=fq_block(type);
            for(unsigned b=0;b<WIDTH;b+=block) {
                fq_decode_block(type,raw+o*row+(b/block)*bs,w);
                for(unsigned j=0;j<block;++j) {
                    volatile float product=w[j]*x[t*WIDTH+b+j];
                    acc[j&3]+=product;
                }
            }
            float gold=(acc[0]+acc[1])+(acc[2]+acc[3]);
            if(!isfinite(y[t*ROWS+o]) || y[t*ROWS+o]!=gold) {
                IM_LOGE("REVIEW|wide_kernel|FAIL|type=%u|t=%u|o=%u",(unsigned)type,t,o);goto done;
            }
        }
        IM_LOGI("PERF|wide_kernel|type=%u|in=%u|out=%u|tokens=%u|repeats=8|us=%u|PASS",
            (unsigned)type,WIDTH,ROWS,TOKENS,(unsigned)us);
    }
    ret=0;IM_LOGI("REVIEW|wide_kernel|PASS|outputs=10240");
done:
    free(y);free(x);free(raw);return ret;
}
static int chat_unpack_check(void)
{
    uint8_t raw[320] __attribute__((aligned(64)));
    float scalar[256] __attribute__((aligned(16))),fast[256] __attribute__((aligned(16)));
    const uint32_t types[]={2,6,8,12,14};
    volatile float sink=0;
    for(unsigned t=0;t<5;++t) {
        uint32_t type=types[t],bs=fq_size(type),n=fq_block(type);
        for(unsigned seed=0;seed<64;++seed) {
            uint8_t *p=raw+(seed%32);
            for(unsigned i=0;i<bs;++i)p[i]=(uint8_t)(i*37+seed*53);
            unsigned off=type==14?208:0;
            /* Finite positive/negative normal and subnormal scales. */
            uint16_t h=(uint16_t)((seed%2?0x8000:0)|((seed%30)<<10)|(seed*13%1024));
            p[off]=(uint8_t)h;p[off+1]=(uint8_t)(h>>8);
            if(type==12){p[2]=seed;p[3]=0x20;}
            fq_decode_block(type,p,scalar);fq_decode_block_fast(type,p,fast);
            for(unsigned i=0;i<n;++i)if(!isfinite(fast[i]) || fast[i]!=scalar[i]) {
                IM_LOGE("REVIEW|unpack|FAIL|type=%u|seed=%u|i=%u|got=%f|want=%f",
                    (unsigned)type,seed,i,(double)fast[i],(double)scalar[i]);return -1;
            }
        }
        uint64_t start=sys_time_get_us();
        for(unsigned r=0;r<400;++r){fq_decode_block(type,raw+31,scalar);sink+=scalar[r%n];}
        uint32_t scalar_us=(uint32_t)(sys_time_get_us()-start);start=sys_time_get_us();
        for(unsigned r=0;r<400;++r){fq_decode_block_fast(type,raw+31,fast);sink+=fast[r%n];}
        IM_LOGI("PERF|unpack|type=%u|scalar_us=%u|aie_us=%u|PASS",(unsigned)type,
            (unsigned)scalar_us,(unsigned)(sys_time_get_us()-start));
    }
    (void)sink;IM_LOGI("REVIEW|unpack|PASS|blocks=320");return 0;
}
static int chat_kernel_check(void)
{
    if(chat_unpack_check())return -1;
    static uint8_t raw[3*8*34] __attribute__((aligned(64)));
    static float x[9*256] __attribute__((aligned(64))),y[27],gold[27];
    const uint32_t types[]={2,6,8,12,14};
    volatile float sink=0;
    for(uint32_t i=0;i<9*256;++i)x[i]=((int)(i%29)-14)/29.0f;
    for(unsigned tt=0;tt<5;++tt) {
        uint32_t type=types[tt],bs=fq_size(type),block=fq_block(type),row=(uint32_t)fq_bytes(type,256);
        for(uint32_t i=0;i<3*row;++i)raw[i]=(uint8_t)(i*37+11);
        for(uint32_t off=0;off<3*row;off+=bs) {
            unsigned h=type==14?208:0;raw[off+h]=0;raw[off+h+1]=0x28;
            if(type==12){raw[off+2]=0;raw[off+3]=0x24;}
        }
        uint64_t start=sys_time_get_us();
        for(unsigned repeat=0;repeat<12;++repeat)for(unsigned t=0;t<9;++t)for(unsigned o=0;o<3;++o)
            {gold[t*3+o]=fq_dot(type,raw+o*row,x+t*256,256);sink+=gold[t*3+o];}
        uint32_t scalar=(uint32_t)(sys_time_get_us()-start);start=sys_time_get_us();
        for(unsigned repeat=0;repeat<12;++repeat) {
            if(fq_matmul(type,raw,x,y,256,3,9,0))return -1;
            sink+=y[repeat%27];
        }
        uint32_t fast=(uint32_t)(sys_time_get_us()-start);
        for(unsigned i=0;i<27;++i)if(!isfinite(y[i]) || fabsf(y[i]-gold[i])>2e-5f*(1+fabsf(gold[i])))return -1;
        IM_LOGI("PERF|kernel|type=%u|block=%u|scalar_us=%u|batch_us=%u|PASS",
                (unsigned)type,(unsigned)block,(unsigned)scalar,(unsigned)fast);
    }
    (void)sink;
    if(chat_wide_kernel_check())return -1;
#if defined(__riscv_xingenicaie) && !defined(LLM_DISABLE_AIE)
    IM_LOGI("REVIEW|matmul|PASS|backend=AIE128");
#else
    IM_LOGI("REVIEW|matmul|PASS|backend=portable4");
#endif
    return 0;
}
#endif
