/* Experimental high-precision TNPU staging. Original model files stay native.
 * A float weight row is rounded to symmetric Q16, split into two signed base
 * 256 digits, and sent as two UINT8 TNPU channels. Inputs use 12-15 signed bits
 * in UINT16 storage. This introduces bounded rounding; it is not bit-exact FP32. */
#ifndef FLAT_TNPU_PACK_H
#define FLAT_TNPU_PACK_H
#include <stdint.h>
#include <math.h>
#include <string.h>

#define FTP_WEIGHT_LIMIT 32639
static inline int ftp_round(float x)
{return (int)(x+(x<0?-0.5f:0.5f));}

/* Input zero and limit keep every raw UINT16 x signed INT8 dot inside INT32,
 * even for all-equal, worst-sign vectors. No accumulator wrap is required. */
static inline unsigned ftp_input_limit(unsigned inputs)
{
    if(!inputs || inputs>16384)return 0;
    unsigned limit=2147483647U/(256U*inputs)-1U;
    return limit<16383?limit:16383;
}
static inline void ftp_weight_zero(uint8_t *packed,unsigned bytes)
{
    for(unsigned i=0;i<bytes;i+=64) {
        __builtin_memset(packed+i,0,32);__builtin_memset(packed+i+32,0x88,32);
    }
}
/* The caller initializes all padded channels with ftp_weight_zero. */
static inline int ftp_weight_row(uint8_t *packed,unsigned inputs,unsigned row,
                                 const float *values,float *scale,int32_t sums[2])
{
    float peak=0;
    for(unsigned i=0;i<inputs;++i) {
        if(!isfinite(values[i]))return -1;
        float a=__builtin_fabsf(values[i]);if(a>peak)peak=a;
    }
    sums[0]=sums[1]=0;*scale=peak/FTP_WEIGHT_LIMIT;
    if(!peak)return 0;
    float inverse=FTP_WEIGHT_LIMIT/peak;
    if(!isfinite(inverse) || !*scale)return -1;
    for(unsigned i=0;i<inputs;i+=2) {
        int q0=ftp_round(values[i]*inverse),q1=ftp_round(values[i+1]*inverse);
        if(q0>FTP_WEIGHT_LIMIT)q0=FTP_WEIGHT_LIMIT;
        if(q0<-FTP_WEIGHT_LIMIT)q0=-FTP_WEIGHT_LIMIT;
        if(q1>FTP_WEIGHT_LIMIT)q1=FTP_WEIGHT_LIMIT;
        if(q1<-FTP_WEIGHT_LIMIT)q1=-FTP_WEIGHT_LIMIT;
        int lo0=((q0+128)&255)-128,hi0=(q0-lo0)/256;
        int lo1=((q1+128)&255)-128,hi1=(q1-lo1)/256;
        unsigned a=(unsigned)(lo0+128),b=(unsigned)(lo1+128);
        unsigned c=(unsigned)(hi0+128),d=(unsigned)(hi1+128);
        unsigned at=((row/4)*(inputs/8)+i/8)*64+(row%4)*8+(i%8)/2;
        packed[at]=(uint8_t)((a&15U)|((b&15U)<<4));
        packed[at+32]=(uint8_t)((a>>4)|(b&0xf0U));
        packed[at+4]=(uint8_t)((c&15U)|((d&15U)<<4));
        packed[at+36]=(uint8_t)((c>>4)|(d&0xf0U));
        sums[0]+=lo0+lo1;sums[1]+=hi0+hi1;
    }
    return 0;
}
static inline int ftp_inputs_shape(uint16_t *packed,const float *x,unsigned inputs,
                             unsigned stride,unsigned tokens,unsigned packed_inputs,
                             unsigned physical,float *scales,unsigned *zero_out)
{
    unsigned limit=ftp_input_limit(packed_inputs),zero=limit+1;
    if(!limit || !inputs || inputs%8 || packed_inputs%8 || inputs>packed_inputs ||
       stride<inputs || !tokens || physical<tokens || physical%2)return -1;
    *zero_out=zero;
    for(unsigned t=0;t<tokens;++t) {
        const float *v=x+(size_t)t*stride;
        float peak=0;
        for(unsigned i=0;i<inputs;++i) {
            if(!isfinite(v[i]))return -1;
            float a=__builtin_fabsf(v[i]);if(a>peak)peak=a;
        }
        scales[t]=peak/limit;
        float inverse=peak?limit/peak:0;
        if(peak && (!isfinite(inverse) || !scales[t]))return -1;
        for(unsigned i=0;i<inputs;++i) {
            int q=ftp_round(v[i]*inverse);
            if(q>(int)limit)q=(int)limit;
            if(q<-(int)limit)q=-(int)limit;
            packed[(i/8)*physical*8+t*8+i%8]=(uint16_t)(q+(int)zero);
        }
    }
    for(unsigned i=0;i<packed_inputs;++i)for(unsigned t=i<inputs?tokens:0;t<physical;++t)
        packed[(i/8)*physical*8+t*8+i%8]=(uint16_t)zero;
    return 0;
}
static inline int ftp_inputs_strided(uint16_t *packed,const float *x,unsigned inputs,
                             unsigned stride,unsigned tokens,float *scales,unsigned *zero_out)
{return ftp_inputs_shape(packed,x,inputs,stride,tokens,inputs,(tokens+1)&~1U,scales,zero_out);}
static inline int ftp_inputs(uint16_t *packed,const float *x,unsigned inputs,
                             unsigned tokens,float *scales,unsigned *zero_out)
{return ftp_inputs_strided(packed,x,inputs,inputs,tokens,scales,zero_out);}
#endif
