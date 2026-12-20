/* Validate the same RGB565 frames after recycling and after a clean draw. */
#include "ui/hub_theme.h"
#include "ui/core/hub_render.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "check_aether_close.h"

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

static uint8_t touch(hub_ui_t *s,bool down,int x,int y)
{
    uint8_t action;
    int px,py;
    hub_ui_to_panel(s,x,y,&px,&py);
    assert(hub_ui_touch(s,down,px,py,&action));
    return action;
}

static void interaction(hub_ui_t s)
{
    hub_button_t b[16];
    const uint8_t actions[]={HUB_PREV,HUB_PLAY,HUB_NEXT,HUB_FILES,HUB_NOTES,HUB_CALC,
        HUB_MUSIC,HUB_SETTINGS,HUB_RETURN,HUB_THEME_SWITCH,HUB_SETTINGS_CLOSE,HUB_MUTE,
        HUB_ORB_TOGGLE,HUB_THEME_SWITCH};
    for(int page=0;page<2;page++){
        if(page){hub_ui_action(&s,HUB_SETTINGS,500);hub_ui_advance(&s,1000);}
        int n=hub_ui_buttons(&s,b);
        assert(n==(page?4:10));
        for(int i=0;i<n;i++){
            int x=b[i].x+b[i].w/2,y=b[i].y+b[i].h/2;
            assert(b[i].action==actions[page*10+i] && b[i].h>=42);
            for(int j=0;j<3;j++){
                assert(touch(&s,true,x,y)==HUB_NONE&&s.pressed==b[i].action);
                assert(touch(&s,false,x,y)==b[i].action&&s.pressed==HUB_NONE);
            }
            touch(&s,true,x,y);
            touch(&s,true,240,235);
            assert(!s.pressed && !touch(&s,false,x,y));
        }
        if(!page){
            assert(!hub_ui_hit(&s,b[1].x-2,b[1].y+32));
            assert(!hub_ui_hit(&s,b[1].x+b[1].w+2,b[1].y+32));
        }
    }
    hub_rect_t p;
    hub_ui_settings_rect(&s,&p);
    assert(hub_ui_hit(&s,p.x+55,p.y+30)==HUB_DESK);
    assert(hub_ui_hit(&s,p.x-1,p.y+35)==HUB_SETTINGS_OUTSIDE);
    assert(b[0].w==44 && b[0].h==44 && b[0].x+22==p.x+p.w-38 && b[0].y+22==p.y+34);
    for(int vol=0;vol<=1;vol++){
        hub_rect_t r;
        hub_ui_slider_rect(&s,vol,&r);
        int x=r.x+r.w/2;
        assert(r.w>=100 && hub_ui_hit(&s,x,r.y-28)==HUB_NONE);
        for(int level=vol?0:20;level<=100;level++){
            int y=r.y+((100-level)*(r.h-1)+(vol?50:40))/(vol?100:80);
            touch(&s,true,x,y);
            assert((vol?s.volume:s.brightness)==level);
        }
        assert(!touch(&s,false,x,r.y));
        touch(&s,true,x,r.y);
        touch(&s,true,x,r.y+r.h+8);
        assert((vol?s.volume:s.brightness)==(vol?0:20));
        touch(&s,false,x,r.y+r.h+8);
    }
    int w,h,x,y;
    hub_ui_size(&s,&w,&h);
    s.orb_hidden=true;
    for(int right=0;right<2;right++){
        hub_edge_touch_t e;
        hub_ui_to_panel(&s,right?w-1:w/2,right?h/2:h-1,&x,&y);
        hub_ui_edge_begin(&e,&s,x,y,0);
        hub_ui_to_panel(&s,right?w-60:w/2,right?h/2:h-60,&x,&y);
        assert(hub_ui_edge_move(&e,&s,x,y,100)==HUB_OPEN);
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
        if(hub_theme_active==&steampunk_ops){
            s->video_valid=step%5<2;
            s->stream_alive=step%7<3;
            s->cpu_valid=s->rates_valid=s->heap_valid=step%8<6;
            s->payload_bytes_s=step%4==2?0:32000000U;
            if(step>36)s->brightness=20;
            s->flash=step<20?HUB_NOTES:HUB_NONE;
            s->flash_ms=4100;
            s->host_result=step%2;
        }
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
        if(hub_theme_active==&steampunk_ops){
            s->brightness=step%3==0?20:step%3==1?40:100;
            s->volume_valid=step%5!=1;
            s->bridge_volume=step%3==0;
        }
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
        if(!t){
            assert(hub_theme_find("aether")==&steampunk_ops && !strcmp(hub_theme.version,"5.1.1"));
            check_aether_close(s,expected,slots[0],base);
            interaction(s);
        }else{
            hub_ui_t anchor=s;
            hub_ui_action(&anchor,HUB_SETTINGS,500);
            hub_ui_advance(&anchor,1000);
            hub_rect_t p;
            hub_ui_settings_rect(&anchor,&p);
            assert(!touch(&anchor,true,p.x-1,p.y+35)&&anchor.pressed==HUB_SETTINGS_CLOSE);
            assert(touch(&anchor,false,p.x-1,p.y+35)==HUB_SETTINGS_CLOSE);
        }
        check_page(&s);
        check_modal(&s);
    }
    puts("Bundle controls PASS: 4 rotations, all 10 home keys and 4 modal keys per theme, press/release, recycled vs fresh RGB565");
    return 0;
}
