#ifndef ANIME_MATH_H
#define ANIME_MATH_H
#include "anime_model.h"
#include <string.h>
#include <math.h>

/* One lookup workspace per text encode. Equal BF16 mantissas share a table
 * across power-of-two scales, including the packer's nearest-even tie cases. */
typedef struct AnimeBf16Int8 {
    uint8_t magnitudes[128][1024],ready[128];
    uint32_t matrices;
    unsigned use_panels,panel_matrices,panel_groups,panel_fallbacks;
    uint64_t reused_input_bytes;
    struct AnimeTextPrepared *prepared;
    unsigned prepared_groups,prepared_misses;
    uint64_t prepared_bytes;
} AnimeBf16Int8;
int anime_bf16_int8_row(AnimeBf16Int8 *table,const uint16_t *source,int8_t *out,unsigned width,float *scale);

/* The SDK libm exposes the IEEE core separately from its errno wrapper. */
static inline float an_exp(float x)
{
#ifdef ANIME_TNPU
    extern float __ieee754_expf(float);
    return __ieee754_expf(x);
#else
    return expf(x);
#endif
}
static inline float an_max(float a,float b)
{
#if defined(__riscv_flen) && __riscv_flen >= 32
    float v;
    __asm__("fmax.s %0,%1,%2":"=f"(v):"f"(a),"f"(b));
    return v;
#else
    return fmaxf(a,b);
#endif
}

/* The original Q8 quantizer rounds the positive FP32 product before adding
 * half a bin. A fused operation can otherwise change a probability code. */
static inline int8_t an_probability_q8(float probability,float gain)
{
#if defined(__GNUC__) && !defined(__clang__) && __GNUC__ >= 12
    float product=__builtin_assoc_barrier(probability*gain);
#else
    volatile float product=probability*gain;
#endif
    int code=(int)(product+.5f);
    return (int8_t)(code>127?127:code);
}

uint16_t anime_half(float x);
float anime_float(uint16_t h);
/* IEEE round-to-nearest-even for normal finite inputs. The conversion
 * functions also handle signed zero, subnormals, infinities and NaNs. */
static inline uint16_t an_half(float value)
{
    uint32_t u;
    __builtin_memcpy(&u,&value,sizeof(u));
    uint32_t mag=u&0x7fffffffU;
    if(mag>=0x38800000U && mag<0x47800000U){
        uint32_t rounded=mag+0xfffU+((mag>>13)&1U);
        return (uint16_t)(((u>>16)&0x8000U)|((rounded>>13)-0x1c000U));
    }
    return anime_half(value);
}
static inline float an_float(uint16_t h)
{
    unsigned mag=h&0x7fffU;
    if(mag && (mag<0x400 || mag>=0x7c00))return anime_float(h);
    uint32_t bits=(uint32_t)(h&0x8000U)<<16;
    if(mag)bits|=(mag<<13)+0x38000000U;
    float value;
    __builtin_memcpy(&value,&bits,sizeof(value));return value;
}
void anime_quantize(const float *x, int8_t *q, unsigned width, float *scale);
void an_quant_scaled(const float *x,int8_t *q,unsigned width,float gain);
int an_quant_aie_check(void);
int an_exp_aie_check(void);
int an_half_aie_check(void);
enum { AN_HALF_STOCK, AN_HALF_AUTO, AN_HALF_CHECKED };
void an_tune_ordered_half(void);
int an_half_allow(int policy);
unsigned an_half_mask(void);
unsigned an_half_checked(void);
unsigned an_half_calls(void);
void an_pack_scaled_half(const float *input,uint16_t *out,unsigned n,float gain);
int an_silu_aie_check(void);
unsigned an_round_activated_row(float *values,unsigned count,int silu);
unsigned an_native_expand_usage(void);
void an_unpack_half(const uint16_t *input,float *out,unsigned n);
void an_pack_half(const float *input,uint16_t *out,unsigned n);
void an_accumulate_scaled(float *acc,const int32_t *dot,float gain,const float *weights,unsigned n);
/* The TNPU groups consecutive eights of output channels before position. */
void an_accumulate_panel(float *acc,const int32_t *raw,const int32_t *correction,
                         const float *gain,const float *weights,unsigned n,unsigned padded,unsigned rows);
void an_pack_panel_rows(const float *acc,unsigned positions,unsigned channels,unsigned first,
                        unsigned count,uint16_t *output,unsigned stride);
void an_add_gated_half(float *state,const uint16_t *delta,const float *gate,unsigned n);
void an_modulate_half(const float *state,uint16_t *out,unsigned n,float mean,float inv,
                      const float *scale,const float *bias);
float an_attention_scores(const int32_t *dots,float query_scale,const float *key_scale,
                          float inverse,float *scores,unsigned n);
float an_softmax_codes(const float *scores,int8_t *codes,unsigned n,float high,float gain,float sum);
int anime_qgemm(const int8_t *input,const int8_t *weights,int32_t *output,
                unsigned positions,unsigned rows,unsigned depth);
int anime_wide_gemm(const int8_t *input,const int8_t *weights,int32_t *output,
                    unsigned positions,unsigned rows,unsigned depth);
int anime_vector(AnimeModel *model,const char *name,float *result,unsigned size);
int anime_linear(AnimeModel *model,const char *prefix,const float *input,float *result,
                 unsigned positions,unsigned depth,unsigned rows);
int anime_layernorm(AnimeModel *model,const char *prefix,const float *x,float *y,
                    unsigned positions,unsigned width,float epsilon);
int anime_clip(AnimeModel *model,const uint16_t ids[77],float *condition);
#endif
