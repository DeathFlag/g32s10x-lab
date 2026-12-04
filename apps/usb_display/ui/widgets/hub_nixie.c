#include "hub_nixie.h"
#include "nixie/hub_nixie_atlas.h"
#include <string.h>
/* Baked cold-cathode artwork: no font scaling, blur, allocation or floating
 * point on the board. RX/UI is the sole renderer (as with frost scratch).
 * Expand only changed cells; normal video returns before reaching this code. */
#define NIXIE_PIXELS (NIXIE_W*NIXIE_H)
static struct {
    uint16_t cells[6][NIXIE_PIXELS],palette[256];
    uint8_t digit[6],previous[6],phase[6],brightness;
    bool valid;
    uint32_t builds;
} nixie_cache;
static void nixie_digits(const hub_ui_t *s,uint32_t now,uint8_t digits[6],uint8_t previous[6],unsigned *phase)
{
    if(!s->clock_valid){memset(digits,NIXIE_OFF,6);memset(previous,NIXIE_OFF,6);*phase=256;return;}
    uint32_t elapsed=now-s->clock_at_ms;
    uint32_t seconds=(s->clock_seconds+elapsed/1000U)%86400U;
    uint32_t before=(seconds+86399U)%86400U;
    unsigned values[3]={seconds/3600U,seconds/60U%60U,seconds%60U};
    unsigned old[3]={before/3600U,before/60U%60U,before%60U};
    for(unsigned i=0;i<3;i++){
        digits[i*2]=(uint8_t)(values[i]/10);digits[i*2+1]=(uint8_t)(values[i]%10);
        previous[i*2]=(uint8_t)(old[i]/10);previous[i*2+1]=(uint8_t)(old[i]%10);
    }
    /* A restrained 80 ms driver-style crossfade, not a rolling counter or
     * simulated incandescent warmup. First host sync displays immediately. */
    unsigned tick=elapsed%1000U;
    *phase=elapsed<1000U||tick>=80?256:(tick<40?128:224);
}
static void nixie_prepare(const hub_ui_t *s,uint32_t now)
{
    uint8_t digits[6],previous[6];unsigned phase;
    nixie_digits(s,now,digits,previous,&phase);
    bool remap=!nixie_cache.valid||nixie_cache.brightness!=s->brightness;
    if(remap){
        for(unsigned i=0;i<256;i++){
            unsigned v=nixie_palette[i],r=(v>>11)*s->brightness/100;
            unsigned g=((v>>5)&63)*s->brightness/100,b=(v&31)*s->brightness/100;
            nixie_cache.palette[i]=(uint16_t)((r<<11)|(g<<5)|b);
        }
        nixie_cache.brightness=s->brightness;
    }
    for(unsigned i=0;i<6;i++){
        unsigned alpha=digits[i]==previous[i]?256:phase;
        uint8_t old=alpha==256?digits[i]:previous[i],key=(uint8_t)(alpha/8);
        if(!remap&&nixie_cache.digit[i]==digits[i]&&nixie_cache.previous[i]==old&&nixie_cache.phase[i]==key)continue;
        const uint8_t *src=nixie_atlas+digits[i]*NIXIE_PIXELS,*prev=nixie_atlas+old*NIXIE_PIXELS;
        uint16_t *dst=nixie_cache.cells[i];
        if(alpha==256)for(unsigned p=0;p<NIXIE_PIXELS;p++)dst[p]=nixie_cache.palette[src[p]];
        else for(unsigned p=0;p<NIXIE_PIXELS;p++)dst[p]=hub_blend(nixie_cache.palette[prev[p]],nixie_cache.palette[src[p]],alpha);
        nixie_cache.digit[i]=digits[i];nixie_cache.previous[i]=old;nixie_cache.phase[i]=key;nixie_cache.builds++;
    }
    nixie_cache.valid=true;
}
static void nixie_cell(hub_canvas_t *c,int x,int y,const uint16_t *src)
{
    int x0=x<c->x0?c->x0:x,y0=y<c->y0?c->y0:y;
    int x1=x+NIXIE_W>c->x1?c->x1:x+NIXIE_W,y1=y+NIXIE_H>c->y1?c->y1:y+NIXIE_H;
    if(x0>=x1||y0>=y1)return;
    int step=c->s->rotation&1?c->s->panel_w:1;if(c->s->rotation&2)step=-step;
    for(int yy=y0;yy<y1;yy++){
        int px,py;hub_ui_to_panel(c->s,x0,yy,&px,&py);
        int dest=py*c->s->panel_w+px,offset=(yy-y)*NIXIE_W+x0-x;
        for(int xx=x0;xx<x1;xx++,offset++,dest+=step){
            unsigned mask=nixie_alpha[offset];if(!mask)continue;
            unsigned alpha=(mask+1)*c->opacity/256;
            if(alpha==256)c->p[dest]=src[offset];
            else c->p[dest]=hub_blend(c->p[dest],src[offset],alpha);
        }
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
    for(int i=0;i<2;i++){
        int x=left+5+i*296;hub_circle(c,x,top+129,2,0x5C695A);hub_pixel(c,x-1,top+128,0xB1BAA2);
        hub_line(c,x-1,top+129,x+1,top+129,0x101A16);
    }
    for(unsigned i=0;i<6;i++)nixie_cell(c,left+(int)i*47+(int)(i/2)*14,top,nixie_cache.cells[i]);
    for(int i=0;i<2;i++)for(int j=0;j<2;j++){
        int x=left+99+i*108,y=top+48+j*23;
        hub_rect(c,x-2,y-4,5,9,0x18231F);hub_line(c,x-2,y-3,x-2,y+2,0x7E8C7E);
        hub_line(c,x-1,y-4,x+1,y-4,0x667865);hub_line(c,x+2,y-2,x+2,y+3,0x3B4940);
        hub_line(c,x-1,y+5,x-1,y+7,0x555B46);hub_line(c,x+1,y+5,x+1,y+7,0x555B46);
        if(c->s->clock_valid){
            hub_rect(c,x-1,y-3,3,7,0x6F3210);hub_rect(c,x-1,y-2,3,5,0xE96713);
            hub_rect(c,x,y-1,1,3,0xFFC576);
        }
    }
    hub_text(c,left+42,top+122,"H",1,muted);hub_text(c,left+150,top+122,"M",1,muted);hub_text(c,left+258,top+122,"S",1,muted);
    const char *caption=c->s->clock_valid?"NIXIE / LOCAL TIME":"WAIT PC SYNC";
    hub_text(c,cx-(int)strlen(caption)*4,top+149,caption,1,accent);
}
