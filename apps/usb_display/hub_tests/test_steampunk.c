#include "ui/hub_theme.h"
#include "ui/core/hub_render.h"
#include "ui/themes/steampunk/chronometer.h"
#include "ui/themes/steampunk/mechanisms.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PIXELS (480U*854U)
#define BYTES (PIXELS*sizeof(uint16_t))

static void save(const hub_ui_t *s,const uint16_t *p,const char *dir,const char *name)
{
    if(!dir)return;
    char path[512];snprintf(path,sizeof(path),"%s/%s.ppm",dir,name);
    FILE *f=fopen(path,"wb");assert(f);
    int w,h;hub_ui_size(s,&w,&h);fprintf(f,"P6\n%d %d\n255\n",w,h);
    for(int y=0;y<h;y++)for(int x=0;x<w;x++){
        int px,py;hub_ui_to_panel(s,x,y,&px,&py);unsigned v=p[py*480+px];
        unsigned char rgb[3]={(unsigned char)((v>>11)*255/31),(unsigned char)(((v>>5)&63)*255/63),(unsigned char)((v&31)*255/31)};
        fwrite(rgb,1,3,f);
    }
    fclose(f);
}

static void clock_contract(void)
{
    hub_ui_t s;hub_ui_init(&s,480,854);
    assert(!steam_clock_time(&s,1000).valid);
    s.clock_valid=true;s.clock_seconds=3*3600+15*60+30;s.clock_at_ms=1000;
    steam_clock_time_t t=steam_clock_time(&s,1000);
    assert(t.valid&&!t.pm&&t.hour==17794&&t.minute==16930&&t.second==32768);
    assert(steam_clock_time(&s,1020).second==32789);
    assert(steam_clock_time(&s,1099).second>steam_clock_time(&s,1020).second);
    s.clock_seconds=86399;s.clock_at_ms=0xfffffff0U;
    t=steam_clock_time(&s,983U);
    assert(t.valid&&t.pm&&t.hour==65535&&t.minute==65535&&t.second==65534);
    t=steam_clock_time(&s,984U);
    assert(t.valid&&!t.pm&&!t.hour&&!t.minute&&!t.second);
    s.clock_seconds=43200;s.clock_at_ms=0;t=steam_clock_time(&s,0);
    assert(t.pm&&!t.hour&&!t.minute&&!t.second);
    s.clock_seconds=UINT32_MAX;t=steam_clock_time(&s,UINT32_MAX);
    assert(t.valid&&t.hour<65536&&t.minute<65536&&t.second<65536);
}

static bool inside(hub_rect_t r,int x,int y)
{return x>=r.x&&x<r.x+r.w&&y>=r.y&&y<r.y+r.h;}

static uint16_t logical_pixel(const hub_ui_t *s,const uint16_t *pixels,int x,int y)
{
    int px,py;
    hub_ui_to_panel(s,x,y,&px,&py);
    return pixels[py*s->panel_w+px];
}

static void title_contract(hub_ui_t s,uint16_t *pixels,uint16_t *reference)
{
    const steam_layout_t *l=steam_layout(&s);
    hub_canvas_t c={.s=&s,.p=pixels,.opacity=256};
    hub_ui_size(&s,&c.w,&c.h);
    c.x1=c.w;c.y1=c.h;
    hub_rect_t p;
    hub_theme_settings_rect(&s,&p);
    for(unsigned modal=0;modal<2;modal++){
        s.settings=modal!=0;
        int x=modal?p.x+25:l->title_x+1,y=modal?p.y+27:l->title_y+9;
        int subtitle_y=modal?p.y+58:l->title_y+44;
        hub_button_t buttons[16];
        int count=hub_theme_buttons(&s,buttons);
        memset(pixels,0x29,BYTES);
        steam_title(&c,x,y,s.settings);
        memcpy(reference,pixels,BYTES);
        hub_canvas_t clip=c;
        assert(steam_clip(&clip,(hub_rect_t){x+6,y+5,63,12}));
        memset(pixels,0x29,BYTES);
        steam_title(&clip,x,y,s.settings);
        unsigned clipped_ink=0,shade_count=0;
        uint16_t shades[8];
        for(int py=0;py<c.h;py++)for(int px=0;px<c.w;px++){
            uint16_t full=logical_pixel(&s,reference,px,py);
            uint16_t partial=logical_pixel(&s,pixels,px,py);
            bool inside_clip=px>=clip.x0&&px<clip.x1&&py>=clip.y0&&py<clip.y1;
            assert(partial==(inside_clip?full:0x2929));
            if(full==0x2929)continue;
            if(inside_clip)clipped_ink++;
            assert(px>=x-2&&py>=y-2&&py<subtitle_y);
            for(int i=0;i<count;i++){
                hub_button_t b=buttons[i];
                assert(!inside((hub_rect_t){b.x,b.y,b.w,b.h},px,py));
            }
            if(!modal){
                int dx=px-l->clock_x,dy=py-l->clock_y;
                assert(dx*dx+dy*dy>l->clock_r*l->clock_r);
            }
            if(shade_count<sizeof(shades)/sizeof(shades[0])){
                unsigned i=0;
                while(i<shade_count&&shades[i]!=full)i++;
                if(i==shade_count)shades[shade_count++]=full;
            }
        }
        assert(clipped_ink>10&&shade_count==sizeof(shades)/sizeof(shades[0]));
    }
}

static void steel_contract(const hub_ui_t *s,const uint16_t *pixels,const uint16_t *previous)
{
    /* A bare patch above the dial and clear of both title layouts. */
    bool has_dither=false;
    for(int y=26;y<70;y++)for(int x=224;x<248;x++){
        uint16_t pixel=logical_pixel(s,pixels,x,y);
        assert(pixel==logical_pixel(s,pixels,x+4,y));
        assert(pixel==logical_pixel(s,previous,x,y));
        has_dither|=pixel!=logical_pixel(s,pixels,x+1,y);
    }
    assert(has_dither);
}

static void mechanism_contract(hub_ui_t *s,uint16_t *pixels,uint16_t *copy)
{
    hub_canvas_t c={.s=s,.p=pixels,.opacity=256};hub_ui_size(s,&c.w,&c.h);c.x1=c.w;c.y1=c.h;
    steam_motion_t motion={0};
    steam_motion_update(&motion,s,UINT32_MAX-9U);
    memset(pixels,0,BYTES);
    steam_mechanisms_draw(&c,&motion);
    steam_gauges_draw(&c,&motion);
    memcpy(copy,pixels,BYTES);
    uint32_t phase=motion.phase_ms;
    steam_motion_update(&motion,s,10);
    assert(motion.phase_ms==(phase+20U)%12288U);
    steam_motion_t subtick=motion;
    steam_motion_update(&subtick,s,13);
    assert(subtick.phase_ms==(phase+23U)%12288U&&subtick.gauge_remainder_ms==3);
    steam_motion_update(&subtick,s,20);
    assert(subtick.phase_ms==(phase+30U)%12288U&&subtick.gauge_remainder_ms==0);
    memset(pixels,0,BYTES);
    steam_mechanisms_draw(&c,&motion);
    steam_gauges_draw(&c,&motion);
    assert(memcmp(copy,pixels,BYTES));
    unsigned a=steam_gear_phase(40,16,false),b=steam_gear_phase(40,12,true);
    unsigned da=(steam_gear_phase(104,16,false)-a)&65535U;
    unsigned db=(b-steam_gear_phase(104,12,true))&65535U;
    assert(abs((int)(da*16)-(int)(db*12))<=12);

    hub_button_t buttons[16];int count=hub_ui_buttons(s,buttons);assert(count==STEAM_BUTTONS);
    const steam_layout_t *l=steam_layout(s);
    unsigned active=0;
    for(int y=0;y<c.h;y++)for(int x=0;x<c.w;x++){
        int px,py;hub_ui_to_panel(s,x,y,&px,&py);
        if(!pixels[py*480+px])continue;
        active++;
        assert(inside(l->mechanism,x,y)||inside(l->gauges,x,y));
        int dx=x-l->clock_x,dy=y-l->clock_y;
        assert(dx*dx+dy*dy>l->clock_r*l->clock_r);
        for(int i=0;i<count;i++)assert(!inside((hub_rect_t){buttons[i].x,buttons[i].y,buttons[i].w,buttons[i].h},x,y));
    }
    assert(active>300);
    memset(pixels,0,BYTES);c.x0=l->mechanism.x+38;c.x1=c.x0+40;c.y0=l->gear_y-12;c.y1=c.y0+25;
    steam_mechanisms_draw(&c,&motion);steam_gauges_draw(&c,&motion);steam_clock_hands(&c,10);
    for(int y=0;y<c.h;y++)for(int x=0;x<c.w;x++)if(x<c.x0||x>=c.x1||y<c.y0||y>=c.y1){
        int px,py;hub_ui_to_panel(s,x,y,&px,&py);assert(!pixels[py*480+px]);
    }
    hub_ui_t load=*s;load.cpu_x10=800;
    int start=motion.position[0],top=start;
    steam_motion_update(&motion,&load,20);
    assert(motion.position[0]>start&&motion.position[0]<800*256);
    for(uint32_t t=30;t<=2400;t+=10){
        steam_motion_update(&motion,&load,t);
        if(motion.position[0]>top)top=motion.position[0];
    }
    assert(top>800*256&&abs(motion.position[0]-800*256)<512);
}

static void retained_contract(hub_ui_t *s,uint16_t *pixels,uint16_t *reference)
{
    hub_retained_frame_t state={0};
    for(unsigned i=0;i<20;i++){
        uint32_t now=2800+i*20;
        s->pressed=i==3?HUB_FILES:i==4?HUB_MUSIC:HUB_NONE;
        s->flash=HUB_PLAY;s->flash_ms=2820;
        if(i==5)s->brightness=43;
        if(i==11){s->brightness=100;s->clock_seconds=7*3600+4*60+2;s->clock_at_ms=now;}
        if(i==16)s->clock_valid=false;
        assert(hub_theme_render_retained(s,pixels,now,&state));
        hub_theme_render(s,reference,now,NULL,NULL);
        assert(!memcmp(reference,pixels,BYTES));
    }
}

int main(int argc,char **argv)
{
    clock_contract();
    const char *dir=argc>1?argv[1]:NULL;
    uint16_t *memory=malloc(BYTES+4),*copy=malloc(BYTES);assert(memory&&copy);
    uint16_t *pixels=memory+1;
    memory[0]=0x1234;memory[PIXELS+1]=0x5678;
    assert(!hub_theme.home_glass&&!hub_theme.settings_glass);
    assert(!hub_ui_prepare_glass(NULL,NULL,NULL));
    for(unsigned rotation=0;rotation<4;rotation++){
        hub_ui_t s;hub_ui_init(&s,480,854);s.rotation=(uint8_t)rotation;
        s.clock_valid=true;s.clock_seconds=21*3600+47*60+38;s.clock_at_ms=1000;
        s.host_alive=s.stream_alive=s.video_valid=s.volume_valid=true;s.volume=64;
        s.cpu_valid=s.heap_valid=s.rates_valid=true;s.cpu_x10=237;s.heap_free=18*1048576;s.payload_bytes_s=5232820;
        title_contract(s,pixels,copy);
        assert(memory[0]==0x1234&&memory[PIXELS+1]==0x5678);
        mechanism_contract(&s,pixels,copy);
        hub_ui_render_over(&s,pixels,1000);memcpy(copy,pixels,BYTES);
        char name[48];snprintf(name,sizeof(name),"home-%u",rotation);if(rotation<2)save(&s,pixels,dir,name);
        memset(pixels,0,BYTES);hub_ui_render_over(&s,pixels,1000);assert(!memcmp(copy,pixels,BYTES));
        hub_ui_render_over(&s,pixels,1020);assert(memcmp(copy,pixels,BYTES));
        steel_contract(&s,pixels,copy);
        hub_ui_action(&s,HUB_SETTINGS,1500);hub_ui_advance(&s,1860);
        hub_ui_render_over(&s,pixels,1860);memcpy(copy,pixels,BYTES);
        snprintf(name,sizeof(name),"settings-%u",rotation);if(rotation<2)save(&s,pixels,dir,name);
        for(unsigned brightness=20;brightness<=100;brightness+=8){
            s.brightness=(uint8_t)brightness;s.volume=(uint8_t)(100-brightness);
            hub_ui_render_over(&s,pixels,1900+brightness);
            assert(memory[0]==0x1234&&memory[PIXELS+1]==0x5678);
        }
        s.brightness=100;s.volume=64;hub_ui_render_over(&s,pixels,2100);
        assert(!memcmp(copy,pixels,BYTES));
        s.muted=true;hub_ui_render_over(&s,pixels,2100);assert(memcmp(copy,pixels,BYTES));
        hub_rect_t slider;hub_ui_slider_rect(&s,true,&slider);s.volume_valid=false;
        assert(hub_ui_hit(&s,slider.x+slider.w/2,slider.y+slider.h/2)==HUB_NONE);
        hub_ui_action(&s,HUB_SETTINGS_CLOSE,2150);hub_ui_advance(&s,2510);
        s.clock_valid=s.cpu_valid=s.rates_valid=false;
        hub_ui_render_over(&s,pixels,2510);memcpy(copy,pixels,BYTES);
        hub_ui_render_over(&s,pixels,2530);assert(memcmp(copy,pixels,BYTES));
        s.clock_valid=true;retained_contract(&s,pixels,copy);
        hub_ui_set_home(&s,false,3300,false);memcpy(copy,pixels,BYTES);
        hub_ui_render_over(&s,pixels,3300);assert(!memcmp(copy,pixels,BYTES));
        assert(memory[0]==0x1234&&memory[PIXELS+1]==0x5678);
    }
    free(copy);free(memory);
    puts("AETHER PASS: fixed Bayer texture, AA title clips, continuous clock and mechanisms, four rotations, modal cache, retained/full equivalence and framebuffer guards");
}
