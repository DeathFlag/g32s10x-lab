#ifndef ANIME_STYLE_H
#define ANIME_STYLE_H
#include <stddef.h>
enum { ANIMA_STYLE_DEFAULT, ANIMA_STYLE_COOL, ANIMA_STYLE_CINEMATIC, ANIMA_STYLE_ACADEMY, ANIMA_STYLE_WATERCOLOR, ANIMA_STYLE_POSTER, ANIMA_STYLE_COUNT };
const char *anime_style_label(unsigned style);
unsigned anime_style_command(const char **subject);
int anime_style_apply(unsigned style,char *prompt,size_t capacity);
#endif
