#ifndef HUB_SIMD_H
#define HUB_SIMD_H

#include <stdint.h>
#include <string.h>

/* Each operation is bounded to one short RAM span. The audio worker remains
 * preemptible between spans, and these helpers never touch peripheral memory. */
#if !defined(HUB_DRAW_SCALAR) && defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
#include <riscv_aie.h>
#define HUB_DRAW_VECTOR 1
typedef aie_vuint16_t hub_vec16_t __attribute__((aligned(16), may_alias));
typedef aie_vuint32_t hub_vec32_t __attribute__((aligned(16), may_alias));
#elif defined(HUB_DRAW_VECTOR_TEST)
#define HUB_DRAW_VECTOR 1
typedef uint16_t hub_vec16_t __attribute__((vector_size(16), aligned(16), may_alias));
typedef uint32_t hub_vec32_t __attribute__((vector_size(16), aligned(16), may_alias));
#endif

#ifdef HUB_DRAW_VECTOR
static inline hub_vec16_t hub_splat16(unsigned value)
{
    const uint16_t v = (uint16_t)value;
    return (hub_vec16_t){v,v,v,v,v,v,v,v};
}

static inline hub_vec16_t hub_vector_blend_lanes(hub_vec16_t a, hub_vec16_t b, hub_vec16_t t)
{
    hub_vec16_t inverse = hub_splat16(32)-t;
    hub_vec16_t red = (((a>>11)*inverse+(b>>11)*t)>>5)<<11;
    hub_vec16_t green = ((((a>>5)&63)*inverse+((b>>5)&63)*t)>>5)<<5;
    hub_vec16_t blue = (((a&31)*inverse+(b&31)*t)>>5);
    return red|green|blue;
}

static inline hub_vec16_t hub_vector_blend(hub_vec16_t a, hub_vec16_t b, unsigned alpha)
{
    return hub_vector_blend_lanes(a,b,hub_splat16(alpha));
}
#endif

static inline uint16_t hub_span_mix(uint16_t a, uint16_t b, unsigned t)
{
    unsigned rb = (((a&0xf81f)*(32-t)+(b&0xf81f)*t)>>5)&0xf81f;
    unsigned g = (((a&0x07e0)*(32-t)+(b&0x07e0)*t)>>5)&0x07e0;
    return (uint16_t)(rb|g);
}

/* NULL source selects a solid color. Input/output identity is supported. */
static inline void hub_blend_span(uint16_t *dst, const uint16_t *src,
                                  uint16_t color, unsigned count, unsigned opacity)
{
    unsigned alpha = (opacity+4)/8;
    if(alpha>32)alpha=32;
    if(!alpha)return;
#ifdef HUB_DRAW_VECTOR
    while(count && ((uintptr_t)dst&15U)){
        *dst=hub_span_mix(*dst,src?*src++:color,alpha);
        dst++;count--;
    }
    if(!src || !((uintptr_t)src&15U)){
        hub_vec16_t solid=hub_splat16(color);
        while(count>=8){
            hub_vec16_t input=src?*(const hub_vec16_t*)src:solid;
            hub_vec16_t *output=(hub_vec16_t*)dst;
            *output=alpha==32?input:hub_vector_blend(*output,input,alpha);
            if(src)src+=8;
            dst+=8;count-=8;
        }
    }
#endif
    while(count--){
        uint16_t input=src?*src++:color;
        *dst=alpha==32?input:hub_span_mix(*dst,input,alpha);
        dst++;
    }
}
#endif
