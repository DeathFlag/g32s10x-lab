#ifndef ANIMA_DIT_H
#define ANIMA_DIT_H
#include "dense.h"
/* Text conditioning is constant across Euler steps. Each layer owns a pair
 * of normalized keys and unchanged values in the current job's scratch. */
typedef struct AnimaTextCache {
    AnImage *layer[28][2];
    unsigned hits,stored;
    int full;
} AnimaTextCache;
int anima_dit_step(AnRun *run,const char *dir,const float *latent,unsigned side,float sigma,
                   const AnImage *condition,float *velocity,uint64_t *weight_bytes);
#ifdef ANIME_TNPU
int anima_compare_attention(AnRun *run,const char *dir,const float *latent,unsigned side,const AnImage *condition);
int anima_compare_state(AnRun *run,const char *dir,const float *latent,unsigned side,const AnImage *condition);
int anima_compare_input(AnRun *run,const char *dir,const float *latent,unsigned side,const AnImage *condition);
int anima_compare_dit(AnRun *run,const char *dir,const float *latent,unsigned side,const AnImage *condition);
#endif
#endif
