#ifndef ANIME_SPEED_H
#define ANIME_SPEED_H
#include "anime_generate.h"
#include <stddef.h>
#include <stdint.h>

typedef enum { GRID_NATIVE, GRID_PROGRESSIVE, GRID_PROJECTED, GRID_SHORT_MIXED, GRID_SOTE_MIXED, GRID_UPSCALE,
               GRID_COARSE_FIRST, GRID_FIRST_224, GRID_FIRST_192 } SamplingGrid;
enum { MODEL_SOTE=0, MODEL_ANIMA=1, MODEL_SDXS=16 };
typedef enum { SPEED_SOTE, SPEED_QUICK, SPEED_MIXED, SPEED_NATIVE, SPEED_SDXS } AnimeSpeedGroup;
enum { SPEED_HAS_SOTE=1, SPEED_HAS_ANIMA=2, SPEED_HAS_SDXS=4, SPEED_HAS_TINY=8,
       SPEED_HAS_TAEW=16, SPEED_HAS_SPD=32 };

typedef struct {
    uint16_t size;
    uint8_t group,steps,grid,decoder,tiny,fast_six;
    const char *time;
} AnimeSpeedPreset;

extern const AnimeSpeedPreset anime_speeds[];
extern const unsigned anime_speed_count;
unsigned anime_speed_model(const AnimeSpeedPreset *p);
const char *anime_speed_model_name(unsigned model);
const char *anime_speed_missing(const AnimeSpeedPreset *p,unsigned assets);
unsigned anime_speed_default(unsigned assets);
void anime_speed_label(const AnimeSpeedPreset *p,char *out,size_t length);
void anime_speed_menu_open(unsigned current,unsigned (*available)(void),void (*select)(unsigned));
void anime_speed_menu_update(void);
#endif
