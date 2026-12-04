#ifndef ANIME_MODEL_H
#define ANIME_MODEL_H
#include <stddef.h>
#include <stdint.h>

enum { ANIME_F32=1, ANIME_Q8=2, ANIME_BF16=3, ANIME_PANELS=4 };

typedef struct {
    char name[128];
    uint32_t type, ndim, dim[4], offset, bytes, scales, convolution, reserved[6];
} AnimeWeight;

typedef struct {
    int fd;
    uint32_t count, size, source_size, source_stamp;
    AnimeWeight *entries;
    uint64_t bytes_read;
    void *fat_index;
    struct AnimeBf16Int8 *bf16_int8;
    /* Zero means unknown; ANQ file positions are below INT32_MAX. */
    uint32_t next_read_offset_plus_one;
#ifdef ANIMA_PROMPT_PERSIST
    void *observer;
    void (*observe)(void *,uint32_t,const void *,size_t);
#endif
} AnimeModel;

typedef struct {
    AnimeModel *model;
    uint8_t *buffer;
    uint32_t offset, length, loaded;
    int failed;
} AnPanelRead;
void an_panel_read_during(AnPanelRead *next,unsigned positions,unsigned rows,unsigned depth);
#ifdef ANIME_TNPU
void *anime_fat_index(int fd,unsigned reserve);
void anime_fat_unindex(int fd,void *index);
#endif

int anime_model_open(AnimeModel *model, const char *path);
void anime_model_close(AnimeModel *model);
const AnimeWeight *anime_weight(const AnimeModel *model, const char *name);
int anime_read(AnimeModel *model, uint32_t offset, void *dst, size_t bytes);
int anime_tokenize(const char *table_path, const char *prompt, uint16_t ids[77]);
#endif
