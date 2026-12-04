#ifndef ANIME_TEXT_PREPARED_H
#define ANIME_TEXT_PREPARED_H
#include "anime_model.h"

struct AnimaTextMedia;
typedef struct AnimeTextCache {
    struct AnimaTextMedia *media;
    struct { uint32_t *digest; unsigned groups; int repair; } source[2];
} AnimeTextCache;

/* Group digests come from the actual BF16 projections on this mount. They
 * stay in memory and are discarded when either text model is changed. */
typedef struct AnimeTextPrepared {
    AnimeModel file;
    struct AnimeTextIndex *index;
    AnimeTextCache *cache;
    unsigned component,count;
} AnimeTextPrepared;

int anime_text_cache_prepare(AnimeTextCache *cache,const char *directory);
void anime_text_cache_close(AnimeTextCache *cache);
int anime_text_prepare_files(AnimeTextCache *cache,const char *directory);
int anime_text_prepared_open(AnimeTextPrepared *p,AnimeTextCache *cache,unsigned component,
                             const char *directory,const AnimeModel *source);
void anime_text_prepared_close(AnimeTextPrepared *p);
int anime_text_prepared_read(AnimeTextPrepared *p,unsigned entry,unsigned row,unsigned depth,uint8_t *block);
void anime_text_prepared_learn(AnimeTextPrepared *p,unsigned entry,unsigned row,unsigned depth,
                               const float *scales,const uint8_t *panel);
#endif
