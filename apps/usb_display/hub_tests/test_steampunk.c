/* Exercise actual production artwork and renderer, not a separate mockup. */
#include "ui/hub_theme.h"
#include "ui/themes/steampunk/assets/steam_art.h"
#include "ui/themes/steampunk/assets/chrono_art.h"
#include "ui/themes/steampunk/chronometer.h"
#include "ui/themes/steampunk/mechanisms.h"
#include "ui/themes/steampunk/assets/mechanism_art.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static void save(const hub_ui_t *s,const uint16_t *p,const char *dir,const char *name)
{
    if(!dir)return;char path[512];snprintf(path,sizeof(path),"%s/%s.ppm",dir,name);
    FILE *f=fopen(path,"wb");assert(f);int w,h;hub_ui_size(s,&w,&h);fprintf(f,"P6\n%d %d\n255\n",w,h);
    for(int y=0;y<h;y++)for(int x=0;x<w;x++){
        int px,py;hub_ui_to_panel(s,x,y,&px,&py);unsigned v=p[py*480+px];
        unsigned char rgb[3]={(unsigned char)((v>>11)*255/31),(unsigned char)(((v>>5)&63)*255/63),(unsigned char)((v&31)*255/31)};
        fwrite(rgb,1,3,f);
    }fclose(f);
}
static void video(uint16_t *p)
{for(int y=0;y<854;y++)for(int x=0;x<480;x++)p[y*480+x]=(uint16_t)((x/16<<11)|((y/14&63)<<5)|12);}
static void render(hub_ui_t *s,uint16_t *p,uint32_t now)
{video(p);hub_ui_render_materials(s,p,now,NULL,NULL);}
static void clock_contract(void)
{
    hub_ui_t s;hub_ui_init(&s,480,854);
    assert(!steam_clock_time(&s,1000).valid);
    s.clock_valid=true;s.clock_seconds=3*3600+15*60+30;s.clock_at_ms=1000;
    steam_clock_time_t t=steam_clock_time(&s,1000);
    assert(t.valid&&!t.pm&&t.hour==196&&t.minute==186&&t.second==300);
    assert(steam_clock_time(&s,1099).second==300);
    assert(steam_clock_time(&s,1100).second==301);
    s.clock_seconds=86399;s.clock_at_ms=0xfffffff0U;
    t=steam_clock_time(&s,984U); /* 1000 ms elapsed across uint32 wrap. */
    assert(t.valid&&!t.pm&&t.hour==0&&t.minute==0&&t.second==0);
    s.clock_seconds=43200;s.clock_at_ms=0;t=steam_clock_time(&s,0);
    assert(t.pm&&t.hour==0&&t.minute==0&&t.second==0);
    /* Validate every pre-baked angle, including frames not in the preview.
     * Decoder bounds are part of the resource contract, not image appearance. */
    assert(chrono_hand_offsets[0]==0);
    assert(chrono_hand_offsets[CHRONO_FRAME_COUNT]==CHRONO_DATA_BYTES);
    for(unsigned f=0;f<CHRONO_FRAME_COUNT;f++){
        unsigned a=chrono_hand_offsets[f],end=chrono_hand_offsets[f+1];
        assert(a+4<end&&end<=CHRONO_DATA_BYTES);
        unsigned ox=chrono_hand_data[a]|(unsigned)chrono_hand_data[a+1]<<8;
        unsigned oy=chrono_hand_data[a+2]|(unsigned)chrono_hand_data[a+3]<<8;a+=4;
        while(a<end){
            assert(a+3<=end);unsigned y=chrono_hand_data[a++],x=chrono_hand_data[a++],n=chrono_hand_data[a++];
            assert(n&&a+n<=end&&ox+x+n<=CHRONO_HAND_SIDE&&oy+y<CHRONO_HAND_SIDE);
            for(unsigned k=0;k<n;k++)assert(chrono_hand_data[a+k]&15U);
            a+=n;
        }assert(a==end);
    }
}
static void mechanism_contract(hub_ui_t *s,uint16_t *p,uint16_t *copy)
{
    hub_canvas_t c={.s=s,.p=p,.x0=0,.y0=0,.opacity=256};hub_ui_size(s,&c.w,&c.h);c.x1=c.w;c.y1=c.h;
    size_t bytes=480*854*2U;memset(p,0,bytes);steam_mechanisms_draw(&c,0);memcpy(copy,p,bytes);
    memset(p,0,bytes);steam_mechanisms_draw(&c,6000);assert(!memcmp(copy,p,bytes));
    /* Decorative patches may never cover the clock face or touch controls. */
    int land=s->rotation&1,size=land?300:400,left=land?63:40,top=land?5:40;
    const uint8_t *alpha=land?chrono_alpha_1:chrono_alpha_0;
    for(int y=0;y<size;y++)for(int x=0;x<size;x++)if(alpha[y*size+x]>127){
        int px,py;hub_ui_to_panel(s,left+x,top+y,&px,&py);assert(!p[py*480+px]);
    }
    hub_button_t buttons[16];int count=hub_ui_buttons(s,buttons);
    for(int i=0;i<count;i++)for(int y=buttons[i].y;y<buttons[i].y+buttons[i].h;y++)for(int x=buttons[i].x;x<buttons[i].x+buttons[i].w;x++){
        int px,py;hub_ui_to_panel(s,x,y,&px,&py);assert(!p[py*480+px]);
    }
    for(unsigned f=1;f<STEAM_MECH_FRAMES;f++){
        memset(p,0,bytes);steam_mechanisms_draw(&c,f*100);assert(memcmp(copy,p,bytes));
    }
    memset(p,0,bytes);c.x0=20;c.y0=25;c.x1=45;c.y1=50;steam_mechanisms_draw(&c,UINT32_MAX);
    for(int y=0;y<c.h;y++)for(int x=0;x<c.w;x++)if(x<c.x0||x>=c.x1||y<c.y0||y>=c.y1){
        int px,py;hub_ui_to_panel(s,x,y,&px,&py);assert(!p[py*480+px]);
    }
}
int main(int argc,char **argv)
{
    clock_contract();
    const char *dir=argc>1?argv[1]:NULL;const size_t n=480*854;
    uint16_t *mem=malloc((n+2)*2),*copy=malloc(n*2),*p=mem+1;assert(mem&&copy);
    mem[0]=0x1234;mem[n+1]=0x5678;
    assert(!hub_theme.home_glass&&!hub_theme.settings_glass);
    assert(!hub_ui_prepare_glass(NULL,NULL,NULL));
    for(unsigned rot=0;rot<4;rot++){
        hub_ui_t s;hub_ui_init(&s,480,854);s.rotation=(uint8_t)rot;
        s.clock_valid=true;s.clock_seconds=21*3600+47*60+38;s.clock_at_ms=1000;
        s.host_alive=s.stream_alive=s.video_valid=s.volume_valid=true;s.volume=64;
        s.cpu_valid=s.heap_valid=s.rates_valid=true;s.cpu_x10=237;s.heap_free=18*1048576;s.payload_bytes_s=5232820;
        mechanism_contract(&s,p,copy);
        hub_button_t b[16];int count=hub_ui_buttons(&s,b);assert(count==9);
        for(int i=0;i<count;i++)for(int j=i+1;j<count;j++)assert(b[i].x+b[i].w<=b[j].x||b[j].x+b[j].w<=b[i].x||b[i].y+b[i].h<=b[j].y||b[j].y+b[j].h<=b[i].y);
        render(&s,p,1000);memcpy(copy,p,n*2);
        char name[60];snprintf(name,sizeof(name),"home-%u",rot);if(rot<2)save(&s,p,dir,name);
        // Fully open home never depends on uninitialized/stale/video pixels.
        memset(p,0,n*2);hub_ui_render_materials(&s,p,1000,NULL,NULL);assert(!memcmp(copy,p,n*2));
        render(&s,p,1099);assert(!memcmp(copy,p,n*2));
        render(&s,p,1100);assert(memcmp(copy,p,n*2));
        hub_ui_action(&s,HUB_SETTINGS,1500);hub_ui_advance(&s,1860);render(&s,p,1860);
        snprintf(name,sizeof(name),"settings-%u",rot);if(rot<2)save(&s,p,dir,name);
        memcpy(copy,p,n*2);
        for(unsigned brightness=20;brightness<=100;brightness+=8){
            s.brightness=(uint8_t)brightness;s.volume=(uint8_t)(100-brightness);render(&s,p,2000);
            assert(mem[0]==0x1234&&mem[n+1]==0x5678);
        }
        // Regulator backing is frozen, unscaled and excludes live controls.
        // Returning the controls to their old values must restore exact pixels.
        s.brightness=100;s.volume=64;render(&s,p,2000);assert(!memcmp(copy,p,n*2));
        s.volume=12;render(&s,p,2000);assert(memcmp(copy,p,n*2));
        s.volume=64;s.muted=true;render(&s,p,2000);assert(memcmp(copy,p,n*2));s.muted=false;
        s.brightness=100;s.volume_valid=false;render(&s,p,2100);
        hub_rect_t r;hub_ui_slider_rect(&s,true,&r);assert(hub_ui_hit(&s,r.x+r.w/2,r.y+r.h/2)==HUB_NONE);
        s.volume_valid=true;s.volume=64;s.settings=false;s.settings_from=s.settings_to=0;
        if(rot<2&&dir){
            unsigned frame=0;hub_ui_set_home(&s,false,3000,false);hub_ui_action(&s,HUB_OPEN,3000);
            for(int i=0;i<=9;i++){
                render(&s,p,3000+i*40);snprintf(name,sizeof(name),"motion-%u-%03u",rot,frame++);save(&s,p,dir,name);
            }
            hub_ui_advance(&s,3360);
            for(int i=0;i<20;i++){
                render(&s,p,3360+i*100);snprintf(name,sizeof(name),"motion-%u-%03u",rot,frame++);save(&s,p,dir,name);
            }
            hub_ui_action(&s,HUB_SETTINGS,5400);
            for(int i=0;i<=9;i++){
                render(&s,p,5400+i*40);snprintf(name,sizeof(name),"motion-%u-%03u",rot,frame++);save(&s,p,dir,name);
            }
            hub_ui_advance(&s,5760);s.pressed=HUB_SLIDER_VOLUME;s.touching=true;
            for(int i=0;i<12;i++){
                s.volume=(uint8_t)(20+i*7);render(&s,p,5800+i*80);snprintf(name,sizeof(name),"motion-%u-%03u",rot,frame++);save(&s,p,dir,name);
            }
            s.touching=false;s.pressed=HUB_NONE;hub_ui_action(&s,HUB_SETTINGS_CLOSE,6900);
            for(int i=0;i<=9;i++){
                render(&s,p,6900+i*40);snprintf(name,sizeof(name),"motion-%u-%03u",rot,frame++);save(&s,p,dir,name);
            }
            hub_ui_advance(&s,7260);hub_ui_action(&s,HUB_RETURN,7400);
            for(int i=0;i<=9;i++){
                render(&s,p,7400+i*40);snprintf(name,sizeof(name),"motion-%u-%03u",rot,frame++);save(&s,p,dir,name);
            }
        }
        // Midnight, no clock/telemetry, maximum input, timestamp wrap.
        hub_ui_set_home(&s,true,0,false);s.clock_seconds=86399;s.clock_at_ms=0xfffffff0U;
        render(&s,p,1024);s.clock_valid=s.cpu_valid=s.rates_valid=false;render(&s,p,1100);
        s.cpu_valid=s.rates_valid=true;s.cpu_x10=1000;s.payload_bytes_s=UINT32_MAX;render(&s,p,1200);
        hub_ui_set_home(&s,false,1500,false);video(p);memcpy(copy,p,n*2);hub_ui_render_over(&s,p,1500);assert(!memcmp(copy,p,n*2));
        assert(mem[0]==0x1234&&mem[n+1]==0x5678);
    }
    free(copy);free(mem);puts("AETHER PASS: clock angles/AM-PM/10Hz/midnight/timer-wrap and all sparse hand frames; mechanical 60-frame cycle, clock/control exclusion and clipping in four rotations; cache, regulator and hidden-page bypass.");return 0;
}
