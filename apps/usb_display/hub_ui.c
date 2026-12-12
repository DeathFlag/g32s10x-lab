/* Stable UI API for the USB/display adapter and host renderers. */
#include "ui/hub_theme.h"
#include "ui/core/hub_music.h"
#include <stddef.h>
#if HUB_THEME_BUNDLE
#include "ui/hub_theme_workspace.h"
#include <string.h>

hub_theme_workspace_t hub_theme_workspace;
const hub_theme_ops_t *hub_theme_active=&steampunk_ops;

const hub_theme_ops_t *hub_theme_find(const char *id)
{
    if(strcmp(id,steampunk_ops.info->id)==0)return &steampunk_ops;
    if(strcmp(id,endfield_ops.info->id)==0)return &endfield_ops;
    return NULL;
}

void hub_theme_select(const hub_theme_ops_t *next)
{
    if(next==hub_theme_active)return;
    hub_theme_stop();
    hub_theme_active=next;
    hub_theme_start();
}
#endif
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
__attribute__((weak)) bool hub_theme_touch(const hub_ui_t *s,bool down,int x,int y,uint32_t now)
{(void)s;(void)down;(void)x;(void)y;(void)now;return false;}
__attribute__((weak)) bool hub_theme_touch_redraw(void) {return true;}
__attribute__((weak)) bool hub_theme_needs_redraw(void) {return false;}
__attribute__((weak)) void hub_theme_on_present(uint32_t submit_us) {(void)submit_us;}
__attribute__((weak)) int  hub_theme_shell_cmd(int argc,char *argv[]) {(void)argc;(void)argv;return -1;}
#if !HUB_THEME_BUNDLE
__attribute__((weak)) void hub_theme_start(void) {}
__attribute__((weak)) void hub_theme_stop(void) {}
__attribute__((weak)) bool hub_theme_is_opaque(void) {return false;}
__attribute__((weak)) bool hub_theme_can_skip_idle(void) {return false;}
__attribute__((weak)) bool hub_theme_has_live_motion(void) {return false;}
__attribute__((weak)) bool hub_theme_render_retained(const hub_ui_t *s,uint16_t *p,uint32_t now,
                                                    const uint16_t *material,hub_retained_frame_t *frame)
{(void)s;(void)p;(void)now;(void)material;(void)frame;return false;}
__attribute__((weak)) unsigned hub_theme_frame_period(const hub_ui_t *s,uint32_t now)
{(void)s;(void)now;return 0;}
__attribute__((weak)) void hub_theme_print_status(void) {}
#endif
