/* Simulated static ISA plug-in. No hardware instruction claim. */
#define GRAPHICS565_PIXEL_VECTOR 1
typedef uint16_t graphics565_u16x8_t __attribute__((vector_size(16),aligned(16),may_alias));
typedef uint32_t graphics565_u32x4_t __attribute__((vector_size(16),aligned(16),may_alias));
extern unsigned new_v1_hits;
static inline graphics565_u16x8_t new_mix(graphics565_u16x8_t x,graphics565_u16x8_t y,
                                         graphics565_u16x8_t w)
{
    ++new_v1_hits;
    graphics565_u16x8_t t=32-w;
    graphics565_u16x8_t hi=((x>>11)*t+(y>>11)*w)>>5;
    graphics565_u16x8_t mid=(((x>>5)&63)*t+((y>>5)&63)*w)>>5;
    graphics565_u16x8_t lo=((x&31)*t+(y&31)*w)>>5;
    return (hi<<11)|(mid<<5)|lo;
}
#define GFX_ISA_MIX8 new_mix
