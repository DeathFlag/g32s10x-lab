#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ui/hub_theme.h"
#include "ui/core/hub_render.h"

static uint16_t *guarded_frame(void)
{
    uint16_t *p=calloc(HUB_SETTINGS_PIXELS+2,sizeof(*p));
    assert(p);
    p[0]=0x1234;
    p[HUB_SETTINGS_PIXELS+1]=0x5678;
    return p+1;
}

static void check_frame(uint16_t *p)
{
    assert(p[-1]==0x1234&&p[HUB_SETTINGS_PIXELS]==0x5678);
}

static void assert_frames(const uint16_t *expected,const uint16_t *actual,unsigned rot,unsigned step)
{
    for(unsigned i=0;i<HUB_SETTINGS_PIXELS;i++)if(expected[i]!=actual[i]){
        fprintf(stderr,"rot=%u step=%u native=(%u,%u): %04x != %04x\n",rot,step,i%480,i/480,expected[i],actual[i]);
        abort();
    }
}

static void check_caption(const hub_ui_t *s,const uint16_t *frame,bool online)
{
    int w,h;
    hub_ui_size(s,&w,&h);
    bool land=w>h;
    hub_canvas_t c={s,guarded_frame(),w,h,0,0,w,h,256};
    const char *label=online?"NIXIE / LOCAL TIME":"NIXIE / UPTIME";
    int x=(land?168:240)-(int)strlen(label)*4,y=(land?247:244)+74;
    hub_text(&c,x,y,label,1,0xE2EA36);
    unsigned lit=0;
    uint16_t yellow=hub_color(s,0xE2EA36);
    for(int yy=y;yy<y+16;yy++)for(int xx=x;xx<x+(int)strlen(label)*8;xx++){
        int px,py;
        hub_ui_to_panel(s,xx,yy,&px,&py);
        unsigned idx=(unsigned)(py*480+px);
        assert((c.p[idx]==yellow)==(frame[idx]==yellow));
        if(c.p[idx]==yellow)lit++;
    }
    assert(lit>100);
    free(c.p-1);
}

int main(void)
{
    const size_t bytes=HUB_SETTINGS_PIXELS*sizeof(uint16_t);
    uint16_t *frames[]={guarded_frame(),guarded_frame(),guarded_frame()},*reference=guarded_frame();
    uint16_t *saved=guarded_frame(),*glass=guarded_frame(),*modal_pixels=guarded_frame();
    uint16_t *small=malloc(HUB_BACK_W*HUB_BACK_H*sizeof(*small));
    assert(small);
    hub_theme_start();

    hub_retained_frame_t state[3]={0};
    for(unsigned rot=0;rot<4;rot++){
        hub_ui_t s;
        hub_ui_init(&s,480,854);
        s.rotation=(uint8_t)rot;
        s.cpu_valid=s.heap_valid=s.rates_valid=true;
        s.heap_free=21578304;
        const uint16_t *material=NULL;
        for(unsigned i=0;i<86;i++){
            uint32_t now=8760+i*20;
            unsigned slot=i%3;
            if(i==7)s.pressed=HUB_PLAY;
            if(i==10){s.pressed=HUB_NONE;s.flash=HUB_PLAY;s.flash_ms=now;s.host_result=1;}
            if(i==13)s.brightness=20;
            if(i==16)s.brightness=100;
            if(i==20){
                s.clock_valid=s.host_alive=true;
                s.clock_at_ms=now;
                s.clock_seconds=12*3600+34*60+56;
            }
            if(i==25||i==41){
                s.video_valid=s.stream_alive=true;
                for(unsigned j=0;j<HUB_BACK_W*HUB_BACK_H;j++)small[j]=(uint16_t)(j/12+i*551);
                assert(hub_ui_prepare_glass(&s,small,glass));
                material=glass;
            }
            if(i==60){material=NULL;s.video_valid=s.stream_alive=false;}
            if(i==68){s.pressed=HUB_RETURN;}
            if(i==71){s.pressed=HUB_NONE;s.flash=HUB_RETURN;s.flash_ms=now;}
            if(i==76)s.clock_valid=s.host_alive=false;
            s.cpu_x10=i*2;
            s.submit_x10=(i/8)*47;
            assert(hub_theme_frame_period(&s,now)==18);
            assert(!hub_theme_can_skip_idle());
            hub_ui_render_materials(&s,reference,now,material,NULL);
            assert(hub_theme_render_retained(&s,frames[slot],now,material,&state[slot]));
            assert_frames(reference,frames[slot],rot,i);
            if(i==0||i==20||i==76)check_caption(&s,frames[slot],s.clock_valid);
            check_frame(frames[slot]);
            check_frame(reference);
        }

        hub_ui_action(&s,HUB_SETTINGS,11000);
        assert(!hub_theme_render_retained(&s,reference,11020,NULL,&state[0]));
        hub_settings_cache_t modal={.pixels=modal_pixels,.capacity=HUB_SETTINGS_PIXELS};
        /* Opening settings must not bake its transient button flash into the
         * backdrop, even when the glass is sampled before the flash expires. */
        hub_ui_render_materials(&s,reference,11210,NULL,&modal);
        assert(modal.valid&&modal.builds==1);
        s.flash=HUB_NONE;
        modal.valid=false;
        hub_ui_render_materials(&s,saved,11210,NULL,&modal);
        assert_frames(saved,reference,rot,98);
        modal=(hub_settings_cache_t){.pixels=modal_pixels,.capacity=HUB_SETTINGS_PIXELS};
        hub_ui_render_materials(&s,reference,11400,NULL,&modal);
        assert(modal.valid&&modal.builds==1);
        assert(hub_theme_frame_period(&s,11400)==0&&hub_theme_can_skip_idle());
        memcpy(saved,reference,bytes);
        modal.defer_refresh=true;
        hub_ui_render_materials(&s,reference,12400,NULL,&modal);
        assert(modal.builds==1&&modal.reuses==1);
        assert_frames(saved,reference,rot,100);
        s.brightness=20;
        hub_ui_render_materials(&s,reference,12420,NULL,&modal);
        assert(modal.builds==1&&memcmp(saved,reference,bytes));
        s.brightness=100;
        hub_ui_render_materials(&s,reference,12440,NULL,&modal);
        assert_frames(saved,reference,rot,101);
        check_frame(saved);
        check_frame(glass);
        check_frame(modal_pixels);
        check_frame(reference);
    }
    free(small);
    free(modal_pixels-1);
    free(glass-1);
    free(saved-1);
    free(reference-1);
    for(unsigned i=0;i<3;i++)free(frames[i]-1);
    puts("Endfield PASS: three-buffer pixel equality in four rotations, clock labels, live and offline glass, input feedback, lossless brightness, cached modal and guard pixels");
    return 0;
}
