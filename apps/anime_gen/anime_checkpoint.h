#ifndef ANIME_CHECKPOINT_H
#define ANIME_CHECKPOINT_H
#include "anime_generate.h"

typedef struct {
    const AnimeOptions *opt;
    uint32_t model,encoding_bytes;
    unsigned early_steps,early_count;
} AnimeCheckpoint;

enum {ANIME_CK_SOTE=1,ANIME_CK_ANIMA=2,ANIME_CK_ANIMA_FAST_SIX=3,
      ANIME_CK_ANIMA_PROGRESSIVE=4,ANIME_CK_ANIMA_PROJECTED=5,ANIME_CK_ANIMA_SHORT_MIXED=6,
      ANIME_CK_SOTE_MIXED=7,ANIME_CK_ANIMA_COARSE_FIRST=8};
void anime_ck_init(AnimeCheckpoint *ck,const AnimeOptions *opt,unsigned model);
unsigned anime_ck_load(const AnimeCheckpoint *ck,float *latent,unsigned count,uint32_t *rng);
void anime_ck_save(const AnimeCheckpoint *ck,unsigned step,const float *latent,unsigned count,uint32_t rng);
void anime_ck_finish(const AnimeCheckpoint *ck);

/* Optional selected-six to original-eight continuation, independent of power-loss slots. */
uint32_t anime_ck_checksum(uint32_t h,const void *data,size_t count);
const char *anime_ck_build_id(void);
int anime_refine_load(const AnimeCheckpoint *ck,float *latent,unsigned count,
                      unsigned context_rows,uint32_t context_hash);
void anime_refine_save(const AnimeCheckpoint *ck,const float *latent,unsigned count,
                       unsigned context_rows,uint32_t context_hash);
#endif
