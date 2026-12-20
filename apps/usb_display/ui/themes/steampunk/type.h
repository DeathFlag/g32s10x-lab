#ifndef STEAM_TYPE_H
#define STEAM_TYPE_H

#include "ui/core/hub_draw.h"

/* The two engraved cuts share a baseline within each size. Rotation is a
 * clockwise Q16 turn about the center of the entire inscription. */
void steam_engrave(hub_canvas_t *,int x,int y,const char *,int height,int tracking,
                   unsigned turn,uint32_t color);
void steam_roman(hub_canvas_t *,int x,int y,const char *,int height,unsigned turn);
int steam_caption(hub_canvas_t *, int x, int cy, const char *key, uint32_t color);
int steam_reading(hub_canvas_t *, int x, int cy, const char *text, uint32_t color);
#endif
