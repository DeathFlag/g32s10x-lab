#include "anime_math.h"
#include "anime_panel.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(ANIME_TNPU) || defined(ANIME_TEXT_PANEL_HOST_CHECK)
#include <malloc.h>
#define AN_TEXT_PANELS 1
#endif
#if defined(ANIME_PREPARED_TEXT) || defined(ANIME_PREPARED_TEXT_HOST_CHECK)
#include "anime_text_prepared.h"
#define AN_PREPARED_TEXT 1
#endif
#if defined(ANIME_TNPU) && defined(__riscv_xingenicaie)
#include <riscv_aie.h>
#define AN_AIE_QUANT 1
static int vector_quant;
#include "anime_exp_aie.h"
#include "anime_half_aie.h"
static int vector_exp;
static int vector_attention_rows;
static int vector_silu;
int an_aie_halves;
#endif

#if defined(AN_AIE_QUANT) || defined(ANIME_HALF_HOST_CHECK)
#define AN_ORDERED_HALF 1
#ifndef AN_AIE_QUANT
#include "anime_half_aie.h"
#endif
#endif

static unsigned ordered_checked,ordered_selected,ordered_active,ordered_calls;
static int ordered_policy=AN_HALF_AUTO;
unsigned an_half_mask(void){return ordered_active;}
unsigned an_half_checked(void){return ordered_checked;}
unsigned an_half_calls(void){return ordered_calls;}

int an_half_allow(int policy)
{
    int previous=ordered_policy;
    ordered_policy=policy;
    ordered_active=policy==AN_HALF_CHECKED?ordered_checked:policy==AN_HALF_AUTO?ordered_selected:0;
    return previous;
}

#ifdef AN_ORDERED_HALF
static unsigned native_expand_shapes,native_expand_used;
void an_native_expand_select(unsigned mask){native_expand_shapes=mask;native_expand_used=0;}
void an_half_install(unsigned checked,unsigned selected)
{
    ordered_checked=checked;ordered_selected=selected&checked;
    an_half_allow(ordered_policy);
}

static inline int ordered_half(unsigned op,unsigned n)
{
    if(!ordered_active || !(ordered_active&an_half_bit(op,n)))return 0;
    ordered_calls++;
    return 1;
}
#endif

uint16_t anime_half(float value)
{
    uint32_t x;
    __builtin_memcpy(&x,&value,4);
    uint32_t sign=(x>>16)&0x8000, mant=x&0x7fffff, exp=(x>>23)&255;
    if(exp==255) return (uint16_t)(sign|0x7c00|(mant?0x200:0));
    if(exp>142) return (uint16_t)(sign|0x7c00);
    if(exp<102)return (uint16_t)sign;
    if(exp<113) {
        unsigned shift=126-exp;
        uint32_t m=mant|0x800000, base=m>>shift, remainder=m&((1U<<shift)-1);
        uint32_t tie=1U<<(shift-1);
        return (uint16_t)(sign+base+(remainder>tie || (remainder==tie && (base&1))));
    }
    uint32_t base=((exp-112)<<10)+(mant>>13), rem=mant&8191;
    return (uint16_t)(sign+base+(rem>4096 || (rem==4096 && (base&1))));
}

float anime_float(uint16_t h)
{
    uint32_t sign=(uint32_t)(h&0x8000)<<16, exp=(h>>10)&31, m=h&1023, x;
    if(exp==0 && m) {
        exp=113;
        while(!(m&1024)){m<<=1;--exp;}
        x=sign|(exp<<23)|((m&1023)<<13);
    } else if(!exp) x=sign;
    else if(exp==31) x=sign|0x7f800000|(m<<13);
    else x=sign|((exp+112)<<23)|(m<<13);
    float v;
    __builtin_memcpy(&v,&x,4);
    return v;
}

unsigned an_native_expand_usage(void)
{
#ifdef AN_ORDERED_HALF
    return native_expand_used;
#else
    return 0;
#endif
}

void an_unpack_half(const uint16_t *input,float *out,unsigned n)
{
    unsigned i=0;
#ifdef AN_ORDERED_HALF
    unsigned eight=native_expand_shapes && ordered_policy==AN_HALF_AUTO?native_expand_shapes&an_native_expand_bit(n):0;
    if(eight){
        native_expand_used|=eight;
        for(;i+8<=n;i+=8)an_native_expand_eight(input+i,out+i);
        for(;i<n;i++)out[i]=an_float(input[i]);
        return;
    }
    if(ordered_half(AN_HALF_EXPAND,n))for(;i+4<=n;i+=4)
        an_ordered_expand_four(input+i,out+i);
#endif
#ifdef AN_AIE_QUANT
    if(an_aie_halves)for(;i+8<=n;i+=8)an_expand_eight(input+i,out+i);
#endif
    for(;i<n;i++)out[i]=an_float(input[i]);
}

void an_pack_half(const float *input,uint16_t *out,unsigned n)
{
    unsigned i=0;
#ifdef AN_ORDERED_HALF
    if(ordered_half(AN_HALF_NARROW,n))for(;i+4<=n;i+=4){
        aie_vfloat32_t v;
        __builtin_memcpy(&v,input+i,sizeof(v));
        an_ordered_narrow_four(v,out+i);
    }
#endif
#ifdef AN_AIE_QUANT
    if(an_aie_halves)for(;i+8<=n;i+=8){
        aie_vfloat32_t a,b;
        __builtin_memcpy(&a,input+i,sizeof(a));__builtin_memcpy(&b,input+i+4,sizeof(b));
        an_narrow_eight(a,b,out+i);
    }
#endif
    for(;i<n;i++)out[i]=an_half(input[i]);
}

void an_pack_scaled_half(const float *input,uint16_t *out,unsigned n,float gain)
{
    unsigned i=0;
#ifdef AN_ORDERED_HALF
    if(ordered_half(AN_HALF_SCALE,n))for(;i+4<=n;i+=4){
        aie_vfloat32_t v;
        __builtin_memcpy(&v,input+i,sizeof(v));
        an_ordered_narrow_four(v*gain,out+i);
    }
#endif
    for(;i<n;i++)out[i]=an_half(input[i]*gain);
}

#ifdef AN_AIE_QUANT
static inline aie_vfloat32_t silu_four(aie_vfloat32_t a)
{
    float input[4],exponent[4];
    aie_vuint32_t negative=(aie_vuint32_t)a^0x80000000U;
    __builtin_memcpy(input,&negative,sizeof(input));
    an_exp_four(input,0.f,exponent);
    for(unsigned i=0;i<4;i++)a[i]=a[i]/(1.f+exponent[i]);
    return a;
}
#endif

unsigned an_round_activated_row(float *values,unsigned count,int silu)
{
    unsigned i=0,maximum=0;
#ifdef AN_AIE_QUANT
    if(vector_silu){
        aie_vuint32_t top={0,0,0,0};
        for(;i+4<=count;i+=4){
            aie_vfloat32_t v;
            __builtin_memcpy(&v,values+i,sizeof(v));
            if(silu)v=silu_four(v);
            top=_aie_maxuw(top,an_round_half_four(v,values+i));
        }
        uint32_t peak[4];
        __builtin_memcpy(peak,&top,sizeof(peak));
        for(unsigned lane=0;lane<4;lane++)if(peak[lane]>maximum)maximum=peak[lane];
    }else if(an_aie_halves && !silu)for(;i+8<=count;i+=8){
        aie_vfloat32_t a,b;
        uint16_t rounded[8];
        __builtin_memcpy(&a,values+i,sizeof(a));__builtin_memcpy(&b,values+i+4,sizeof(b));
        an_narrow_eight(a,b,rounded);an_expand_eight(rounded,values+i);
        for(unsigned lane=0;lane<8;lane++){
            unsigned mag=rounded[lane]&0x7fffU;
            if(mag>maximum)maximum=mag;
        }
    }
#endif
    for(;i<count;i++){
        float a=values[i];
        uint16_t v=an_half(silu?a/(1.f+an_exp(-a)):a);
        unsigned mag=v&0x7fffU;
        if(mag>maximum)maximum=mag;
        values[i]=an_float(v);
    }
    return maximum;
}

int an_silu_aie_check(void)
{
#ifdef AN_AIE_QUANT
    if(!vector_exp)return -1;
    uint32_t rng=91631;
    for(unsigned i=0;i<4096;i++){
        float input[9],gold[9];
        int activate=(i&2U)!=0;
        for(unsigned j=0;j<9;j++){
            rng=rng*1664525U+1013904223U;
            input[j]=i&1?(float)((int)(rng>>16)-32768)/903.f:
                       anime_float((uint16_t)((rng&0x8000U)|((rng>>16)%0x7c00)));
        }
        if(!i){
            const float edges[]={-0.f,0.f,0x1p-25f,0x1p-24f,-0x1p-14f,
                                 65504.f,65519.f,65520.f,-65520.f};
            memcpy(input,edges,sizeof(input));
        }
        memcpy(gold,input,sizeof(gold));
        vector_silu=0;unsigned slow=an_round_activated_row(gold,9,activate);
        vector_silu=1;unsigned fast=an_round_activated_row(input,9,activate);
        if(slow!=fast || memcmp(input,gold,sizeof(gold))){vector_silu=0;return -1;}
    }
#endif
    return 0;
}

int an_half_aie_check(void)
{
#ifdef AN_AIE_QUANT
    uint16_t h[8],round[8];float f[8],test[8];
    for(unsigned base=0;base<65536;base+=8){
        for(unsigned i=0;i<8;i++){h[i]=(uint16_t)(base+i);f[i]=anime_float(h[i]);}
        an_expand_eight(h,test);
        if(memcmp(f,test,sizeof(f))){
            for(unsigned i=0;i<8;i++)if(memcmp(f+i,test+i,4)){
                uint32_t want,got;memcpy(&want,f+i,4);memcpy(&got,test+i,4);
                printf("ANIME half unpack h=%04x got=%08lx want=%08lx\n",
                       (unsigned)h[i],(unsigned long)got,(unsigned long)want);
                goto fail;
            }
        }
        for(unsigned edge=0;edge<4;edge++){
            for(unsigned i=0;i<8;i++){
                float a=anime_float(h[i]);
                unsigned mag=h[i]&0x7fffU;
                if(!edge || mag>0x7bffU)test[i]=a;
                else{
                    float middle=mag==0x7bffU?copysignf(65520.f,a):.5f*(a+anime_float(h[i]+1));
                    test[i]=edge==1?middle:nextafterf(middle,edge==2?-INFINITY:INFINITY);
                }
            }
            aie_vfloat32_t a,b;
            __builtin_memcpy(&a,test,sizeof(a));__builtin_memcpy(&b,test+4,sizeof(b));
            an_narrow_eight(a,b,round);
            for(unsigned i=0;i<8;i++)if(round[i]!=anime_half(test[i])){
                uint32_t bits;memcpy(&bits,test+i,4);
                printf("ANIME half pack x=%08lx got=%04x want=%04x\n",
                       (unsigned long)bits,(unsigned)round[i],(unsigned)anime_half(test[i]));
                goto fail;
            }
        }
    }
    an_aie_halves=1;
#endif
    return 0;
#ifdef AN_AIE_QUANT
fail:
    an_aie_halves=0;return -1;
#endif
}

void an_accumulate_scaled(float *acc,const int32_t *dot,float gain,const float *weights,unsigned n)
{
    unsigned i=0;
#ifdef AN_AIE_QUANT
    aie_vfloat32_t g=an_splat(gain);
    for(;i+4<=n;i+=4){
        aie_vint32_t d;aie_vfloat32_t w,a;
        __builtin_memcpy(&d,dot+i,sizeof(d));__builtin_memcpy(&w,weights+i,sizeof(w));
        __builtin_memcpy(&a,acc+i,sizeof(a));
        a=_aie_faddw(a,_aie_fmulw(_aie_fmulw(_aie_ffsiw(d),g),w));
        __builtin_memcpy(acc+i,&a,sizeof(a));
    }
#endif
    for(;i<n;i++)acc[i]+=dot[i]*gain*weights[i];
}

float an_attention_tile_scores(const AnAttentionTile *tile,unsigned position,unsigned padded,
                               float query_scale,const float *key_scale,float inverse,float *scores)
{
    float peak=-INFINITY;
#ifdef AN_AIE_QUANT
    aie_vfloat32_t high=an_splat(peak);
#endif
    for(unsigned c=0;c<AN_PANEL_ROWS;c+=8){
        const int32_t *raw=tile->raw+(size_t)c*padded+position*8;
#ifdef AN_AIE_QUANT
        for(unsigned j=0;j<8;j+=4){
            aie_vint32_t r,k;aie_vfloat32_t w;
            __builtin_memcpy(&r,raw+j,sizeof(r));__builtin_memcpy(&k,tile->correction+c+j,sizeof(k));
            __builtin_memcpy(&w,key_scale+c+j,sizeof(w));
            aie_vfloat32_t s=_aie_fmulw(_aie_fmulw(_aie_fmulw(_aie_ffsiw(r-k),an_splat(query_scale)),w),an_splat(inverse));
            __builtin_memcpy(scores+c+j,&s,sizeof(s));
            high=_aie_fmaxw(high,s);
        }
#else
        for(unsigned j=0;j<8;j++)scores[c+j]=(raw[j]-tile->correction[c+j])*query_scale*key_scale[c+j]*inverse;
        for(unsigned j=0;j<8;j++)peak=an_max(peak,scores[c+j]);
#endif
    }
#ifdef AN_AIE_QUANT
    for(unsigned j=0;j<4;j++)peak=an_max(peak,high[j]);
#endif
    return peak;
}

static void accumulate_tile(const AnAttentionTile *tile,unsigned channels,float *acc,unsigned stride,
                                  unsigned positions,unsigned padded,const float *gain,const float *scales)
{
    /* Visit a handful of accumulator rows at a time. Most board attention heads
     * have 128 channels; each returned tile contributes half of one head. */
    for(unsigned first=0;first<positions;first+=8){
        unsigned end=positions-first<8?positions:first+8;
        for(unsigned c=0;c<channels;c+=8){
            const int32_t *src=tile->raw+(size_t)c*padded;
#ifdef AN_AIE_QUANT
            aie_vint32_t correction[2];aie_vfloat32_t w[2];
            for(unsigned j=0;j<2;j++){
                __builtin_memcpy(&correction[j],tile->correction+c+4*j,sizeof(correction[j]));
                __builtin_memcpy(&w[j],scales+c+4*j,sizeof(w[j]));
            }
#endif
            for(unsigned t=first;t<end;t++){
                float *dest=acc+(size_t)t*stride+c;
#ifdef AN_AIE_QUANT
                for(unsigned j=0;j<2;j++){
                    aie_vint32_t dots;aie_vfloat32_t a;
                    __builtin_memcpy(&dots,src+t*8+j*4,sizeof(dots));__builtin_memcpy(&a,dest+j*4,sizeof(a));
                    aie_vfloat32_t x=_aie_fmulw(_aie_ffsiw(dots-correction[j]),an_splat(gain[t]));
                    a=_aie_faddw(a,_aie_fmulw(x,w[j]));__builtin_memcpy(dest+j*4,&a,sizeof(a));
                }
#else
                for(unsigned j=0;j<8;j++)dest[j]+=(src[t*8+j]-tile->correction[c+j])*gain[t]*scales[c+j];
#endif
            }
        }
    }
}

void an_attention_tiles_accumulate(const AnAttentionTile *tiles,unsigned channels,float *acc,unsigned stride,
                                   unsigned positions,unsigned padded,const float *gain,const float *scales)
{
    for(unsigned first=0;first<channels;first+=AN_PANEL_ROWS){
        unsigned used=channels-first<AN_PANEL_ROWS?channels-first:AN_PANEL_ROWS;
        accumulate_tile(tiles+first/AN_PANEL_ROWS,used,acc+first,stride,positions,padded,gain,scales+first);
    }
}

void an_attention_tile_accumulate(const AnAttentionTile *tile,float *acc,unsigned stride,
                                  unsigned positions,unsigned padded,const float *gain,const float *scales)
{
    accumulate_tile(tile,AN_PANEL_ROWS,acc,stride,positions,padded,gain,scales);
}

void an_accumulate_panel(float *restrict acc,const int32_t *restrict raw,const int32_t *correction,
                         const float *gain,const float *weights,unsigned n,unsigned padded,unsigned rows)
{
    for(unsigned h=0;h<rows;h+=8){
        const int32_t *src=raw+(size_t)h*padded;
        float *dest=acc+(size_t)h*n;
#ifdef AN_AIE_QUANT
        aie_vint32_t c[2];
        aie_vfloat32_t w[2];
        for(unsigned j=0;j<2;j++){
            __builtin_memcpy(&c[j],correction+h+4*j,sizeof(c[j]));
            __builtin_memcpy(&w[j],weights+h+4*j,sizeof(w[j]));
        }
        for(unsigned p=0;p<n;p++){
            aie_vfloat32_t g=an_splat(gain[p]);
            for(unsigned j=0;j<2;j++){
                unsigned at=p*8+4*j;
                aie_vint32_t d;
                aie_vfloat32_t a;
                __builtin_memcpy(&d,src+at,sizeof(d));
                __builtin_memcpy(&a,dest+at,sizeof(a));
                aie_vfloat32_t scaled=_aie_fmulw(_aie_ffsiw(d-c[j]),g);
                a=_aie_faddw(a,_aie_fmulw(scaled,w[j]));
                __builtin_memcpy(dest+at,&a,sizeof(a));
            }
        }
#else
        for(unsigned p=0;p<n;p++)for(unsigned j=0;j<8;j++)
            dest[p*8+j]+=(src[p*8+j]-correction[h+j])*gain[p]*weights[h+j];
#endif
    }
}

/* Convert only after all sixteen FFN strips have accumulated. Keep neighboring
 * positions together so the final transpose walks short contiguous runs. */
void an_pack_panel_rows(const float *acc,unsigned positions,unsigned channels,unsigned first,
                        unsigned count,uint16_t *output,unsigned stride)
{
    for(unsigned h=0;h<channels;h+=8){
        const float *source=acc+(size_t)h*positions+first*8;
        for(unsigned p=0;p<count;p++)an_pack_half(source+p*8,output+(size_t)p*stride+h,8);
    }
}

void an_add_gated_half(float *state,const uint16_t *delta,const float *gate,unsigned n)
{
    unsigned i=0;
#ifdef AN_ORDERED_HALF
    if(ordered_half(AN_HALF_GATE,n))for(;i+4<=n;i+=4){
        float v[4];
        an_ordered_expand_four(delta+i,v);
        for(unsigned j=0;j<4;j++)state[i+j]+=v[j]*gate[i+j];
    }
#endif
#ifdef AN_AIE_QUANT
    if(an_aie_halves)for(;i+8<=n;i+=8){
        float v[8];
        an_expand_eight(delta+i,v);
        for(unsigned j=0;j<8;j+=4){
            aie_vfloat32_t a,x,g;
            __builtin_memcpy(&a,state+i+j,sizeof(a));__builtin_memcpy(&x,v+j,sizeof(x));
            __builtin_memcpy(&g,gate+i+j,sizeof(g));a=_aie_faddw(a,_aie_fmulw(x,g));
            __builtin_memcpy(state+i+j,&a,sizeof(a));
        }
    }
#endif
    for(;i<n;i++)state[i]+=an_float(delta[i])*gate[i];
}

void an_modulate_half(const float *state,uint16_t *out,unsigned n,float mean,float inv,
                      const float *scale,const float *bias)
{
    unsigned i=0;
#ifdef AN_ORDERED_HALF
    if(ordered_half(AN_HALF_MODULATE,n))for(;i+4<=n;i+=4){
        aie_vfloat32_t v;
        for(unsigned j=0;j<4;j++)v[j]=(state[i+j]-mean)*inv*scale[i+j]+bias[i+j];
        an_ordered_narrow_four(v,out+i);
    }
#endif
#ifdef AN_AIE_QUANT
    if(an_aie_halves){
        aie_vfloat32_t m=an_splat(mean),v=an_splat(inv);
        for(;i+8<=n;i+=8){
            aie_vfloat32_t result[2];
            for(unsigned j=0;j<2;j++){
                unsigned k=i+4*j;
                aie_vfloat32_t x,s,b;
                __builtin_memcpy(&x,state+k,sizeof(x));__builtin_memcpy(&s,scale+k,sizeof(s));
                __builtin_memcpy(&b,bias+k,sizeof(b));
                result[j]=_aie_faddw(_aie_fmulw(_aie_fmulw(_aie_fsubw(x,m),v),s),b);
            }
            an_narrow_eight(result[0],result[1],out+i);
        }
    }
#endif
    for(;i<n;i++)out[i]=an_half((state[i]-mean)*inv*scale[i]+bias[i]);
}

static void scalar_codes(const float *x,int8_t *q,unsigned width,float inv)
{
    for(unsigned i=0;i<width;++i) {
        float v=x[i]*inv;
        int rounded=(int)(v+(v>=0 ? 0.5f:-0.5f));
        q[i]=(int8_t)(rounded<-127 ? -127 : rounded>127 ? 127 : rounded);
    }
}

#ifdef AN_AIE_QUANT
static inline aie_vint32_t quant_four(const float *x,aie_vfloat32_t gain)
{
    const aie_vuint32_t sign={0x80000000U,0x80000000U,0x80000000U,0x80000000U};
    const aie_vuint32_t half={0x3f000000U,0x3f000000U,0x3f000000U,0x3f000000U};
    aie_vfloat32_t v;
    __builtin_memcpy(&v,x,16);
    v=_aie_fmulw(v,gain);
    aie_vfloat32_t bias=(aie_vfloat32_t)(((aie_vuint32_t)v&sign)|half);
    return _aie_ftruncsw(_aie_faddw(v,bias));
}

static inline aie_vint8_t pack_code_words(aie_vint32_t a,aie_vint32_t b,aie_vint32_t c,aie_vint32_t d)
{
    aie_vint16_t lo=(aie_vint16_t)a,hi=(aie_vint16_t)b;
    aie_vint8_t ab=(aie_vint8_t)__builtin_shufflevector(lo,hi,0,2,4,6,8,10,12,14);
    lo=(aie_vint16_t)c;hi=(aie_vint16_t)d;
    aie_vint8_t cd=(aie_vint8_t)__builtin_shufflevector(lo,hi,0,2,4,6,8,10,12,14);
    return __builtin_shufflevector(ab,cd,0,2,4,6,8,10,12,14,16,18,20,22,24,26,28,30);
}
#endif

/* All callers supply the reciprocal of the row or patch peak divided by
 * 127. Each finite scaled value is within half a bin of a signed Q8 code. */
void an_quant_scaled(const float *x,int8_t *q,unsigned width,float gain)
{
    unsigned i=0;
#ifdef AN_AIE_QUANT
    if(vector_quant && isfinite(gain)){
        aie_vfloat32_t g={gain,gain,gain,gain};
        for(;i+16<=width;i+=16){
            aie_vint8_t codes=pack_code_words(quant_four(x+i,g),quant_four(x+i+4,g),
                                              quant_four(x+i+8,g),quant_four(x+i+12,g));
            __builtin_memcpy(q+i,&codes,16);
        }
    }
#endif
    scalar_codes(x+i,q+i,width-i,gain);
}

static float quant_peak(const float *x,unsigned width)
{
    float peak=0;
    unsigned i=0;
#ifdef AN_AIE_QUANT
    if(vector_quant && width>=16){
        const aie_vuint32_t mask={0x7fffffff,0x7fffffff,0x7fffffff,0x7fffffff};
        aie_vuint32_t high={0,0,0,0};
        for(;i+4<=width;i+=4){
            aie_vuint32_t v;__builtin_memcpy(&v,x+i,16);
            high=_aie_maxuw(high,v&mask);
        }
        uint32_t v[4],largest=0;
        __builtin_memcpy(v,&high,16);
        for(unsigned j=0;j<4;j++)if(v[j]>largest)largest=v[j];
        if(largest<0x7f800000U)__builtin_memcpy(&peak,&largest,4);
        else i=0;
    }
#endif
    for(;i<width;i++)peak=an_max(peak,fabsf(x[i]));
    return peak;
}

void anime_quantize(const float *x,int8_t *q,unsigned width,float *scale)
{
    float peak=quant_peak(x,width);
    *scale=peak>0?peak/127.f:1.f;
    an_quant_scaled(x,q,width,1.f/ *scale);
}

int an_quant_aie_check(void)
{
#ifdef AN_AIE_QUANT
    float input[260],a,b;
    int8_t slow[260],fast[260];
    uint32_t rng=286637;
    for(unsigned t=0;t<32;t++){
        for(unsigned j=0;j<260;j++){
            rng=1664525U*rng+1013904223U;
            input[j]=t==0?0.f:t==1?((int)(j%255)-127)*.5f:
                     an_float((uint16_t)((rng&0x8000U)|((rng>>16)%0x7c00U)));
        }
        unsigned offset=t%4,n=257-t%9;
        vector_quant=0;anime_quantize(input+offset,slow+offset,n,&a);
        vector_quant=1;anime_quantize(input+offset,fast+offset,n,&b);
        if(memcmp(&a,&b,4) || memcmp(slow+offset,fast+offset,n)){
            vector_quant=0;return -1;
        }
    }
#endif
    return 0;
}

float an_attention_scores(const int32_t *dots,float query_scale,const float *key_scale,
                          float inverse,float *scores,unsigned n)
{
    unsigned i=0;
    float peak=-INFINITY;
#ifdef AN_AIE_QUANT
    if(vector_attention_rows && n>=4){
        aie_vfloat32_t high=an_splat(peak);
        for(;i+4<=n;i+=4){
            aie_vint32_t raw;
            aie_vfloat32_t scale;
            __builtin_memcpy(&raw,dots+i,sizeof(raw));
            __builtin_memcpy(&scale,key_scale+i,sizeof(scale));
            aie_vfloat32_t v=_aie_fmulw(_aie_ffsiw(raw),an_splat(query_scale));
            v=_aie_fmulw(_aie_fmulw(v,scale),an_splat(inverse));
            __builtin_memcpy(scores+i,&v,sizeof(v));
            high=_aie_fmaxw(high,v);
        }
        for(unsigned j=0;j<4;j++)peak=an_max(peak,high[j]);
    }
#endif
    for(;i<n;i++){
        scores[i]=dots[i]*query_scale*key_scale[i]*inverse;
        peak=an_max(peak,scores[i]);
    }
    return peak;
}

#ifdef AN_AIE_QUANT
static inline aie_vint32_t probability_codes_four(const float *scores,float high,aie_vfloat32_t gain,float *sum)
{
    float probability[4];
    an_exp_four(scores,high,probability);
    /* Each row's denominator is an ordered FP32 reduction. Only independent
     * products and conversions may be grouped across keys. */
    for(unsigned j=0;j<4;j++)*sum+=probability[j];
    aie_vfloat32_t p;
    __builtin_memcpy(&p,probability,sizeof(p));
    aie_vfloat32_t scaled=_aie_fmulw(p,gain);
    aie_vint32_t code=_aie_ftruncsw(_aie_faddw(scaled,an_splat(.5f)));
    return _aie_minsw(code,(aie_vint32_t){127,127,127,127});
}
#endif

float an_softmax_codes(const float *scores,int8_t *codes,unsigned n,float high,float gain,float sum)
{
    unsigned i=0;
#ifdef AN_AIE_QUANT
    if(vector_attention_rows)for(;i+16<=n;i+=16){
        aie_vfloat32_t g=an_splat(gain);
        aie_vint32_t a=probability_codes_four(scores+i,high,g,&sum);
        aie_vint32_t b=probability_codes_four(scores+i+4,high,g,&sum);
        aie_vint32_t c=probability_codes_four(scores+i+8,high,g,&sum);
        aie_vint32_t d=probability_codes_four(scores+i+12,high,g,&sum);
        aie_vint8_t packed=pack_code_words(a,b,c,d);
        __builtin_memcpy(codes+i,&packed,sizeof(packed));
    }
    if(vector_exp)for(;i+4<=n;i+=4){
        float v[4];
        an_exp_four(scores+i,high,v);
        for(unsigned j=0;j<4;j++){sum+=v[j];codes[i+j]=an_probability_q8(v[j],gain);}
    }
#endif
    for(;i<n;i++){
        float v=an_exp(scores[i]-high);
        sum+=v;codes[i]=an_probability_q8(v,gain);
    }
    return sum;
}

#ifdef AN_AIE_QUANT
static int check_attention_rows(void)
{
    int32_t dots[64];
    float scales[64],expected[64],actual[64];
    int8_t before[64],after[64];
    uint32_t rng=0x2689abU;
    for(unsigned test=0;test<192;test++){
        unsigned n=test%64+1;
        for(unsigned i=0;i<n;i++){
            rng=rng*1664525U+1013904223U;
            dots[i]=test<64?0:(int32_t)(rng&0xfffffU)-524288;
            scales[i]=(float)((rng>>20)+1)*0x1p-17f;
        }
        float q=.0038125f,inv=.15811388f;
        vector_attention_rows=0;
        float a=an_attention_scores(dots,q,scales,inv,expected,n);
        float high=a+(test&1U?2.125f:0.f);
        float gain=1.f/(an_exp(a-high)/127.f);
        float first=an_softmax_codes(expected,before,n,high,gain,7.25f);
        vector_attention_rows=1;
        float b=an_attention_scores(dots,q,scales,inv,actual,n);
        float second=an_softmax_codes(actual,after,n,high,gain,7.25f);
        if(memcmp(&a,&b,4) || memcmp(expected,actual,n*4) ||
           memcmp(&first,&second,4) || memcmp(before,after,n)){
            vector_attention_rows=0;return -1;
        }
    }
    return 0;
}
#endif

int an_exp_aie_check(void)
{
#ifdef AN_AIE_QUANT
    static const uint32_t boundaries[]={0,1,0x33ffffffU,0x34000000U,0x34000001U,
        0x3eb17217U,0x3eb17218U,0x3eb17219U,0x3f851591U,0x3f851592U,0x3f851593U,
        0x429fffffU,0x42a00000U,0x42a00001U,0x7f800000U};
    uint32_t rng=568433;
    for(unsigned row=0;row<8192;row++){
        float x[4],v[4];
        for(unsigned lane=0;lane<4;lane++){
            unsigned i=row*4+lane;
            rng=1664525U*rng+1013904223U;
            if(i<2*sizeof(boundaries)/sizeof(boundaries[0])){
                uint32_t bits=boundaries[i/2]|((i&1U)<<31);memcpy(x+lane,&bits,4);
            }else if(i&4)x[lane]=((int)(rng>>16)-32768)/440.f;
            else{
                uint32_t bits=(rng&0x80000000U)|(rng%0x42a00001U);memcpy(x+lane,&bits,4);
            }
        }
        an_exp_four(x,0.f,v);
        for(unsigned lane=0;lane<4;lane++){
            float want=an_exp(x[lane]);
            if(memcmp(v+lane,&want,4)){
                printf("ANIME exp mismatch x=%a got=%a expected=%a\n",(double)x[lane],(double)v[lane],(double)want);
                return -1;
            }
        }
    }
    vector_exp=1;
    printf("ANIME ordered attention rows check=%d\n",check_attention_rows());
#endif
    return 0;
}

#ifdef ANIME_TNPU
int anime_tnpu_dot(const int8_t *,const int8_t *,int32_t *,unsigned,unsigned,unsigned);
static int accel_dot(const int8_t *input,const int8_t *weights,int32_t *output,
                     unsigned positions,unsigned rows,unsigned depth)
{
    /* The inference worker exclusively owns the accelerator and this tile. */
    static int32_t tile[64*64];
    for(unsigned p=0;p<positions;p+=64) {
        unsigned count=positions-p<64?positions-p:64;
        for(unsigned row=0;row<rows;row+=64) {
            unsigned width=rows-row<64?rows-row:64;
            int32_t *target=rows<=64?output+(size_t)p*rows:tile;
            if(anime_tnpu_dot(input+(size_t)p*depth,weights+(size_t)row*depth,
                              target,count,width,depth))return -1;
            if(rows>64)for(unsigned t=0;t<count;t++)
                memcpy(output+(size_t)(p+t)*rows+row,tile+t*width,width*sizeof(*tile));
        }
    }
    return 0;
}
#endif

int anime_qgemm(const int8_t *input,const int8_t *weights,int32_t *output,
                unsigned positions,unsigned rows,unsigned depth)
{
    if(depth>65536 || !depth || !rows || !positions) return -1;
#ifdef ANIME_TNPU
    if(positions>=8 && rows>=8 && accel_dot(input,weights,output,positions,rows,depth)==0)return 0;
#endif
#if defined(_OPENMP)
#pragma omp parallel for if(positions*rows*depth>1500000)
#endif
    for(unsigned p=0;p<positions;p++) {
        const int8_t *x=input+(size_t)p*depth;
        for(unsigned row=0;row<rows;row++) {
            const int8_t *w=weights+(size_t)row*depth;
            int32_t sum=0;
            for(unsigned k=0;k<depth;k++)sum+=(int)x[k]*(int)w[k];
            output[(size_t)p*rows+row]=sum;
        }
    }
    return 0;
}

int anime_wide_gemm(const int8_t *input,const int8_t *weights,int32_t *output,
                    unsigned positions,unsigned rows,unsigned depth)
{
#ifdef ANIME_TNPU
    int anime_wide_tnpu(const int8_t *,const int8_t *,int32_t *,unsigned,unsigned,unsigned);
    if(positions>=8 && rows>=8 && depth>=8 && depth<=65536 &&
       anime_wide_tnpu(input,weights,output,positions,rows,depth)==0)return 0;
#endif
    return anime_qgemm(input,weights,output,positions,rows,depth);
}

int anime_vector(AnimeModel *model,const char *name,float *result,unsigned size)
{
    const AnimeWeight *w=anime_weight(model,name);
    if(!w || w->type!=1 || w->bytes!=size*sizeof(float))return -1;
    return anime_read(model,w->offset,result,w->bytes);
}

static float bf16_value(unsigned word)
{
    uint32_t bits=word<<16;
    float value;
    __builtin_memcpy(&value,&bits,sizeof(value));
    return value;
}

int anime_bf16_int8_row(AnimeBf16Int8 *t,const uint16_t *source,int8_t *out,unsigned width,float *scale)
{
    unsigned peak=0;
    for(unsigned i=0;i<width;i++){
        unsigned magnitude=source[i]&0x7fffU;
        if(magnitude>peak)peak=magnitude;
    }
    if(peak>=0x7f80)return -1;
    float step=bf16_value(peak)/127.f;
    if(step<1e-12f){
        *scale=1e-12f;
        for(unsigned i=0;i<width;i++)out[i]=(int8_t)nearbyintf(bf16_value(source[i])/ *scale);
        return 0;
    }
    *scale=step;
    unsigned mantissa=peak&127;
    uint8_t *lookup=t->magnitudes[mantissa];
    if(!t->ready[mantissa]){
        unsigned unit=0x3f80U+mantissa;
        float divisor=bf16_value(unit)/127.f;
        for(unsigned d=0;d<1024;d++)lookup[d]=(uint8_t)nearbyintf(bf16_value(unit-d)/divisor);
        t->ready[mantissa]=1;
    }
    for(unsigned i=0;i<width;i++){
        unsigned word=source[i],delta=peak-(word&0x7fffU);
        int code=delta<1024?lookup[delta]:0;
        out[i]=(int8_t)(word&0x8000U?-code:code);
    }
    return 0;
}

#ifdef AN_TEXT_PANELS
static int text_panel_dot(const uint8_t *input,uint8_t *panel,int32_t *dots,
                          unsigned positions,unsigned rows,unsigned depth)
{
    an_panel_clean(panel,an_panel_bytes(rows,depth));
    for(unsigned p=0;p<positions;p+=AN_PANEL_POSITIONS){
        unsigned n=positions-p<AN_PANEL_POSITIONS?positions-p:AN_PANEL_POSITIONS;
        if(an_panel_dot_groups(input+(size_t)p*an_align64(depth),panel,dots+(size_t)p*rows,
                               n,rows,depth,rows,NULL))return -1;
    }
    return 0;
}
#endif

int anime_linear(AnimeModel *model,const char *prefix,const float *input,float *result,
                 unsigned positions,unsigned depth,unsigned rows)
{
    char name[150];
    snprintf(name,sizeof(name),"%s.weight",prefix);
    const AnimeWeight *w=anime_weight(model,name);
    int convert=w && w->type==ANIME_BF16 && model->bf16_int8;
    unsigned element_bytes=convert?2U:1U;
    if(!positions || !rows || !depth || !w || (!convert && w->type!=ANIME_Q8) ||
       w->dim[0]!=rows || (uint64_t)rows*depth*element_bytes!=w->bytes)return -1;
    snprintf(name,sizeof(name),"%s.bias",prefix);
    const AnimeWeight *b=anime_weight(model,name);
    if(b && (b->type!=1 || b->bytes!=rows*4))return -1;
    unsigned batch=rows<64 ? rows : 64;
    size_t slice=(size_t)batch*depth;
    int8_t *q=malloc((size_t)positions*depth),*weights=NULL;
    int32_t *dots=malloc((size_t)positions*batch*sizeof(*dots));
    float *xs=malloc(positions*4), *ws=malloc(rows*4), *bias=calloc(rows,4);
    int ret=-1;
#ifdef AN_TEXT_PANELS
    AnimeBf16Int8 *stats=model->bf16_int8;
    uint8_t *packed_input=NULL,*packed_weight=NULL;
    size_t input_bytes=(size_t)((positions+7)&~7U)*an_align64(depth);
    if(stats && stats->use_panels && positions>=8 && rows%8==0 && depth%8==0 && depth<=65536 &&
       (uint64_t)positions*batch*depth>=65536){
        /* After BF16 compaction the back half of this same read buffer is free.
         * It holds one aligned TNPU weight panel until all its position tiles finish. */
        size_t offset=(slice+63)&~(size_t)63;
        weights=memalign(64,offset+an_panel_bytes(batch,depth));
        if(weights){
            packed_input=memalign(64,input_bytes);
            if(packed_input)packed_weight=(uint8_t *)weights+offset;
        }
        if(!packed_input){
            free(weights);weights=NULL;stats->panel_fallbacks++;
        }
    }
#endif
    if(!weights)weights=malloc(slice*element_bytes);
    if(!q || !weights || !dots || !xs || !ws || !bias)goto done;
    if((!convert && anime_read(model,w->scales,ws,rows*4)) || (b && anime_read(model,b->offset,bias,b->bytes)))goto done;
    for(unsigned p=0;p<positions;p++)
        anime_quantize(input+(size_t)p*depth,q+(size_t)p*depth,depth,xs+p);
#ifdef AN_TEXT_PANELS
    if(packed_input){
        an_pack_input_matrix(packed_input,q,positions,depth);
        an_panel_clean(packed_input,input_bytes);
    }
#endif
    for(unsigned row=0;row<rows;row+=batch) {
        unsigned count=rows-row<batch ? rows-row : batch;
        int packed=0;
#if defined(AN_TEXT_PANELS) && defined(AN_PREPARED_TEXT)
        unsigned entry=(unsigned)(w-model->entries);
        if(packed_input && convert && stats->prepared && count==64 && depth>=64){
            uint8_t *block=packed_weight-64*sizeof(float);
            int hit=anime_text_prepared_read(stats->prepared,entry,row,depth,block);
            if(hit==1){
                if(!text_panel_dot(packed_input,packed_weight,dots,positions,count,depth)){
                    memcpy(ws+row,block,64*sizeof(float));packed=1;stats->prepared_groups++;
                }else{
                    free(packed_input);packed_input=NULL;stats->panel_fallbacks++;
                }
            }
            if(hit<0)stats->prepared_misses++;
        }
#endif
        if(!packed){
            if(anime_read(model,w->offset+row*depth*element_bytes,weights,(size_t)count*depth*element_bytes))goto done;
            if(convert){
                /* Compact in increasing row order before reusing the back half for the panel. */
                for(unsigned c=0;c<count;c++)
                    if(anime_bf16_int8_row(model->bf16_int8,(const uint16_t *)weights+(size_t)c*depth,
                                           weights+(size_t)c*depth,depth,ws+row+c))goto done;
            }
#ifdef AN_TEXT_PANELS
            if(packed_input){
                an_pack_weights(packed_weight,weights,count,depth);
#ifdef AN_PREPARED_TEXT
                if(convert && stats->prepared && count==64)
                    anime_text_prepared_learn(stats->prepared,entry,row,depth,ws+row,packed_weight);
#endif
                packed=text_panel_dot(packed_input,packed_weight,dots,positions,count,depth)==0;
                if(!packed){
                    free(packed_input);packed_input=NULL;stats->panel_fallbacks++;
                }
            }
#endif
            if(!packed && anime_wide_gemm(q,weights,dots,positions,count,depth))goto done;
        }
#ifdef AN_TEXT_PANELS
        if(packed){
            stats->panel_groups++;
            if(row)stats->reused_input_bytes+=input_bytes;
        }
#endif
        for(unsigned p=0;p<positions;p++)for(unsigned c=0;c<count;c++)
            result[(size_t)p*rows+row+c]=dots[(size_t)p*count+c]*xs[p]*ws[row+c]+bias[row+c];
    }
    if(convert)model->bf16_int8->matrices++;
#ifdef AN_TEXT_PANELS
    if(packed_input)stats->panel_matrices++;
#endif
    ret=0;
done:
#ifdef AN_TEXT_PANELS
    free(packed_input);
#endif
    free(q);free(weights);free(dots);free(xs);free(ws);free(bias);
    return ret;
}

int anime_layernorm(AnimeModel *model,const char *prefix,const float *x,float *y,
                    unsigned positions,unsigned width,float epsilon)
{
    char name[150];
    float *scale=malloc(width*4),*bias=malloc(width*4);
    int ret=-1;
    if(!scale || !bias)goto done;
    snprintf(name,sizeof(name),"%s.weight",prefix);
    if(anime_vector(model,name,scale,width))goto done;
    snprintf(name,sizeof(name),"%s.bias",prefix);
    if(anime_vector(model,name,bias,width))goto done;
    for(unsigned p=0;p<positions;++p) {
        const float *v=x+(size_t)p*width;
        float *out=y+(size_t)p*width, sum=0, var=0;
        for(unsigned i=0;i<width;i++)sum+=v[i];
        float mean=sum/width;
        for(unsigned i=0;i<width;i++){float d=v[i]-mean;var+=d*d;}
        float inv=1.0f/sqrtf(var/width+epsilon);
        for(unsigned i=0;i<width;i++)out[i]=(v[i]-mean)*inv*scale[i]+bias[i];
    }
    ret=0;
done:
    free(scale);free(bias);
    return ret;
}
