#ifndef HUB_THEME_BALL_H
#define HUB_THEME_BALL_H
#include <stdint.h>
#include <stdlib.h>
/* Inlined in the pixel-format adapter: no per-pixel virtual dispatch. */
static inline uint32_t hub_theme_ball_color(int x,int y,int radius)
{
    int d=x*x+y*y;
    uint32_t col=d>(radius-2)*(radius-2)?0xe2ea36:0x202c29;
    if(abs(x)+abs(y)<12&&abs(x)+abs(y)>8)col=0xe2ea36;
    return col;
}
#endif
