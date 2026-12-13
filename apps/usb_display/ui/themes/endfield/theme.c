#define HUB_THEME_PROVIDER endfield_
#include "ui/hub_theme.h"
#include "style.h"
#include <stdio.h>
#include <string.h>
#if HUB_THEME_BUNDLE
#include "hub_theme_ball.h"
const hub_theme_info_t hub_theme={"endfield",HUB_ENDFIELD_VERSION,BG,320,true,true,false,false};
const hub_theme_ops_t endfield_ops={
    .info=&hub_theme,.settings_rect=hub_theme_settings_rect,.slider_rect=hub_theme_slider_rect,
    .buttons=hub_theme_buttons,.render=hub_theme_render,.render_retained=hub_theme_render_retained,
    .frame_period=hub_theme_frame_period,.prepare_glass=hub_theme_prepare_glass,.ball_color=hub_theme_ball_color,
    .start=hub_theme_start,.stop=hub_theme_stop,.is_opaque=hub_theme_is_opaque,
    .can_skip_idle=hub_theme_can_skip_idle,.has_live_motion=hub_theme_has_live_motion,
    .print_status=hub_theme_print_status,
};
#else
const hub_theme_info_t hub_theme={HUB_THEME_ID,HUB_THEME_VERSION,BG,320,true,true,false,false};
#endif
const hub_glass_style_t endfield_glass={BG,INK,0x36423c,216,HUB_THEME_BUNDLE?148:80,144,14};
static void slider(hub_canvas_t *c,bool volume)
{
    hub_rect_t r;hub_ui_slider_rect(c->s,volume,&r);
    int level=volume?c->s->volume:c->s->brightness;
    bool valid=!volume||c->s->volume_valid;
    int filled=valid?hub_clampi(level-(volume?0:20),0,volume?100:80)*r.h/(volume?100:80):0;
    int x0=r.x*256,y0=r.y*256,x1=(r.x+r.w)*256,y1=(r.y+r.h)*256,cut=14*256;
    /* Sample the 45-degree chamfers halfway down each row. */
    hub_point_q8_t outline[]={{x0+cut-128,y0},{x1-cut+128,y0},{x1,y0+cut-128},{x1,y1-cut+128},
                              {x1-cut+128,y1},{x0+cut-128,y1},{x0,y1-cut+128},{x0,y0+cut-128}};
    hub_canvas_t fill=*c;
    fill.opacity=c->opacity*228/256;
    hub_polygon_aa(&fill,outline,8,0x13201e);
    if(filled){
        fill.y0=hub_clampi(r.y+r.h-filled,c->y0,c->y1);
        fill.opacity=c->opacity*240/256;
        hub_polygon_aa(&fill,outline,8,volume?0xd7ddcb:YELLOW);
    }
    hub_line(c,r.x+14,r.y,r.x+r.w-14,r.y,MUTED);
    hub_line(c,r.x,r.y+14,r.x,r.y+r.h-14,MUTED);
    if(valid){
        int yy=hub_clampi(r.y+r.h-filled,r.y+12,r.y+r.h-12);
        hub_rect(c,r.x+7,yy,9,3,MUTED);
        hub_rect(c,r.x+r.w-16,yy,9,3,MUTED);
    }
    char value[12];
    if(volume&&!c->s->bridge_volume){
        unsigned half=100u-(unsigned)hub_clampi(level,0,100);
        snprintf(value,sizeof(value),"%s%u%s",half?"-":"",half/2,half&1?".5":"");
    }
    else if(valid)snprintf(value,sizeof(value),"%u%%",level);else snprintf(value,sizeof(value),"--");
    hub_rect(c,r.x+r.w/2-42,r.y+r.h/2-19,84,38,INK);
    hub_text(c,r.x+(r.w-(int)strlen(value)*16)/2,r.y+r.h/2-16,value,2,volume?WHITE:YELLOW);
    if(volume)hub_text(c,r.x+r.w/2-24,r.y+r.h/2+21,c->s->bridge_volume?"PC":"HUB DB",1,WHITE);
    hub_chinese(c,r.x+(r.w-(volume?44:88))/2,r.y+r.h+12,volume?"音量":"屏幕亮度",WHITE);
}
static void switch_plate(hub_canvas_t *c,hub_rect_t b,bool bright)
{
    int l=b.x*256,t=b.y*256,r=(b.x+b.w)*256,d=(b.y+b.h)*256,cut=9*256;
    hub_point_q8_t face[]={{l+cut,t},{r,t},{r,d-cut},{r-cut,d},{l,d},{l,t+cut}};
    hub_polygon_aa(c,face,6,bright?YELLOW:INK);
    hub_line(c,b.x+9,b.y,b.x+b.w-1,b.y,bright?0xf7faab:MUTED);
}

static void settings_controls(hub_canvas_t *glass,hub_rect_t p)
{
    const hub_ui_t *s=glass->s;
    hub_ui_t modal=*s;
    modal.settings=true;
    hub_button_t keys[16];
    int count=hub_theme_buttons(&modal,keys);
    hub_line(glass,p.x+14,p.y,p.x+p.w-1,p.y,0xc6cfad);
    hub_line(glass,p.x,p.y+14,p.x,p.y+p.h-1,0x8b967b);
    hub_line(glass,p.x,p.y+p.h-1,p.x+p.w-15,p.y+p.h-1,0x8b967b);
    hub_rect(glass,p.x+24,p.y+17,4,44,YELLOW);
    hub_chinese(glass,p.x+40,p.y+17,"副屏设置",WHITE);
    hub_text(glass,p.x+40,p.y+43,HUB_THEME_BUNDLE?"DESKTOP  >":"DISPLAY / CONTROL",1,YELLOW);
    int x=keys[0].x+24,y=keys[0].y+24;
    uint32_t color=s->pressed==HUB_SETTINGS_CLOSE?YELLOW:WHITE;
    hub_line_aa(glass,x-8,y-8,x+8,y+8,550,color);
    hub_line_aa(glass,x-8,y+8,x+8,y-8,550,color);
#if HUB_THEME_BUNDLE
    hub_rect_t current=endfield_segment(s,true);
    switch_plate(glass,current,true);
    endfield_mark(glass,current.x+88,current.y+26,"ENDFIELD",15,INK);
#endif
    slider(glass,true);slider(glass,false);
    for(int i=1;i<count;i++){
        hub_button_t b=keys[i];
        bool down=s->pressed==b.action;
        switch_plate(glass,(hub_rect_t){b.x,b.y,b.w,b.h},down);
        int cy=b.y+b.h/2+(down?1:0);
        if(b.action==HUB_THEME_SWITCH){
            endfield_mark(glass,b.x+b.w/2,cy,b.label,15,down?INK:WHITE);
        }else{
            bool on=b.action==HUB_MUTE?s->muted:!s->orb_hidden;
            hub_chinese(glass,b.x+20,cy-11,b.label,down?INK:WHITE);
            hub_text(glass,b.x+79,cy-8,on?"ON":"OFF",1,down?INK:on?YELLOW:MUTED);
            hub_rect(glass,b.x+115,cy-9,40,18,down?INK:on?YELLOW:0x43554e);
            hub_rect(glass,b.x+(on?138:118),cy-6,14,12,on&&!down?INK:WHITE);
        }
    }
}
static void settings(hub_canvas_t *c,uint32_t now,hub_settings_cache_t *cache)
{
    unsigned amount=hub_ui_settings_amount(c->s,now);if(!amount)return;
    hub_rect_t p;hub_ui_settings_rect(c->s,&p);
    if(cache){
        /* Capture the clean home BEFORE dimming or drawing any modal controls. */
        if(!cache->valid||cache->rotation!=c->s->rotation||(!cache->defer_refresh&&(uint32_t)(now-cache->at_ms)>=200))
            (void)hub_glass_prepare_settings(c,p,cache,now,&endfield_glass);
        else cache->reuses++;
    }
    bool complete=cache&&cache->pixels&&cache->valid&&amount==256&&c->opacity==256;
    if(complete)hub_ui_copy_brightness(c->p,cache->pixels,(uint32_t)c->s->panel_w*c->s->panel_h,
                                       c->s->brightness,cache->brightness);
    else hub_rect_alpha(c,0,0,c->w,c->h,INK,amount*endfield_glass.shade_alpha/256);
    hub_canvas_t glass=*c;glass.opacity=c->opacity*amount/256;
    int inset=(int)((256-amount)*p.w/512);
    glass.x0=p.x+inset;glass.x1=p.x+p.w-inset;
    glass.y0=p.y+(int)((256-amount)*p.h/512);glass.y1=p.y+p.h-(int)((256-amount)*p.h/512);
    if(glass.x0<c->x0)glass.x0=c->x0;
    if(glass.x1>c->x1)glass.x1=c->x1;
    if(glass.y0<c->y0)glass.y0=c->y0;
    if(glass.y1>c->y1)glass.y1=c->y1;
    if(!complete){if(cache)hub_glass_settings_tile(&glass,p,cache,&endfield_glass);else hub_glass_frost(&glass,p,&endfield_glass);}
    settings_controls(&glass,p);
}
void hub_theme_render(const hub_ui_t *s,uint16_t *pixels,uint32_t now,const uint16_t *material,hub_settings_cache_t *settings_cache)
{
    unsigned amount=hub_ui_amount(s,now);if(!amount)return;
    hub_canvas_t c={.s=s,.p=pixels,.opacity=amount};hub_ui_size(s,&c.w,&c.h);
    int bx,by,br;hub_ui_ball(s,&bx,&by,&br);
    /* Expanding aperture anchored at the draggable orb, reversed on return. */
    c.x0=(bx-br)*(int)(256-amount)/256;c.y0=(by-br)*(int)(256-amount)/256;
    c.x1=bx+br+(c.w-bx-br)*(int)amount/256;c.y1=by+br+(c.h-by-br)*(int)amount/256;
    c.x0=hub_clampi(c.x0,0,c.w);c.x1=hub_clampi(c.x1,0,c.w);c.y0=hub_clampi(c.y0,0,c.h);c.y1=hub_clampi(c.y1,0,c.h);
    if(amount==256&&hub_ui_settings_amount(s,now)==256&&settings_cache&&settings_cache->pixels&&
       settings_cache->valid&&settings_cache->rotation==s->rotation&&
       (settings_cache->defer_refresh||(uint32_t)(now-settings_cache->at_ms)<200)){
        hub_ui_copy_brightness(pixels,settings_cache->pixels,(uint32_t)s->panel_w*s->panel_h,
                               s->brightness,settings_cache->brightness);
        settings_cache->reuses++;hub_rect_t p;hub_ui_settings_rect(s,&p);settings_controls(&c,p);return;
    }
    endfield_render_home(&c,now,material,NULL);
    settings(&c,now,settings_cache);
}
