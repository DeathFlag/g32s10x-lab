#ifndef ANIME_HALF_AIE_H
#define ANIME_HALF_AIE_H
#include "anime_math.h"
#include <riscv_aie.h>

extern int an_aie_halves;

static inline int an_any_word(aie_vuint32_t v)
{
    return (v[0]|v[1]|v[2]|v[3])!=0;
}

/* G32S107 implements the integer lanes used here. Its CPU raises an
 * illegal-instruction exception for the SDK's half-precision FCVT opcode. */
static inline aie_vfloat32_t an_expand_four(aie_vuint32_t h)
{
    aie_vuint32_t m=h&0x7fffU;
    aie_vuint32_t sign=(h&0x8000U)<<16;
    aie_vuint32_t body=((m<<13)+0x38000000U)&(aie_vuint32_t)(m!=0U);
    return (aie_vfloat32_t)(sign|body);
}

static inline void an_expand_eight(const uint16_t *source,float *out)
{
    aie_vuint32_t words;
    __builtin_memcpy(&words,source,sizeof(words));
    aie_vfloat32_t even=an_expand_four(words&0xffffU),odd=an_expand_four(words>>16);
    aie_vfloat32_t a=__builtin_shufflevector(even,odd,0,4,1,5);
    aie_vfloat32_t b=__builtin_shufflevector(even,odd,2,6,3,7);
    __builtin_memcpy(out,&a,sizeof(a));__builtin_memcpy(out+4,&b,sizeof(b));
    aie_vuint16_t mag=(aie_vuint16_t)words&0x7fffU;
    aie_vuint16_t unusual=(aie_vuint16_t)((mag-1U)<0x3ffU)|(aie_vuint16_t)(mag>=0x7c00U);
    if(an_any_word((aie_vuint32_t)unusual))for(unsigned i=0;i<8;i++){
        unsigned m=source[i]&0x7fffU;
        if((m && m<0x400) || m>=0x7c00)out[i]=anime_float(source[i]);
    }
}

/* Widen the low four and high four halfwords in their original order. */
static inline void an_native_expand_eight(const uint16_t *source,float *out)
{
    aie_vuint16_t h;
    __builtin_memcpy(&h,source,sizeof(h));
#ifdef __riscv_xingenicaie
    aie_vuint32_t lo=_aie_extuhl(h),hi=_aie_extuhh(h);
#else
    aie_vuint32_t lo={h[0],h[1],h[2],h[3]},hi={h[4],h[5],h[6],h[7]};
#endif
    aie_vfloat32_t first=an_expand_four(lo),second=an_expand_four(hi);
    __builtin_memcpy(out,&first,sizeof(first));__builtin_memcpy(out+4,&second,sizeof(second));
    aie_vuint16_t m=h&0x7fffU;
    aie_vuint16_t special=(aie_vuint16_t)((m-1U)<0x3ffU)|(aie_vuint16_t)(m>=0x7c00U);
    if(an_any_word((aie_vuint32_t)special))for(unsigned j=0;j<8;j++){
        unsigned mag=source[j]&0x7fffU;
        if((mag && mag<0x400U) || mag>=0x7c00U)out[j]=anime_float(source[j]);
    }
}

static inline unsigned an_native_expand_bit(unsigned n)
{
    switch(n){
    case 8:return 1U<<0;
    case 32:return 1U<<1;
    case 40:return 1U<<2;
    case 64:return 1U<<3;
    case 80:return 1U<<4;
    case 128:return 1U<<5;
    case 160:return 1U<<6;
    case 256:return 1U<<7;
    case 320:return 1U<<8;
    case 512:return 1U<<9;
    case 640:return 1U<<10;
    case 768:return 1U<<11;
    case 1024:return 1U<<12;
    case 1280:return 1U<<13;
    case 2048:return 1U<<14;
    default:return 0;
    }
}

void an_native_expand_select(unsigned mask);

static inline aie_vuint32_t an_unusual_float(aie_vfloat32_t x)
{
    aie_vuint32_t m=(aie_vuint32_t)x&0x7fffffffU;
    return (aie_vuint32_t)((m-1U)<0x387fffffU)|(aie_vuint32_t)(m>=0x47800000U);
}

static inline aie_vuint32_t an_half_words(aie_vfloat32_t x)
{
    aie_vuint32_t u=(aie_vuint32_t)x,m=u&0x7fffffffU;
    aie_vuint32_t rounded=(m+0xfffU+((m>>13)&1U))>>13;
    return ((u>>16)&0x8000U)|(((rounded-0x1c000U)&0x7fffU)&(aie_vuint32_t)(m!=0U));
}

static inline void an_narrow_eight(aie_vfloat32_t a,aie_vfloat32_t b,uint16_t *out)
{
    aie_vuint16_t lo=(aie_vuint16_t)an_half_words(a),hi=(aie_vuint16_t)an_half_words(b);
    aie_vuint16_t packed=__builtin_shufflevector(lo,hi,0,2,4,6,8,10,12,14);
    __builtin_memcpy(out,&packed,sizeof(packed));
    aie_vuint32_t ma=an_unusual_float(a),mb=an_unusual_float(b);
    if(an_any_word(ma|mb))for(unsigned i=0;i<4;i++){
        if(ma[i])out[i]=anime_half(a[i]);
        if(mb[i])out[i+4]=anime_half(b[i]);
    }
}

/* Each 32-bit lane carries a single half. Keep words in their original order
 * throughout and leave exceptional IEEE values to the same scalar reference. */
static inline void an_ordered_expand_four(const uint16_t *src,float *dst)
{
    aie_vuint32_t h={src[0],src[1],src[2],src[3]};
    aie_vfloat32_t v=an_expand_four(h);
    __builtin_memcpy(dst,&v,sizeof(v));
    aie_vuint32_t m=h&0x7fffU;
    aie_vuint32_t special=(aie_vuint32_t)((m-1U)<0x3ffU)|(aie_vuint32_t)(m>=0x7c00U);
    if(an_any_word(special))for(unsigned i=0;i<4;i++){
        unsigned mag=src[i]&0x7fffU;
        if((mag && mag<0x400U) || mag>=0x7c00U)dst[i]=anime_float(src[i]);
    }
}

static inline void an_ordered_narrow_four(aie_vfloat32_t v,uint16_t *dst)
{
    aie_vuint32_t codes=an_half_words(v),special=an_unusual_float(v);
    uint32_t lane[4];
    __builtin_memcpy(lane,&codes,sizeof(lane));
    for(unsigned i=0;i<4;i++)dst[i]=(uint16_t)lane[i];
    if(an_any_word(special))for(unsigned i=0;i<4;i++)if(special[i])dst[i]=anime_half(v[i]);
}

enum { AN_HALF_EXPAND, AN_HALF_NARROW, AN_HALF_SCALE, AN_HALF_GATE, AN_HALF_MODULATE, AN_HALF_OPS };
enum { AN_HALF_SIZES=6 };

static inline unsigned an_half_bit(unsigned op,unsigned n)
{
    unsigned shape;
    switch(n){
    case 8:shape=1U;break;
    case 64:shape=2U;break;
    case 128:shape=4U;break;
    case 512:shape=8U;break;
    case 1024:shape=16U;break;
    case 2048:shape=32U;break;
    default:return 0;
    }
    return shape<<(op*AN_HALF_SIZES);
}

/* A fused activation needs the rounded float and the magnitude code. Keep
 * one half in each 32-bit lane, from narrowing through expansion. */
static inline aie_vuint32_t an_round_half_four(aie_vfloat32_t v,float *dst)
{
    aie_vuint32_t h=an_half_words(v),mag=h&0x7fffU;
    aie_vfloat32_t expanded=an_expand_four(h);
    __builtin_memcpy(dst,&expanded,sizeof(expanded));
    aie_vuint32_t special=an_unusual_float(v)|(aie_vuint32_t)(mag>=0x7c00U);
    if(an_any_word(special))for(unsigned i=0;i<4;i++)if(special[i]){
        uint16_t code=an_half(v[i]);
        mag[i]=code&0x7fffU;
        dst[i]=an_float(code);
    }
    return mag;
}

/* Installed by the startup comparison before the inference worker can draw. */
void an_half_install(unsigned checked,unsigned selected);
#endif
