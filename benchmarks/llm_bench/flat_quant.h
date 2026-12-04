/* Scalar GGML block formats used by the two source GGUFs. No requantization.
 * Layouts match ggml-quants.c; differential tests use its C reference kernels. */
#ifndef FLAT_QUANT_H
#define FLAT_QUANT_H
#include <stdint.h>
#include <string.h>
static inline uint32_t fq_block(uint32_t type)
{ return type==0?1:(type==2||type==6||type==8)?32:(type==12||type==14)?256:0; }
static inline uint32_t fq_size(uint32_t type)
{ return type==0?4:type==2?18:type==6?22:type==8?34:type==12?144:type==14?210:0; }
static inline uint64_t fq_bytes(uint32_t type,uint32_t n)
{ uint32_t block=fq_block(type);return block && n%block==0?(uint64_t)(n/block)*fq_size(type):0; }
static inline float fq_half(const uint8_t *p)
{
    uint32_t h=(uint32_t)p[0]|(uint32_t)p[1]<<8;
    uint32_t sign=(h&0x8000U)<<16,exp=(h>>10)&31U,mant=h&1023U,bits;
    if(!exp) {
        if(!mant)bits=sign;
        else {exp=113;while(!(mant&1024U)){mant<<=1;--exp;}bits=sign|(exp<<23)|((mant&1023U)<<13);}
    } else bits=sign|((exp==31?255:exp+112)<<23)|(mant<<13);
    /* Explicit builtin: the freestanding SDK disables ordinary memcpy folding. */
    float out;__builtin_memcpy(&out,&bits,4);return out;
}
static inline void fq_decode_block(uint32_t type,const uint8_t *p,float *out)
{
    uint32_t i;
    if(type==0) {memcpy(out,p,4);return;}
    if(type==2 || type==6 || type==8) {
        float d=fq_half(p);
        uint32_t high=type==6?((uint32_t)p[2]|(uint32_t)p[3]<<8|(uint32_t)p[4]<<16|(uint32_t)p[5]<<24):0;
        for(i=0;i<32;++i) {
            int q;
            if(type==8)q=(int8_t)p[2+i];
            else {
                uint32_t v=p[(type==6?6:2)+(i&15U)];q=(int)((v>>(i<16?0:4))&15U);
                if(type==6)q=(q|(int)(((high>>i)&1U)<<4))-16;else q-=8;
            }
            out[i]=d*(float)q;
        }
    } else if(type==12) {
        float d=fq_half(p),dm=fq_half(p+2);const uint8_t *sc=p+4,*q=p+16;
        for(uint32_t g=0;g<8;++g) {
            uint32_t scale=g<4?sc[g]&63U:(sc[g+4]&15U)|((sc[g-4]>>6)<<4);
            uint32_t min=g<4?sc[g+4]&63U:((uint32_t)sc[g+4]>>4)|(((uint32_t)sc[g]>>6)<<4);
            float ds=d*(float)scale,ms=dm*(float)min;
            for(i=0;i<32;++i)out[g*32+i]=ds*(float)((q[(g/2)*32+i]>>((g&1U)*4))&15U)-ms;
        }
    } else if(type==14) {
        float d=fq_half(p+208);
        for(uint32_t h=0;h<2;++h)for(uint32_t g=0;g<4;++g)for(i=0;i<32;++i) {
            uint32_t low=(p[h*64+(g&1U)*32+i]>>(g<2?0:4))&15U;
            uint32_t high=(p[128+h*32+i]>>(g*2))&3U;
            int q=(int)(low|(high<<4))-32;
            int scale=(int8_t)p[192+h*8+g*2+i/16];
            out[h*128+g*32+i]=(d*(float)scale)*(float)q;
        }
    }
}
static inline void fq_decode(uint32_t type,const uint8_t *p,float *out,uint32_t n)
{
    uint32_t block=fq_block(type),bytes=fq_size(type);
    if(!block)return;
    if(type==0){memcpy(out,p,n*sizeof(*out));return;}
    for(uint32_t i=0;i<n;i+=block,p+=bytes)fq_decode_block(type,p,out+i);
}
static inline float fq_dot(uint32_t type,const uint8_t *p,const float *x,uint32_t n)
{
    float weights[256],sum=0;uint32_t block=fq_block(type),bytes=fq_size(type);
    if(!block)return 0;
    for(uint32_t i=0;i<n;i+=block,p+=bytes) {
        fq_decode_block(type,p,weights);
        for(uint32_t j=0;j<block;++j)sum+=weights[j]*x[i+j];
    }
    return sum;
}
#endif
