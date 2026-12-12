#ifndef STEAM_BACKDROP_H
#define STEAM_BACKDROP_H

#include "ui/core/hub_draw.h"

enum { STEAM_TILE_W=32, STEAM_TILE_H=16, STEAM_TILE_COLS=15, STEAM_TILE_ROWS=54 };
/* RGB565 is losslessly packed into tile-local palettes. */
typedef struct { uint32_t offset:18, colors:8, bits:6; } steam_tile_t;
typedef struct {
    steam_tile_t tiles[STEAM_TILE_ROWS][STEAM_TILE_COLS];
    _Alignas(16) uint16_t background[352U*1024U/2U];
} steam_backdrop_t;
/* Encode the full native 480 x 854 RGB565 chassis from the free draw slot.
 * Restoration walks native spans, independent of the logical rotation. */
unsigned steam_backdrop_save(const uint16_t *);
void steam_backdrop_copy(const hub_canvas_t *,hub_rect_t native);
#endif
