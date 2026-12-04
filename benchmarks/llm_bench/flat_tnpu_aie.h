/* AIE staging preserves the portable half-away rounding and packed bytes. */
#ifndef FLAT_TNPU_AIE_H
#define FLAT_TNPU_AIE_H
#include "flat_tnpu_pack.h"
#if defined(__riscv_xingenicaie) && !defined(LLM_DISABLE_AIE)
#include <riscv_aie.h>
static inline int ftpa_peak(const float *v,unsigned count,float *peak)
{
    const aie_vuint32_t mask={0x7fffffff,0x7fffffff,0x7fffffff,0x7fffffff};
    aie_vuint32_t high={0,0,0,0};
    for(unsigned i=0;i<count;i+=4) {
        aie_vuint32_t bits;__builtin_memcpy(&bits,v+i,16);
        high=_aie_maxuw(high,bits&mask);
    }
    uint32_t lanes[4],largest=0;__builtin_memcpy(lanes,&high,16);
    for(unsigned i=0;i<4;++i)if(lanes[i]>largest)largest=lanes[i];
    if(largest>=0x7f800000U)return -1;
    __builtin_memcpy(peak,&largest,4);return 0;
}
static inline aie_vint32_t ftpa_quant4(const float *v,aie_vfloat32_t inverse,
                                      aie_vint32_t low,aie_vint32_t high)
{
    const aie_vuint32_t sign={0x80000000,0x80000000,0x80000000,0x80000000};
    const aie_vuint32_t half={0x3f000000,0x3f000000,0x3f000000,0x3f000000};
    aie_vfloat32_t x;__builtin_memcpy(&x,v,16);x=_aie_fmulw(x,inverse);
    aie_vfloat32_t bias=(aie_vfloat32_t)(((aie_vuint32_t)x&sign)|half);
    /* ftruncsw is explicit truncation; ftsiw rounds to nearest and would
     * change the portable half-away rule after adding the signed half. */
    return _aie_maxsw(low,_aie_minsw(high,_aie_ftruncsw(_aie_faddw(x,bias))));
}
static inline int ftpa_inputs_shape(uint16_t *packed,const float *x,unsigned inputs,
                         unsigned stride,unsigned tokens,unsigned packed_inputs,
                         unsigned physical,float *scales,unsigned *zero_out)
{
    unsigned limit=ftp_input_limit(packed_inputs),zero=limit+1;
    if(!limit || !inputs || inputs%8 || packed_inputs%8 || inputs>packed_inputs ||
       stride<inputs || !tokens || physical<tokens || physical%2)return -1;
    *zero_out=zero;
    int lim=(int)limit;
    aie_vint32_t low={-lim,-lim,-lim,-lim},high={lim,lim,lim,lim};
    aie_vint32_t offset={(int)zero,(int)zero,(int)zero,(int)zero};
    for(unsigned t=0;t<tokens;++t) {
        const float *v=x+(size_t)t*stride;float peak;
        if(ftpa_peak(v,inputs,&peak))return -1;
        scales[t]=peak/limit;
        float inverse=peak?limit/peak:0;
        if(peak && (!isfinite(inverse) || !scales[t]))return -1;
        aie_vfloat32_t inv={inverse,inverse,inverse,inverse};
        for(unsigned i=0;i<inputs;i+=8) {
            aie_vint32_t a=_aie_addw(ftpa_quant4(v+i,inv,low,high),offset);
            aie_vint32_t b=_aie_addw(ftpa_quant4(v+i+4,inv,low,high),offset);
            int32_t lanes[8];__builtin_memcpy(lanes,&a,16);__builtin_memcpy(lanes+4,&b,16);
            uint16_t *p=packed+(i/8)*physical*8+t*8;
            for(unsigned j=0;j<8;++j)p[j]=(uint16_t)lanes[j];
        }
    }
    aie_vuint16_t zeros={(uint16_t)zero,(uint16_t)zero,(uint16_t)zero,(uint16_t)zero,
        (uint16_t)zero,(uint16_t)zero,(uint16_t)zero,(uint16_t)zero};
    for(unsigned i=0;i<packed_inputs;i+=8)for(unsigned t=i<inputs?tokens:0;t<physical;++t)
        __builtin_memcpy(packed+(i/8)*physical*8+t*8,&zeros,16);
    return 0;
}
static inline int ftpa_inputs_strided(uint16_t *packed,const float *x,unsigned inputs,
                         unsigned stride,unsigned tokens,float *scales,unsigned *zero_out)
{return ftpa_inputs_shape(packed,x,inputs,stride,tokens,inputs,(tokens+1)&~1U,scales,zero_out);}
static inline int ftpa_weight_row(uint8_t *packed,unsigned inputs,unsigned row,
                                 const float *values,float *scale,int32_t sums[2])
{
    float peak;if(ftpa_peak(values,inputs,&peak))return -1;
    sums[0]=sums[1]=0;*scale=peak/FTP_WEIGHT_LIMIT;
    if(!peak)return 0;
    float inverse=FTP_WEIGHT_LIMIT/peak;
    if(!isfinite(inverse) || !*scale)return -1;
    aie_vfloat32_t inv={inverse,inverse,inverse,inverse};
    aie_vint32_t low={-FTP_WEIGHT_LIMIT,-FTP_WEIGHT_LIMIT,-FTP_WEIGHT_LIMIT,-FTP_WEIGHT_LIMIT};
    aie_vint32_t high={FTP_WEIGHT_LIMIT,FTP_WEIGHT_LIMIT,FTP_WEIGHT_LIMIT,FTP_WEIGHT_LIMIT};
    for(unsigned i=0;i<inputs;i+=4) {
        aie_vint32_t v=ftpa_quant4(values+i,inv,low,high);
        int32_t q[4];__builtin_memcpy(q,&v,16);
        for(unsigned j=0;j<4;j+=2) {
            int lo0=((q[j]+128)&255)-128,hi0=(q[j]-lo0)/256;
            int lo1=((q[j+1]+128)&255)-128,hi1=(q[j+1]-lo1)/256;
            unsigned a=(unsigned)(lo0+128),b=(unsigned)(lo1+128);
            unsigned c=(unsigned)(hi0+128),d=(unsigned)(hi1+128);
            unsigned at=((row/4)*(inputs/8)+(i+j)/8)*64+(row%4)*8+((i+j)%8)/2;
            packed[at]=(uint8_t)((a&15U)|((b&15U)<<4));
            packed[at+32]=(uint8_t)((a>>4)|(b&0xf0U));
            packed[at+4]=(uint8_t)((c&15U)|((d&15U)<<4));
            packed[at+36]=(uint8_t)((c>>4)|(d&0xf0U));
            sums[0]+=lo0+lo1;sums[1]+=hi0+hi1;
        }
    }
    return 0;
}
#else
#define ftpa_inputs_shape ftp_inputs_shape
#define ftpa_inputs_strided ftp_inputs_strided
#define ftpa_weight_row ftp_weight_row
#endif
#endif
