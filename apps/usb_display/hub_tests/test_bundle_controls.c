/* Validate the same RGB565 frames after recycling and after a clean draw. */
#include "ui/hub_theme.h"
#include "ui/core/hub_render.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint16_t slots[3][HUB_SETTINGS_PIXELS],expected[HUB_SETTINGS_PIXELS];
static uint16_t base[HUB_SETTINGS_PIXELS],fresh[HUB_SETTINGS_PIXELS];

static void same(const hub_ui_t *s,const uint16_t *actual,int step)
{
    for(unsigned i=0;i<HUB_SETTINGS_PIXELS;i++)if(actual[i]!=expected[i]){
        fprintf(stderr,"%s rot %u step %d pressed %u, pixel %u,%u: %04x != %04x\n",
                hub_theme.id,s->rotation,step,s->pressed,i%480,i/480,actual[i],expected[i]);
        assert(actual[i]==expected[i]);
    }
}

static void check_page(hub_ui_t *s)
{
    hub_button_t keys[16];
    int count=hub_ui_buttons(s,keys);
    assert(count==10);
    hub_retained_frame_t frames[3]={0};
    for(int step=0;step<6*count;step++){
        uint32_t now=4100+step*21;
        int k=step%3;
        s->pressed=step%6<3?keys[step/6].action:HUB_NONE;
        /* Force all three slots through press and release, including the
         * selector, at brightnesses which exercise partial rescaling. */
        s->brightness=step<24?100:63;
        s->clock_valid=s->host_alive=step>=12;
        s->cpu_x10=(uint32_t)step*15;
        s->heap_free=20000000;
        s->submit_x10=485;
        assert(hub_theme_render_retained(s,slots[k],now,NULL,&frames[k]));
        assert(frames[k].valid);
        hub_ui_render_materials(s,expected,now,NULL,NULL);
        same(s,slots[k],step);
    }
}

static void check_modal(hub_ui_t *s)
{
    hub_button_t keys[16];
    hub_ui_action(s,HUB_SETTINGS,6100);
    hub_ui_advance(s,6600);
    int count=hub_ui_buttons(s,keys);
    assert(count==4);
    hub_settings_cache_t cache={.pixels=base,.capacity=HUB_SETTINGS_PIXELS};
    s->brightness=100;
    for(int step=0;step<4*count;step++){
        s->pressed=step%2?keys[step/4].action:HUB_NONE;
        s->muted=step%4>=2;
        s->orb_hidden=!s->muted;
        s->volume=step&1?0:100;
        hub_ui_render_materials(s,slots[0],6600,NULL,&cache);
        assert(cache.valid&&cache.builds==1);
        hub_settings_cache_t clean={.pixels=fresh,.capacity=HUB_SETTINGS_PIXELS};
        hub_ui_render_materials(s,expected,6600,NULL,&clean);
        assert(clean.valid);
        same(s,slots[0],step);
    }
}

int main(void)
{
    for(unsigned rot=0;rot<4;rot++)for(int t=0;t<2;t++){
        hub_theme_select(t?&endfield_ops:&steampunk_ops);
        hub_ui_t s;
        hub_ui_init(&s,480,854);
        s.rotation=(uint8_t)rot;
        s.clock_seconds=10*3600+9*60+38;
        s.volume_valid=s.cpu_valid=s.heap_valid=s.rates_valid=true;
        check_page(&s);
        check_modal(&s);
    }
    puts("Bundle controls PASS: 4 rotations, all 10 home keys and 4 modal keys per theme, press/release, recycled vs fresh RGB565");
    return 0;
}
