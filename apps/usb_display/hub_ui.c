/* Stable UI API for the USB/display adapter and host renderers. */
#include "ui/hub_theme.h"
#include "ui/core/hub_music.h"
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#if HUB_THEME_BUNDLE
#include "ui/hub_theme_workspace.h"
#include <string.h>

hub_theme_workspace_t hub_theme_workspace;
const hub_theme_ops_t *hub_theme_active=HUB_DEFAULT_THEME;

const hub_theme_ops_t *hub_theme_find(const char *id)
{
    if(strcmp(id,steampunk_ops.info->id)==0||strcmp(id,"aether")==0)return &steampunk_ops;
    if(strcmp(id,endfield_ops.info->id)==0||strcmp(id,"endfield")==0)return &endfield_ops;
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
static int desktop_buttons(const hub_ui_t *s,hub_button_t b[16])
{
    static const uint8_t actions[]={HUB_PREV,HUB_PLAY,HUB_NEXT,HUB_VOL_DOWN,HUB_MUTE,HUB_VOL_UP,
        HUB_SHOW_DESKTOP,HUB_WIN_FILES,HUB_CUSTOM,HUB_POINTER,HUB_PAD,HUB_TURN,
        HUB_HOUR,HUB_MINUTE,HUB_SET_TIME};
    static const char *const labels[]={"PREV","PLAY / PAUSE","NEXT","VOL -","MUTE","VOL +",
        "WIN + D","WIN + E","CUSTOM","AUTO","PAD","ROTATE","HOUR +","MIN +","SET TIME"};
    static const char *const modes[]={"AUTO","TOUCH","MOUSE","LEGACY"};
    int w,h;hub_ui_size(s,&w,&h);
    int width=(w-56)/3,step=(h-130)/5;
    for(int i=0;i<15;i++)
        b[i]=(hub_button_t){18+i%3*(width+10),90+i/3*step,width,step-10,actions[i],
            i==9?modes[s->pointer_mode]:labels[i]};
    b[15]=(hub_button_t){w-104,14,86,50,HUB_BACK,"BACK"};
    return 16;
}

static void desktop(const hub_ui_t *s,uint16_t *p)
{
    int w,h;hub_ui_size(s,&w,&h);
    hub_canvas_t c={s,p,w,h,0,0,w,h,256};
    bool warm=!strcmp(hub_theme.id,"steampunk");
    unsigned ink=warm?0x1c1712:0x132020,accent=warm?0xf6c67b:0xe7ff52;
    hub_rect(&c,0,0,w,h,ink);
    if(s->pad){
        for(int y=24;y<h;y+=40)for(int x=24;x<w;x+=40)hub_circle(&c,x,y,2,0x566057);
        hub_rect(&c,0,h/2-42,w,84,ink);
        hub_text(&c,w/2-72,h/2-30,"TOUCH PAD",2,accent);
        hub_text(&c,w/2-120,h/2+10,"SWIPE FROM RIGHT EDGE TO EXIT",1,0xf3e6d1);
        return;
    }
    hub_text(&c,18,17,"DESKTOP",2,accent);
    char status[60];
    snprintf(status,sizeof(status),"HUB %s%d.%u DB %s / %s",s->gain_db<0?"-":"",-s->gain_db/256,
        (unsigned)(-s->gain_db%256)*10/256,s->gain_mute?"MUTED":"ON",s->bridge_volume?"PC LINK":"HID VOL --");
    hub_text(&c,18,56,status,1,0xdacfbf);
    hub_button_t b[16];desktop_buttons(s,b);
    for(int i=0;i<16;i++){
        hub_button_t k=b[i];
        bool down=k.action==s->pressed;
        bool special=i==9||i==10||i==14||i==15;
        hub_round_rect(&c,(hub_rect_t){k.x,k.y,k.w,k.h},warm?13:5,
            down?accent:warm?0x382a1f:0x253333,special?accent:warm?0x735739:0x4a5957,1);
        int scale=k.w>=200?2:1;
        hub_text(&c,k.x+(k.w-(int)strlen(k.label)*8*scale)/2,k.y+k.h/2-8*scale,
                 k.label,scale,down?ink:special?accent:0xf8f1de);
    }
    snprintf(status,sizeof(status),"SET %02u:%02u   /   %s   /   %s",s->edit_hour,s->edit_minute,
        s->clock_valid?"CLOCK":"UPTIME",s->bridge_live?"BRIDGE":"USB");
    hub_text(&c,20,h-32,status,1,accent);
}

int hub_ui_buttons(const hub_ui_t *s,hub_button_t b[16])
{
    if(s->desktop)return s->pad?0:desktop_buttons(s,b);
    if(s->music)return hub_music_buttons(s,b);
    int n=hub_theme_buttons(s,b);
    for(int i=0;i<n;i++)if(b[i].action==HUB_CUSTOM){b[i].action=HUB_MUSIC;b[i].label="MUSIC SPACE";}
    return n;
}
bool hub_ui_prepare_glass(const hub_ui_t *s,const uint16_t *small,uint16_t *out)
{return hub_theme_prepare_glass(s,small,out);}
void hub_ui_render_materials(const hub_ui_t *s,uint16_t *p,uint32_t now,const uint16_t *m,hub_settings_cache_t *c)
{
    if(s->desktop){desktop(s,p);return;}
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
