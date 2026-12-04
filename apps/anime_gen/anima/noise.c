#include "generate.h"
#include <math.h>

/* Anima's 16-channel latent always has a multiple of 16 elements. Match the
 * CPU torch/ComfyUI stream, including its arrangement of Box-Muller pairs. */
void anima_noise(uint32_t seed,float *out,unsigned count)
{
    uint32_t mt[624];
    mt[0]=seed;
    for(unsigned i=1;i<624;i++)mt[i]=1812433253U*(mt[i-1]^(mt[i-1]>>30))+i;
    for(unsigned i=0;i<count;i++) {
        unsigned slot=i%624;
        if(slot==0)for(unsigned j=0;j<624;j++) {
            uint32_t bits=(mt[j]&0x80000000U)|(mt[(j+1)%624]&0x7fffffffU);
            mt[j]=mt[(j+397)%624]^(bits>>1)^((bits&1)?0x9908b0dfU:0);
        }
        uint32_t bits=mt[slot];
        bits^=bits>>11;bits^=(bits<<7)&0x9d2c5680U;
        bits^=(bits<<15)&0xefc60000U;bits^=bits>>18;
        out[i]=(bits&0xffffffU)*(1.0f/16777216.0f);
    }
    for(unsigned i=0;i+16<=count;i+=16)for(unsigned j=0;j<8;j++) {
        float radius=sqrtf(-2.0f*logf(1.0f-out[i+j]));
        float angle=6.283185307179586f*out[i+j+8];
        out[i+j]=radius*cosf(angle);
        out[i+j+8]=radius*sinf(angle);
    }
}
