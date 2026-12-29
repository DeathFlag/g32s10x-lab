#ifndef HUB_SIMD_H
#define HUB_SIMD_H

#if defined(HUB_DRAW_SCALAR)
#define GRAPHICS565_PIXELS_SCALAR 1
#elif defined(HUB_DRAW_VECTOR_TEST)
#define GRAPHICS565_MASK_VECTOR_TEST 1
#endif

#include "graphics565_blur.h"

static inline void hub_blend_span(uint16_t *dst,const uint16_t *src,uint16_t color,
                                  unsigned count,unsigned opacity)
{
    graphics565_blend_span_q8(dst,src,color,count,opacity);
}
#endif
