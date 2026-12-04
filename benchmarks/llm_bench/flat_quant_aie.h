/* Native GGML unpacking using V1 AIE128. Arithmetic matches flat_quant.h:
 * integer expansion -> FP32 scale -> optional FP32 subtraction, without FMA. */
#ifndef FLAT_QUANT_AIE_H
#define FLAT_QUANT_AIE_H
#include "flat_quant.h"
#if defined(__riscv_xingenicaie) && !defined(LLM_DISABLE_AIE)
#include <riscv_aie.h>
static inline aie_vuint8_t fqa_load(const uint8_t *p)
{aie_vuint8_t v;__builtin_memcpy(&v,p,16);return v;}
static inline void fqa_four(aie_vint32_t q,float d,float m,float *out)
{
    aie_vfloat32_t scale={d,d,d,d},offset={m,m,m,m};
    aie_vfloat32_t v=_aie_fsubw(_aie_fmulw(_aie_ffsiw(q),scale),offset);
    __builtin_memcpy(out,&v,16);
}
static inline void fqa_sixteen(aie_vuint8_t q,int bias,float d,float m,float *out)
{
    aie_vint32_t b={bias,bias,bias,bias};
    aie_vuint16_t lo=_aie_extubl(q),hi=_aie_extubh(q);
    fqa_four(_aie_subw((aie_vint32_t)_aie_extuhl(lo),b),d,m,out);
    fqa_four(_aie_subw((aie_vint32_t)_aie_extuhh(lo),b),d,m,out+4);
    fqa_four(_aie_subw((aie_vint32_t)_aie_extuhl(hi),b),d,m,out+8);
    fqa_four(_aie_subw((aie_vint32_t)_aie_extuhh(hi),b),d,m,out+12);
}
static inline aie_vuint8_t fqa_high16(uint32_t h)
{
    static const uint32_t spread[16]={0,1,0x100,0x101,0x10000,0x10001,0x10100,0x10101,
        0x1000000,0x1000001,0x1000100,0x1000101,0x1010000,0x1010001,0x1010100,0x1010101};
    aie_vuint32_t v={spread[h&15],spread[(h>>4)&15],spread[(h>>8)&15],spread[(h>>12)&15]};
    return (aie_vuint8_t)_aie_slliw((aie_vint32_t)v,4);
}
static inline void fq_decode_block_fast(uint32_t type,const uint8_t *p,float *out)
{
    const aie_vuint8_t mask15={15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15};
    const aie_vuint8_t mask3={3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3};
    if(type==2 || type==6) {
        float d=fq_half(p);
        aie_vuint8_t packed=fqa_load(p+(type==6?6:2));
        aie_vuint8_t lo=packed&mask15,hi=_aie_srlib(packed,4);
        int bias=8;
        if(type==6) {
            uint32_t h=(uint32_t)p[2]|(uint32_t)p[3]<<8|(uint32_t)p[4]<<16|(uint32_t)p[5]<<24;
            lo|=fqa_high16(h);hi|=fqa_high16(h>>16);bias=16;
        }
        fqa_sixteen(lo,bias,d,0,out);fqa_sixteen(hi,bias,d,0,out+16);
    } else if(type==8) {
        float d=fq_half(p);
        const aie_vuint8_t sign={128,128,128,128,128,128,128,128,128,128,128,128,128,128,128,128};
        fqa_sixteen(fqa_load(p+2)^sign,128,d,0,out);
        fqa_sixteen(fqa_load(p+18)^sign,128,d,0,out+16);
    } else if(type==12) {
        float d=fq_half(p),dm=fq_half(p+2);const uint8_t *sc=p+4,*q=p+16;
        for(uint32_t g=0;g<8;++g) {
            uint32_t scale=g<4?sc[g]&63U:(sc[g+4]&15U)|((sc[g-4]>>6)<<4);
            uint32_t min=g<4?sc[g+4]&63U:((uint32_t)sc[g+4]>>4)|(((uint32_t)sc[g]>>6)<<4);
            float ds=d*(float)scale,ms=dm*(float)min;
            for(uint32_t i=0;i<32;i+=16) {
                aie_vuint8_t v=fqa_load(q+(g/2)*32+i);
                if(g&1)v=_aie_srlib(v,4);else v&=mask15;
                fqa_sixteen(v,0,ds,ms,out+g*32+i);
            }
        }
    } else if(type==14) {
        float d=fq_half(p+208);
        for(uint32_t h=0;h<2;++h)for(uint32_t g=0;g<4;++g)for(uint32_t i=0;i<32;i+=16) {
            aie_vuint8_t lo=fqa_load(p+h*64+(g&1)*32+i);
            aie_vuint8_t hi=fqa_load(p+128+h*32+i);
            if(g>=2)lo=_aie_srlib(lo,4);else lo&=mask15;
            /* Shift-immediate operands must be constants on this ISA. */
            switch(g){case 1:hi=_aie_srlib(hi,2);break;case 2:hi=_aie_srlib(hi,4);break;case 3:hi=_aie_srlib(hi,6);break;default:break;}
            hi=(aie_vuint8_t)_aie_sllib((aie_vint8_t)(hi&mask3),4);
            float ds=d*(float)(int8_t)p[192+h*8+g*2+i/16];
            fqa_sixteen(lo|hi,32,ds,0,out+h*128+g*32+i);
        }
    } else fq_decode_block(type,p,out);
}
#else
#define fq_decode_block_fast fq_decode_block
#endif
#endif
