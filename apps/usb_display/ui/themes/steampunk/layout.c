#include "ui/hub_theme.h"
#include "assets/steam_art.h"
#include <string.h>
void hub_theme_settings_rect(const hub_ui_t *s,hub_rect_t *r)
{*r=steam_modals[s->rotation&1];}
void hub_theme_slider_rect(const hub_ui_t *s,bool volume,hub_rect_t *r)
{*r=steam_sliders[s->rotation&1][volume?0:1];}
int hub_theme_buttons(const hub_ui_t *s,hub_button_t out[16])
{
    if(s->settings){
        hub_rect_t p;hub_theme_settings_rect(s,&p);
        out[0]=(hub_button_t){p.x+p.w-65,p.y+12,48,48,HUB_SETTINGS_CLOSE,"CLOSE"};
        hub_rect_t m=steam_mutes[s->rotation&1];
        out[1]=(hub_button_t){m.x,m.y,m.w,m.h,HUB_MUTE,"MUTE"};return 2;
    }
    memcpy(out,steam_buttons[s->rotation&1],sizeof(steam_buttons[0]));return 9;
}
