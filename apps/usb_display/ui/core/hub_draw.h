#ifndef HUB_DRAW_H
#define HUB_DRAW_H
#include "hub_ui.h"
typedef struct { const hub_ui_t *s; uint16_t *p; int w,h,x0,y0,x1,y1; unsigned opacity; } hub_canvas_t;
static inline int hub_clampi(int v,int lo,int hi){return v<lo?lo:v>hi?hi:v;}
static inline uint16_t hub_color(const hub_ui_t *s, uint32_t c)
{
    unsigned r=((c>>16)&255)*s->brightness/100;
    unsigned g=((c>>8)&255)*s->brightness/100;
    unsigned b=(c&255)*s->brightness/100;
    return (uint16_t)(((r>>3)<<11)|((g>>2)<<5)|(b>>3));
}
static inline uint16_t hub_blend(uint16_t a,uint16_t b,unsigned alpha)
{
    unsigned t=(alpha+4)/8;if(t>32)t=32;
    unsigned rb=(((a&0xf81f)*(32-t)+(b&0xf81f)*t)>>5)&0xf81f;
    unsigned g=(((a&0x07e0)*(32-t)+(b&0x07e0)*t)>>5)&0x07e0;
    return (uint16_t)(rb|g);
}

void hub_pixel(hub_canvas_t*,int,int,uint32_t);
void hub_rect_alpha(hub_canvas_t*,int,int,int,int,uint32_t,unsigned);
void hub_rect(hub_canvas_t*,int,int,int,int,uint32_t);
void hub_line(hub_canvas_t*,int,int,int,int,uint32_t);
void hub_circle(hub_canvas_t*,int,int,int,uint32_t);
void hub_text(hub_canvas_t*,int,int,const char*,int,uint32_t);
void hub_chinese(hub_canvas_t*,int,int,const char*,uint32_t);
void hub_cached_background(hub_canvas_t*,const uint16_t*,uint32_t,unsigned);
#endif
