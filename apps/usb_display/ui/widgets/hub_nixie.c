#include "hub_nixie.h"
#include "nixie/hub_nixie_atlas.h"
#include "ui/core/hub_simd.h"
#include <string.h>

#define NIXIE_PIXELS (NIXIE_W * NIXIE_H)
#define NIXIE_ROW(w) (((w) + 7) & ~7)
#define NIXIE_STORAGE (NIXIE_ROW(NIXIE_W) * NIXIE_H)

/* Store the expanded sprite in scanout order in every rotation. Each frame
 * then blends contiguous native rows, including in landscape. */
typedef struct {
    int w, h, first, dx, dy;
} nixie_layout_t;

static const nixie_layout_t layouts[4]={
    {NIXIE_W,NIXIE_H,0,1,NIXIE_W},
    {NIXIE_H,NIXIE_W,NIXIE_PIXELS-NIXIE_W,-NIXIE_W,1},
    {NIXIE_W,NIXIE_H,NIXIE_PIXELS-1,-1,-NIXIE_W},
    {NIXIE_H,NIXIE_W,NIXIE_W-1,NIXIE_W,-1},
};
_Static_assert(NIXIE_ROW(NIXIE_H)*NIXIE_W<=NIXIE_STORAGE,"Nixie rotation exceeds cache");
_Static_assert(sizeof(nixie_atlas)==(NIXIE_OFF+1)*NIXIE_PIXELS,"All eleven atlas states are required");

static struct {
    _Alignas(16) uint16_t cells[6][NIXIE_STORAGE],mask[NIXIE_STORAGE];
    uint16_t palette[256];
    uint8_t digit[6],previous[6],phase[6],brightness,rotation;
    bool valid,layout_valid;
    uint32_t builds;
} nixie_cache;

static void nixie_digits(const hub_ui_t *s,uint32_t now,uint8_t digits[6],uint8_t previous[6],unsigned *phase)
{
    static const uint16_t fade[]={0,16,48,104,152,208,240,256};
    uint64_t elapsed=s->clock_valid?(uint32_t)(now-s->clock_at_ms):hub_ui_uptime_ms(s,now);
    uint32_t base=s->clock_valid?s->clock_seconds:0;
    uint32_t seconds=(base+(uint32_t)(elapsed/1000U%86400U))%86400U;
    uint32_t before=(seconds+86399U)%86400U;
    unsigned values[3]={seconds/3600U,seconds/60U%60U,seconds%60U};
    unsigned old[3]={before/3600U,before/60U%60U,before%60U};
    for(unsigned i=0;i<3;i++){
        digits[i*2]=(uint8_t)(values[i]/10);digits[i*2+1]=(uint8_t)(values[i]%10);
        previous[i*2]=(uint8_t)(old[i]/10);previous[i*2+1]=(uint8_t)(old[i]%10);
    }
    /* Smoothstep in 20 ms steps, rounded to the RGB565 blender's alpha grid.
     * A newly synchronized clock displays the received value immediately. */
    unsigned step=(unsigned)(elapsed%1000U)/20U;
    *phase=elapsed<1000U||step>=7?256:fade[step];
}

static void nixie_mask(const nixie_layout_t *layout)
{
    int stride=NIXIE_ROW(layout->w);
    for(int y=0;y<layout->h;y++){
        int pos=layout->first+y*layout->dy;
        for(int x=0;x<layout->w;x++,pos+=layout->dx){
            unsigned mask=nixie_alpha[pos];
            nixie_cache.mask[y*stride+x]=(uint16_t)(mask?mask+1:0);
        }
    }
}

static void nixie_expand(const nixie_layout_t *layout,uint16_t *dst,
                         const uint8_t *target,const uint8_t *old,unsigned alpha)
{
    const uint16_t *palette=nixie_cache.palette;
    int stride=NIXIE_ROW(layout->w);
    for(int y=0;y<layout->h;y++,dst+=stride){
        int pos=layout->first+y*layout->dy;
        if(alpha==256){
            for(int x=0;x<layout->w;x++,pos+=layout->dx)dst[x]=palette[target[pos]];
            continue;
        }
        int x=0;
#ifdef HUB_DRAW_VECTOR
        for(;x+8<=layout->w;x+=8){
            _Alignas(16) uint16_t a[8],b[8];
            for(int lane=0;lane<8;lane++,pos+=layout->dx){
                a[lane]=palette[old[pos]];
                b[lane]=palette[target[pos]];
            }
            *(hub_vec16_t *)(dst+x)=hub_vector_blend(*(const hub_vec16_t *)a,
                                                    *(const hub_vec16_t *)b,alpha/8);
        }
#endif
        for(;x<layout->w;x++,pos+=layout->dx)dst[x]=hub_blend(palette[old[pos]],palette[target[pos]],alpha);
    }
}

static void nixie_prepare(const hub_ui_t *s,uint32_t now)
{
    uint8_t digits[6],previous[6];
    unsigned phase,rotation=s->rotation&3U;
    nixie_digits(s,now,digits,previous,&phase);
    bool remap=!nixie_cache.valid||nixie_cache.brightness!=s->brightness;
    bool rotate=!nixie_cache.layout_valid||nixie_cache.rotation!=rotation;
    const nixie_layout_t *layout=&layouts[rotation];
    if(rotate){
        nixie_mask(layout);
        nixie_cache.rotation=(uint8_t)rotation;
        nixie_cache.layout_valid=true;
    }
    if(remap){
        /* Use the explicit RGB565 scaler. The target compiler's automatic
         * narrowing of per-channel division corrupts the atlas palette. */
        hub_ui_copy_brightness(nixie_cache.palette,nixie_palette,256,s->brightness,100);
        nixie_cache.brightness=s->brightness;
    }
    for(unsigned i=0;i<6;i++){
        unsigned alpha=digits[i]==previous[i]?256:phase;
        uint8_t digit=alpha?digits[i]:previous[i];
        if(!alpha)alpha=256;
        uint8_t old=alpha==256?digit:previous[i],key=(uint8_t)(alpha/8);
        if(!remap&&!rotate&&nixie_cache.digit[i]==digit&&nixie_cache.previous[i]==old&&nixie_cache.phase[i]==key)continue;
        nixie_expand(layout,nixie_cache.cells[i],nixie_atlas+digit*NIXIE_PIXELS,
                     nixie_atlas+old*NIXIE_PIXELS,alpha);
        nixie_cache.digit[i]=digit;
        nixie_cache.previous[i]=old;
        nixie_cache.phase[i]=key;
        nixie_cache.builds++;
    }
    nixie_cache.valid=true;
}

static void nixie_span(uint16_t *dst,const uint16_t *src,const uint16_t *mask,int count,unsigned opacity)
{
#ifdef HUB_DRAW_VECTOR
    while(count>=8){
        hub_vec16_t weights,pixels,under;
        /* A clipped sprite and its destination can have different alignment.
         * Loads stay inside the clipped row, even for an unaligned viewport. */
        __builtin_memcpy(&weights,mask,16);
        if(opacity!=256)weights=(weights*hub_splat16(opacity))>>8;
        weights=(weights+4)>>3;
        __builtin_memcpy(&pixels,src,16);
        __builtin_memcpy(&under,dst,16);
        pixels=hub_vector_blend_lanes(under,pixels,weights);
        __builtin_memcpy(dst,&pixels,16);
        count-=8;
        dst+=8;
        src+=8;
        mask+=8;
    }
#endif
    for(int i=0;i<count;i++)if(mask[i])dst[i]=hub_blend(dst[i],src[i],mask[i]*opacity/256);
}

static void nixie_cell(hub_canvas_t *c,int x,int y,const uint16_t *src)
{
    int x0=x<c->x0?c->x0:x,y0=y<c->y0?c->y0:y;
    int x1=x+NIXIE_W>c->x1?c->x1:x+NIXIE_W,y1=y+NIXIE_H>c->y1?c->y1:y+NIXIE_H;
    if(x0>=x1||y0>=y1||!c->opacity)return;
    int ax,ay,bx,by,ox,oy;
    hub_ui_to_panel(c->s,x,y,&ax,&ay);
    hub_ui_to_panel(c->s,x+NIXIE_W-1,y+NIXIE_H-1,&bx,&by);
    ox=ax<bx?ax:bx;
    oy=ay<by?ay:by;
    hub_ui_to_panel(c->s,x0,y0,&ax,&ay);
    hub_ui_to_panel(c->s,x1-1,y1-1,&bx,&by);
    int left=ax<bx?ax:bx,right=ax>bx?ax:bx;
    int top=ay<by?ay:by,bottom=ay>by?ay:by;
    int stride=NIXIE_ROW(layouts[c->s->rotation&3].w);
    for(int row=top;row<=bottom;row++){
        int offset=(row-oy)*stride+left-ox;
        nixie_span(c->p+row*c->s->panel_w+left,src+offset,nixie_cache.mask+offset,
                   right-left+1,c->opacity);
    }
}
void hub_nixie_draw(hub_canvas_t *c,int cx,int cy,uint32_t now,uint32_t muted,uint32_t accent)
{
    int left=cx-153,top=cy-75;
    nixie_prepare(c->s,now);
    /* Thin chamfered instrument rail; shaded rows occupy the same footprint
     * as the old flat panel. No texture allocation or runtime blur. */
    for(int row=0;row<22;row++){
        int inset=row<4?4-row:(row>18?row-18:0);
        unsigned shade=(unsigned)(43-row*18/21);
        uint32_t rgb=(shade<<16)|((shade+6)<<8)|(shade+2);
        hub_rect(c,left+inset,top+117+row,307-inset*2,1,rgb);
    }
    hub_line(c,left+4,top+117,left+302,top+117,0x89917D);
    hub_line(c,left+4,top+118,left+302,top+118,0x444D40);
    hub_line(c,left+4,top+138,left+302,top+138,0x0A1410);
    for(int i=0;i<6;i++){
        int x=left+i*47+i/2*14+NIXIE_W/2;
        hub_rect_alpha(c,x-19,top+118,39,1,0xA06432,64);
        hub_rect_alpha(c,x-13,top+119,27,1,0x8E5029,48);
    }
    for(int i=0;i<2;i++){
        int x=left+5+i*296;hub_circle(c,x,top+129,2,0x5C695A);hub_pixel(c,x-1,top+128,0xB1BAA2);
        hub_line(c,x-1,top+129,x+1,top+129,0x101A16);
    }
    for(unsigned i=0;i<6;i++)nixie_cell(c,left+(int)i*47+(int)(i/2)*14,top,nixie_cache.cells[i]);
    int pulse=hub_sin_q15((now%2000U)*65536U/2000U)/4096;
    uint32_t core=(uint32_t)((233+pulse)<<16|(103+pulse)<<8|19);
    uint32_t highlight=(uint32_t)((250+pulse/2)<<16|(197+pulse)<<8|118);
    for(int i=0;i<2;i++)for(int j=0;j<2;j++){
        int x=left+99+i*108,y=top+48+j*23;
        hub_rect(c,x-2,y-4,5,9,0x18231F);hub_line(c,x-2,y-3,x-2,y+2,0x7E8C7E);
        hub_line(c,x-1,y-4,x+1,y-4,0x667865);hub_line(c,x+2,y-2,x+2,y+3,0x3B4940);
        hub_line(c,x-1,y+5,x-1,y+7,0x555B46);hub_line(c,x+1,y+5,x+1,y+7,0x555B46);
        hub_rect(c,x-1,y-3,3,7,0x6F3210);hub_rect(c,x-1,y-2,3,5,core);
        hub_rect(c,x,y-1,1,3,highlight);
    }
    hub_text(c,left+42,top+122,"H",1,muted);hub_text(c,left+150,top+122,"M",1,muted);hub_text(c,left+258,top+122,"S",1,muted);
    const char *caption=c->s->clock_valid?"NIXIE / LOCAL TIME":"NIXIE / UPTIME";
    hub_text(c,cx-(int)strlen(caption)*4,top+149,caption,1,accent);
}
