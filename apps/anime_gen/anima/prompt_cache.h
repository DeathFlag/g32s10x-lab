#ifndef ANIMA_PROMPT_CACHE_H
#define ANIMA_PROMPT_CACHE_H
#include "anime_generate.h"
#include "anime_ops.h"

typedef struct AnimaTextMedia AnimaTextMedia;
enum { ANIMA_PROMPT_SLOTS = 16 };

typedef struct {
    char *prompt;
    unsigned rows,slot;
    AnimaTextPrecision precision;
    uint32_t checksum;
} AnimaPromptEntry;

typedef struct AnimaPromptCache {
    AnimaTextMedia *media;
    char directory[146];
    /* Most recently used entry first. Slot IDs keep the SD payloads in place. */
    AnimaPromptEntry entries[ANIMA_PROMPT_SLOTS];
    unsigned count,spare;
#ifdef ANIMA_PROMPT_PERSIST
    struct AnimaPromptIdentity *identity;
#endif
} AnimaPromptCache;

AnImage *anima_prompt_load(AnimaPromptCache *cache,const AnimeOptions *opt,AnRun *run,uint32_t *context_hash);
void anima_prompt_store(AnimaPromptCache *cache,const AnimeOptions *opt,const AnImage *image);
void anima_prompt_cache_close(AnimaPromptCache *cache);

/* One renderer owns a cache. The board tracks writes to the exact text-model
 * sectors while it is mounted. Each operation also checks the file mappings. */
int anima_text_media_prepare(AnimaTextMedia **state,const char *directory);
int anima_mixed_media_prepare(AnimaTextMedia **state,const char *directory);
int anima_projection_media_prepare(AnimaTextMedia **state,const char *directory);
int anima_text_media_intact(AnimaTextMedia *state);
void anima_text_media_close(AnimaTextMedia *state);
#ifdef ANIME_TNPU
void anima_text_media_changed(void);
void anima_mixed_media_changed(void);
#endif
#endif
