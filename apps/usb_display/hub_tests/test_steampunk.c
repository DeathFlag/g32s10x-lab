#include "ui/hub_theme.h"
#include "ui/core/hub_render.h"
#include "ui/themes/steampunk/chronometer.h"
#include "ui/themes/steampunk/mechanisms.h"
#include "ui/core/hub_jpeg_decode.h"
#include "ui/themes/steampunk/backdrop.h"
#include "ui/themes/steampunk/assets/steam_photo_data.h"
#include <assert.h>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "check_aether_close.h"

#define PIXELS (480U*854U)
#define BYTES (PIXELS*sizeof(uint16_t))

static void save(const hub_ui_t *s,const uint16_t *p,const char *dir,const char *name)
{
    if(!dir)return;
    char path[512];
    snprintf(path,sizeof(path),"%s/%s-%u.ppm",dir,name,s->rotation);
    FILE *f=fopen(path,"wb");
    assert(f);
    int w,h;
    hub_ui_size(s,&w,&h);
    fprintf(f,"P6\n%d %d\n255\n",w,h);
    for(int y=0;y<h;y++)for(int x=0;x<w;x++){
        int px,py;
        hub_ui_to_panel(s,x,y,&px,&py);
        unsigned v=p[py*480+px];
        unsigned char rgb[3]={(unsigned char)((v>>11)*255/31),
            (unsigned char)(((v>>5)&63)*255/63),(unsigned char)((v&31)*255/31)};
        fwrite(rgb,1,3,f);
    }
    assert(!fclose(f));
}

static void clock_contract(void)
{
    hub_ui_t s;
    hub_ui_init(&s,480,854);
    assert(!steam_clock_time(&s,1000).valid);
    s.clock_valid=true;
    s.clock_seconds=3*3600+15*60+30;
    s.clock_at_ms=1000;
    steam_clock_time_t t=steam_clock_time(&s,1000);
    assert(t.valid&&!t.pm&&t.hour==17794&&t.minute==16930&&t.second==32768);
    assert(steam_clock_time(&s,1020).second==32789);
    assert(steam_clock_time(&s,1099).second>steam_clock_time(&s,1020).second);
    hub_clock_set(&s,0,0);
    hub_ui_advance(&s,UINT32_MAX);hub_ui_advance(&s,704);
    t=steam_clock_time(&s,704);
    assert(t.valid&&t.pm&&t.second==48*65536/60);
    hub_clock_set(&s,86399,705);
    assert(steam_clock_time(&s,1705).hour==0);
    hub_ui_init(&s,480,854);s.clock_valid=true;
    s.clock_seconds=86399;
    s.clock_at_ms=0xfffffff0U;
    t=steam_clock_time(&s,983U);
    assert(t.valid&&t.pm&&t.hour==65535&&t.minute==65535&&t.second==65534);
    t=steam_clock_time(&s,984U);
    assert(t.valid&&!t.pm&&!t.hour&&!t.minute&&!t.second);
    s.clock_seconds=43200;
    s.clock_at_ms=0;
    t=steam_clock_time(&s,0);
    assert(t.pm&&!t.hour&&!t.minute&&!t.second);
    s.clock_seconds=UINT32_MAX;
    t=steam_clock_time(&s,UINT32_MAX);
    assert(t.valid&&t.hour<65536&&t.minute<65536&&t.second<65536);
}

static bool inside(hub_rect_t r,int x,int y)
{
    return x>=r.x&&x<r.x+r.w&&y>=r.y&&y<r.y+r.h;
}

static uint16_t logical_pixel(const hub_ui_t *s,const uint16_t *pixels,int x,int y)
{
    int px,py;
    hub_ui_to_panel(s,x,y,&px,&py);
    return pixels[py*480+px];
}

static void layout_contract(const hub_ui_t *s,uint16_t *pixels)
{
    static const char *const labels[]={"上一首","播放暂停","下一首","文件管理","记事本",
                                      "计算器","音乐空间","副屏设置","返回投屏"};
    int w,h;
    hub_ui_size(s,&w,&h);
    hub_button_t buttons[16];
    assert(hub_ui_buttons(s,buttons)==STEAM_BUTTONS);
    hub_ui_t hit=*s;
    for(unsigned i=0;i<STEAM_BUTTONS;i++){
        hub_button_t b=buttons[i];
        assert(!strcmp(b.label,labels[i]));
        assert(b.x>=0&&b.y>=0&&b.x+b.w<=w&&b.y+b.h<=h);
        if(b.action==HUB_PLAY)assert(b.w==64&&b.h==64);
        else assert(b.w>=(int)(strlen(b.label)/3)*16+24&&b.h>=44);
        int x,y;
        hub_ui_to_panel(&hit,b.x+b.w/2,b.y+b.h/2,&x,&y);
        uint8_t action;
        assert(hub_ui_touch(&hit,true,x,y,&action)&&hit.pressed==b.action);
        assert(hub_ui_touch(&hit,false,x,y,&action)&&action==b.action);
        if(i==6)assert(action==HUB_MUSIC);
    }

    const steam_layout_t *l=steam_layout(s);
    hub_canvas_t c={s,pixels,w,h,0,0,w,h,256};
    steam_motion_t motion={0};
    steam_motion_update(&motion,s,1000);
    /* Test mixed, horizontal, vertical and diagonal hand orientations while
     * the wheels also move. Every changed native pixel must be in its damage
     * rectangle and clear of all nine touch targets. */
    for(unsigned step=0;step<12;step++){
        uint32_t now=1000+step*(3600000+300000+5000);
        memset(pixels,0,BYTES);
        steam_motion_update(&motion,s,now);
        steam_mechanisms_draw(&c,&motion);
        steam_clock_hands(&c,now);
        hub_rect_t dial=steam_clock_bounds(s,now);
        unsigned active=0;
        for(int y=0;y<h;y++)for(int x=0;x<w;x++)if(logical_pixel(s,pixels,x,y)){
            active++;
            assert(inside(dial,x,y)||inside(l->mechanism,x,y)||inside(l->crank,x,y));
            for(unsigned i=0;i<STEAM_BUTTONS;i++){
                hub_button_t b=buttons[i];
                assert(!inside((hub_rect_t){b.x,b.y,b.w,b.h},x,y));
            }
        }
        assert(active>500);
    }
}

/* Validate actual signed increments against an independent continuous
 * reference, including non-integral tooth steps, rollover and re-entry. */
static void motion_reference(void)
{
    const double rad=6.283185307179586;
    const unsigned jitter[]={13,21,7,31,11,17,16,92,14,18};
    for(int mode=0;mode<3;mode++){
        uint64_t start=mode==2?UINT32_MAX-12003U:0;
        hub_ui_t s={0};
        steam_motion_t m={0};
        unsigned prev[4]={0};
        double last[4]={0};
        for(unsigned t=0,i=0;t<50000;i++,t+=mode?jitter[i%10]:16){
            uint64_t ms=start+t;
            hub_ui_advance(&s,(uint32_t)ms);
            steam_motion_update(&m,&s,(uint32_t)ms);
            assert(m.mesh_ms==ms%7920 && m.beat_ms==ms%750 && m.escape_ms==ms%4800);
            unsigned angle[]={steam_gear_phase(m.mesh_ms,18,false),steam_gear_phase(m.mesh_ms,12,true),
                steam_balance_turn(&m),m.escape_ms*65536U/4800};
            double ref[]={ms/3960.,.5/12-ms/2640.,sin(rad*(ms%750)/750.)*125/360,ms/4800.};
            for(int j=0;j<4;j++){
                double exact=remainder((ref[j]-last[j])*65536,65536);
                int step=(int16_t)(angle[j]-prev[j]);
                if(i)assert(fabs(remainder(step-exact,65536))<(j==2?7:2));
                last[j]=ref[j];
                prev[j]=angle[j];
            }
            assert(abs((int16_t)(angle[0]*18+angle[1]*12-32768))<=24);
            if(i==510){
                t+=2003;
                if(mode==2)m=(steam_motion_t){0};
            }
        }
    }
}

static void motion_contract(hub_ui_t *s,uint16_t *pixels,uint16_t *reference)
{
    steam_motion_t motion={0};
    steam_motion_update(&motion,s,UINT32_MAX-9U);
    uint32_t phase=motion.mesh_ms;
    steam_motion_update(&motion,s,10);
    assert(motion.mesh_ms==(phase+20U)%7920U);
    steam_motion_t subtick=motion;
    steam_motion_update(&subtick,s,13);
    assert(subtick.mesh_ms==(phase+23U)%7920U&&subtick.gauge_remainder_ms==3);
    steam_motion_update(&subtick,s,20);
    assert(subtick.mesh_ms==(phase+30U)%7920U&&subtick.gauge_remainder_ms==0);
    unsigned a=steam_gear_phase(40,16,false),b=steam_gear_phase(40,12,true);
    unsigned da=(steam_gear_phase(104,16,false)-a)&65535U;
    unsigned db=(b-steam_gear_phase(104,12,true))&65535U;
    assert(abs((int)(da*16)-(int)(db*12))<=12);

    int w,h;
    hub_ui_size(s,&w,&h);
    hub_canvas_t c={s,pixels,w,h,0,0,w,h,256};
    memset(pixels,0,BYTES);
    steam_mechanisms_draw(&c,&motion);
    memcpy(reference,pixels,BYTES);
    steam_motion_update(&motion,s,50);
    memset(pixels,0,BYTES);
    steam_mechanisms_draw(&c,&motion);
    const steam_layout_t *l=steam_layout(s);
    unsigned changed[2]={0};
    for(int y=0;y<h;y++)for(int x=0;x<w;x++){
        if(logical_pixel(s,pixels,x,y)==logical_pixel(s,reference,x,y))continue;
        bool left=inside(l->mechanism,x,y),heart=inside(l->crank,x,y);
        assert(left||heart);
        changed[left?0:1]++;
    }
    assert(changed[0]>20&&changed[1]>20);

    hub_ui_t load=*s;
    load.cpu_x10=800;
    int start=motion.position[0],top=start;
    steam_motion_update(&motion,&load,60);
    assert(motion.position[0]>start&&motion.position[0]<800*256);
    for(uint32_t now=70;now<=2400;now+=10){
        steam_motion_update(&motion,&load,now);
        if(motion.position[0]>top)top=motion.position[0];
    }
    assert(top>800*256&&abs(motion.position[0]-800*256)<512);
}

static void material_contract(const hub_ui_t *s,const uint16_t *pixels,const uint16_t *previous)
{
    /* A quiet patch below the controls. Micrograin must be stationary and
     * must break the four-pixel periodicity of the Bayer pattern. */
    unsigned non_periodic=0;
    int y0=(s->rotation&1)?451:828;
    for(int y=y0;y<y0+18;y++)for(int x=224;x<248;x++){
        uint16_t pixel=logical_pixel(s,pixels,x,y);
        assert(pixel==logical_pixel(s,previous,x,y));
        non_periodic+=pixel!=logical_pixel(s,pixels,x+4,y);
    }
    assert(non_periodic>30);
}

static void retained_contract(hub_ui_t s,uint16_t *slots[3],uint16_t *reference)
{
    hub_retained_frame_t frames[3]={{0}};
    uint32_t generation=0;
    for(unsigned i=0;i<50;i++){
        uint32_t now=3000+i*21;
        unsigned slot=i%3;
        s.pressed=i>=3&&i<=9?HUB_FILES:i>=10&&i<=15?HUB_MUSIC:HUB_NONE;
        s.flash=HUB_PLAY;
        s.flash_ms=3000;
        s.cpu_x10=237+i*7;
        s.spectrum_active=i%6>=3;
        memset(s.spectrum,i*5,sizeof(s.spectrum));
        if(i==19)s.brightness=43;
        if(i==34){s.brightness=100;s.clock_seconds=7*3600+4*60+2;s.clock_at_ms=now;}
        if(i==41)s.clock_valid=false;
        assert(hub_theme_frame_period(&s,now)==15&&!hub_theme_can_skip_idle());
        assert(hub_theme_render_retained(&s,slots[slot],now,NULL,&frames[slot]));
        if(!i)generation=frames[slot].background_generation;
        assert(frames[slot].background_generation==generation);
        if(s.brightness<100){
            hub_ui_t canonical=s;
            canonical.brightness=100;
            hub_theme_render(&canonical,reference,now,NULL,NULL);
            hub_ui_copy_brightness(reference,reference,PIXELS,s.brightness,100);
        }else hub_theme_render(&s,reference,now,NULL,NULL);
        assert(!memcmp(reference,slots[slot],BYTES));
    }
}

/* Independent logical-pixel reference for the native row blitter.
 * Include odd clip widths and unaligned buffers, not just whole panels. */
static void modal_rows_contract(hub_ui_t s,uint16_t *out,uint16_t *reference,uint16_t *jpeg)
{
    bool land=s.rotation&1;
    assert(hub_jpeg_decode_480x854_rgb565(land?steam_jpg_reg_1:steam_jpg_reg_0,
           land?STEAM_JPG_REG_1_SIZE:STEAM_JPG_REG_0_SIZE,jpeg));
    hub_rect_t p;
    hub_ui_settings_rect(&s,&p);
    hub_canvas_t c={.s=&s,.p=out};
    hub_ui_size(&s,&c.w,&c.h);
    for(int k=0;k<6;k++){
        c.opacity=(k&2)?137:256;
        s.brightness=k>=3?37:100;
        c.x0=k&1?p.x+7:0; c.x1=k&1?p.x+p.w-12:c.w;
        c.y0=k&1?p.y+13:0; c.y1=k&1?p.y+p.h-8:c.h;
        for(unsigned i=0;i<PIXELS;i++)out[i]=reference[i]=(uint16_t)(i*31U+5U);
        for(int y=p.y;y<p.y+p.h;y++)for(int x=p.x;x<p.x+p.w;x++){
            if(x<c.x0||x>=c.x1||y<c.y0||y>=c.y1)continue;
            int u=x-p.x,v=y-p.y,px,py;
            uint16_t raw=jpeg[land?(p.w-1-u)*480+v:v*480+u];
            unsigned b=s.brightness;
            uint16_t src=(uint16_t)((((raw>>11)*b/100)<<11)|
                ((((raw>>5)&63)*b/100)<<5)|((raw&31)*b/100));
            hub_ui_to_panel(&s,x,y,&px,&py);
            uint16_t *dst=&reference[py*480+px];
            *dst=c.opacity==256?src:hub_blend(*dst,src,c.opacity);
        }
        assert(steam_backdrop_blit_modal(&c,p));
        assert(!memcmp(reference,out,BYTES));
    }
}

static void regulator_contract(hub_ui_t s,uint16_t *pixels,uint16_t *reference,const char *previews)
{
    hub_ui_action(&s,HUB_SETTINGS,1500);
    hub_ui_advance(&s,1860);
    hub_button_t opts[16];
    assert(hub_ui_buttons(&s,opts)==3);
    for(int k=0;k<3;k++)assert(opts[k].action!=HUB_THEME_SWITCH);
    assert(hub_theme_frame_period(&s,1860)==0&&hub_theme_can_skip_idle());
    hub_retained_frame_t home={0};
    assert(!hub_theme_render_retained(&s,pixels,1860,NULL,&home));
    hub_ui_render_over(&s,pixels,1860);
    save(&s,pixels,previews,"settings");
    memcpy(reference,pixels,BYTES);
    hub_settings_cache_t cache={.pixels=malloc(BYTES),.capacity=PIXELS};
    uint16_t *cached=malloc(BYTES);
    assert(cache.pixels&&cached);
    /* Stationary controls and a frozen backdrop need no new frames as the
     * synchronized clock, telemetry, and spectrum keep arriving. */
    s.cpu_x10=490;
    s.clock_seconds=56300;
    s.spectrum_active=true;
    for(uint32_t now=1900;now<8000;now+=1130){
        assert(hub_theme_frame_period(&s,now)==0&&hub_theme_can_skip_idle());
        hub_ui_render_over(&s,pixels,now);
        assert(!memcmp(reference,pixels,BYTES));
    }
    for(unsigned brightness=20;brightness<=100;brightness+=8){
        s.brightness=(uint8_t)brightness;
        s.volume=(uint8_t)(100-brightness);
        s.muted=(brightness&8U)!=0;
        s.orb_hidden=(brightness&16U)!=0;
        s.pressed=(brightness&32U)?HUB_MUTE:HUB_ORB_TOGGLE;
        hub_ui_render_over(&s,pixels,8050+brightness);
        hub_ui_render_materials(&s,cached,8050+brightness,NULL,&cache);
        assert(!memcmp(cached,pixels,BYTES)&&cache.builds==1);
    }
    assert(cache.reuses==10);
    free(cached);
    free(cache.pixels);
    s.muted=s.orb_hidden=false;s.pressed=0;
    s.brightness=100;
    s.volume=64;
    hub_ui_render_over(&s,pixels,8200);
    assert(!memcmp(reference,pixels,BYTES));
    s.muted=true;
    hub_ui_render_over(&s,pixels,8250);
    assert(memcmp(reference,pixels,BYTES));
    hub_rect_t r;
    hub_ui_slider_rect(&s,true,&r);
    s.volume_valid=false;
    assert(hub_ui_hit(&s,r.x+r.w/2,r.y+r.h/2)==HUB_NONE);
    hub_ui_render_over(&s,pixels,8300);
    hub_ui_action(&s,HUB_SETTINGS_CLOSE,8350);
    hub_ui_advance(&s,8710);
    assert(hub_theme_frame_period(&s,8710)==15);
}

int main(int argc,char **argv)
{
    const char *dir=argc>1?argv[1]:NULL;
    uint16_t *memory[3],*slots[3];
    for(unsigned i=0;i<3;i++){
        memory[i]=malloc(BYTES+4);
        assert(memory[i]);
        slots[i]=memory[i]+1;
        memory[i][0]=0x1234;
        memory[i][PIXELS+1]=0x5678;
    }
    uint16_t *ref=malloc(BYTES);
    assert(ref);
    clock_contract();
    motion_reference();
    assert(!hub_theme.home_glass&&!hub_theme.settings_glass);
    assert(!hub_ui_prepare_glass(NULL,NULL,NULL));
    hub_theme_start();
    for(unsigned rotation=0;rotation<4;rotation++){
        hub_ui_t s;
        hub_ui_init(&s,480,854);
        s.rotation=(uint8_t)rotation;
        s.clock_valid=true;
        s.clock_seconds=10*3600+9*60+38;
        s.clock_at_ms=1000;
        s.host_alive=s.stream_alive=s.video_valid=s.volume_valid=true;
        s.volume=64;
        s.cpu_valid=s.heap_valid=s.rates_valid=true;
        s.cpu_x10=237;
        s.heap_free=23*1048576;
        s.payload_bytes_s=5232820;
        assert(STEAM_BUTTONS==9 && !strcmp(hub_theme.version,"5.1.1"));
        assert(hub_ui_hit(&s,rotation&1?627:240,rotation&1?354:752)==HUB_NONE);
        check_aether_close(s,ref,slots[0],slots[1]);
        layout_contract(&s,slots[0]);
        motion_contract(&s,slots[0],ref);
        hub_ui_render_over(&s,slots[0],1000);
        save(&s,slots[0],dir,"home");
        memcpy(ref,slots[0],BYTES);
        memset(slots[0],0,BYTES);
        hub_ui_render_over(&s,slots[0],1000);
        assert(!memcmp(ref,slots[0],BYTES));
        hub_ui_render_over(&s,slots[0],1020);
        assert(memcmp(ref,slots[0],BYTES));
        material_contract(&s,slots[0],ref);
        modal_rows_contract(s,slots[0],ref,slots[1]);
        regulator_contract(s,slots[0],ref,dir);
        retained_contract(s,slots,ref);
        s.clock_valid=s.host_alive=s.stream_alive=s.video_valid=false;
        hub_ui_render_over(&s,slots[0],36923000);
        save(&s,slots[0],dir,"uptime");
        hub_ui_set_home(&s,false,36923100,false);
        memcpy(ref,slots[0],BYTES);
        hub_ui_render_over(&s,slots[0],36923100);
        assert(!memcmp(ref,slots[0],BYTES));
        for(unsigned i=0;i<3;i++)assert(memory[i][0]==0x1234&&memory[i][PIXELS+1]==0x5678);
    }
    for(unsigned i=0;i<3;i++)free(memory[i]);
    free(ref);
    puts("AETHER PASS: four rotations and touch maps, modal row reference, mechanical damage, three-slot equivalence, brightness, idle regulator and guards");
}
