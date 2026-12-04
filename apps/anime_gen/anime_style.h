#ifndef ANIME_STYLE_H
#define ANIME_STYLE_H
#include <stddef.h>
enum { ANIMA_STYLE_DEFAULT, ANIMA_STYLE_COOL, ANIMA_STYLE_CINEMATIC, ANIMA_STYLE_ACADEMY, ANIMA_STYLE_WATERCOLOR, ANIMA_STYLE_POSTER, ANIMA_STYLE_SHARP, ANIMA_STYLE_COUNT };
enum {
    ANIME_AVOID_CUTE=1, ANIME_AVOID_ROUND_FACE=2, ANIME_AVOID_BIG_EYES=4,
    ANIME_AVOID_SMILE=8, ANIME_AVOID_BUSY_BACKGROUND=16, ANIME_AVOID_SOFT_PAINT=32,
    ANIME_AVOID_WARM=64, ANIME_AVOID_PEOPLE=128
};
const char *anime_style_label(unsigned style);
unsigned anime_style_command(const char **subject);
int anime_style_apply(unsigned style,char *prompt,size_t capacity);
int anima_style_prompt(const char *root,const char *input,unsigned style,char *output,unsigned capacity);
int anime_compose_prompt(const char *root,const char *input,unsigned *style,unsigned exclude,int keep_style,
                         char *output,unsigned capacity,unsigned *unmapped);
#endif
