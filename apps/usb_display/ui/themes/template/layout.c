#include "ui/hub_theme.h"
void hub_theme_settings_rect(const hub_ui_t *s,hub_rect_t *r)
{
    int w,h;hub_ui_size(s,&w,&h);
    int rw=w>h?520:w-48,rh=w>h?360:480;
    *r=(hub_rect_t){(w-rw)/2,(h-rh)/2,rw,rh};
}
void hub_theme_slider_rect(const hub_ui_t *s,bool volume,hub_rect_t *r)
{
    hub_rect_t p;hub_theme_settings_rect(s,&p);
    int bw=80,x=p.x+p.w/4-40+(volume?0:p.w/2);
    *r=(hub_rect_t){x,p.y+90,bw,p.h-170};
}
int hub_theme_buttons(const hub_ui_t *s,hub_button_t out[16])
{
    int w,h,n=0;hub_ui_size(s,&w,&h);
    if(s->settings){
        hub_rect_t p;hub_theme_settings_rect(s,&p);
        out[n++]=(hub_button_t){p.x+p.w-62,p.y+12,48,42,HUB_SETTINGS_CLOSE,"X"};
        out[n++]=(hub_button_t){p.x+24,p.y+p.h-48,p.w-48,32,HUB_MUTE,"MUTE"};
        return n;
    }
    const uint8_t actions[]={HUB_SETTINGS,HUB_PLAY,HUB_PREV,HUB_NEXT,HUB_FILES,HUB_NOTES,HUB_CALC,HUB_CUSTOM};
    const char *labels[]={"SETTINGS","PLAY / PAUSE","PREVIOUS","NEXT","FILES","NOTES","CALCULATOR","APP SLOT"};
    int cols=w>h?4:2,bw=(w-48-(cols-1)*12)/cols;
    for(int i=0;i<8;i++)out[n++]=(hub_button_t){24+i%cols*(bw+12),204+i/cols*68,bw,56,actions[i],labels[i]};
    out[n++]=(hub_button_t){w-152,24,128,44,HUB_RETURN,"RETURN"};
    return n;
}
