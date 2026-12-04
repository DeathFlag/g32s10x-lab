/* Stable API for USB/display code; concrete theme is selected at build time. */
#include "ui/hub_theme.h"
#include "ui/core/hub_music.h"
#include <stddef.h>
void hub_ui_settings_rect(const hub_ui_t *s,hub_rect_t *r){hub_theme_settings_rect(s,r);}
void hub_ui_slider_rect(const hub_ui_t *s,bool v,hub_rect_t *r){hub_theme_slider_rect(s,v,r);}
int hub_ui_buttons(const hub_ui_t *s,hub_button_t b[16])
{
    if(s->music)return hub_music_buttons(s,b);
    int n=hub_theme_buttons(s,b);
    for(int i=0;i<n;i++)if(b[i].action==HUB_CUSTOM){b[i].action=HUB_MUSIC;b[i].label="MUSIC SPACE";}
    return n;
}
bool hub_ui_prepare_glass(const hub_ui_t *s,const uint16_t *small,uint16_t *out)
{return hub_theme_prepare_glass(s,small,out);}
void hub_ui_render_materials(const hub_ui_t *s,uint16_t *p,uint32_t now,const uint16_t *m,hub_settings_cache_t *c)
{
    if(s->music){hub_music_render(s,p,now);return;}
    hub_theme_render(s,p,now,m,c);
    /* Existing steampunk artwork has a generic APP plate. Relabel just that
     * plate at full opacity; keep all baked artwork and clock caches intact. */
    if(!s->settings&&s->home&&hub_ui_amount(s,now)==256){
        hub_button_t buttons[16];int n=hub_ui_buttons(s,buttons);
        for(int i=0;i<n;i++)if(buttons[i].action==HUB_MUSIC&&buttons[i].w<120){
            int w,h;hub_ui_size(s,&w,&h);hub_canvas_t canvas={s,p,w,h,0,0,w,h,256};
            hub_button_t b=buttons[i];int x=b.x+(b.w-44)/2,y=b.y+(b.h-22)/2;
            hub_rect(&canvas,x-7,y-2,58,26,0x262820);hub_chinese(&canvas,x,y,"音乐",0xe4b979);
        }
    }
}
void hub_ui_render_cached(const hub_ui_t *s,uint16_t *p,uint32_t now,const uint16_t *m)
{hub_ui_render_materials(s,p,now,m,NULL);}
void hub_ui_render_over(const hub_ui_t *s,uint16_t *p,uint32_t now)
{hub_ui_render_cached(s,p,now,NULL);}
void hub_ui_render(const hub_ui_t *s,uint16_t *p,uint32_t now)
{
    uint16_t bg=hub_color(s,hub_theme.background);
    for(unsigned i=0;i<(unsigned)s->panel_w*s->panel_h;i++)p[i]=bg;
    hub_ui_render_over(s,p,now);
}
__attribute__((weak)) void hub_theme_start(void) {}
__attribute__((weak)) void hub_theme_stop(void) {}
__attribute__((weak)) bool hub_theme_touch(const hub_ui_t *s,bool down,int x,int y,uint32_t now)
{(void)s;(void)down;(void)x;(void)y;(void)now;return false;}
__attribute__((weak)) bool hub_theme_touch_redraw(void) {return true;}
__attribute__((weak)) bool hub_theme_needs_redraw(void) {return false;}
__attribute__((weak)) bool hub_theme_is_opaque(void) {return false;}
__attribute__((weak)) bool hub_theme_can_skip_idle(void) {return false;}
__attribute__((weak)) void hub_theme_on_present(uint32_t submit_us) {(void)submit_us;}
__attribute__((weak)) void hub_theme_print_status(void) {}
__attribute__((weak)) int  hub_theme_shell_cmd(int argc,char *argv[]) {(void)argc;(void)argv;return -1;}
