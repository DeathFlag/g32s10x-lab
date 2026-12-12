#include "hub_glass.h"
#include "ui/core/hub_simd.h"
#include <stdlib.h>
/* Mobile-style material: area-filter before reducing, a broad Gaussian-like
 * blur, then bilinear reconstruction. RGB888 intermediates avoid repeated
 * RGB565 rounding. Only the final composite is quantized (with fixed dither).
 * Padding samples beyond the card, avoiding a smeared/clamped border. */
#define FROST_PAD 12
#define FROST_RADIUS 4
#define FROST_W 168
#define FROST_H 152
/* Settings and the native video thumbnail reuse the same scratch sequentially. */
#define FROST_PIXELS (HUB_BACK_W*HUB_BACK_H)
#define FROST_ROW_W 560
static uint32_t frost_a[FROST_PIXELS],frost_b[FROST_PIXELS];
static uint32_t frost_rows[2][FROST_ROW_W];
static uint32_t unpack565(uint16_t v)
{
    unsigned r=v>>11,g=(v>>5)&63,b=v&31;
    return (((r<<3)|(r>>2))<<16)|(((g<<2)|(g>>4))<<8)|((b<<3)|(b>>2));
}
static uint32_t lerp_rgb8(uint32_t a,uint32_t b,unsigned t)
{
    unsigned rb=((((a&0xff00ff)*(8-t)+(b&0xff00ff)*t)>>3)&0xff00ff);
    unsigned g=((((a&0x00ff00)*(8-t)+(b&0x00ff00)*t)>>3)&0x00ff00);
    return rb|g;
}
static uint32_t mix_rgb(uint32_t a,uint32_t b,unsigned alpha)
{
    unsigned rb=((((a&0xff00ff)*(256-alpha)+(b&0xff00ff)*alpha)>>8)&0xff00ff);
    unsigned g=((((a&0x00ff00)*(256-alpha)+(b&0x00ff00)*alpha)>>8)&0x00ff00);
    return rb|g;
}
static uint16_t quantize565(uint32_t rgb,int x,int y)
{
    /* Stationary ordered dithering prevents RGB565 contour bands; no temporal
     * noise, no bright grain on top of the foreground controls or labels. */
    unsigned d=hub_bayer4(x,y);
    unsigned r=(((rgb>>16)&255)+(d>>1))>>3,g=(((rgb>>8)&255)+(d>>2))>>2,b=((rgb&255)+(d>>1))>>3;
    return (uint16_t)(((r>31?31:r)<<11)|((g>63?63:g)<<5)|(b>31?31:b));
}
static void blur_axis(const uint32_t *src,uint32_t *dst,int w,int h,bool vertical,int radius)
{
#ifdef HUB_DRAW_VECTOR
    if(vertical){
        /* Four independent columns, RGB888 running sums with exact division.
         * memcpy permits the quarter-image's unaligned row strides. */
        hub_vec32_t round=radius==4?(hub_vec32_t){4,4,4,4}:(hub_vec32_t){5,5,5,5};
        hub_vec32_t reciprocal=radius==4?(hub_vec32_t){7282,7282,7282,7282}:(hub_vec32_t){5958,5958,5958,5958};
        int x=0;
        for(;x+4<=w;x+=4){
            hub_vec32_t r={0},g={0},b={0};
            for(int k=-radius;k<=radius;k++){
                hub_vec32_t v;__builtin_memcpy(&v,src+hub_clampi(k,0,h-1)*w+x,16);
                r+=(v>>16)&255;g+=(v>>8)&255;b+=v&255;
            }
            for(int y=0;y<h;y++){
                hub_vec32_t value=((((r+round)*reciprocal)>>16)<<16)|
                    ((((g+round)*reciprocal)>>16)<<8)|(((b+round)*reciprocal)>>16);
                __builtin_memcpy(dst+y*w+x,&value,16);
                hub_vec32_t old,next;
                __builtin_memcpy(&old,src+hub_clampi(y-radius,0,h-1)*w+x,16);
                __builtin_memcpy(&next,src+hub_clampi(y+radius+1,0,h-1)*w+x,16);
                r+=((next>>16)&255)-((old>>16)&255);
                g+=((next>>8)&255)-((old>>8)&255);b+=(next&255)-(old&255);
            }
        }
        /* The same scalar kernel handles up to three remaining columns. */
        if(x==w)return;
        for(int column=x;column<w;column++){
            unsigned r=0,g=0,b=0;
            for(int k=-radius;k<=radius;k++){
                uint32_t v=src[hub_clampi(k,0,h-1)*w+column];r+=(v>>16)&255;g+=(v>>8)&255;b+=v&255;
            }
            for(int y=0;y<h;y++){
                unsigned divisor=2U*(unsigned)radius+1U;
                dst[y*w+column]=(((r+(unsigned)radius)/divisor)<<16)|(((g+(unsigned)radius)/divisor)<<8)|((b+(unsigned)radius)/divisor);
                uint32_t old=src[hub_clampi(y-radius,0,h-1)*w+column],next=src[hub_clampi(y+radius+1,0,h-1)*w+column];
                r+=((next>>16)&255)-((old>>16)&255);g+=((next>>8)&255)-((old>>8)&255);b+=(next&255)-(old&255);
            }
        }
        return;
    }
#endif
    int lines=vertical?w:h,len=vertical?h:w,step=vertical?w:1;
    for(int hub_line=0;hub_line<lines;hub_line++){
        int origin=vertical?hub_line:hub_line*w;unsigned r=0,g=0,b=0;
        for(int k=-radius;k<=radius;k++){
            uint32_t v=src[origin+hub_clampi(k,0,len-1)*step];r+=(v>>16)&255;g+=(v>>8)&255;b+=v&255;
        }
        for(int i=0;i<len;i++){
            /* Fixed divisors let the compiler use reciprocal multiplies on
             * the embedded target instead of three variable divisions. */
            dst[origin+i*step]=radius==4?(((r+4)/9)<<16)|(((g+4)/9)<<8)|((b+4)/9):
                                            (((r+5)/11)<<16)|(((g+5)/11)<<8)|((b+5)/11);
            uint32_t old=src[origin+hub_clampi(i-radius,0,len-1)*step];
            uint32_t next=src[origin+hub_clampi(i+radius+1,0,len-1)*step];
            r+=((next>>16)&255)-((old>>16)&255);g+=((next>>8)&255)-((old>>8)&255);b+=(next&255)-(old&255);
        }
    }
}
static void expand_frost_row(uint32_t *out,int width,int sy,int stride)
{
    for(int x=0;x<width;x++){
        int qx=2*x+8*FROST_PAD-3,sx=qx/8;unsigned tx=(unsigned)qx&7;
        out[x]=lerp_rgb8(frost_a[sy*stride+sx],frost_a[sy*stride+sx+1],tx);
    }
}
static int frost_filter(hub_canvas_t *c,hub_rect_t p,unsigned shade,int passes,int radius,const hub_glass_style_t *style)
{
    int gw=(p.w+3)/4+2*FROST_PAD,gh=(p.h+3)/4+2*FROST_PAD;
    if(gw>FROST_W||gh>FROST_H||p.w>FROST_ROW_W)return 0;
    uint32_t shade_color=unpack565(hub_color(c->s,style->shade));
    for(int y=0;y<gh;y++)for(int x=0;x<gw;x++){
        unsigned r=0,g=0,b=0;
        int lx=p.x+(x-FROST_PAD)*4,ly=p.y+(y-FROST_PAD)*4;
        if(lx>=0&&ly>=0&&lx+3<c->w&&ly+3<c->h){
            /* The rotated block is still an axis-aligned 4x4 square. Transform
             * two corners, then read contiguous rows instead of 16 transforms. */
            int ax,ay,bx,by;hub_ui_to_panel(c->s,lx,ly,&ax,&ay);hub_ui_to_panel(c->s,lx+3,ly+3,&bx,&by);
            const uint16_t *row=c->p+(ay<by?ay:by)*c->s->panel_w+(ax<bx?ax:bx);
            for(int dy=0;dy<4;dy++,row+=c->s->panel_w)for(int dx=0;dx<4;dx++){
                uint32_t v=unpack565(row[dx]);r+=(v>>16)&255;g+=(v>>8)&255;b+=v&255;
            }
        }else{
            for(int dy=0;dy<4;dy++)for(int dx=0;dx<4;dx++){
                int px,py;hub_ui_to_panel(c->s,hub_clampi(lx+dx,0,c->w-1),hub_clampi(ly+dy,0,c->h-1),&px,&py);
                uint32_t v=unpack565(c->p[py*c->s->panel_w+px]);r+=(v>>16)&255;g+=(v>>8)&255;b+=v&255;
            }
        }
        uint32_t rgb=(((r+8)>>4)<<16)|(((g+8)>>4)<<8)|((b+8)>>4);
        frost_a[y*gw+x]=shade?mix_rgb(rgb,shade_color,shade):rgb;
    }
    /* Three separable 9-tap boxes approximate a Gaussian with sigma ~18 panel
     * pixels. Running sums make blur cost independent of kernel area. */
    for(int pass=0;pass<passes;pass++){
        blur_axis(frost_a,frost_b,gw,gh,false,radius);blur_axis(frost_b,frost_a,gw,gh,true,radius);
    }
    return gw;
}
void hub_glass_frost(hub_canvas_t *c,hub_rect_t p,const hub_glass_style_t *style)
{
    int gw=frost_filter(c,p,0,3,FROST_RADIUS,style);if(!gw)return;
    uint32_t tint=unpack565(hub_color(c->s,style->tint));
    uint32_t *top=frost_rows[0],*bottom=frost_rows[1];int cached_sy=-100;
    for(int y=p.y;y<p.y+p.h;y++){
        if(y<c->y0||y>=c->y1)continue;
        /* Sample centres are +1.5px. Reuse horizontal interpolation across
         * four output rows; the resulting pixels equal the full bilinear path. */
        int qy=2*(y-p.y)+8*FROST_PAD-3,sy=qy/8;unsigned ty=(unsigned)qy&7;
        if(sy!=cached_sy){
            if(sy==cached_sy+1){uint32_t *swap=top;top=bottom;bottom=swap;}
            else expand_frost_row(top,p.w,sy,gw);
            expand_frost_row(bottom,p.w,sy+1,gw);cached_sy=sy;
        }
        int px,py,nx,ny;hub_ui_to_panel(c->s,p.x,y,&px,&py);hub_ui_to_panel(c->s,p.x+1,y,&nx,&ny);
        int first=py*c->s->panel_w+px,step=(ny-py)*c->s->panel_w+nx-px;
        int inset_l=hub_clampi((int)style->corner-(y-p.y),0,p.w);
        int inset_r=hub_clampi((int)style->corner-(p.y+p.h-1-y),0,p.w);
        for(int x=p.x;x<p.x+p.w;x++){
            if(x<c->x0||x>=c->x1)continue;
            int dx=x-p.x;
            if(dx<inset_l||dx>=p.w-inset_r)continue;
            unsigned alpha=c->opacity;
            if((inset_l&&dx==inset_l)||(inset_r&&dx==p.w-1-inset_r))alpha/=2;
            uint16_t *dst=c->p+first+(x-p.x)*step;
            uint32_t blurred=mix_rgb(lerp_rgb8(top[x-p.x],bottom[x-p.x],ty),tint,style->tint_alpha);
            *dst=quantize565(mix_rgb(unpack565(*dst),blurred,alpha),x,y);
        }
    }
}
bool hub_glass_prepare_home(const hub_ui_t *s,const uint16_t *small,uint16_t *material,const hub_glass_style_t *style)
{
    if(s->panel_w!=480||s->panel_h!=854||!small||!material)return false;
    /* Never expand the video just to shrink it again. All six blur passes run
     * on 25,680 pixels; brightness/tint are also applied at thumbnail size. */
    for(int i=0;i<HUB_BACK_W*HUB_BACK_H;i++)frost_a[i]=unpack565(small[i]);
    for(int pass=0;pass<3;pass++){
        blur_axis(frost_a,frost_b,HUB_BACK_W,HUB_BACK_H,false,FROST_RADIUS);
        blur_axis(frost_b,frost_a,HUB_BACK_W,HUB_BACK_H,true,FROST_RADIUS);
    }
    uint32_t tint=unpack565(hub_color(s,style->background));
    for(int i=0;i<HUB_BACK_W*HUB_BACK_H;i++){
        uint32_t v=frost_a[i];
        unsigned r=((v>>16)&255)*s->brightness/100,g=((v>>8)&255)*s->brightness/100,b=(v&255)*s->brightness/100;
        frost_a[i]=mix_rgb((r<<16)|(g<<8)|b,tint,style->home_alpha);
    }
    /* Native panel orientation avoids coordinate transforms. Interpolated rows
     * are reused, and this full-size result is cached, not rebuilt every tick. */
    uint32_t *top=frost_rows[0],*bottom=frost_rows[1];int cached_sy=-100;
    for(int y=0;y<854;y++){
        int qy=2*y-3,sy=qy>=0?qy/8:-1;unsigned ty=(unsigned)(qy-sy*8);
        if(sy!=cached_sy){
            if(sy==cached_sy+1){uint32_t *swap=top;top=bottom;bottom=swap;}
            for(int row=0;row<2;row++){
                if(row==0&&sy==cached_sy+1)continue;
                uint32_t *out=row?bottom:top;int iy=hub_clampi(sy+row,0,HUB_BACK_H-1);
                for(int x=0;x<480;x++){
                    int qx=2*x-3,sx=qx>=0?qx/8:-1;unsigned tx=(unsigned)(qx-sx*8);
                    out[x]=lerp_rgb8(frost_a[iy*HUB_BACK_W+hub_clampi(sx,0,HUB_BACK_W-1)],
                                     frost_a[iy*HUB_BACK_W+hub_clampi(sx+1,0,HUB_BACK_W-1)],tx);
                }
            }
            cached_sy=sy;
        }
        for(int x=0;x<480;x++)material[y*480+x]=quantize565(lerp_rgb8(top[x],bottom[x],ty),x,y);
    }
    return true;
}
bool hub_glass_prepare_settings(hub_canvas_t *c,hub_rect_t p,hub_settings_cache_t *cache,uint32_t now,const hub_glass_style_t *style)
{
    cache->valid=false;
    if(!cache->pixels||cache->capacity<(uint32_t)c->s->panel_w*c->s->panel_h)return false;
    uint64_t begin=cache->clock_us?cache->clock_us():0;
    /* Two 11-tap boxes have the same variance as three 9-tap boxes:
     * 2*(11^2-1)/12 == 3*(9^2-1)/12 == 20 at quarter resolution.
     * Shade and tint are linear, so do them on the small image, once. */
    int gw=frost_filter(c,p,style->shade_alpha,2,5,style);if(!gw)return false;
    int gh=(p.h+3)/4+2*FROST_PAD;
    uint32_t tint=unpack565(hub_color(c->s,style->tint));
    for(int i=0;i<gw*gh;i++)frost_a[i]=mix_rgb(frost_a[i],tint,style->tint_alpha);
    int ax,ay,bx,by;hub_ui_to_panel(c->s,p.x,p.y,&ax,&ay);hub_ui_to_panel(c->s,p.x+p.w-1,p.y+p.h-1,&bx,&by);
    cache->x=ax<bx?ax:bx;cache->y=ay<by?ay:by;
    cache->w=abs(bx-ax)+1;cache->h=abs(by-ay)+1;
    /* Keep the entire clean home plus modal shading, without controls. Reuse
     * also removes hidden home drawing and full-screen dimming on cache hits. */
    /* The opaque modal overwrites its interior below. Shade/copy only the
     * visible surround, including the two clipped corners, in native rows.
     * This avoids a full-frame copy and blending pixels that get discarded. */
    uint16_t shade=hub_color(c->s,style->shade);
    for(int y=0;y<c->s->panel_h;y++){
        int begin=0,end=0,dy=y-cache->y;
        if(dy>=0&&dy<cache->h){
            int cut_t=hub_clampi((int)style->corner-dy,0,(int)style->corner),cut_b=hub_clampi((int)style->corner-(cache->h-1-dy),0,(int)style->corner);
            begin=cache->x+((c->s->rotation&1)?cut_b:cut_t);
            end=cache->x+cache->w-((c->s->rotation&1)?cut_t:cut_b);
        }
        const uint16_t *src=c->p+y*c->s->panel_w;
        uint16_t *dst=cache->pixels+y*c->s->panel_w;
        hub_ui_copy_pixels(dst,src,(uint32_t)begin);
        hub_blend_span(dst,NULL,shade,(unsigned)begin,style->shade_alpha);
        hub_ui_copy_pixels(dst+end,src+end,(uint32_t)(c->s->panel_w-end));
        hub_blend_span(dst+end,NULL,shade,(unsigned)(c->s->panel_w-end),style->shade_alpha);
    }
    uint32_t *top=frost_rows[0],*bottom=frost_rows[1];int cached_sy=-100;
    for(int y=0;y<p.h;y++){
        int qy=2*y+8*FROST_PAD-3,sy=qy/8;unsigned ty=(unsigned)qy&7;
        if(sy!=cached_sy){
            if(sy==cached_sy+1){uint32_t *swap=top;top=bottom;bottom=swap;}
            else expand_frost_row(top,p.w,sy,gw);
            expand_frost_row(bottom,p.w,sy+1,gw);cached_sy=sy;
        }
        int px,py,nx,ny;hub_ui_to_panel(c->s,p.x,p.y+y,&px,&py);hub_ui_to_panel(c->s,p.x+1,p.y+y,&nx,&ny);
        int first=py*c->s->panel_w+px,step=(ny-py)*c->s->panel_w+nx-px;
        int inset_l=hub_clampi((int)style->corner-y,0,p.w);
        int inset_r=hub_clampi((int)style->corner-(p.h-1-y),0,p.w);
        for(int x=inset_l;x<p.w-inset_r;x++){
            int pos=first+x*step;
            uint16_t value=quantize565(lerp_rgb8(top[x],bottom[x],ty),p.x+x,p.y+y);
            if((inset_l&&x==inset_l)||(inset_r&&x==p.w-1-inset_r))
                value=hub_blend(hub_blend(c->p[pos],shade,style->shade_alpha),value,128);
            cache->pixels[pos]=value;
        }
    }
    cache->rotation=c->s->rotation;cache->brightness=c->s->brightness;
    cache->valid=true;cache->at_ms=now;cache->builds++;
    cache->build_us=cache->clock_us?(uint32_t)(cache->clock_us()-begin):0;
    if(cache->build_us>cache->max_us)cache->max_us=cache->build_us;
    return true;
}
void hub_glass_settings_tile(hub_canvas_t *c,hub_rect_t p,const hub_settings_cache_t *cache,const hub_glass_style_t *style)
{
    if(c->x0>=c->x1||c->y0>=c->y1||!c->opacity)return;
    int ax,ay,bx,by;hub_ui_to_panel(c->s,p.x,p.y,&ax,&ay);hub_ui_to_panel(c->s,p.x+p.w-1,p.y+p.h-1,&bx,&by);
    int left=ax<bx?ax:bx,top=ay<by?ay:by,w=abs(bx-ax)+1,h=abs(by-ay)+1;
    hub_ui_to_panel(c->s,c->x0,c->y0,&ax,&ay);hub_ui_to_panel(c->s,c->x1-1,c->y1-1,&bx,&by);
    int clip_l=ax<bx?ax:bx,clip_r=ax>bx?ax:bx,clip_t=ay<by?ay:by,clip_b=ay>by?ay:by;
    bool cached=cache&&cache->pixels&&cache->valid;
    uint16_t fallback=hub_color(c->s,style->tint);
    for(int y=0;y<h;y++){
        if(top+y<clip_t||top+y>clip_b)continue;
        /* Preserve the two cut corners under all four native orientations. */
        int cut_t=hub_clampi((int)style->corner-y,0,(int)style->corner),cut_b=hub_clampi((int)style->corner-(h-1-y),0,(int)style->corner);
        int x0=hub_clampi((c->s->rotation&1)?cut_b:cut_t,clip_l-left,w);
        int x1=hub_clampi(w-((c->s->rotation&1)?cut_t:cut_b),0,clip_r-left+1);
        if(x0>=x1)continue;
        uint16_t *dst=c->p+(top+y)*c->s->panel_w+left+x0;
        const uint16_t *src=cached?cache->pixels+(top+y)*c->s->panel_w+left+x0:NULL;
        if(cached&&c->opacity==256)hub_ui_copy_pixels(dst,src,(uint32_t)(x1-x0));
        else hub_blend_span(dst,src,fallback,(unsigned)(x1-x0),src?c->opacity:c->opacity*224/256);
    }
}
