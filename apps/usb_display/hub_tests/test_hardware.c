/* Hardware-free execution of production adapter. USB, scanout and clock mocked. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "usb_display_hub.c"
static uint32_t fake_ms=1000;
static int critical_depth,fail_pan,alloc_left=-1,allocations,host_count,ack_count,volume_count,pan_calls,fail_on_pan;
static fb_layer_config_t configured,visible;
static uint8_t last_report[6],incoming[6],last_media_action;static bool input_ready;
static bool test_pcm_active;
static uint64_t repair_bytes,clean_bytes;
static uint8_t test_pcm_levels[HUB_SPECTRUM_BANDS];
bool usb_display_audio_spectrum(uint8_t *out)
{
    if(test_pcm_active)memcpy(out,test_pcm_levels,sizeof(test_pcm_levels));
    return test_pcm_active;
}
void os_enter_critical(void){critical_depth++;}
void os_exit_critical(void){assert(critical_depth>0);critical_depth--;}
uint32_t sys_time_get_ms(void){return fake_ms;}
uint64_t sys_time_get_us(void){return (uint64_t)fake_ms*1000;}
void *sys_cache_aligned_malloc(uint32_t n){if(alloc_left==0)return NULL;if(alloc_left>0)alloc_left--;void *p=calloc(1,n);if(p)allocations++;return p;}
void sys_cache_free(void *p){if(p)allocations--;free(p);}
void sys_cache_data_clean_by_addr(const void *p,size_t bytes){assert(p&&bytes<=2*USB_TOAST_WIDTH*2);clean_bytes+=bytes;}
error_code_t fb_set_config(fb_handle_t *f,const fb_layer_config_t *c){(void)f;assert(!critical_depth);configured=*c;return 0;}
error_code_t fb_enable_config(fb_handle_t *f){(void)f;assert(!critical_depth);return 0;}
error_code_t fb_pan_display(fb_handle_t *f,uint32_t i){(void)f;(void)i;assert(!critical_depth);pan_calls++;if(fail_pan||pan_calls==fail_on_pan)return -1;visible=configured;return 0;}
error_code_t board_lcd_backlight_set(bool on){(void)on;assert(!critical_depth);return 0;}
static int16_t fake_gain;
void usb_display_gain_toggle(void){}
int16_t usb_display_gain(bool *muted){*muted=false;return fake_gain;}
void usb_display_gain_set(unsigned level){fake_gain=((int)level-100)*128;}
int hub_input_tap(unsigned id,unsigned key,unsigned mods){(void)id;(void)key;(void)mods;return 1;}
uint32_t hub_input_policy(unsigned mask,unsigned rotation){(void)mask;(void)rotation;return 1;}
int hub_input_media(unsigned action){(void)action;return 0;}
int gadget_hid_get_connect_status(void){return 1;}
int gadget_hid_write(const uint8_t *p,unsigned n,unsigned blocking,unsigned timeout){
    (void)blocking;(void)timeout;assert(!critical_depth&&n==6);memcpy(last_report,p,6);
    if(p[2]==0x41)ack_count++;else if(p[2]==0x40)volume_count++;else if(p[2]>=HUB_VOL_DOWN&&p[2]<=HUB_CUSTOM){host_count++;last_media_action=p[2];}return 6;
}
int gadget_hid_read(uint8_t *p,unsigned n,unsigned blocking,unsigned timeout){
    assert(n==6&&!blocking&&!timeout&&!critical_depth);if(!input_ready)return 0;
    memcpy(p,incoming,6);input_ready=false;return 6;
}
void usb_perf_osd(usb_perf_osd_t *p){memset(p,0,sizeof(*p));p->cpu_valid=true;p->heap_valid=true;p->heap_free=5000000;}
void usb_perf_add(usb_perf_counter_t c,uint64_t value){assert(c==UP_RECT_COPY_BYTES);repair_bytes+=value;}
int im_shell_printf(const char *fmt,...){(void)fmt;return 0;}
static void packet(uint8_t cmd,uint8_t a,uint8_t b,uint8_t c,bool valid){
    incoming[0]=0xa2;incoming[1]=cmd;incoming[2]=a;incoming[3]=b;incoming[4]=c;
    incoming[5]=(valid?0x5a:0x5b)^0xa2^cmd^a^b^c;input_ready=true;usb_hub_tick();
}
static void touch_at(bool down,int x,int y){int px,py;hub_ui_to_panel(&ui,x,y,&px,&py);assert(usb_hub_touch(down,px,py));}
static void touch_action(uint8_t action){
    hub_button_t b[16];int n=hub_ui_buttons(&ui,b),x=-1,y=-1;
    if(action==HUB_OPEN){int r;hub_ui_ball(&ui,&x,&y,&r);}
    else for(int i=0;i<n;i++)if(b[i].action==action){x=b[i].x+b[i].w/2;y=b[i].y+b[i].h/2;}
    assert(x>=0&&y>=0);touch_at(true,x,y);touch_at(false,x,y);
}
static void settle(void){fake_ms+=360;usb_hub_tick();}
static bool receive_video(fb_layer_config_t *cfg){
    bool hidden=usb_hub_video(cfg);if(hidden||present(cfg)==IM_OK)usb_hub_accept_video(cfg,hidden);return hidden;
}

static usb_hub_touch_route_t logical_touch(bool down,int x,int y)
{
    int px,py;
    hub_ui_to_panel(&ui,x,y,&px,&py);
    return usb_hub_route_touch(down,px,py);
}

static void edge_contract(void)
{
    int prior=host_count;
    assert(usb_hub_start((fb_handle_t*)1,480,854)==IM_OK);
    ui.video_valid=true;
    ui.orb_hidden=true;
    for(unsigned rot=0;rot<4;rot++){
        int w,h;
        ui.rotation=(uint8_t)rot;
        hub_ui_set_home(&ui,false,fake_ms,false);
        hub_ui_size(&ui,&w,&h);
        int x=w-15,y=h/2;
        assert(logical_touch(true,x-1,y)==USB_HUB_TOUCH_PC);
        assert(logical_touch(true,x-70,y)==USB_HUB_TOUCH_PC);
        assert(logical_touch(false,x-70,y)==USB_HUB_TOUCH_PC);
        assert(logical_touch(true,x,y)==USB_HUB_TOUCH_WAIT);
        assert(logical_touch(false,x,y)==USB_HUB_TOUCH_PC);
        assert(logical_touch(true,x,y)==USB_HUB_TOUCH_WAIT);
        assert(logical_touch(true,x-47,y)==USB_HUB_TOUCH_WAIT);
        assert(logical_touch(false,x-47,y)==USB_HUB_TOUCH_PC);
        assert(logical_touch(true,x,y)==USB_HUB_TOUCH_WAIT);
        assert(logical_touch(true,x-20,y+19)==USB_HUB_TOUCH_PC);
        assert(logical_touch(true,x-100,y)==USB_HUB_TOUCH_PC);
        assert(logical_touch(false,x-100,y)==USB_HUB_TOUCH_PC);
        assert(logical_touch(true,x,y)==USB_HUB_TOUCH_WAIT);
        assert(logical_touch(true,x-23,y)==USB_HUB_TOUCH_WAIT);
        assert(logical_touch(true,x-8,y)==USB_HUB_TOUCH_PC);
        assert(logical_touch(false,x-8,y)==USB_HUB_TOUCH_PC);
        assert(logical_touch(true,x,y)==USB_HUB_TOUCH_WAIT);
        fake_ms+=300;
        assert(logical_touch(true,x-56,y)==USB_HUB_TOUCH_PC);
        assert(logical_touch(false,x-56,y)==USB_HUB_TOUCH_PC);
        assert(logical_touch(true,x,y)==USB_HUB_TOUCH_WAIT);
        assert(logical_touch(true,x-48,y+10)==USB_HUB_TOUCH_LOCAL);
        usb_hub_tick();
        assert(ui.home);
        assert(logical_touch(false,x-48,y+10)==USB_HUB_TOUCH_LOCAL);

        hub_ui_set_home(&ui,false,fake_ms,false);
        assert(logical_touch(true,w/2,h-1)==USB_HUB_TOUCH_WAIT);
        assert(logical_touch(true,w/2,h-64)==USB_HUB_TOUCH_LOCAL);
        assert(logical_touch(false,w/2,h-64)==USB_HUB_TOUCH_LOCAL);
        usb_hub_tick();
        assert(ui.home);

        hub_ui_set_home(&ui,false,fake_ms,false);
        for(int step=-60;step<=60;step+=120){
            /* Current video policy keeps top-edge PC drags immediate. */
            assert(logical_touch(true,w/2,0)==USB_HUB_TOUCH_PC);
            assert(logical_touch(true,w/2+step,3)==USB_HUB_TOUCH_PC);
            assert(logical_touch(false,w/2+step,3)==USB_HUB_TOUCH_PC);
            usb_hub_tick();
            assert(!ui.home&&host_count==prior);
        }
    }
    usb_hub_stop();
    assert(!allocations);
    puts("Edge PASS: 4 rotations, exact 14/48 px boundaries, taps, diagonal and reversal pass-through, timeout, non-edge strokes and top-edge PC pass-through");
}

static void toast_contract(void)
{
    for(unsigned mode=0;mode<2;mode++){
        bool nv12=mode==0;
        unsigned stride=nv12?512U:976U;
        size_t len=nv12?stride*864U*3U/2U:stride*854U;
        uint8_t *video=malloc(len+16),*clean=malloc(len+16),*orb_only=malloc(len+16);
        uint16_t *back=malloc(480*854*2U);
        assert(video&&clean&&orb_only&&back);
        for(size_t i=0;i<len+16;i++)clean[i]=(uint8_t)(i*41U+i/233U);
        fb_layer_config_t cfg={.format=nv12?FB_PIXEL_FORMAT_NV12:FB_PIXEL_FORMAT_RGB565,.width=480,.height=854};
        if(nv12){
            cfg.y.addr=video;cfg.y.stride_bytes=stride;
            cfg.uv.addr=video+stride*864U;cfg.uv.stride_bytes=stride;
        }else{cfg.rgb.addr=video;cfg.rgb.stride_bytes=stride;}
        for(unsigned rot=0;rot<4;rot++){
            assert(usb_hub_start((fb_handle_t*)1,480,854)==IM_OK);
            ui.rotation=(uint8_t)rot;ui.ball_nx=32768;ui.ball_ny=0;
            memcpy(video,clean,len+16);
            usb_hub_note_video();assert(!receive_video(&cfg));memcpy(orb_only,video,len+16);
            assert(memcmp(orb_only,clean,len));
            unsigned pans=pan_calls,copy=ui_submitted;
            uint64_t flushed=clean_bytes;
            show_toast(HUB_VOL_UP,64,fake_ms);
            fake_ms+=60;usb_hub_tick();
            usb_display_rect_t r=latest_overlay->toast.rect;
            assert(r.width*r.height==USB_TOAST_WIDTH*USB_TOAST_HEIGHT);
            assert(!((r.x|r.y|r.width|r.height)&1));
            assert(memcmp(video,orb_only,len));
            assert(clean_bytes>flushed&&clean_bytes-flushed<=USB_TOAST_PATCH_BYTES);
            for(unsigned y=0;y<854;y++){
                unsigned from=y>=r.y&&y<r.y+r.height?r.x*(nv12?1U:2U):stride;
                unsigned to=from==stride?stride:from+r.width*(nv12?1U:2U);
                assert(!memcmp(video+y*stride,orb_only+y*stride,from));
                assert(!memcmp(video+y*stride+to,orb_only+y*stride+to,stride-to));
            }
            if(nv12)for(unsigned y=0;y<427;y++){
                size_t offset=stride*(864U+y);
                unsigned from=y>=r.y/2&&y<(r.y+r.height)/2U?r.x:stride;
                unsigned to=from==stride?stride:from+r.width;
                assert(!memcmp(video+offset,orb_only+offset,from));
                assert(!memcmp(video+offset+to,orb_only+offset+to,stride-to));
            }
            make_background(back,&ui,true);
            memcpy(video,clean,len+16);
            for(int y=0;y<854;y++)for(int x=0;x<480;x++)
                assert(back[y*480+x]==read565(&cfg,x,y));
            /* A new frame during the hold interval gets the same stamp. */
            assert(!receive_video(&cfg));
            fake_ms+=1240;usb_hub_tick();
            assert(latest_overlay->toast.revision&&memcmp(video,orb_only,len));
            fake_ms+=200;usb_hub_tick();
            assert(!latest_overlay->toast.revision&&!memcmp(video,orb_only,len+16));

            hub_ui_action(&ui,HUB_ORB_TOGGLE,fake_ms);
            show_toast(HUB_ORB_TOGGLE,1,fake_ms);
            usb_hub_tick();
            assert(latest_overlay->orb_hidden&&latest_overlay->toast.revision);
            ui.last_video_ms=fake_ms;
            fake_ms+=1500;usb_hub_tick();
            assert(!memcmp(video,clean,len+16));
            assert((unsigned)pan_calls==pans+1&&ui_submitted==copy);
            usb_hub_stop();
        }
        free(video);free(clean);free(orb_only);free(back);
    }
    assert(!allocations);
    puts("Toast PASS: exact NV12 Y/UV and RGB565 restoration, pitched planes, guards, reverse overlap undo, 4 rotations, local cache writes and unchanged descriptor");
}
static void rgb_damage_contract(void)
{
    enum { WIDTH=480,HEIGHT=854,PIXELS=WIDTH*HEIGHT };
    uint16_t *base=malloc(PIXELS*2U),*gold=malloc(PIXELS*2U);
    uint16_t *frames[3]={malloc(PIXELS*2U),malloc(PIXELS*2U),malloc(PIXELS*2U)};
    usb_display_rgb_slot_t slots[3]={0};
    assert(base&&gold&&frames[0]&&frames[1]&&frames[2]);
    assert(usb_hub_start((fb_handle_t*)1,WIDTH,HEIGHT)==IM_OK);
    for(unsigned i=0;i<PIXELS;i++)base[i]=(uint16_t)(i*107U);
    for(unsigned index=0;index<10;index++){
        unsigned slot=index%3U;
        fb_layer_config_t frame={.format=FB_PIXEL_FORMAT_RGB565,.width=WIDTH,.height=HEIGHT,
                                  .rgb={.addr=frames[slot],.stride_bytes=WIDTH*2U}};
        if(index==0)memcpy(frames[slot],base,PIXELS*2U);
        else {
            usb_display_rect_t damage={56+index,81+index,3,4};
            for(unsigned y=damage.y;y<damage.y+damage.height;y++)
                for(unsigned x=damage.x;x<damage.x+damage.width;x++)
                    base[y*WIDTH+x]=(uint16_t)(0xcfffU-index);
            for(unsigned i=0;i<3;i++)usb_display_add_damage(&slots[i].damage,damage);
        }
        if(index==4){ui.rotation=1;ui.ball_nx=0;ui.ball_revision++;}
        if(index==7)ui.brightness=63;
        uint64_t before=repair_bytes;
        bool retained=slots[slot].valid&&slots[slot].brightness==ui.brightness;
        (void)usb_hub_video_rgb(&frame,base,&slots[slot],index!=0U);
        fb_layer_config_t reference=frame;reference.rgb.addr=gold;
        memcpy(gold,base,PIXELS*2U);
        (void)usb_hub_video(&reference);
        assert(memcmp(frames[slot],gold,PIXELS*2U)==0);
        if(retained)assert(repair_bytes-before<6000U);
        else if(index!=0)assert(repair_bytes-before==PIXELS*2U);
    }
    usb_hub_stop();
    for(unsigned i=0;i<3;i++)free(frames[i]);
    free(base);free(gold);
    assert(!allocations);
    puts("RGB damage PASS: three recycled slots, moving orb, brightness fallback, full-frame equality and bounded copies");
}
static void transition_contract(void)
{
    /* Single-pixel detail exposes the old 4x thumbnail expansion. Exercise the
     * actual adapter/transition, not just the standalone theme renderer. */
    for(int format=0;format<3;format++){
        unsigned stride=format==0?512U:(format==1?976U:1944U);
        size_t len=format==0?stride*864U*3U/2U:stride*854U;
        uint8_t *video=malloc(len+16),*before=malloc(len);uint16_t *out=malloc(480*854*2U);assert(video&&before&&out);
        fb_layer_config_t cfg={0};cfg.width=480;cfg.height=854;
        cfg.format=format==0?FB_PIXEL_FORMAT_NV12:(format==1?FB_PIXEL_FORMAT_RGB565:FB_PIXEL_FORMAT_ARGB8888);
        if(format==0){cfg.y.addr=video;cfg.y.stride_bytes=stride;cfg.uv.addr=video+stride*864U;cfg.uv.stride_bytes=stride;}
        else{cfg.rgb.addr=video;cfg.rgb.stride_bytes=stride;}
        for(int rot=0;rot<4;rot++){
            assert(usb_hub_start((fb_handle_t*)1,480,854)==IM_OK);ui.rotation=(uint8_t)rot;
            memset(video,128,len);memset(video+len,0xa7,16);
            for(unsigned y=0;y<854;y++)for(unsigned x=0;x<480;x++){
                unsigned k=(x*17+y*11)%180;
                if(format==0)video[y*stride+x]=(uint8_t)(40+k);
                else if(format==1)((uint16_t*)(video+y*stride))[x]=(uint16_t)((x+y)&1?0xf81f:0x07e0);
                else ((uint32_t*)(video+y*stride))[x]=0xff000000U|(k<<16)|((255-k)<<8)|(x&255);
            }
            if(format==0)for(unsigned y=0;y<427;y++)for(unsigned x=0;x<480;x+=2){
                ((uint8_t*)cfg.uv.addr)[y*stride+x]=(uint8_t)(40+(x+y)%180);
                ((uint8_t*)cfg.uv.addr)[y*stride+x+1]=(uint8_t)(220-(x+y)%180);
            }
            /* The orb and NV12 chroma footprint must be reversible to the
             * exact pre-overlay RGB565 pixels through all four rotations. */
            uint16_t *original=malloc(480*854*2U);assert(original);
            for(int y=0;y<854;y++)for(int x=0;x<480;x++)original[y*480+x]=read565(&cfg,x,y);
            usb_hub_note_video();assert(!receive_video(&cfg));memcpy(before,video,len);
            for(unsigned brightness=20;brightness<=100;brightness+=40){
                ui.brightness=(uint8_t)brightness;make_background(out,&ui,true);
                for(int y=0;y<854;y++)for(int x=0;x<480;x++){
                    assert(out[y*480+x]==scale565(original[y*480+x],brightness,latest_overlay->brightness));
                }
            }
            free(original);
            assert(!memcmp(before,video,len));ui.brightness=100;
            hub_ui_set_home(&ui,true,fake_ms,false);ui.user_home=true;usb_hub_tick();
            hub_ui_action(&ui,HUB_RETURN,fake_ms);usb_hub_tick();unsigned frozen_builds=glass_builds;
            for(int phase=0;phase<3;phase++){
                fake_ms+=80;
                /* New full-size pixels arrive before a new 200ms thumbnail.
                 * The revealed edge must already show them at original detail. */
                for(int y=0;y<24;y++)for(int x=0;x<8;x++){
                    int px,py;hub_ui_to_panel(&ui,x,y,&px,&py);
                    if(format==0)video[py*stride+px]=(uint8_t)(70+phase*25+(x&1)*35);
                    else if(format==1)((uint16_t*)(video+py*stride))[px]=(uint16_t)((phase+x)&1?0xffff:0x001f);
                    else ((uint32_t*)(video+py*stride))[px]=((phase+x)&1)?0xff9a3712U:0xff1735efU;
                }
                usb_hub_note_video();assert(receive_video(&cfg));memcpy(before,video,len);usb_hub_tick();
                assert(displayed_home&&visible.format==FB_PIXEL_FORMAT_RGB565&&glass_builds==frozen_builds);
                /* Template fades over the whole frame; themes may paint this
                 * edge. Compare its overlay on a full-size reference, rather
                 * than assuming every theme leaves the same strip uncovered. */
                if(!hub_theme.home_glass){make_background(out,&ui,true);hub_ui_render_over(&ui,out,fake_ms);}
                for(int y=0;y<24;y++)for(int x=0;x<8;x++){
                    int px,py;hub_ui_to_panel(&ui,x,y,&px,&py);
                    uint16_t expected=hub_theme.home_glass?read565(&cfg,px,py):out[py*480+px];
                    assert(((uint16_t*)visible.rgb.addr)[py*480+px]==expected);
                }assert(!memcmp(before,video,len));
            }
            fake_ms+=500;usb_hub_tick();assert(!displayed_home);
            const void *expected=format==0?cfg.y.addr:cfg.rgb.addr;
            bool failed;
            assert(usb_hub_take_restored_video(&failed)==expected&&!failed);
            for(int i=0;i<16;i++)assert(video[len+i]==0xa7);
            usb_hub_stop();assert(!allocations);
        }
        free(out);free(before);free(video);
    }
    fake_ms=1000;pan_calls=host_count=ack_count=volume_count=0;
    puts("Transition PASS: full-resolution live pixels throughout return; 3 formats/padded strides/4 rotations, brightness, source ownership, no closing blur rebuild and latest-frame handoff");
}
static void music_contract(void)
{
    uint8_t *video=calloc(1,480*864*3/2);assert(video);
    fb_layer_config_t cfg={0};cfg.width=480;cfg.height=854;cfg.format=FB_PIXEL_FORMAT_NV12;
    cfg.y.stride_bytes=cfg.uv.stride_bytes=480;cfg.y.addr=video;cfg.uv.addr=video+480*864;
    for(unsigned rot=0;rot<4;rot++){
        assert(usb_hub_start((fb_handle_t*)1,480,854)==IM_OK);ui.rotation=(uint8_t)rot;
        packet(3,1,0,0,true);assert(ui.music&&ui.home&&displayed_home);
        uint32_t music_submits=ui_submitted;
        for(unsigned frame=0;frame<3;frame++){fake_ms+=20;usb_hub_tick();}
        assert(ui_submitted==music_submits&&music_idle_skips==3);
        uint8_t state[49]={0xaf,0x70,4,1,0,0,0,0,0,0,0,0,0,0,0,0,5,60};
        usb_hub_music_packet(state,sizeof(state));fake_ms+=20;usb_hub_tick();
        assert(ui.spectrum_active&&!ui.spectrum_local&&ui.spectrum[0]==60);
        /* Host data has priority until it explicitly drops MUSIC_LEVELS. */
        test_pcm_active=true;
        test_pcm_levels[7]=12;
        fake_ms+=20;usb_hub_tick();
        assert(ui.spectrum_active&&!ui.spectrum_local&&ui.spectrum[0]==60);
        state[16]=1;
        usb_hub_music_packet(state,sizeof(state));
        music_submits=ui_submitted;
        for(unsigned frame=1;frame<=6;frame++){
            test_pcm_levels[7]=(uint8_t)(32*frame);
            fake_ms+=20;usb_hub_tick();
            assert(ui.spectrum_local&&ui.spectrum[0]==0&&ui.spectrum[7]==32*frame);
            assert(ui_submitted==music_submits+frame);
        }
        assert(music_retained_frames>0);
        test_pcm_active=false;state[16]=5;usb_hub_music_packet(state,sizeof(state));
        fake_ms+=20;usb_hub_tick();
        assert(ui.spectrum_active&&!ui.spectrum_local&&ui.spectrum[0]==60);
        usb_hub_stream_start();usb_hub_note_video();assert(receive_video(&cfg));
        fake_ms+=40;usb_hub_tick();assert(ui.music&&ui.home&&visible.format==FB_PIXEL_FORMAT_RGB565);
        assert(!glass_cache&&!settings_cache.pixels);
        uint8_t begin[16]={0xaf,0x70,1,1,1,0,0,0,0,0,16,0,0,0,0,0};
        usb_hub_music_packet(begin,16);assert(hub_music_memory()==1048576U);
        touch_action(HUB_MUSIC_HOME);usb_hub_tick();settle();assert(!ui.music&&ui.home&&!hub_music_memory());
        usb_hub_music_packet(state,sizeof(state));fake_ms+=20;usb_hub_tick();
        assert(ui.spectrum_active==hub_theme.home_spectrum&&!ui.spectrum_local);
        state[16]=1;usb_hub_music_packet(state,sizeof(state));
        test_pcm_active=true;fake_ms+=20;usb_hub_tick();
        assert(ui.spectrum_local==hub_theme.home_spectrum);
        if(hub_theme.home_spectrum)assert(ui.spectrum[7]==192);
        test_pcm_active=false;
        usb_hub_music_packet(begin,16);assert(!hub_music_memory());
        touch_action(HUB_MUSIC);usb_hub_tick();assert(ui.music);
        usb_hub_stream_stop();fake_ms+=40;usb_hub_tick();assert(ui.music&&ui.home);
        usb_hub_stream_start();usb_hub_note_video();assert(receive_video(&cfg));
        touch_action(HUB_MUSIC_RETURN);usb_hub_tick();assert(!ui.music&&!ui.home);
        bool failed;
        assert(visible.format==FB_PIXEL_FORMAT_NV12&&usb_hub_take_restored_video(&failed)==cfg.y.addr&&!failed);
        usb_hub_stop();assert(!allocations&&!hub_music_memory());
    }
    free(video);fake_ms=1000;pan_calls=host_count=ack_count=volume_count=0;
    puts("Music adapter PASS: HID entry, touch navigation, 4 rotations, stream start/stop retention, full-resolution return, closed-page rejection and allocation release");
}
#if HUB_THEME_BUNDLE
#include "ui/hub_theme_workspace.h"

static void check_controls(void)
{
    hub_button_t b[16];
    int w,h,n=hub_ui_buttons(&ui,b),themes=0,orbs=0;
    hub_ui_size(&ui,&w,&h);
    for(int i=0;i<n;i++){
        int left=b[i].x,top=b[i].y,right=left+b[i].w,bottom=top+b[i].h;
        assert(left>=0&&top>=0&&right<=w&&bottom<=h);
        assert(b[i].w>=44&&b[i].h>=44);
        for(int j=0;j<i;j++)
            assert(left>=b[j].x+b[j].w||right<=b[j].x||top>=b[j].y+b[j].h||bottom<=b[j].y);
        if(b[i].action==HUB_ORB_TOGGLE)orbs++;
        if(b[i].action==HUB_THEME_SWITCH){
            themes++;
            if(ui.settings){
                /* ANCHOR mirrors the read-only segment. AETHER puts the
                 * independent orb toggle in the opposite half. */
                assert(hub_ui_hit(&ui,w-(left+right)/2,(top+bottom)/2)==
                       (hub_theme_active==&steampunk_ops?HUB_ORB_TOGGLE:HUB_NONE));
            }
        }
        for(int y=top;y<bottom;y+=bottom-top-1)for(int x=left;x<right;x+=right-left-1)
            assert(hub_ui_hit(&ui,x,y)==b[i].action);
    }
    assert(themes==1&&orbs==ui.settings);
}

static void bundle_contract(void)
{
    assert(sizeof(hub_theme_workspace_t)==sizeof(endfield_backdrop_t));
    assert((void *)&hub_theme_workspace.steampunk==(void *)&hub_theme_workspace.endfield);
    assert(usb_hub_start((fb_handle_t*)1,480,854)==IM_OK);
    assert(hub_theme_active==&endfield_ops);
    usb_hub_tick();
    touch_action(HUB_THEME_SWITCH);
    usb_hub_tick();
    assert(hub_theme_active==&steampunk_ops);
    usb_hub_stop();
    assert(usb_hub_start((fb_handle_t*)1,480,854)==IM_OK);
    assert(hub_theme_active==&endfield_ops);
    puts("Bundle cold start + restart after Steampunk: Endfield PASS");
    assert(usb_hub_bench_theme("steampunk"));
    usb_hub_tick();
    assert(hub_theme_active==&steampunk_ops);
    assert(!usb_hub_bench_theme("handheld_rt"));
    uint32_t brass=hub_theme_ball_color(0,0,HUB_BALL_RADIUS);
    usb_hub_tick();
    for(unsigned rot=0;rot<4;rot++){
        usb_hub_command(0x32,(uint8_t)rot);
        for(unsigned t=0;t<2;t++){
            check_controls();
            const uint8_t tracks[] = {HUB_PREV, HUB_PLAY, HUB_NEXT};
            for (unsigned k=0;k<sizeof(tracks);k++) {
                int before=host_count;
                touch_action(tracks[k]);
                fake_ms+=21;
                usb_hub_tick();
                assert(host_count==before+1&&last_media_action==tracks[k]&&ui.home);
            }
            const hub_theme_ops_t *previous=hub_theme_active;
            touch_action(HUB_THEME_SWITCH);
            fake_ms+=21;
            usb_hub_tick();
            assert(hub_theme_active!=previous&&ui.home&&!ui.settings);
            assert(!settings_cache.pixels&&allocations==HUB_BUFFERS);
        }
    }
    puts("Home switch PASS: both directions, four rotations, 44 px touch targets, exact media HID reports");
    for(unsigned i=0;i<50;i++){
        usb_hub_command(0x32,(uint8_t)((i/2)%4));
        if(!ui.settings){touch_action(HUB_SETTINGS);usb_hub_tick();settle();}
        check_controls();
        uint16_t *shared=settings_cache.pixels;
        assert(shared&&settings_cache.valid);
        const hub_theme_ops_t *next=(i&1)?&steampunk_ops:&endfield_ops;
        if(i&2)assert(usb_hub_bench_theme(next->info->id));
        else touch_action(HUB_THEME_SWITCH);
        fake_ms+=21;
        usb_hub_tick();
        assert(hub_theme_active==next&&ui.settings&&ui.home&&settings_cache.valid);
        assert(settings_cache.pixels==shared&&allocations==HUB_BUFFERS+1);
        assert(hub_theme.home_glass==(next==&endfield_ops));
        assert((hub_theme_ball_color(0,0,HUB_BALL_RADIUS)==brass)==(next==&steampunk_ops));
        for(unsigned index=0;index<HUB_BUFFERS;index++)assert(!retained[index].valid);
        uint32_t before=ui_submitted;
        fake_ms+=500;
        usb_hub_tick();
        assert(ui_submitted==before);
        touch_action(HUB_ORB_TOGGLE);
        usb_hub_tick();
        assert(ui.orb_hidden==((i&1)==0));
        touch_action(HUB_SETTINGS_CLOSE);
        usb_hub_tick();
        settle();
        assert(!ui.settings&&!settings_cache.pixels&&allocations==HUB_BUFFERS);
        assert(retained[(draw_index+HUB_BUFFERS-1)%HUB_BUFFERS].valid);
    }
    uint16_t *video=malloc(HUB_SETTINGS_PIXELS*2U);
    assert(video);
    for(unsigned i=0;i<HUB_SETTINGS_PIXELS;i++)video[i]=0x4210;
    fb_layer_config_t cfg={.format=FB_PIXEL_FORMAT_RGB565,.width=480,.height=854,
                          .rgb={.addr=video,.stride_bytes=960}};
    ui.user_home=true;
    assert(receive_video(&cfg)&&!background_ready);
    assert(usb_hub_bench_theme("endfield"));
    usb_hub_tick();
    assert(background_ready&&glass_valid);
    for(unsigned i=0;i<BACK_W*BACK_H;i++)assert(background[i]==0x4210);
    assert(usb_hub_bench_theme("steampunk"));
    usb_hub_tick();
    assert(!glass_cache&&allocations==HUB_BUFFERS);
    usb_hub_stop();
    free(video);
    assert(!allocations&&!critical_depth);
    puts("Bundle PASS: 50 switches via button/serial, shared storage, all rotations, retained frames, stable settings and allocations");
}
#endif

#ifdef HUB_TEST_TEMPLATE
int main(void){
#if HUB_THEME_BUNDLE
    bundle_contract();
#endif
    edge_contract();toast_contract();music_contract();transition_contract();rgb_damage_contract();
    fb_handle_t *fb=(fb_handle_t*)1;
    assert(usb_hub_start(fb,480,854)==0);
#if HUB_THEME_BUNDLE
    assert(hub_theme_active==&endfield_ops);
    assert(usb_hub_bench_theme("steampunk")); /* exercise warm-theme invariants below */
#endif
    usb_hub_tick();assert(allocations==3);
    packet(1,12,34,56,true);packet(2,64,0,0,true);assert(ui.clock_valid&&ui.volume_valid);
    touch_action(HUB_SETTINGS);usb_hub_tick();settle();
    assert((settings_cache.pixels!=NULL)==hub_theme.static_settings&&!glass_cache);
    assert(allocations==HUB_BUFFERS+hub_theme.static_settings);
#ifdef HUB_TEST_STEAMPUNK
    uint32_t modal_submits=ui_submitted,idle_skips=ui_idle_skips;
    for(int i=0;i<10;i++){fake_ms+=40;usb_hub_tick();}
    assert(ui_submitted==modal_submits&&ui_idle_skips-idle_skips==10);
#endif
    hub_rect_t v;hub_ui_slider_rect(&ui,true,&v);touch_at(true,v.x+20,v.y);usb_hub_tick();
    assert(ui.volume==100&&volume_count);touch_at(false,v.x+20,v.y);
    touch_action(HUB_SETTINGS_CLOSE);usb_hub_tick();settle();
    uint8_t *video=malloc(480*864*3/2);assert(video);memset(video,128,480*864*3/2);
    fb_layer_config_t cfg={0};cfg.width=480;cfg.height=854;cfg.format=FB_PIXEL_FORMAT_NV12;
    cfg.y.stride_bytes=cfg.uv.stride_bytes=480;cfg.y.addr=video;cfg.uv.addr=video+480*864;
    assert(!receive_video(&cfg));touch_action(HUB_OPEN);usb_hub_tick();settle();
#ifdef HUB_TEST_STEAMPUNK
    uint32_t home_submits=ui_submitted;
    for(int i=0;i<10;i++){fake_ms+=20;usb_hub_tick();}
    assert(ui_submitted-home_submits==10);
    for(unsigned i=0;i<HUB_BUFFERS;i++)assert(retained[i].valid);
    assert(!background_samples);
#endif
    for(int i=0;i<30;i++){fake_ms+=40;assert(receive_video(&cfg));usb_hub_tick();}
    assert(ui.home&&!glass_cache&&!settings_cache.pixels&&allocations==3);
    touch_action(HUB_SETTINGS);usb_hub_tick();settle();assert((settings_cache.pixels!=NULL)==hub_theme.static_settings);
    touch_action(HUB_SETTINGS_CLOSE);usb_hub_tick();settle();touch_action(HUB_RETURN);usb_hub_tick();settle();assert(!ui.home);
    assert(!receive_video(&cfg));usb_hub_stop();assert(allocations==0);free(video);
    puts(HUB_THEME_ID " adapter PASS: clock, volume gesture, video/home/settings/return and cache release");return 0;
}
#else
int main(void){
    edge_contract();toast_contract();music_contract();transition_contract();rgb_damage_contract();
    fb_handle_t *fb=(fb_handle_t*)1;
    for(int failure=0;failure<3;failure++){alloc_left=failure;assert(usb_hub_start(fb,480,854)!=0);assert(allocations==0);}
    alloc_left=-1;assert(usb_hub_start(fb,480,854)==0);usb_hub_tick();assert(ui_submitted==1);
    assert(visible.format==FB_PIXEL_FORMAT_RGB565&&!ui.clock_valid);
    /* Synchronize while idle, with zero video frames received. */
    packet(1,23,59,58,false);packet(1,24,0,0,true);packet(1,0,60,0,true);assert(!ui.clock_valid&&!ack_count);
    packet(1,23,59,58,true);assert(ui.clock_valid&&ui.clock_seconds==86398&&ack_count==1&&clock_sync_count==1);
    packet(2,64,0,1,true);assert(ui.volume_valid&&ui.volume==64&&ui.rotation==1&&ui.host_alive);
    packet(2,101,0,0,true);assert(ui.volume==64&&ui.rotation==1);packet(2,64,0,0,true);
    /* Real-volume slider produces percent events and ignores stale feedback while held. */
    touch_action(HUB_SETTINGS);usb_hub_tick();settle();hub_rect_t v;hub_ui_slider_rect(&ui,true,&v);
    touch_at(true,v.x+20,v.y);assert(ui.volume==100);usb_hub_tick();assert(volume_count==1&&last_report[2]==0x40&&last_report[3]==100);
    packet(2,64,0,0,true);assert(ui.volume==100);touch_at(false,v.x+20,v.y);fake_ms+=610;
    packet(2,100,0,0,true);assert(ui.volume==100);touch_action(HUB_SETTINGS_CLOSE);usb_hub_tick();settle();
    size_t bytes=480*864*3/2;uint8_t *video[3];
    for(int i=0;i<3;i++){video[i]=malloc(bytes);assert(video[i]);memset(video[i],128,bytes);}
    fb_layer_config_t cfg={0};cfg.width=480;cfg.height=854;cfg.format=FB_PIXEL_FORMAT_NV12;
    cfg.y.stride_bytes=cfg.uv.stride_bytes=480;cfg.y.addr=video[0];cfg.uv.addr=video[0]+480*864;
    usb_hub_note_video();assert(!receive_video(&cfg));touch_action(HUB_OPEN);usb_hub_tick();assert(ui.home&&ui.user_home&&displayed_home);
    /* Continue decode while UI animates and keep the latest frame for return. */
    for(int i=0;i<120;i++){
        fake_ms+=20;cfg.y.addr=video[i%3];cfg.uv.addr=video[i%3]+480*864;memset(video[i%3],128,bytes);
        usb_hub_note_video();assert(receive_video(&cfg));usb_hub_tick();assert(visible.format==FB_PIXEL_FORMAT_RGB565);
    }
    assert(ui_submitted>20&&glass_builds==1&&glass_reuses>20&&glass_valid);
    assert(visible.rgb.addr!=glass_cache);
    /* New material is capped at 5 Hz while the home animation keeps ticking.
     * Unchanged input reuses the finished cache. */
    uint32_t start_builds=glass_builds,start_samples=background_samples,start_ui=ui_submitted;
    for(int i=0;i<50;i++){
        fake_ms+=20;memset(cfg.y.addr,60+i,480*864);memset(cfg.uv.addr,128,480*864/2);
        usb_hub_note_video();assert(receive_video(&cfg));uint32_t count=glass_builds,at=glass_at;
        usb_hub_tick();if(glass_builds!=count)assert((uint32_t)(fake_ms-at)>=200);
    }
    assert(glass_builds-start_builds>=4&&glass_builds-start_builds<=5);
    assert(background_samples-start_samples==5&&ui_submitted-start_ui>=20);
    start_builds=glass_builds;
    for(int i=0;i<50;i++){
        fake_ms+=20;memset(cfg.y.addr,109,480*864);memset(cfg.uv.addr,128,480*864/2);
        usb_hub_note_video();assert(receive_video(&cfg));usb_hub_tick();
    }
    assert(glass_builds-start_builds<=1);
    /* Rotation uses the same native cache; brightness invalidates at next 5 Hz update. */
    start_builds=glass_builds;usb_hub_command(0x32,1);fake_ms+=200;usb_hub_tick();assert(glass_builds==start_builds);
    ui.brightness=50;fake_ms+=200;usb_hub_tick();assert(glass_builds==start_builds+1&&glass_brightness==50);
    ui.brightness=100;usb_hub_command(0x32,0);fake_ms+=200;usb_hub_tick();
    printf("Cache PASS: 50 Hz input, <=5 builds/s, >=20 UI submissions/s; static reuse, rotation and brightness invalidation\n");
    packet(2,50,0,0,true);touch_action(HUB_SETTINGS);usb_hub_tick();settle();assert(settings_cache.valid&&settings_cache.pixels);
    start_builds=settings_cache.builds;start_ui=ui_submitted;
    for(int i=0;i<50;i++){
        fake_ms+=20;memset(cfg.y.addr,109,480*864);memset(cfg.uv.addr,128,480*864/2);
        usb_hub_note_video();assert(receive_video(&cfg));ui.volume=(uint8_t)i;
        uint32_t count=settings_cache.builds,at=settings_cache.at_ms;usb_hub_tick();
        if(settings_cache.builds!=count)assert((uint32_t)(fake_ms-at)>=200);
    }
    assert(settings_cache.builds-start_builds<=1&&ui_submitted-start_ui>=20&&settings_cache.reuses>=20);
    start_builds=settings_cache.builds;
    /* Finish any refresh queued by the source change before measuring idle. */
    for(int i=0;i<20;i++){
        fake_ms+=20;usb_hub_note_video();assert(receive_video(&cfg));usb_hub_tick();
    }
    assert(settings_cache.builds-start_builds<=1);
    start_builds=settings_cache.builds;start_ui=ui_submitted;uint32_t skips=ui_idle_skips;
    for(int i=0;i<50;i++){
        fake_ms+=20;usb_hub_note_video();assert(receive_video(&cfg));usb_hub_tick();
    }
    assert(settings_cache.builds==start_builds&&ui_submitted==start_ui&&ui_idle_skips>skips);
    /* A genuinely changing material invalidates the modal at 5 Hz, while an
     * identical incoming frame leaves both the blur and scanout alone. */
    start_builds=settings_cache.builds;start_ui=ui_submitted;
    for(int i=0;i<50;i++){
        fake_ms+=20;memset(cfg.y.addr,100+i,480*864);
        ui.last_host_ms=bridge_at=fake_ms; /* Keep controls fixed while measuring the backdrop. */
        usb_hub_note_video();assert(receive_video(&cfg));usb_hub_tick();
    }
    assert(settings_cache.builds-start_builds>=4&&settings_cache.builds-start_builds<=5);
    assert(ui_submitted-start_ui==settings_cache.builds-start_builds);
    /* A failed changed control must be retried, never mistaken for scanout. */
    fake_ms+=40;ui.muted=!ui.muted;start_ui=ui_submitted;fail_pan=1;usb_hub_tick();
    assert(ui_submitted==start_ui&&!settled_settings_presented&&redraw);
    fail_pan=0;usb_hub_tick();assert(ui_submitted==start_ui+1&&settled_settings_presented);
    fake_ms+=40;ui.volume_valid=!ui.volume_valid;usb_hub_tick();assert(ui_submitted==start_ui+2);
    puts("Idle settings PASS: unchanged 50 Hz source submits zero, changes <=5/s, controls and retries redraw");
    /* Real gestures across many 200ms deadlines must never rebuild either
     * blur while a slider is held. Foreground still updates at its own cadence. */
    for(int rot=0;rot<4;rot++)for(int is_volume=0;is_volume<2;is_volume++){
        usb_hub_command(0x32,(uint8_t)rot);ui.volume_valid=true;ui.host_alive=true;ui.last_host_ms=bridge_at=fake_ms;
        fake_ms+=200;usb_hub_tick();hub_rect_t slider;hub_ui_slider_rect(&ui,is_volume!=0,&slider);
        uint32_t home_builds=glass_builds,modal_builds=settings_cache.builds,at=settings_cache.at_ms;
        start_ui=ui_submitted;touch_at(true,slider.x+slider.w/2,slider.y+slider.h/2);
        for(int i=0;i<30;i++){
            fake_ms+=20;touch_at(true,slider.x+slider.w/2,slider.y+15+(i*11)%(slider.h-30));
            memset(cfg.y.addr,80+i,480*864);usb_hub_note_video();assert(receive_video(&cfg));usb_hub_tick();
            assert(glass_builds==home_builds&&settings_cache.builds==modal_builds);
            assert(settings_cache.at_ms==at&&settings_cache.defer_refresh);
            assert(shown_brightness==ui.brightness&&shown_volume==ui.volume);
        }
        assert(ui_submitted-start_ui>=25&&drag_frames>0);
        /* Release uses the last value immediately; hold expires even if idle
         * frames have been skipped, then resumes normal 5 Hz background work. */
        touch_at(false,slider.x+slider.w/2,slider.y+slider.h/2);
        fake_ms+=40;usb_hub_tick();assert(settings_cache.builds==modal_builds);
        fake_ms+=120;usb_hub_tick();assert(!settings_cache.defer_refresh&&settings_cache.builds==modal_builds+1);
        assert(settings_cache.brightness==ui.brightness);
    }
    /* A heartbeat cannot renew the volume lease. Do not transfer a held
     * PC slider position onto local audio when its source disappears. */
    assert(ui.bridge_live&&ui.bridge_volume);
    hub_ui_slider_rect(&ui,true,&v);
    touch_at(true,v.x+20,v.y+10);
    int16_t saved_gain=fake_gain;
    /* Keep the video session (not the volume lease) alive over the full
     * 3600 ms. A single late PAN would already be outside its lifetime. */
    fake_ms+=1800;usb_hub_note_video();usb_hub_tick();
    fake_ms+=1800;usb_hub_command(0x33,1);usb_hub_note_video();usb_hub_tick();
    assert(ui.host_alive&&!ui.bridge_live&&!ui.bridge_volume&&ui.pressed==HUB_NONE);
    assert(ui.stream_alive&&ui.video_valid&&has_latest&&ui.settings);
    touch_at(false,v.x+20,v.y+10);usb_hub_tick();
    assert(fake_gain==saved_gain&&ui.volume_valid);
    puts("Volume lease PASS: heartbeat isolated, active edit cancelled, local gain intact");
    /* Failed presentation during a held drag must retry without a blur. */
    hub_ui_slider_rect(&ui,false,&v);touch_at(true,v.x+20,v.y);fake_ms+=40;
    start_builds=settings_cache.builds;start_ui=ui_submitted;fail_pan=1;usb_hub_tick();
    assert(redraw&&ui_submitted==start_ui&&settings_cache.builds==start_builds);
    fail_pan=0;usb_hub_tick();assert(ui_submitted==start_ui+1&&settings_cache.builds==start_builds);
    touch_at(false,v.x+20,v.y);fake_ms+=160;usb_hub_tick();
    puts("Slider priority PASS: 4 rotations, dim/volume gestures, zero blur builds during drag, release resumes, failed present retries");
    usb_hub_command(0x32,1);fake_ms+=40;usb_hub_tick();assert(settings_cache.rotation==1);
    usb_hub_command(0x32,0);fake_ms+=40;usb_hub_tick();assert(settings_cache.rotation==0);
    touch_action(HUB_SETTINGS_CLOSE);usb_hub_tick();settle();assert(!settings_cache.pixels&&!settings_attempted);
    puts("Settings cache PASS: 50 Hz input, 5 builds/s, independent controls, rotation and release on close");
    touch_action(HUB_RETURN);usb_hub_tick();assert(!ui.home&&displayed_home);
    fake_ms+=160;usb_hub_note_video();assert(receive_video(&cfg));usb_hub_tick();assert(displayed_home);
    fake_ms+=170;usb_hub_tick();assert(!displayed_home&&visible.y.addr==cfg.y.addr);
    bool failed;
    assert(usb_hub_take_restored_video(&failed)==cfg.y.addr&&!failed);
    assert(usb_hub_take_restored_video(&failed)==NULL&&!failed);
    for(int rot=0;rot<4;rot++){
        usb_hub_command(0x32,(uint8_t)rot);touch_action(HUB_OPEN);usb_hub_tick();settle();
        touch_action(HUB_PLAY);usb_hub_tick();assert(last_report[2]==HUB_PLAY);
        touch_action(HUB_RETURN);usb_hub_tick();settle();assert(!ui.home);
        /* Drag on a paused/static source, erase old orb, do not mutate source scanout. */
        memset(video[0],128,bytes);cfg.y.addr=video[0];cfg.uv.addr=video[0]+480*864;
        usb_hub_note_video();assert(!receive_video(&cfg));uint8_t *copy=malloc(bytes);assert(copy);memcpy(copy,video[0],bytes);
        int cx,cy,r;hub_ui_ball(&ui,&cx,&cy,&r);touch_at(true,cx,cy);touch_at(true,cx>200?90:350,cy>200?80:350);touch_at(false,cx>200?90:350,cy>200?80:350);
        fake_ms+=80;usb_hub_tick();assert(!ui.home&&displayed_home&&visible.format==FB_PIXEL_FORMAT_RGB565);
        assert(memcmp(copy,video[0],bytes)==0);free(copy);
        int bx,by,px,py;hub_ui_ball(&ui,&bx,&by,&r);hub_ui_to_panel(&ui,bx,by,&px,&py);
        uint16_t expected=read565(&cfg,0,0);uint16_t *out=visible.rgb.addr;
        for(int y=0;y<854;y++)for(int x=0;x<480;x++)if(abs(x-px)>27||abs(y-py)>27)assert(out[y*480+x]==expected);
    }
    assert(host_count==4);
    /* Reconfigure retires video on two owned UI submissions, without stopping DSI. */
    hub_ui_set_home(&ui,true,fake_ms,false);hub_ui_action(&ui,HUB_SETTINGS,fake_ms);settle();assert(settings_cache.pixels);
    int pans=pan_calls,allocated=HUB_BUFFERS;
    assert(usb_hub_prepare_config()==IM_OK&&pan_calls==pans+2&&allocations==allocated);
    assert(displayed_home&&!has_latest&&!ui.video_valid&&visible.format==FB_PIXEL_FORMAT_RGB565&&!glass_cache&&!glass_attempted);
    /* Reconfiguration can still draw an open settings menu after releasing its
     * old cache. It must not reserve a new cache before video allocation. */
    assert(!settings_cache.pixels&&!settings_attempted);
    assert(visible.rgb.addr!=cfg.y.addr&&usb_hub_take_restored_video(&failed)==NULL&&!failed);
    for(int pass=1;pass<=2;pass++){
        fail_on_pan=pan_calls+pass;assert(usb_hub_prepare_config()!=IM_OK);assert(allocations==allocated);fail_on_pan=0;
    }
    fake_ms+=4000;usb_hub_tick();assert(ui.home&&!ui.stream_alive&&!ui.host_alive&&ui.clock_valid&&ui.volume_valid&&!ui.bridge_volume);
    usb_hub_stream_start();usb_hub_note_video();memset(video[0],128,bytes);assert(!receive_video(&cfg));
    usb_hub_stream_stop();assert(!ui.video_valid&&!has_latest&&!ui.stream_alive);usb_hub_tick();assert(ui.home&&displayed_home);
    usb_hub_note_video();usb_hub_tick();assert(!ui.stream_alive&&!ui.video_valid&&!has_latest);
    touch_action(HUB_RETURN);settle();assert(ui.home&&displayed_home);
    usb_hub_stop();assert(allocations==0);
    /* Optional cache allocation failure never prevents video/UI operation and
     * does not retry an allocation every frame. A new format may retry later. */
    assert(usb_hub_start(fb,480,854)==0);memset(video[0],128,bytes);
    usb_hub_note_video();assert(!receive_video(&cfg));
    hub_ui_set_home(&ui,true,fake_ms,false);ui.user_home=true;alloc_left=0;usb_hub_tick();
    assert(glass_attempted&&!glass_cache&&displayed_home&&allocations==HUB_BUFFERS);
    touch_action(HUB_SETTINGS);usb_hub_tick();settle();assert(settings_attempted&&!settings_cache.pixels&&!settings_cache.builds);
    alloc_left=-1;fake_ms+=400;usb_hub_tick();assert(!glass_cache);
    assert(!settings_cache.pixels&&!settings_cache.builds);
    usb_hub_invalidate_video();assert(!glass_attempted);
    usb_hub_stop();assert(allocations==0);
    /* Submission failure cannot publish the failed video buffer or abandon scanout. */
    assert(usb_hub_start(fb,480,854)==0);fail_pan=1;usb_hub_tick();ui.user_home=true;
    assert(!receive_video(&cfg));assert(!has_latest&&ui_errors==1);fail_pan=0;usb_hub_tick();assert(displayed_home);
    usb_hub_stop();assert(allocations==0);
    /* Packed formats and guarded buffers (NV12 stride/padding covered above). */
    for(int format=0;format<2;format++){
        assert(usb_hub_start(fb,480,854)==0);unsigned stride=480*(format?4:2),len=stride*854;
        uint8_t *packed=calloc(1,len+16);assert(packed);memset(packed+len,0xab,16);
        cfg.format=format?FB_PIXEL_FORMAT_ARGB8888:FB_PIXEL_FORMAT_RGB565;cfg.rgb.addr=packed;cfg.rgb.stride_bytes=stride;
        for(int rot=0;rot<4;rot++){
            usb_hub_command(0x32,(uint8_t)rot);ui.ball_nx=rot&1?0:65535;ui.ball_ny=rot&2?0:65535;
            usb_hub_note_video();receive_video(&cfg);fake_ms+=80;usb_hub_tick();
            for(unsigned i=len;i<len+16;i++)assert(packed[i]==0xab);
        }
        usb_hub_stop();free(packed);assert(allocations==0);
    }
    for(int i=0;i<3;i++)free(video[i]);assert(!critical_depth);
    puts("Adapter PASS: idle clock/CRC/ACK, volume feedback, live transitions, static drag/no trails, rotations, formats, failures");return 0;
}

#endif
