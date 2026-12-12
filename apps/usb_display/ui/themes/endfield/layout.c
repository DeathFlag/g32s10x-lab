#define HUB_THEME_PROVIDER endfield_
#include "ui/hub_theme.h"
#include "style.h"
void hub_theme_settings_rect(const hub_ui_t *s,hub_rect_t *r)
{
    int w,h;hub_ui_size(s,&w,&h);
    *r=w>h?(hub_rect_t){(w-558)/2,58,558,364}:(hub_rect_t){38,174,w-76,500};
}
void hub_theme_slider_rect(const hub_ui_t *s,bool volume,hub_rect_t *r)
{
    hub_rect_t p;hub_ui_settings_rect(s,&p);
    int bw=p.w>450?106:98, gap=p.w>450?88:52;
    int x=p.x+(p.w-2*bw-gap)/2+(volume?0:bw+gap);
    *r=(hub_rect_t){x,p.y+98,bw,p.h-194};
}

int endfield_settings_options(const hub_ui_t *s,hub_button_t out[2])
{
    hub_rect_t p;
    hub_theme_settings_rect(s,&p);
    int n=0,x=p.x+p.w/2;
#if HUB_THEME_BUNDLE
    out[n++]=(hub_button_t){x-161,p.y+72,154,22,HUB_THEME_SWITCH,"THEME / AETHER"};
#endif
    out[n++]=(hub_button_t){x+7,p.y+72,154,22,HUB_ORB_TOGGLE,
                            s->orb_hidden?"ORB / OFF":"ORB / ON"};
    return n;
}
int hub_theme_buttons(const hub_ui_t *s,hub_button_t out[16])
{
    int w,h,n=0;hub_ui_size(s,&w,&h);
    if(s->settings){
        hub_rect_t p;hub_ui_settings_rect(s,&p);
        out[n++]=(hub_button_t){p.x+p.w-66,p.y+16,44,40,HUB_SETTINGS_CLOSE,"X"};
        out[n++]=(hub_button_t){p.x+28,p.y+p.h-56,p.w-56,36,HUB_MUTE,"MUTE"};
        return n+endfield_settings_options(s,out+n);
    }
    bool land=w>h;int left=land?350:30,top=land?144:386;
    int gap=land?8:12,bw=(w-left-30-gap)/2,bh=land?52:64;
    const uint8_t a[]={HUB_SETTINGS,HUB_PLAY,HUB_PREV,HUB_NEXT,HUB_FILES,HUB_NOTES,HUB_CALC,HUB_CUSTOM};
    const char *labels[]={"DISPLAY SETTINGS","PLAY / PAUSE","PREVIOUS","NEXT","FILES","NOTES","CALCULATOR","APP SLOT"};
    for(int i=0;i<8;i++)out[n++]=(hub_button_t){left+(i%2)*(bw+gap),top+(i/2)*(bh+gap),bw,bh,a[i],labels[i]};
    out[n++]=(hub_button_t){w-182,30,154,52,HUB_RETURN,"RETURN >"};
    return n;
}
