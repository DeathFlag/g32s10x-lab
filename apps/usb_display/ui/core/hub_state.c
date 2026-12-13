#include "ui/hub_theme.h"
#include "hub_simd.h"
#include <stdlib.h>
#include <string.h>
void hub_ui_copy_pixels(uint16_t *dst,const uint16_t *src,uint32_t pixels)
{
    if(dst==src||!pixels)return;
#ifdef HUB_DRAW_VECTOR
    if((((uintptr_t)dst^(uintptr_t)src)&15U)==0){
        while(pixels&&((uintptr_t)dst&15U)){*dst++=*src++;pixels--;}
        while(pixels>=8){
            *(hub_vec16_t*)dst=*(const hub_vec16_t*)src;
            dst+=8;src+=8;pixels-=8;
        }
        if(!pixels)return;
    }
#endif
    typedef uint32_t alias_word_t __attribute__((may_alias));
    if((((uintptr_t)dst^(uintptr_t)src)&3U)==0){
        if((uintptr_t)dst&3U){*dst++=*src++;pixels--;}
        alias_word_t *d=(alias_word_t *)dst;
        const alias_word_t *s=(const alias_word_t *)src;
        while(pixels>=16){
            d[0]=s[0];d[1]=s[1];d[2]=s[2];d[3]=s[3];
            d[4]=s[4];d[5]=s[5];d[6]=s[6];d[7]=s[7];
            d+=8;s+=8;pixels-=16;
        }
        while(pixels>=2){*d++=*s++;pixels-=2;}
        dst=(uint16_t *)d;src=(const uint16_t *)s;
    }
    while(pixels>=4){dst[0]=src[0];dst[1]=src[1];dst[2]=src[2];dst[3]=src[3];dst+=4;src+=4;pixels-=4;}
    while(pixels--)*dst++=*src++;
}

#ifdef HUB_DRAW_VECTOR
/* Q16 gives exact floor(channel * level / cached) for RGB565. The error
 * from rounding the ratio up is <63/65536, below the smallest possible
 * nonzero distance to the next integer (1/100). A product fits in 32 bits.
 * When a channel exceeds its limit, unsigned subtraction wraps and sets
 * all upper 16 bits. Clamp before packing so it cannot bleed into its peer. */
static inline hub_vec32_t brighten_channel(hub_vec32_t color,hub_vec32_t scale,unsigned limit)
{
    hub_vec32_t scaled=((color&limit)*scale)>>16;
    return (scaled|((limit-scaled)>>16))&limit;
}
static inline hub_vec32_t brighten_rgb565(hub_vec32_t v,hub_vec32_t scale)
{
    return (brighten_channel(v>>11,scale,31)<<11)|
           (brighten_channel(v>>5,scale,63)<<5)|brighten_channel(v,scale,31);
}
#endif

void hub_ui_copy_brightness(uint16_t *dst,const uint16_t *src,uint32_t pixels,
                            unsigned brightness,unsigned cached_brightness)
{
    if(brightness==cached_brightness||!cached_brightness){hub_ui_copy_pixels(dst,src,pixels);return;}
#ifdef HUB_DRAW_VECTOR
    if(brightness>cached_brightness&&brightness<=100&&pixels>=8&&
       (((uintptr_t)dst|(uintptr_t)src)&15U)==0){
        unsigned factor=((brightness<<16)+cached_brightness-1)/cached_brightness;
        hub_vec32_t scale={factor,factor,factor,factor};
        while(pixels>=8){
            hub_vec32_t v=*(const hub_vec32_t*)src;
            *(hub_vec32_t*)dst=brighten_rgb565(v,scale)|(brighten_rgb565(v>>16,scale)<<16);
            dst+=8;src+=8;pixels-=8;
        }
        if(!pixels)return;
    }
    if(brightness<=cached_brightness&&cached_brightness<=100&&
       (((uintptr_t)dst^(uintptr_t)src)&15U)==0){
        /* ceil(2^24/d) gives exact floor(channel*b/d) over every supported
         * channel and brightness. The largest product fits uint32_t. */
        unsigned factor=brightness*((0x1000000U+cached_brightness-1)/cached_brightness);
        while(pixels&&((uintptr_t)dst&15U)){
            unsigned v=*src++;
            *dst++=(uint16_t)(((v>>11)*brightness/cached_brightness<<11)|
                ((((v>>5)&63)*brightness/cached_brightness)<<5)|((v&31)*brightness/cached_brightness));
            pixels--;
        }
        hub_vec32_t scale={factor,factor,factor,factor};
        while(pixels>=8){
            hub_vec32_t v=*(const hub_vec32_t*)src;
            hub_vec32_t low=((((v>>11)&31)*scale)>>24)<<11;
            low|=(((((v>>5)&63)*scale)>>24)<<5)|(((v&31)*scale)>>24);
            hub_vec32_t high=((((v>>27)&31)*scale)>>24)<<11;
            high|=(((((v>>21)&63)*scale)>>24)<<5)|((((v>>16)&31)*scale)>>24);
            *(hub_vec32_t*)dst=low|(high<<16);
            dst+=8;src+=8;pixels-=8;
        }
        if(!pixels)return;
    }
#endif
    /* 256 bytes of tables on the renderer stack, not another image cache.
     * No divides or multiplies in the full-frame hub_pixel loop. Always map from
     * the untouched cache, so repeated slider motion cannot accumulate loss. */
    uint16_t red[32],green[64],blue[32];
    for(unsigned i=0;i<64;i++){
        unsigned v=i*brightness/cached_brightness;
        green[i]=(uint16_t)((v>63?63:v)<<5);
        if(i<32){blue[i]=(uint16_t)(v>31?31:v);red[i]=(uint16_t)(blue[i]<<11);}
    }
#define MAP_PIXEL(v) (red[(v)>>11]|green[((v)>>5)&63]|blue[(v)&31])
    while(pixels>=4){
        uint16_t a=src[0],b=src[1],c=src[2],d=src[3];
        dst[0]=MAP_PIXEL(a);dst[1]=MAP_PIXEL(b);dst[2]=MAP_PIXEL(c);dst[3]=MAP_PIXEL(d);
        src+=4;dst+=4;pixels-=4;
    }
    while(pixels--){uint16_t v=*src++;*dst++=MAP_PIXEL(v);}
#undef MAP_PIXEL
}

void hub_ui_init(hub_ui_t *s, uint16_t w, uint16_t h)
{
    memset(s, 0, sizeof(*s));
    s->panel_w=w; s->panel_h=h; s->brightness=100; s->home=true;
    s->ball_nx=65535; s->ball_ny=32768; s->transition_from=s->transition_to=256;
}
void hub_ui_size(const hub_ui_t *s, int *w, int *h)
{
    *w=(s->rotation&1)?s->panel_h:s->panel_w;
    *h=(s->rotation&1)?s->panel_w:s->panel_h;
}
void hub_ui_to_panel(const hub_ui_t *s, int x, int y, int *px, int *py)
{
    switch (s->rotation&3) {
    case 1: *px=s->panel_w-1-y; *py=x; break;
    case 2: *px=s->panel_w-1-x; *py=s->panel_h-1-y; break;
    case 3: *px=y; *py=s->panel_h-1-x; break;
    default: *px=x; *py=y; break;
    }
}
void hub_ui_from_panel(const hub_ui_t *s, int px, int py, int *x, int *y)
{
    switch (s->rotation&3) {
    case 1: *x=py; *y=s->panel_w-1-px; break;
    case 2: *x=s->panel_w-1-px; *y=s->panel_h-1-py; break;
    case 3: *x=s->panel_h-1-py; *y=px; break;
    default: *x=px; *y=py; break;
    }
}
static unsigned tween(unsigned from,unsigned to,uint32_t start,uint32_t now)
{
    uint32_t elapsed=now-start;if(elapsed>=hub_theme.transition_ms)return to;
    int u=(int)(elapsed*256/hub_theme.transition_ms),v=256-u,ease=256-v*v*v/65536;
    return (unsigned)((int)from+((int)to-(int)from)*ease/256);
}
unsigned hub_ui_amount(const hub_ui_t *s,uint32_t now)
{return tween(s->transition_from,s->transition_to,s->transition_ms,now);}
unsigned hub_ui_settings_amount(const hub_ui_t *s,uint32_t now)
{return tween(s->settings_from,s->settings_to,s->settings_ms,now);}
void hub_ui_advance(hub_ui_t *s,uint32_t now)
{
    if(now<s->uptime_last_ms)s->uptime_wraps++;
    s->uptime_last_ms=now;
    if((uint32_t)(now-s->transition_ms)>=hub_theme.transition_ms)s->transition_from=s->transition_to;
    if((uint32_t)(now-s->settings_ms)>=hub_theme.transition_ms)s->settings_from=s->settings_to;
}
uint64_t hub_ui_uptime_ms(const hub_ui_t *s,uint32_t now)
{
    /* A render can follow the hardware rollover before the next UI tick. */
    uint32_t wraps=s->uptime_wraps+(now<s->uptime_last_ms);
    return ((uint64_t)wraps<<32)|now;
}
uint64_t hub_clock_elapsed(const hub_ui_t *s,uint32_t now)
{
    uint64_t stamp=hub_ui_uptime_ms(s,now);
    if(!s->clock_valid)return stamp;
    if(stamp<s->clock_at_ms)stamp+=UINT64_C(1)<<32;
    return stamp-s->clock_at_ms;
}
void hub_clock_set(hub_ui_t *s,uint32_t seconds,uint32_t now)
{
    s->clock_at_ms=hub_ui_uptime_ms(s,now);
    s->clock_seconds=seconds%86400U;
    s->clock_valid=true;
}
void hub_ui_set_home(hub_ui_t *s,bool home,uint32_t now,bool animate)
{
    s->transition_from=animate?(uint16_t)hub_ui_amount(s,now):(home?256:0);
    s->transition_to=home?256:0;s->transition_ms=now;s->home=home;
    if(!home){s->desktop=s->pad=false;s->music=false;s->settings=false;s->settings_from=s->settings_to=0;}
}
void hub_ui_ball(const hub_ui_t *s,int *x,int *y,int *r)
{
    int w,h;hub_ui_size(s,&w,&h);*r=HUB_BALL_RADIUS;
    *x=29+(int)((uint32_t)s->ball_nx*(w-58)/65535);
    *y=29+(int)((uint32_t)s->ball_ny*(h-58)/65535);
}
static bool inside(hub_rect_t r,int x,int y)
{return x>=r.x&&x<r.x+r.w&&y>=r.y&&y<r.y+r.h;}

enum { EDGE_TOP=1, EDGE_RIGHT, EDGE_BOTTOM };
enum { EDGE_BAND=18, EDGE_TRAVEL=48, EDGE_JITTER=8, EDGE_TIMEOUT_MS=300 };

static uint8_t edge_side(const hub_ui_t *s,int x,int y)
{
    int w,h;
    hub_ui_size(s,&w,&h);
    if(x<0||y<0||x>=w||y>=h)return 0;
    if(y<=EDGE_BAND)return EDGE_TOP;
    if(w-1-x<=EDGE_BAND)return EDGE_RIGHT;
    if(h-1-y<=EDGE_BAND)return EDGE_BOTTOM;
    return 0;
}

uint8_t hub_ui_hit(const hub_ui_t *s,int x,int y)
{
    if(!s->home){
        if(s->orb_hidden||(s->video_valid&&edge_side(s,x,y)))return HUB_NONE;
        int cx,cy,r;hub_ui_ball(s,&cx,&cy,&r);
        return (x-cx)*(x-cx)+(y-cy)*(y-cy)<=(r+7)*(r+7)?HUB_OPEN:HUB_NONE;
    }
    if(s->settings&&!s->desktop){
        hub_rect_t p,v,d;hub_ui_settings_rect(s,&p);hub_ui_slider_rect(s,true,&v);hub_ui_slider_rect(s,false,&d);
        if(!inside(p,x,y))return HUB_SETTINGS_CLOSE;
#if HUB_THEME_BUNDLE
        if(y<p.y+73&&x<p.x+p.w-83)return HUB_DESK;
#endif
        /* The local UAC1 gain remains usable after a bridge expires. */
        if(inside(v,x,y))return (s->volume_valid||s->bridge_volume)?HUB_SLIDER_VOLUME:HUB_NONE;
        if(inside(d,x,y))return HUB_SLIDER_DIM;
    }
    hub_button_t b[16];int n=hub_ui_buttons(s,b);
    for(int i=0;i<n;i++)if(inside((hub_rect_t){b[i].x,b[i].y,b[i].w,b[i].h},x,y))return b[i].action;
    return HUB_NONE;
}
bool hub_ui_touch(hub_ui_t *s,bool down,int px,int py,uint8_t *action)
{
    int x,y;hub_ui_from_panel(s,px,py,&x,&y);*action=HUB_NONE;
    uint8_t hit=hub_ui_hit(s,x,y);
    if(down&&!s->touching){
        s->touching=true;s->pressed=hit;s->consumed=(s->home&&!s->pad)||hit==HUB_OPEN||s->transition_from!=s->transition_to;
        if(s->transition_from!=s->transition_to||s->settings_from!=s->settings_to)s->pressed=HUB_NONE;
        s->down_x=x;s->down_y=y;s->dragging=false;
        int r;hub_ui_ball(s,&s->ball_down_x,&s->ball_down_y,&r);
    }
    bool consumed=s->consumed;
    if(s->touching&&s->pressed==HUB_OPEN){
        int dx=x-s->down_x,dy=y-s->down_y;
        if(dx*dx+dy*dy>64)s->dragging=true;
        if(s->dragging){
            int w,h;hub_ui_size(s,&w,&h);
            int bx=hub_clampi(s->ball_down_x+dx,29,w-29),by=hub_clampi(s->ball_down_y+dy,29,h-29);
            uint16_t nx=(uint16_t)((uint32_t)(bx-29)*65535/(w-58)),ny=(uint16_t)((uint32_t)(by-29)*65535/(h-58));
            if(nx!=s->ball_nx||ny!=s->ball_ny){s->ball_nx=nx;s->ball_ny=ny;s->ball_revision++;}
        }
    }
    if(s->touching&&(s->pressed==HUB_SLIDER_DIM||s->pressed==HUB_SLIDER_VOLUME)){
        bool volume=s->pressed==HUB_SLIDER_VOLUME;hub_rect_t r;hub_ui_slider_rect(s,volume,&r);
        int min=volume?0:20,level=min+(hub_clampi(r.y+r.h-1-y,0,r.h-1)*(100-min)+(r.h-1)/2)/(r.h-1);
        if(volume){if(s->volume!=level){s->volume=(uint8_t)level;s->volume_revision++;}}
        else s->brightness=(uint8_t)level;
    }
    if(!down&&s->touching){
        if(consumed&&!s->dragging&&hit==s->pressed&&hit!=HUB_SLIDER_DIM&&hit!=HUB_SLIDER_VOLUME)*action=hit;
        s->touching=false;s->pressed=HUB_NONE;s->consumed=false;s->dragging=false;
    }
    return consumed;
}

void hub_ui_edge_begin(hub_edge_touch_t *e,const hub_ui_t *s,int px,int py,uint32_t now)
{
    int x,y;
    hub_ui_from_panel(s,px,py,&x,&y);
    *e=(hub_edge_touch_t){.x=x,.y=y,.started_ms=now,.side=edge_side(s,x,y),.rotation=s->rotation};
}

uint8_t hub_ui_edge_move(hub_edge_touch_t *e,const hub_ui_t *s,int px,int py,uint32_t now)
{
    if(!e->side)return HUB_NONE;
    if(s->rotation!=e->rotation||px<0||py<0||px>=s->panel_w||py>=s->panel_h||
       (uint32_t)(now-e->started_ms)>=EDGE_TIMEOUT_MS){
        e->side=0;
        return HUB_NONE;
    }
    int x,y;
    hub_ui_from_panel(s,px,py,&x,&y);
    int dx=x-e->x,dy=y-e->y;
    int along=-dx,cross=abs(dy);
    uint8_t action=HUB_OPEN;
    if(e->side==EDGE_TOP){
        if(!e->direction&&abs(dx)>=EDGE_JITTER)e->direction=dx>0?1:-1;
        along=e->direction?dx*e->direction:abs(dx);
        action=e->direction>0?HUB_NEXT:HUB_PREV;
    }else if(e->side==EDGE_BOTTOM){
        along=-dy;
        cross=abs(dx);
    }
    if(along<e->peak-EDGE_JITTER||(cross>12&&along<2*cross)){
        e->side=0;
        return HUB_NONE;
    }
    if(along>e->peak)e->peak=along;
    if(along<EDGE_TRAVEL||along<2*cross)return HUB_NONE;
    e->side=0;
    return action;
}

void hub_ui_action(hub_ui_t *s,uint8_t action,uint32_t now)
{
    s->flash=action;s->flash_ms=now;
    if(action==HUB_DESK){
        s->desktop=true;s->pad=false;s->settings=true;
        unsigned t=(s->clock_seconds+hub_clock_elapsed(s,now)/1000U)%86400U;
        s->edit_hour=t/3600;s->edit_minute=t/60%60;
    }
    else if(action==HUB_BACK){s->desktop=s->pad=false;}
    else if(action==HUB_POINTER)s->pointer_mode=(s->pointer_mode+1)%4;
    else if(action==HUB_PAD)s->pad=true;
    else if(action==HUB_TURN){s->rotation=(s->rotation+1)%4;s->ball_revision++;}
    else if(action==HUB_HOUR)s->edit_hour=(s->edit_hour+1)%24;
    else if(action==HUB_MINUTE)s->edit_minute=(s->edit_minute+1)%60;
    else if(action==HUB_SET_TIME)hub_clock_set(s,s->edit_hour*3600+s->edit_minute*60,now);
    else if(action==HUB_MUSIC){
        s->desktop=s->pad=false;
        s->music=true;s->settings=false;s->settings_from=s->settings_to=0;s->user_home=true;
        hub_ui_set_home(s,true,now,false);
    }
    else if(action==HUB_MUSIC_HOME){s->music=false;s->user_home=true;hub_ui_set_home(s,true,now,false);}
    else if(action==HUB_MUSIC_RETURN){
        s->music=false;s->user_home=!s->video_valid;hub_ui_set_home(s,!s->video_valid,now,false);
    }
    else if(action==HUB_OPEN&&s->pad)s->pad=false;
    else if(action==HUB_OPEN){s->user_home=true;hub_ui_set_home(s,true,now,true);}
    else if(action==HUB_RETURN&&s->video_valid){s->user_home=false;hub_ui_set_home(s,false,now,true);}
    else if(action==HUB_SETTINGS||action==HUB_SETTINGS_CLOSE){
        s->settings_from=(uint16_t)hub_ui_settings_amount(s,now);s->settings=action==HUB_SETTINGS;
        s->settings_to=s->settings?256:0;s->settings_ms=now;
    }
    else if(action==HUB_DIM_DOWN)s->brightness=(uint8_t)hub_clampi(s->brightness-10,20,100);
    else if(action==HUB_DIM_UP)s->brightness=(uint8_t)hub_clampi(s->brightness+10,20,100);
    else if(action==HUB_ORB_TOGGLE){s->orb_hidden=!s->orb_hidden;s->ball_revision++;}
}
