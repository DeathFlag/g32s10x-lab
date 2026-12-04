/* Native GGML weights, FP32 activations. No additional quantization.
 * Eight prompt vectors share each unpacked block; AIE processes four lanes.
 * The portable path uses the same reduction order for differential tests. */
#ifndef FLAT_MATMUL_H
#define FLAT_MATMUL_H
#include "flat_quant.h"
#include "flat_quant_aie.h"
#if defined(__riscv_xingenicaie) && !defined(LLM_DISABLE_AIE)
#include <riscv_aie.h>
#if __RISCV_FEATURE_AIE_BITS != 128
#error This kernel requires 128-bit G32S10 AIE
#endif
typedef aie_vfloat32_t fq_acc_t;
static inline fq_acc_t fq_zero(void) { return (fq_acc_t){0,0,0,0}; }
static inline fq_acc_t fq_macv(fq_acc_t a,fq_acc_t w,fq_acc_t x)
{
    return _aie_faddw(a,_aie_fmulw(w,x));
}
static inline fq_acc_t fq_mac(fq_acc_t a,const float *w,const float *x)
{
    /* Model workspaces and rows are 16-byte aligned. Builtin memcpy avoids
     * aliasing violations and remains inline with the SDK's -fno-builtin. */
    fq_acc_t vw,vx;
    __builtin_memcpy(&vw,w,16);__builtin_memcpy(&vx,x,16);
    return fq_macv(a,vw,vx);
}
/* Fixed accumulators stay in vector registers. Each weight vector is loaded
 * once for eight prompt tokens; all output lanes retain their summation order. */
static inline void fq_block8(fq_acc_t *acc,const float *w,const float *x,
                             uint32_t stride,uint32_t span)
{
    fq_acc_t a0=acc[0],a1=acc[1],a2=acc[2],a3=acc[3];
    fq_acc_t a4=acc[4],a5=acc[5],a6=acc[6],a7=acc[7];
    for(uint32_t j=0;j<span;j+=4) {
        fq_acc_t vw,vx;__builtin_memcpy(&vw,w+j,16);
#define FQ_STEP(k) do {__builtin_memcpy(&vx,x+(size_t)(k)*stride+j,16);a##k=fq_macv(a##k,vw,vx);} while(0)
        FQ_STEP(0);FQ_STEP(1);FQ_STEP(2);FQ_STEP(3);
        FQ_STEP(4);FQ_STEP(5);FQ_STEP(6);FQ_STEP(7);
#undef FQ_STEP
    }
    acc[0]=a0;acc[1]=a1;acc[2]=a2;acc[3]=a3;
    acc[4]=a4;acc[5]=a5;acc[6]=a6;acc[7]=a7;
}
static inline float fq_sum(fq_acc_t a)
{float s[4];__builtin_memcpy(s,&a,16);return (s[0]+s[1])+(s[2]+s[3]);}
#else
typedef struct {float v[4];} fq_acc_t;
static inline fq_acc_t fq_zero(void) {fq_acc_t a={{0,0,0,0}};return a;}
static inline fq_acc_t fq_mac(fq_acc_t a,const float *w,const float *x)
{for(unsigned i=0;i<4;++i)a.v[i]+=w[i]*x[i];return a;}
static inline float fq_sum(fq_acc_t a)
{return (a.v[0]+a.v[1])+(a.v[2]+a.v[3]);}
#endif

#include "flat_matmul_pair.h"
/* X=[count,in], Y=[count,out]. Returns -1 on cancellation; partial Y is invalid.
 * All supported model widths are multiples of 32, verified by flat_validate. */
static inline int fq_matmul(uint32_t type,const uint8_t *w,const float *x,
                            float *y,uint32_t in,uint32_t out,uint32_t count,
                            int (*cancel)(void))
{
#if defined(__riscv_xingenicaie) && !defined(LLM_DISABLE_AIE) && defined(LLM_PAIR_KERNEL)
    if(count>1 && out>1)return fq_matmul_pair(type,w,x,y,in,out,count,cancel);
#endif
    const uint32_t block=fq_block(type),bytes=fq_size(type);
    const size_t row=(size_t)fq_bytes(type,in);
    float decoded[256] __attribute__((aligned(16)));
    if(!block || in%32 || in%block)return -1;
    for(uint32_t o=0;o<out;++o) {
        if((o&15U)==0 && cancel && cancel())return -1;
        for(uint32_t t=0;t<count;t+=64) {
            const uint32_t nt=count-t<64?count-t:64;
            fq_acc_t acc[64];
            for(uint32_t k=0;k<nt;++k)acc[k]=fq_zero();
            for(uint32_t b=0;b<in;b+=(type?block:32)) {
                const float *v=decoded;
                uint32_t span=type?block:32;
                if(type)fq_decode_block_fast(type,w+(size_t)o*row+(b/block)*bytes,decoded);
                else {__builtin_memcpy(decoded,w+(size_t)o*row+b*4,128);}
#if defined(__riscv_xingenicaie) && !defined(LLM_DISABLE_AIE)
                uint32_t k=0;
                for(;k+8<=nt;k+=8)fq_block8(acc+k,v,x+(size_t)(t+k)*in+b,in,span);
#else
                uint32_t k=0;
#endif
                for(;k<nt;++k) {
                    const float *z=x+(size_t)(t+k)*in+b;
                    fq_acc_t a=acc[k];
                    for(uint32_t j=0;j<span;j+=4)a=fq_mac(a,v+j,z+j);
                    acc[k]=a;
                }
            }
            for(uint32_t k=0;k<nt;++k)y[(size_t)(t+k)*out+o]=fq_sum(acc[k]);
        }
    }
    return 0;
}
static inline float fq_dot_fast(uint32_t type,const uint8_t *w,const float *x,uint32_t n)
{
    float y=0;
    (void)fq_matmul(type,w,x,&y,n,1,1,NULL);
    return y;
}
#endif
