#include "ui/hub_theme.h"
#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
int main(void)
{
    size_t count=480*854;uint16_t *mem=malloc((count+2)*2);assert(mem);
    mem[0]=0x1234;mem[count+1]=0x5678;
    assert(hub_theme.transition_ms>0&&hub_theme.transition_ms<=1000);
    assert(!strcmp(hub_theme.id,HUB_THEME_ID)&&!strcmp(hub_theme.version,HUB_THEME_VERSION));
    for(unsigned rot=0;rot<4;rot++){
        hub_ui_t s;hub_ui_init(&s,480,854);s.rotation=(uint8_t)rot;s.volume_valid=true;s.volume=50;
        s.clock_valid=true;s.clock_seconds=86399;s.video_valid=true;
        int w,h;hub_ui_size(&s,&w,&h);hub_button_t b[16];int n=hub_ui_buttons(&s,b);
        for(int i=0;i<n;i++){
            assert(b[i].x>=0&&b[i].y>=0&&b[i].x+b[i].w<=w&&b[i].y+b[i].h<=h);
            assert(hub_ui_hit(&s,b[i].x+b[i].w/2,b[i].y+b[i].h/2)==b[i].action);
        }
        hub_ui_render(&s,mem+1,2000);hub_ui_action(&s,HUB_SETTINGS,2000);hub_ui_advance(&s,2000+hub_theme.transition_ms);
        for(int volume=0;volume<2;volume++){
            hub_rect_t r;hub_ui_slider_rect(&s,volume!=0,&r);int px,py;uint8_t action;
            assert(r.x>=0&&r.y>=0&&r.x+r.w<=w&&r.y+r.h<=h);
            hub_ui_to_panel(&s,r.x+r.w/2,r.y,&px,&py);assert(hub_ui_touch(&s,true,px,py,&action));
            hub_ui_to_panel(&s,r.x+r.w/2,r.y+r.h-1,&px,&py);assert(hub_ui_touch(&s,true,px,py,&action));
            assert((volume?s.volume:s.brightness)==(volume?0:20));assert(hub_ui_touch(&s,false,px,py,&action));
        }
        hub_ui_render(&s,mem+1,2400);assert(mem[0]==0x1234&&mem[count+1]==0x5678);
        hub_ui_action(&s,HUB_RETURN,2500);hub_ui_advance(&s,2500+hub_theme.transition_ms);
        memset(mem+1,0,count*2);hub_ui_render_over(&s,mem+1,2500+hub_theme.transition_ms);
        for(size_t i=0;i<count;i++)assert(mem[i+1]==0);
    }
    free(mem);puts("Theme contract PASS: independent layout, common actions/sliders, all rotations, bounds and hidden-video bypass");return 0;
}
