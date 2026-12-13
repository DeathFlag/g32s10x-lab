/* Development starting point. All actions use the shared state/protocol. */
#include "ui/hub_theme.h"
#include <stdio.h>
#include <string.h>
const hub_theme_info_t hub_theme={HUB_THEME_ID,HUB_THEME_VERSION,0x10212A,320,false,false,false,false};
bool hub_theme_prepare_glass(const hub_ui_t *s,const uint16_t *in,uint16_t *out)
{(void)s;(void)in;(void)out;return false;}
static void button(hub_canvas_t *c,hub_button_t b)
{
    bool active=c->s->pressed==b.action;
    hub_rect(c,b.x,b.y,b.w,b.h,active?0x477C80:0x25404E);
    hub_line(c,b.x,b.y,b.x+b.w-1,b.y,0x77BCBA);
    hub_text(c,b.x+12,b.y+(b.h-16)/2,b.label,1,0xE6F5F2);
}
static void slider(hub_canvas_t *c,bool volume)
{
    hub_rect_t r;hub_theme_slider_rect(c->s,volume,&r);
    int level=volume?c->s->volume:c->s->brightness,min=volume?0:20;
    bool valid=!volume||c->s->volume_valid;
    int fill=valid?(level-min)*r.h/(100-min):0;
    hub_rect(c,r.x,r.y,r.w,r.h,0x132832);
    hub_rect(c,r.x,r.y+r.h-fill,r.w,fill,0x73B6B5);
    char label[16];if(valid)snprintf(label,sizeof(label),"%d%%",level);else snprintf(label,sizeof(label),"--");
    hub_text(c,r.x+8,r.y+r.h/2-8,label,1,0xE6F5F2);
    hub_text(c,r.x-4,r.y+r.h+12,volume?"VOLUME":"BRIGHTNESS",1,0xE6F5F2);
}
void hub_theme_render(const hub_ui_t *s,uint16_t *pixels,uint32_t now,const uint16_t *material,hub_settings_cache_t *cache)
{
    (void)material;(void)cache;
    unsigned amount=hub_ui_amount(s,now);if(!amount)return;
    hub_canvas_t c={.s=s,.p=pixels,.opacity=amount};hub_ui_size(s,&c.w,&c.h);c.x1=c.w;c.y1=c.h;
    hub_rect_alpha(&c,0,0,c.w,c.h,hub_theme.background,244);
    hub_text(&c,24,30,"G32 / TEMPLATE",1,0x7DDCD5);
    char clock[16];
    if(s->clock_valid){
        uint32_t t=(s->clock_seconds+(uint32_t)(hub_clock_elapsed(s,now)%86400000U)/1000)%86400;
        snprintf(clock,sizeof(clock),"%02u:%02u:%02u",(unsigned)(t/3600),(unsigned)(t/60%60),(unsigned)(t%60));
    }else snprintf(clock,sizeof(clock),"--:--:--");
    hub_text(&c,24,100,clock,3,0xE6F5F2);
    hub_text(&c,24,160,s->clock_valid?"LOCAL TIME":"WAIT PC SYNC",1,0x7DDCD5);
    hub_ui_t page=*s;page.settings=false;hub_button_t b[16];int n=hub_theme_buttons(&page,b);
    for(int i=0;i<n;i++)button(&c,b[i]);
    hub_text(&c,24,c.h-36,s->stream_alive?"STREAM LIVE":"STANDBY",1,0x7DDCD5);
    unsigned modal=hub_ui_settings_amount(s,now);if(!modal)return;
    hub_rect_alpha(&c,0,0,c.w,c.h,0x060D13,modal*150/256);
    hub_rect_t p;hub_theme_settings_rect(s,&p);c.opacity=amount*modal/256;
    hub_rect(&c,p.x,p.y,p.w,p.h,0x25404E);hub_text(&c,p.x+24,p.y+26,"DISPLAY SETTINGS",1,0xE6F5F2);
    slider(&c,true);slider(&c,false);page.settings=true;n=hub_theme_buttons(&page,b);
    for(int i=0;i<n;i++){if(b[i].action==HUB_MUTE)b[i].label=s->muted?"MUTE / ON":"MUTE / OFF";button(&c,b[i]);}
}
