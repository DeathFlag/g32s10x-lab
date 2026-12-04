/* Four-lane evaluation of the normal-range binary32 exponential in the SDK.
 * Coefficients and range reduction are from fdlibm/newlib ef_exp.c, converted
 * to float by Ian Lance Taylor, Cygnus Support.
 *
 * Copyright (C) 1993 by Sun Microsystems, Inc. All rights reserved.
 * Developed at SunPro, a Sun Microsystems, Inc. business.
 * Permission to use, copy, modify, and distribute this software is freely
 * granted, provided that this notice is preserved.
 */
#ifndef ANIME_EXP_AIE_H
#define ANIME_EXP_AIE_H
#include <riscv_aie.h>

static inline aie_vfloat32_t an_splat(float x)
{
    return (aie_vfloat32_t){x,x,x,x};
}

static inline void an_exp_four(const float *scores,float high,float result[4])
{
    const aie_vuint32_t abs_mask={0x7fffffff,0x7fffffff,0x7fffffff,0x7fffffff};
    aie_vfloat32_t x;
    __builtin_memcpy(&x,scores,16);
    x=_aie_fsubw(x,an_splat(high));
    aie_vuint32_t mag=(aie_vuint32_t)x&abs_mask;
    /* Outside this interval the library handles subnormal results, NaNs
     * and infinities. Conversion to a signed exponent stays in range. */
    if((mag[0]>0x42a00000U) || (mag[1]>0x42a00000U) ||
       (mag[2]>0x42a00000U) || (mag[3]>0x42a00000U)){
        for(unsigned i=0;i<4;i++)result[i]=an_exp(x[i]);
        return;
    }
    aie_vuint32_t sign=(aie_vuint32_t)x&~abs_mask;
    aie_vfloat32_t half=(aie_vfloat32_t)(sign|(aie_vuint32_t)an_splat(.5f));
    aie_vint32_t k=_aie_ftruncsw(_aie_faddw(_aie_fmulw(x,an_splat(1.4426950216f)),half));
    aie_vint32_t small=(aie_vint32_t)(mag<=0x3eb17218U);
    aie_vint32_t first=(aie_vint32_t)(mag<0x3f851592U);
    aie_vint32_t unit=(aie_vint32_t){1,1,1,1}|((aie_vint32_t)sign>>31);
    k=((k&~first)|(unit&first))&~small;
    aie_vfloat32_t factor=_aie_ffsiw(k);
    aie_vfloat32_t hi=_aie_fsubw(x,_aie_fmulw(factor,an_splat(.69313812256f)));
    aie_vfloat32_t lo=_aie_fmulw(factor,an_splat(9.0580006145e-6f));
    aie_vfloat32_t reduced=_aie_fsubw(hi,lo),t=_aie_fmulw(reduced,reduced);
    aie_vfloat32_t p=_aie_fsubw(_aie_fmulw(t,an_splat(4.1381369442e-8f)),an_splat(1.6533901999e-6f));
    p=_aie_faddw(_aie_fmulw(t,p),an_splat(6.6137559770e-5f));
    p=_aie_fsubw(_aie_fmulw(t,p),an_splat(2.7777778450e-3f));
    p=_aie_faddw(_aie_fmulw(t,p),an_splat(.16666667163f));
    aie_vfloat32_t c=_aie_fsubw(reduced,_aie_fmulw(t,p));
    aie_vfloat32_t num=_aie_fmulw(reduced,c),den=_aie_fsubw(an_splat(2.f),c),quot;
    for(unsigned i=0;i<4;i++)quot[i]=num[i]/den[i];
    aie_vfloat32_t y=_aie_fsubw(an_splat(1.f),_aie_fsubw(_aie_fsubw(lo,quot),hi));
    aie_vuint32_t bits=(aie_vuint32_t)y+((aie_vuint32_t)k<<23);
    aie_vuint32_t tiny=(aie_vuint32_t)(mag<0x34000000U);
    bits=(bits&~tiny)|((aie_vuint32_t)_aie_faddw(an_splat(1.f),x)&tiny);
    __builtin_memcpy(result,&bits,16);
}
#endif
