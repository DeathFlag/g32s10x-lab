#define HUB_THEME_PROVIDER endfield_
#include "ui/hub_theme.h"
#include "style.h"
void hub_theme_settings_rect(const hub_ui_t *s,hub_rect_t *r)
{
    int w,h;hub_ui_size(s,&w,&h);
    int height=(w>h?384:490)+64*HUB_THEME_BUNDLE;
    int width=w>h?558:w-76;
    *r=(hub_rect_t){(w-width)/2,(h-height)/2-((w<h&&HUB_THEME_BUNDLE)?12:0),width,height};
}

void hub_theme_slider_rect(const hub_ui_t *s,bool volume,hub_rect_t *r)
{
    hub_rect_t p;hub_theme_settings_rect(s,&p);
    bool land=p.w>450;
    int bw=land?106:98, gap=land?88:52;
    int x=p.x+(p.w-2*bw-gap)/2+(volume?0:bw+gap);
    *r=(hub_rect_t){x,p.y+85+64*HUB_THEME_BUNDLE,bw,land?172:268};
}

hub_rect_t endfield_segment(const hub_ui_t *s,bool current)
{
    hub_rect_t p;hub_theme_settings_rect(s,&p);
    return (hub_rect_t){p.x+p.w/2+(current?3:-179),p.y+79,176,52};
}

int hub_theme_buttons(const hub_ui_t *s,hub_button_t out[16])
{
    int w,h,n=0;hub_ui_size(s,&w,&h);
    if(s->settings){
        hub_rect_t p;hub_theme_settings_rect(s,&p);
        int x=p.x+p.w/2,y=p.y+p.h-78;
        out[n++]=(hub_button_t){p.x+p.w-72,p.y+15,48,48,HUB_SETTINGS_CLOSE,"X"};
        out[n++]=(hub_button_t){x-179,y,175,54,HUB_MUTE,"静音"};
        out[n++]=(hub_button_t){x+4,y,175,54,HUB_ORB_TOGGLE,"浮球"};
#if HUB_THEME_BUNDLE
        hub_rect_t b=endfield_segment(s,false);
        out[n++]=(hub_button_t){b.x,b.y,b.w,b.h,HUB_THEME_SWITCH,"AETHER"};
#endif
        return n;
    }
    bool land=w>h;int left=land?350:30,top=land?144:386;
    int gap=land?8:12,bw=(w-left-30-gap)/2,bh=land?52:(HUB_THEME_BUNDLE?64:82);
    const uint8_t a[]={HUB_SETTINGS,HUB_PLAY,HUB_PREV,HUB_NEXT,HUB_FILES,HUB_NOTES,HUB_CALC,HUB_CUSTOM};
    const char *labels[]={"DISPLAY SETTINGS","PLAY / PAUSE","PREVIOUS","NEXT","FILES","NOTES","CALCULATOR","APP SLOT"};
    for(int i=0;i<8;i++)out[n++]=(hub_button_t){left+(i%2)*(bw+gap),top+(i/2)*(bh+gap),bw,bh,a[i],labels[i]};
    out[n++]=(hub_button_t){w-182,30,154,52,HUB_RETURN,"RETURN >"};
#if HUB_THEME_BUNDLE
    out[n++]=land?(hub_button_t){350,30,244,52,HUB_THEME_SWITCH,"AETHER"}:
                  (hub_button_t){30,698,420,54,HUB_THEME_SWITCH,"AETHER"};
#endif
    return n;
}
