#ifndef ANIMA_MIXED_CACHE_H
#define ANIMA_MIXED_CACHE_H
#include "prompt_cache.h"

enum { ANIMA_MIX_SECOND, ANIMA_MIX_THIRD, ANIMA_MIX_FINAL, ANIMA_MIX_SLOTS };
typedef struct {
    char *prompt;
    uint32_t seed,context_hash,checksum;
    unsigned rows,steps,bank;
} AnimaMixedEntry;
/* Only this live board session can authorize a file. Actual model-file sectors
 * and FAT mappings are watched, and the saved payload is checked on every use. */
typedef struct AnimaMixedCache {
    AnimaTextMedia *media;
    AnimaMixedEntry entry[ANIMA_MIX_SLOTS];
    char directory[146];
    uint32_t spectral_identity;
} AnimaMixedCache;

void anima_mixed_cache_close(AnimaMixedCache *cache);
int anima_mixed_cache_prepare(AnimaMixedCache *cache,const AnimeOptions *opt,uint32_t spectral_identity,AnimaMixedStats *stats);
unsigned anima_mixed_cache_load(AnimaMixedCache *cache,const AnimeOptions *opt,unsigned rows,uint32_t context_hash,
                                unsigned start,float *spare,AnimaMixedStats *stats);
void anima_mixed_cache_save(AnimaMixedCache *cache,unsigned slot,const AnimeOptions *opt,unsigned rows,
                           uint32_t context_hash,const float *latent,AnimaMixedStats *stats);
#endif
