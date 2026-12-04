#ifndef ANIME_UPSCALE_H
#define ANIME_UPSCALE_H
#include <stdint.h>

/* y is counted from the top. A native BMP writer requests BGR; the CNN reads RGB. */
typedef int (*AnimeByteRow)(void *context,unsigned y,uint8_t *row);
int anime_bmp_rows(const char *path,unsigned width,unsigned height,AnimeByteRow bgr,void *context);
int anime_upscale_512(const char *path,unsigned side,AnimeByteRow rgb,void *context);
int anime_upscale_existing(const char *source,const char *output);
#endif
