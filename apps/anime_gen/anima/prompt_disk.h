#ifndef ANIMA_PROMPT_DISK_H
#define ANIMA_PROMPT_DISK_H
#include "prompt_cache.h"

#ifdef ANIMA_PROMPT_PERSIST
void anima_identity_close(AnimaPromptCache *cache);
void anima_identity_watch(AnimaPromptCache *cache,AnimeModel *model,unsigned file);
void anima_identity_end_capture(AnimaPromptCache *cache);
int anima_identity_key(AnimaPromptCache *cache,const AnimeOptions *opt,uint8_t common[32],uint8_t rows[32]);
AnImage *anima_disk_prompt_load(AnimaPromptCache *cache,const AnimeOptions *opt,AnRun *r,uint32_t *hash);
void anima_disk_prompt_store(AnimaPromptCache *cache,const AnimeOptions *opt,const AnImage *image);
#else
static inline void anima_identity_close(AnimaPromptCache *c){(void)c;}
static inline void anima_identity_watch(AnimaPromptCache *c,AnimeModel *m,unsigned f){(void)c;(void)m;(void)f;}
static inline void anima_identity_end_capture(AnimaPromptCache *c){(void)c;}
static inline AnImage *anima_disk_prompt_load(AnimaPromptCache *c,const AnimeOptions *o,AnRun *r,uint32_t *h)
{(void)c;(void)o;(void)r;(void)h;return NULL;}
static inline void anima_disk_prompt_store(AnimaPromptCache *c,const AnimeOptions *o,const AnImage *i)
{(void)c;(void)o;(void)i;}
#endif
#endif
