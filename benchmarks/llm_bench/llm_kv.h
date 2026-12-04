/* Pure C binary16 KV storage. Attention arithmetic remains FP32.
 * One FP32 layer view avoids repeated half conversion in every attention head. */
#ifndef LLM_KV_H
#define LLM_KV_H
#include "flat_quant.h"
#include <stddef.h>
#include <string.h>
static inline uint16_t lk_half(float f)
{
    uint32_t u;__builtin_memcpy(&u,&f,4);
    uint32_t sign=(u>>16)&0x8000U,m=u&0x7fffffU,ex=(u>>23)&255U;
    if(ex==255U)return (uint16_t)(sign|0x7c00U|(m?0x200U:0));
    int e=(int)ex-127+15;
    if(e>=31)return (uint16_t)(sign|0x7c00U);
    if(e<=0) {
        if(e < -10)return (uint16_t)sign;
        m|=0x800000U;unsigned shift=(unsigned)(14-e);
        uint32_t q=m>>shift,rest=m&((1U<<shift)-1U),mid=1U<<(shift-1U);
        if(rest>mid || (rest==mid && (q&1U)))++q;
        return (uint16_t)(sign|q);
    }
    uint32_t q=((uint32_t)e<<10)|(m>>13),rest=m&8191U;
    if(rest>4096U || (rest==4096U && (q&1U)))++q;
    return (uint16_t)(sign|q);
}
static inline float lk_float(uint16_t h) {return fq_half((const uint8_t *)&h);}
static inline int lk_store(void *base,size_t off,const float *x,uint32_t n,int half)
{
    if(!half){memcpy((float *)base+off,x,(size_t)n*sizeof(float));return 0;}
    /* Reject nonfinite/overflow before changing any element in this row. */
    for(uint32_t i=0;i<n;++i){uint32_t u;__builtin_memcpy(&u,x+i,4);if((u&0x7fffffffU)>0x477fe000U)return -1;}
    uint16_t *out=(uint16_t *)base+off;
    for(uint32_t i=0;i<n;++i)out[i]=lk_half(x[i]);
    return 0;
}
static inline void lk_expand(const void *base,size_t off,float *out,uint32_t n)
{
    const uint16_t *in=(const uint16_t *)base+off;
    for(uint32_t i=0;i<n;++i)out[i]=lk_float(in[i]);
}
static inline void lk_expand_layer(const void *base,float *view,uint32_t layer,
                                   uint32_t ctx,uint32_t width,uint32_t valid)
{
    for(uint32_t v=0;v<2;++v)lk_expand(base,((size_t)layer*2+v)*ctx*width,
        view+(size_t)v*ctx*width,valid*width);
}
#endif
