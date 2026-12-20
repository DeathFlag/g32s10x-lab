#include "ui/hub_theme.h"
#include "hub_simd.h"
#include <stdlib.h>
#include <string.h>
void hub_ui_copy_pixels(uint16_t *dst,const uint16_t *src,uint32_t pixels)
{
    graphics565_copy_pixels(dst,src,pixels);
}

void hub_ui_copy_brightness(uint16_t *dst,const uint16_t *src,uint32_t pixels,
                            unsigned brightness,unsigned cached_brightness)
{
    graphics565_copy_brightness(dst,src,pixels,brightness,cached_brightness);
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
enum { EDGE_BAND=14, EDGE_TRAVEL=48, EDGE_JITTER=8, EDGE_TIMEOUT_MS=160 };

static uint8_t edge_side(const hub_ui_t *s,int x,int y)
{
    int w,h;
    hub_ui_size(s,&w,&h);
    if(x<0||y<0||x>=w||y>=h)return 0;
    /* Only reserve center bands on right & bottom when the floating orb is
     * hidden, so taskbar corners, close X buttons, and scrollbars stay instant. */
    if(w-1-x<=EDGE_BAND && y>=h/4 && y<=3*h/4)return EDGE_RIGHT;
    if(h-1-y<=EDGE_BAND && x>=w/4 && x<=3*w/4)return EDGE_BOTTOM;
    return 0;
}

uint8_t hub_ui_hit(const hub_ui_t *s,int x,int y)
{
    if(!s->home){
        if(s->orb_hidden)return HUB_NONE;
        int cx,cy,r;hub_ui_ball(s,&cx,&cy,&r);
        return (x-cx)*(x-cx)+(y-cy)*(y-cy)<=(r+7)*(r+7)?HUB_OPEN:HUB_NONE;
    }
    if(s->settings&&!s->desktop){
        hub_rect_t p,v,d;hub_ui_settings_rect(s,&p);hub_ui_slider_rect(s,true,&v);hub_ui_slider_rect(s,false,&d);
        /* AETHER cancels on exit. The backdrop and X share an action but
         * must not share a press, even when no sample lands in the gap. */
        bool aether=!strcmp(hub_theme.id,"steampunk");
        if(!inside(p,x,y))return aether?HUB_SETTINGS_OUTSIDE:HUB_SETTINGS_CLOSE;
#if HUB_THEME_BUNDLE
        if(y<p.y+(aether?65:73)&&x<p.x+p.w-83)return HUB_DESK;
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
    /* AETHER caps release as soon as the finger leaves. Slider and orb
     * drags retain capture until lift, including beyond the end stops. */
    if(down && s->touching && s->home && !s->desktop && !s->music &&
       s->pressed!=hit && s->pressed!=HUB_SLIDER_VOLUME && s->pressed!=HUB_SLIDER_DIM &&
       !strcmp(hub_theme.id,"steampunk"))s->pressed=HUB_NONE;
    if(!down&&s->touching){
        if(consumed&&!s->dragging&&hit==s->pressed&&hit!=HUB_SLIDER_DIM&&hit!=HUB_SLIDER_VOLUME)
            *action=hit==HUB_SETTINGS_OUTSIDE?HUB_SETTINGS_CLOSE:hit;
        s->touching=false;s->pressed=HUB_NONE;s->consumed=false;s->dragging=false;
    }
    return consumed;
}

void hub_ui_edge_begin(hub_edge_touch_t *e,const hub_ui_t *s,int px,int py,uint32_t now)
{
    if(!s->orb_hidden){
        *e=(hub_edge_touch_t){0};
        return;
    }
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
