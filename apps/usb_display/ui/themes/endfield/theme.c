#include "ui/hub_theme.h"
#include "ui/widgets/hub_nixie.h"
#include "style.h"
#include <stdio.h>
#include <string.h>
const hub_theme_info_t hub_theme={HUB_THEME_ID,HUB_THEME_VERSION,BG,320,true,true};
const hub_glass_style_t endfield_glass={BG,INK,0x36423c,216,80,144,14};
bool hub_theme_prepare_glass(const hub_ui_t *s,const uint16_t *small,uint16_t *out)
{return hub_glass_prepare_home(s,small,out,&endfield_glass);}
static const char *cn_label(uint8_t action)
{
    switch(action){
    case HUB_SETTINGS:return "副屏设置";case HUB_RETURN:return "返回投屏";
    case HUB_PLAY:return "播放暂停";case HUB_PREV:return "上一首";case HUB_NEXT:return "下一首";
    case HUB_FILES:return "文件管理";case HUB_CUSTOM:return "自定应用";
    case HUB_NOTES:return "记事本";case HUB_CALC:return "计算器";
    case HUB_MUTE:return "静音切换";default:return "";
    }
}
static void card(hub_canvas_t *c,hub_button_t b,uint32_t now)
{
    bool active=c->s->pressed==b.action||(c->s->flash==b.action&&(uint32_t)(now-c->s->flash_ms)<230);
    bool light=b.action==HUB_SETTINGS||(b.action==HUB_RETURN&&c->s->video_valid);
    uint32_t bg=active?YELLOW:(light?0xbfc8ad:PANEL),fg=(active||light)?INK:WHITE;
    if(b.action==HUB_RETURN&&light)bg=YELLOW;
    for(int y=0;y<b.h;y++){
        int inset=(b.h-y)*10/b.h;
        hub_rect_alpha(c,b.x+inset,b.y+y,b.w-inset-4,1,bg,light?232:208);
    }
    hub_line(c,b.x+10,b.y,b.x+b.w-4,b.y,active?YELLOW:MUTED);
    if(b.action==HUB_MUSIC)hub_chinese(c,b.x+16,b.y+7,"音乐空间",fg);
    else hub_chinese(c,b.x+16,b.y+7,cn_label(b.action),fg);
    hub_text(c,b.x+16,b.y+34,b.action==HUB_RETURN&&!c->s->video_valid?"WAIT FOR STREAM":b.label,1,fg);
    hub_rect(c,b.x+b.w-13,b.y+10,3,14,active?WHITE:YELLOW);
}
static void slider(hub_canvas_t *c,bool volume)
{
    hub_rect_t r;hub_ui_slider_rect(c->s,volume,&r);
    int level=volume?c->s->volume:c->s->brightness;
    bool valid=!volume||c->s->volume_valid;
    int filled=valid?(level-(volume?0:20))*r.h/(volume?100:80):0;
    for(int y=0;y<r.h;y++){
        int cut=y<14?14-y:(y>=r.h-14?y-(r.h-14):0);
        hub_rect_alpha(c,r.x+cut,r.y+y,r.w-cut*2,1,0x13201e,228);
        if(y>=r.h-filled)hub_rect_alpha(c,r.x+cut,r.y+y,r.w-cut*2,1,volume?0xd7ddcb:YELLOW,240);
    }
    hub_line(c,r.x+14,r.y,r.x+r.w-14,r.y,MUTED);
    hub_line(c,r.x,r.y+14,r.x,r.y+r.h-14,MUTED);
    if(valid){
        int yy=hub_clampi(r.y+r.h-filled,r.y+12,r.y+r.h-12);
        hub_rect(c,r.x+r.w/2-15,yy,30,3,INK);
    }
    char value[12];if(valid)snprintf(value,sizeof(value),"%u%%",level);else snprintf(value,sizeof(value),"--");
    hub_text(c,r.x+(r.w-(int)strlen(value)*16)/2,r.y+r.h/2-15,value,2,filled>r.h/2?INK:WHITE);
    hub_chinese(c,r.x+(r.w-(volume?44:88))/2,r.y+r.h+12,volume?"音量":"屏幕亮度",WHITE);
}
static void settings_controls(hub_canvas_t *glass,hub_rect_t p)
{
    hub_line(glass,p.x+14,p.y,p.x+p.w-1,p.y,0xc6cfad);
    hub_line(glass,p.x,p.y+14,p.x,p.y+p.h-1,0x8b967b);
    hub_line(glass,p.x,p.y+p.h-1,p.x+p.w-14,p.y+p.h-1,0x8b967b);
    hub_rect(glass,p.x+24,p.y+23,4,44,YELLOW);
    hub_chinese(glass,p.x+40,p.y+23,"副屏设置",WHITE);
    hub_text(glass,p.x+40,p.y+49,"DISPLAY / CONTROL",1,YELLOW);
    hub_text(glass,p.x+p.w-54,p.y+22,"X",2,WHITE);
    slider(glass,true);slider(glass,false);
    hub_text(glass,p.x+32,p.y+p.h-43,glass->s->muted?"MUTE / ON":"MUTE / OFF",1,YELLOW);
    hub_chinese(glass,p.x+p.w-120,p.y+p.h-46,"静音切换",WHITE);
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
    else hub_rect_alpha(c,0,0,c->w,c->h,INK,amount*80/256);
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
    bool land=c.w>c.h;char str[80];
    hub_cached_background(&c,material,BG,216);
    int drift=(int)((now/180)%52);
    for(int k=-c.h;k<c.w;k+=52)hub_line(&c,k+drift,0,k+c.h+drift,c.h,0x344137);
    int cx=land?168:240,cy=land?247:244,r=land?119:112;
    for(int i=0;i<4;i++)hub_circle(&c,cx,cy,r+i*5,0x65704d);
    hub_circle(&c,cx,cy,r-13,0x465239);
    int phase=(int)((now/90)%80),sx=cx-r+phase*2*r/79;
    hub_line(&c,sx,cy-r/2,sx,cy+r/2,0x7c853a);
    hub_rect(&c,28,28,4,60,YELLOW);hub_text(&c,42,25,"ENDFIELD / G32",1,MUTED);
    hub_text(&c,40,46,"THE HUB",3,WHITE);
    hub_text(&c,40,100,s->host_alive?"PC CONTROL LINK / ONLINE":"LOCAL TERMINAL / THE HUB",1,YELLOW);
    hub_nixie_draw(&c,cx,cy,now,MUTED,YELLOW);
    /* Render underlying home regardless of whether the modal is open. */
    hub_ui_t page=*s;page.settings=false;hub_button_t b[16];int n=hub_ui_buttons(&page,b);
    for(int i=0;i<n;i++)card(&c,b[i],now);
    int info_y=land?391:746;
    if(s->cpu_valid)snprintf(str,sizeof(str),"V1 BUSY %lu.%lu%%",(unsigned long)(s->cpu_x10/10),(unsigned long)(s->cpu_x10%10));
    else snprintf(str,sizeof(str),"V1 BUSY --");
    hub_text(&c,28,info_y,str,1,WHITE);
    if(s->heap_valid)snprintf(str,sizeof(str),"HEAP %lu KiB",(unsigned long)(s->heap_free/1024));
    else snprintf(str,sizeof(str),"HEAP --");
    hub_text(&c,28,info_y+20,str,1,MUTED);
    if(s->rates_valid)snprintf(str,sizeof(str),"VIDEO SUB %lu.%lu/s",(unsigned long)(s->submit_x10/10),(unsigned long)(s->submit_x10%10));
    else snprintf(str,sizeof(str),"VIDEO SUB --");
    hub_text(&c,land?350:260,info_y,str,1,MUTED);
    snprintf(str,sizeof(str),"DIM %u%% / %s",s->brightness,s->stream_alive?"STREAM LIVE":"STANDBY");
    hub_text(&c,28,c.h-24,str,1,YELLOW);
    if(s->flash>=HUB_VOL_DOWN&&s->flash<=HUB_CUSTOM&&(uint32_t)(now-s->flash_ms)<1500)
        hub_text(&c,land?355:260,c.h-24,s->host_result==1?"REQUEST SENT":"USB UNAVAILABLE",1,YELLOW);
    settings(&c,now,settings_cache);
}
