#include "type.h"
#include "materials.h"
#include <stdlib.h>
#include <string.h>

typedef struct { uint16_t offset; uint8_t width; } steam_glyph_t;
#include "type_data.h"

typedef struct {
    int height;
    const char *chars;
    const steam_glyph_t *glyphs;
    const uint8_t *coverage;
} steam_cut_t;

static const steam_cut_t dial={DIAL_HEIGHT,DIAL_chars,DIAL_glyphs,DIAL_coverage};
static const steam_cut_t caption={CAPTION_HEIGHT,CAPTION_chars,CAPTION_glyphs,CAPTION_coverage};

static const steam_glyph_t *find_glyph(const steam_cut_t *cut,char ch)
{
    const char *entry=strchr(cut->chars,ch);
    return entry?&cut->glyphs[entry-cut->chars]:NULL;
}

static int glyph_width(const steam_cut_t *cut,const steam_glyph_t *glyph,int h,int width_q8)
{
    int width=glyph?(glyph->width*h+cut->height/2)/cut->height:h/3;
    return (width*width_q8+128)/256;
}

static unsigned sample(const uint8_t *ink,int x,int y,int w,int h)
{
    if((unsigned)x>=(unsigned)w||(unsigned)y>=(unsigned)h)return 0;
    int i=y*w+x;
    return (ink[i/2]>>(i&1?0:4))&15U;
}

static void engrave_glyph(hub_canvas_t *c,const steam_map_t *map,const steam_cut_t *cut,
                          const steam_glyph_t *glyph,int cx,int cy,int w,int h,
                          int sin,int cos,uint16_t color)
{
    if(w<=0)return;
    int half_w=(w*abs(cos)+h*abs(sin)+65535)/65536+1;
    int half_h=(w*abs(sin)+h*abs(cos)+65535)/65536+1;
    int left=hub_clampi(cx/256-half_w,c->x0,c->x1),right=hub_clampi(cx/256+half_w+1,c->x0,c->x1);
    int top=hub_clampi(cy/256-half_h,c->y0,c->y1),bottom=hub_clampi(cy/256+half_h+1,c->y0,c->y1);
    const uint8_t *ink=cut->coverage+glyph->offset;
    int gw=glyph->width,gh=cut->height;
    int sx=(gw*4096)/w,sy=(gh*4096)/h;
    /* Pixel-center bilinear lookup in the four-bit coverage field. */
    for(int y=top;y<bottom;y++)for(int x=left;x<right;x++){
        int dx=x*256-cx,dy=y*256-cy;
        int u=((dx*cos+dy*sin)/32768)*sx/4096+(gw-1)*128;
        int v=((-dx*sin+dy*cos)/32768)*sy/4096+(gh-1)*128;
        int ix=u>>8,iy=v>>8;
        if(ix< -1||ix>=gw||iy< -1||iy>=gh)continue;
        unsigned a=(unsigned)(u&255),b=(unsigned)(v&255);
        unsigned hi=sample(ink,ix,iy,gw,gh)*(256U-a)+sample(ink,ix+1,iy,gw,gh)*a;
        unsigned lo=sample(ink,ix,iy+1,gw,gh)*(256U-a)+sample(ink,ix+1,iy+1,gw,gh)*a;
        unsigned coverage=(hi*(256U-b)+lo*b+1920U)/3840U;
        if(coverage)steam_put(c,map,x,y,color,coverage);
    }
}

static void engrave(hub_canvas_t *c,const steam_cut_t *cut,int x,int y,const char *text,int height,int tracking,int width_q8,
                   unsigned turn,uint32_t color)
{
    if(!*text||!c->opacity)return;
    int width=-tracking;
    for(const char *p=text;*p;p++)
        width+=glyph_width(cut,find_glyph(cut,*p),height,width_q8)+tracking;
    int displacement=-width*128;
    int sin=hub_sin_q15(turn),cos=hub_sin_q15(turn+16384U);
    steam_map_t map=steam_map(c);
    uint16_t ink=hub_color(c->s,color);
    for(const char *p=text;*p;p++){
        const steam_glyph_t *glyph=find_glyph(cut,*p);
        int w=glyph_width(cut,glyph,height,width_q8);
        if(glyph){
            int center=displacement+w*128;
            int cx=x*256+center*cos/32768;
            int cy=y*256+center*sin/32768;
            engrave_glyph(c,&map,cut,glyph,cx,cy,w,height,sin,cos,ink);
        }
        displacement+=(w+tracking)*256;
    }
}

void steam_engrave(hub_canvas_t *c,int x,int y,const char *text,int height,int tracking,
                   unsigned turn,uint32_t color)
{
    engrave(c,height<=17?&caption:&dial,x,y,text,height,tracking,256,turn,color);
}

void steam_roman(hub_canvas_t *c,int x,int y,const char *digits,int height,unsigned turn)
{
    engrave(c,&dial,x,y,digits,height,-1,171,turn,0x251b15);
}

#include "assets/steam_photo_data.h"
#include "layout.h"

int steam_caption(hub_canvas_t *canvas, int x, int cy, const char *key, uint32_t color)
{
    for (unsigned i = 0; i < sizeof(steam_labels)/sizeof(steam_labels[0]); ++i) {
        const steam_mask_t *g = &steam_labels[i];
        if (strcmp(key, g->key)) continue;
        int y = cy - g->h/2;
        hub_canvas_t c = *canvas;
        if (steam_clip(&c, (hub_rect_t){x, y, g->w, g->h})) {
            steam_map_t map = steam_map(&c);
            uint16_t ink = hub_color(c.s, color);
            for (int row = c.y0; row < c.y1; ++row) {
                const uint8_t *a = steam_masks + g->offset + (row-y)*g->w;
                for (int col = c.x0; col < c.x1; ++col)
                    if (a[col-x]) steam_put(&c, &map, col, row, ink, a[col-x]+1U);
            }
        }
        return x+g->w;
    }
    return x;
}

int steam_reading(hub_canvas_t *c, int x, int cy, const char *text, uint32_t color)
{
    while (*text) x = steam_caption(c, x, cy, (char[]){*text++, 0}, color);
    return x;
}
