#ifndef STEAM_MATERIALS_H
#define STEAM_MATERIALS_H

#include "ui/core/hub_draw.h"

/* Strides in native pixels for one logical step. A shader can walk a raster
 * without recomputing the rotation for each of its samples. */
typedef struct { int origin, dx, dy; } steam_map_t;

steam_map_t steam_map(const hub_canvas_t *);

static inline uint16_t *steam_address(const hub_canvas_t *c,const steam_map_t *map,int x,int y)
{
    return c->p+map->origin+x*map->dx+y*map->dy;
}

static inline void steam_put(const hub_canvas_t *c,const steam_map_t *map,int x,int y,
                             uint16_t color,unsigned coverage)
{
    uint16_t *p=steam_address(c,map,x,y);
    unsigned alpha=coverage*c->opacity/256U;
    *p=alpha==256?color:hub_blend(*p,color,alpha);
}

static inline uint32_t steam_mix(uint32_t a,uint32_t b,unsigned weight)
{
    unsigned inverse=256U-weight;
    unsigned rb=(((a&0xff00ff)*inverse+(b&0xff00ff)*weight)>>8)&0xff00ff;
    unsigned g=(((a&0x00ff00)*inverse+(b&0x00ff00)*weight)>>8)&0x00ff00;
    return rb|g;
}

static inline uint16_t steam_dither(uint32_t color,int x,int y)
{
    unsigned t=hub_bayer4(x,y);
    /* Scale to the full component range so the top Bayer cells cannot
     * overflow RGB565 at the champagne and enamel highlights. */
    unsigned bias=t*16U;
    unsigned r=(((color>>16)&255U)*31U+bias)/255U;
    unsigned g=(((color>>8)&255U)*63U+bias)/255U;
    unsigned b=((color&255U)*31U+bias)/255U;
    return (uint16_t)((r<<11)|(g<<5)|b);
}

static inline unsigned steam_grain(int x,int y)
{
    uint32_t n=((uint32_t)x*0x9e3779b9U)^((uint32_t)y*0x85ebca6bU);
    n^=n>>15;
    n*=0xc2b2ae35U;
    return n>>24;
}

uint32_t steam_brass(int light);
typedef enum {
    STEAM_CASE, STEAM_REGULATOR, STEAM_OBSIDIAN, STEAM_DEPRESSED, STEAM_RECESS, STEAM_PARCHMENT, STEAM_GILT
} steam_finish_t;
void steam_plate(hub_canvas_t *,hub_rect_t,int radius,steam_finish_t);
void steam_screw(hub_canvas_t *,int x,int y,int radius,unsigned turn,bool cross);
#endif
