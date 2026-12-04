/* AETHER: baked instrument artwork, real telemetry, small mechanical motion.
 * No runtime blur, floating point, allocation, or updates on the video page.
 * A single full-size cache is reused across orientation changes. */
#include "ui/hub_theme.h"
#include "chronometer.h"
#include "mechanisms.h"
#include "assets/steam_art.h"
#include <stdio.h>
#include <string.h>
#define GOLD 0xe0be7d
#define AMBER 0xffa44c
#define GREEN 0x8bb59d
const hub_theme_info_t hub_theme={HUB_THEME_ID,HUB_THEME_VERSION,0x1c1b18,360,false,false};
static uint16_t background[480*854];
static int cached_rotation=-1;
static bool cached_modal;
static uint32_t cached_settings_ms;
bool hub_theme_prepare_glass(const hub_ui_t *s,const uint16_t *small,uint16_t *out)
{(void)s;(void)small;(void)out;return false;}
static void prepare_background(const hub_ui_t *s)
{
    if(cached_rotation==s->rotation&&!cached_modal)return;
    int w,h;hub_ui_size(s,&w,&h);
    const uint16_t *src=s->rotation&1?steam_image_1:steam_image_0;
    for(int y=0;y<h;y++){
        int px,py;hub_ui_to_panel(s,0,y,&px,&py);
        int dest=py*s->panel_w+px,step=s->rotation&1?s->panel_w:1;if(s->rotation&2)step=-step;
        for(int x=0;x<w;x++,dest+=step)background[dest]=*src++;
    }
    hub_canvas_t clock={.s=s,.p=background,.w=w,.h=h,.x0=0,.y0=0,.x1=w,.y1=h,.opacity=256};
    steam_clock_face(&clock);
    if(s->rotation&1)for(int y=0;y<48;y++)for(int x=0;x<320;x++){
        unsigned a=steam_title[y*320+x];if(!a)continue;
        int px,py;hub_ui_to_panel(s,453+x,45+y,&px,&py);uint16_t *p=background+py*s->panel_w+px;
        *p=hub_blend(*p,0xc591,a+1); /* Undimmed brass, cache is always 100%. */
    }
    cached_rotation=s->rotation;cached_modal=false;
}
static void backdrop(hub_canvas_t *c)
{
    prepare_background(c->s);
    if(c->opacity==256){hub_ui_copy_brightness(c->p,background,480U*854U,c->s->brightness,100);return;}
    uint16_t red[32],green[64],blue[32];
    for(unsigned i=0;i<64;i++){
        green[i]=(uint16_t)((i*c->s->brightness/100)<<5);
        if(i<32){blue[i]=(uint16_t)(i*c->s->brightness/100);red[i]=(uint16_t)(blue[i]<<11);}
    }
    if(c->x0>=c->x1||c->y0>=c->y1)return;
    int ax,ay,bx,by;hub_ui_to_panel(c->s,c->x0,c->y0,&ax,&ay);hub_ui_to_panel(c->s,c->x1-1,c->y1-1,&bx,&by);
    int x0=ax<bx?ax:bx,x1=ax>bx?ax:bx,y0=ay<by?ay:by,y1=ay>by?ay:by;
    for(int y=y0;y<=y1;y++)for(int x=x0;x<=x1;x++){
        int at=y*c->s->panel_w+x;uint16_t v=background[at];
        v=red[v>>11]|green[(v>>5)&63]|blue[v&31];c->p[at]=hub_blend(c->p[at],v,c->opacity);
    }
}
static void number(hub_canvas_t *c,int cx,int cy,const char *str,uint32_t color)
{
    int x=cx-(int)strlen(str)*STEAM_FONT_W/2;const char *chars=STEAM_FONT_CHARS;
    uint16_t ink=hub_color(c->s,color);
    for(;*str;str++,x+=STEAM_FONT_W){
        const char *found=strchr(chars,*str);if(!found)continue;
        const uint8_t *glyph=steam_font+(found-chars)*STEAM_FONT_W*STEAM_FONT_H;
        for(int y=0;y<STEAM_FONT_H;y++)for(int xx=0;xx<STEAM_FONT_W;xx++){
            int dx=x+xx,dy=cy-STEAM_FONT_H/2+y;if(dx<c->x0||dx>=c->x1||dy<c->y0||dy>=c->y1)continue;
            unsigned alpha=glyph[y*STEAM_FONT_W+xx];if(!alpha)continue;
            int px,py;hub_ui_to_panel(c->s,dx,dy,&px,&py);uint16_t *p=c->p+py*c->s->panel_w+px;
            *p=hub_blend(*p,ink,(alpha+1)*c->opacity/256);
        }
    }
}
static void lamp(hub_canvas_t *c,int x,int y,bool on,uint32_t col)
{
    hub_circle(c,x,y,5,0x856d42);hub_circle(c,x,y,4,on?col:0x2c3d33);
    hub_circle(c,x,y,3,on?col:0x27332b);hub_circle(c,x,y,2,on?col:0x27332b);
    if(on)hub_pixel(c,x-1,y-2,0xffedc7);
}
static void button_feedback(hub_canvas_t *c,uint32_t now)
{
    const hub_button_t *b=steam_buttons[c->s->rotation&1];
    for(int i=0;i<9;i++){
        bool down=c->s->pressed==b[i].action;
        bool flash=c->s->flash==b[i].action&&(uint32_t)(now-c->s->flash_ms)<220;
        if(down||flash){
            hub_rect_alpha(c,b[i].x+6,b[i].y+6,b[i].w-12,b[i].h-12,AMBER,down?64:32);
            hub_line(c,b[i].x+12,b[i].y+b[i].h-5,b[i].x+b[i].w-12,b[i].y+b[i].h-5,AMBER);
        }
    }
    lamp(c,b[8].x+b[8].w-11,b[8].y+12,c->s->video_valid,GREEN);
}
static void modal_art(hub_canvas_t *c,hub_rect_t p)
{
    int land=c->s->rotation&1;const uint16_t *src=land?steam_image_3:steam_image_2;
    uint16_t red[32],green[64],blue[32];unsigned brightness=c->s->brightness;
    for(unsigned i=0;i<64;i++){
        green[i]=(uint16_t)((i*brightness/100)<<5);
        if(i<32){blue[i]=(uint16_t)(i*brightness/100);red[i]=(uint16_t)(blue[i]<<11);}
    }
    int step=land?c->s->panel_w:1;if(c->s->rotation&2)step=-step;
    int x0=p.x>c->x0?p.x:c->x0,x1=p.x+p.w<c->x1?p.x+p.w:c->x1;
    int y0=p.y>c->y0?p.y:c->y0,y1=p.y+p.h<c->y1?p.y+p.h:c->y1;
    for(int y=y0;y<y1;y++){
        int px,py;hub_ui_to_panel(c->s,x0,y,&px,&py);int at=py*c->s->panel_w+px,off=(y-p.y)*p.w+x0-p.x;
        for(int x=x0;x<x1;x++,at+=step,off++){
            uint16_t value=src[off];if(brightness!=100)value=red[value>>11]|green[(value>>5)&63]|blue[value&31];
            c->p[at]=c->opacity==256?value:hub_blend(c->p[at],value,c->opacity);
        }
    }
}
static void slider(hub_canvas_t *c,bool volume)
{
    hub_rect_t r;hub_theme_slider_rect(c->s,volume,&r);
    int level=volume?c->s->volume:c->s->brightness;bool valid=!volume||c->s->volume_valid;
    int fill=valid?(level-(volume?0:20))*(r.h-12)/(volume?100:80):0;
    /* Continuous liquid column and travelling brass indicator; no blur. */
    int top=r.y+r.h-6-fill;
    if(fill>0){
        /* Curved liquid/glass shading across the channel, computed once per
         * column. No repetitive horizontal stripes or flat coloured slab. */
        for(int x=5;x<r.w-5;x++){
            int t=(x-5)*256/(r.w-10),edge=256-(t-128)*(t-128)/64;
            unsigned red=(unsigned)((volume?23:60)+edge*(volume?48:126)/256);
            unsigned green=(unsigned)((volume?40:26)+edge*(volume?65:66)/256);
            unsigned blue=(unsigned)((volume?36:8)+edge*(volume?50:19)/256);
            hub_rect(c,r.x+x,top,1,fill,(red<<16)|(green<<8)|blue);
        }
        hub_line(c,r.x+6,top,r.x+r.w-7,top,volume?0x95b9a2:0xe8b363);
    }
    hub_rect_alpha(c,r.x+12,r.y+9,2,r.h-18,0xf1e3b3,48);
    hub_rect_alpha(c,r.x+r.w-10,r.y+9,1,r.h-18,0xc6cbbb,24);
    if(valid){
        int yy=hub_clampi(top,r.y+9,r.y+r.h-10);
        hub_rect(c,r.x+3,yy-3,r.w-6,6,0x403120);hub_rect(c,r.x+5,yy-2,r.w-10,4,0x8e7045);
        hub_line(c,r.x+6,yy-2,r.x+r.w-7,yy-2,0xc5a776);hub_line(c,r.x+r.w/2-8,yy,r.x+r.w/2+8,yy,0x332d20);
    }
    char value[12];if(valid)snprintf(value,sizeof(value),"%d%%",level);else strcpy(value,"--");
    hub_rect_alpha(c,r.x+6,r.y+r.h/2-13,r.w-12,26,0x0b100d,208);
    number(c,r.x+r.w/2,r.y+r.h/2,value,0xf4d9a4);
}
static void settings_controls(hub_canvas_t *c,hub_rect_t p)
{
    (void)p;hub_rect_t m=steam_mutes[c->s->rotation&1];
    slider(c,true);slider(c,false);
    lamp(c,m.x+m.w-85,m.y+m.h/2,c->s->muted,AMBER);
    hub_text(c,m.x+m.w-68,m.y+m.h/2-8,c->s->muted?"ON":"OFF",1,GOLD);
    if(c->s->pressed==HUB_MUTE)hub_rect_alpha(c,m.x+4,m.y+4,m.w-8,m.h-8,AMBER,40);
}
static void settings(hub_canvas_t *c,uint32_t now)
{
    unsigned amount=hub_ui_settings_amount(c->s,now);if(!amount)return;
    hub_rect_alpha(c,0,0,c->w,c->h,0x030908,amount*160/256);
    hub_rect_t p;hub_theme_settings_rect(c->s,&p);
    hub_canvas_t modal=*c;modal.opacity=c->opacity*amount/256;
    int inset=(int)((256-amount)*p.w/512),vertical=(int)((256-amount)*p.h/512);
    if(modal.x0<p.x+inset)modal.x0=p.x+inset;
    if(modal.x1>p.x+p.w-inset)modal.x1=p.x+p.w-inset;
    if(modal.y0<p.y+vertical)modal.y0=p.y+vertical;
    if(modal.y1>p.y+p.h-vertical)modal.y1=p.y+p.h-vertical;
    if(modal.x0>=modal.x1||modal.y0>=modal.y1)return;
    modal_art(&modal,p);settings_controls(&modal,p);
}
static void home_details(hub_canvas_t *canvas,uint32_t now)
{
    hub_canvas_t c=*canvas;const hub_ui_t *s=c.s;int land=s->rotation&1;
    steam_mechanisms_draw(&c,now);
    steam_clock_hands(&c,now);
    char value[32];int y=land?157:469;
    if(land){
        hub_text(&c,453,104,"PRECISION CHRONOMETER",1,0x9d927c);
        hub_line(&c,453,128,799,128,0x5a503c);
    }
    hub_text(&c,land?454:91,y-7,"V1",1,0x9d927c);
    if(s->cpu_valid)snprintf(value,sizeof(value),"%lu.%lu%%",(unsigned long)(s->cpu_x10/10),(unsigned long)(s->cpu_x10%10));else strcpy(value,"--");
    number(&c,land?538:176,y,value,0xc7b99c);
    hub_text(&c,land?649:270,y-7,"USB MB/S",1,0x9d927c);
    if(s->rates_valid)snprintf(value,sizeof(value),"%lu.%lu",(unsigned long)(s->payload_bytes_s/1000000U),(unsigned long)(s->payload_bytes_s/100000U%10U));else strcpy(value,"--");
    number(&c,land?752:365,y,value,0xc7b99c);
    if(land)hub_text(&c,453,194,s->clock_valid?"HOST TIME / SYNCHRONIZED":"WAITING FOR HOST TIME",1,0x8d8879);
    button_feedback(&c,now);int fy=steam_footers[land];
    lamp(&c,43,fy,s->host_alive,GREEN);hub_text(&c,55,fy-8,s->host_alive?"PC LINK":"OFFLINE",1,s->host_alive?GREEN:0x9d956f);
    hub_text(&c,land?190:150,fy-8,s->stream_alive?"STREAM LIVE":"STANDBY",1,GOLD);
    if(s->heap_valid)snprintf(value,sizeof(value),"RAM %luM",(unsigned long)(s->heap_free/1048576U));else strcpy(value,"RAM --");
    hub_text(&c,land?430:286,fy-8,value,1,0xa79e7b);
    if(land)hub_text(&c,647,fy-8,s->clock_valid?"CLOCK SYNC":"SYNC WAIT",1,0x9b936f);
    if(s->flash>=HUB_VOL_DOWN&&s->flash<=HUB_CUSTOM&&(uint32_t)(now-s->flash_ms)<1300)
        hub_text(&c,land?450:119,land?390:740,s->host_result==1?"REQUEST SENT":"USB UNAVAILABLE",1,AMBER);
}
void hub_theme_render(const hub_ui_t *s,uint16_t *pixels,uint32_t now,const uint16_t *material,hub_settings_cache_t *cache)
{
    (void)material;(void)cache;unsigned amount=hub_ui_amount(s,now);if(!amount)return;
    if(s->panel_w!=480||s->panel_h!=854)return;
    hub_canvas_t c={.s=s,.p=pixels,.opacity=amount};hub_ui_size(s,&c.w,&c.h);
    int bx,by,br;hub_ui_ball(s,&bx,&by,&br);
    c.x0=hub_clampi((bx-br)*(int)(256-amount)/256,0,c.w);c.y0=hub_clampi((by-br)*(int)(256-amount)/256,0,c.h);
    c.x1=hub_clampi(bx+br+(c.w-bx-br)*(int)amount/256,0,c.w);c.y1=hub_clampi(by+br+(c.h-by-br)*(int)amount/256,0,c.h);
    if(amount==256&&hub_ui_settings_amount(s,now)==256){
        hub_rect_t p;hub_theme_settings_rect(s,&p);
        if(!cached_modal||cached_rotation!=s->rotation||cached_settings_ms!=s->settings_ms){
            /* Reuse the SAME cache for the complete static regulator backing.
             * Freeze the obscured home, always cache at 100% brightness, and
             * keep live slider controls out. Dragging only copies + draws them. */
            hub_ui_t full=*s;full.brightness=100;prepare_background(&full);
            hub_canvas_t baked=c;baked.s=&full;baked.p=background;
            home_details(&baked,now);hub_rect_alpha(&baked,0,0,c.w,c.h,0x030908,160);
            modal_art(&baked,p);cached_modal=true;cached_settings_ms=s->settings_ms;
        }
        hub_ui_copy_brightness(pixels,background,480U*854U,s->brightness,100);
        settings_controls(&c,p);return;
    }
    backdrop(&c);home_details(&c,now);settings(&c,now);
}
