#include "usb_display_hub.h"
#include "ui/hub_theme.h"
#include "ui/core/hub_render.h"
#include "hub_theme_ball.h"
#include "usb_display_perf.h"
#include "im_cache.h"
#include "im_time.h"
#include "im_log.h"
#include "im_shell.h"
#include "os/os.h"
#include "board_lcd.h"
#include "usb/gadget_display_uac1_hid.h"
#include <string.h>
#include <stdlib.h>
#ifdef HUB_BENCH
#include "usb_display_bench.h"
#endif

#define HUB_BUFFERS 3
#define HUB_ACTIONS 16
#define HUB_PERIOD_MS 40U
#define BACK_PERIOD_MS 200U
#define SLIDER_SETTLE_MS 120U
#define BACK_W HUB_BACK_W
#define BACK_H HUB_BACK_H
#define PATCH_SIDE 55
static hub_ui_t ui;
static fb_handle_t *display;
static uint16_t *buffers[HUB_BUFFERS];
static hub_retained_frame_t retained[HUB_BUFFERS];
static uint8_t draw_index;
static fb_layer_config_t latest;
static const void *restored_video;
static bool has_latest,displayed_home,redraw;
static uint8_t actions[HUB_ACTIONS],head,tail,clock_hour,clock_minute;
static uint32_t draw_at,ui_submitted,ui_errors,ui_render_us,hello_at,last_fresh_ms;
static uint64_t ui_render_total_us;
static uint32_t ui_render_max_us;
#ifdef HUB_BENCH
static const uint16_t *bench_visible;
static uint8_t bench_rotation;
static bool bench_capturing;
#endif
static uint32_t volume_sent_revision,volume_sent_ms,clock_sync_count;
static bool light_on;
static bool music_was_active;
static uint8_t music_state_sent=255;
static uint32_t music_state_at;
typedef struct {
    uint16_t patch[PATCH_SIDE*PATCH_SIDE];
    int x,y;
    uint8_t brightness;
    uint32_t ball_revision;
} video_overlay_t;
static video_overlay_t candidate_overlay,latest_overlay;
static uint16_t candidate_background[BACK_W*BACK_H],background[BACK_W*BACK_H];
static bool candidate_background_ready;
static uint32_t background_at;
static uint16_t *glass_cache;
static bool glass_valid,glass_attempted;
static uint8_t glass_brightness;
static uint32_t background_revision,glass_revision,glass_at,background_samples;
static uint32_t glass_builds,glass_reuses,glass_us,glass_max_us;
static hub_settings_cache_t settings_cache;
static bool settings_attempted;
static bool settled_settings_presented;
static uint8_t shown_volume,shown_brightness,shown_rotation,shown_pressed;
static bool shown_muted,shown_volume_valid;
static uint32_t shown_settings_ms;
static uint32_t ui_idle_skips;
/* Touch callbacks publish these under the same critical section as ui. */
static bool slider_seen;
static uint32_t slider_at,drag_frames,drag_render_us,drag_max_us,glass_deferred;

static void release_settings_cache(void)
{
    settled_settings_presented=false;
    if(settings_cache.pixels)sys_cache_free(settings_cache.pixels);
    settings_cache.pixels=NULL;settings_cache.valid=false;settings_cache.defer_refresh=false;settings_attempted=false;
}

static bool host_report(uint8_t code,uint8_t value,bool wait)
{
    uint8_t report[6]={0x80,0x48,code,value,0x47,0x32};
    return gadget_hid_get_connect_status()>0 &&
        gadget_hid_write(report,6,wait,wait?20U:0U)==6;
}
void usb_hub_music_packet(const uint8_t *p,uint32_t size)
{
    bool active;os_enter_critical();active=ui.music;os_exit_critical();
    if(!active)return;
    bool ok=hub_music_receive(p,size,sys_time_get_ms());
    if(ok&&size==8&&p[2]==3){
        uint32_t id=hub_music_sequence();uint8_t report[6]={0x80,0x4d,(uint8_t)id,(uint8_t)(id>>8),(uint8_t)(id>>16),(uint8_t)(id>>24)};
        (void)gadget_hid_write(report,6,1,20);
    }
}
static error_code_t present(const fb_layer_config_t *cfg)
{
    error_code_t ret=fb_set_config(display,cfg);
    if(ret==IM_OK)ret=fb_enable_config(display);
    if(ret==IM_OK)ret=fb_pan_display(display,0);
    if(ret==IM_OK&&!light_on)light_on=board_lcd_backlight_set(true)==IM_OK;
    return ret;
}
error_code_t usb_hub_start(fb_handle_t *fb,uint16_t w,uint16_t h)
{
    if(w!=480||h!=854)return IM_ERR_UNSUPPORTED;
    for(int i=0;i<HUB_BUFFERS;i++){
        buffers[i]=sys_cache_aligned_malloc((uint32_t)w*h*2U);
        if(!buffers[i]){usb_hub_stop();return IM_ERR_NO_MEMORY;}
    }
    /* Allocate optional glass only after video buffers exist, on first open. */
    glass_cache=NULL;glass_valid=glass_attempted=false;candidate_background_ready=false;
    background_revision=glass_revision=glass_at=background_samples=0;
    glass_builds=glass_reuses=glass_us=glass_max_us=0;glass_brightness=0;
    memset(&settings_cache,0,sizeof(settings_cache));settings_cache.clock_us=sys_time_get_us;
    settings_cache.capacity=HUB_SETTINGS_PIXELS;settings_attempted=false;
    settled_settings_presented=false;ui_idle_skips=0;
    slider_seen=false;slider_at=drag_frames=drag_render_us=drag_max_us=glass_deferred=0;
    hub_ui_init(&ui,w,h);display=fb;head=tail=draw_index=0;
    memset(retained,0,sizeof(retained));
    hub_music_reset();music_was_active=false;music_state_sent=255;music_state_at=0;
    has_latest=false;restored_video=NULL;displayed_home=false;redraw=true;draw_at=0;
    ui_submitted=ui_errors=ui_render_us=hello_at=last_fresh_ms=background_at=0;
    ui_render_total_us=0;ui_render_max_us=0;
#ifdef HUB_BENCH
    bench_visible=NULL;bench_capturing=false;
#endif
    volume_sent_revision=volume_sent_ms=clock_sync_count=0;light_on=false;
    hub_theme_start();
    return IM_OK;
}
void usb_hub_stop(void)
{
    hub_theme_stop();
    display=NULL;
    hub_music_reset();
    for(int i=0;i<HUB_BUFFERS;i++)if(buffers[i]){sys_cache_free(buffers[i]);buffers[i]=NULL;}
    if(glass_cache){sys_cache_free(glass_cache);glass_cache=NULL;}glass_valid=false;
    release_settings_cache();
    has_latest=false;restored_video=NULL;
}
void usb_hub_invalidate_video(void)
{
    has_latest=false;restored_video=NULL;glass_valid=glass_attempted=false;candidate_background_ready=false;
    /* The cache is CPU-only, never scanned out. Release it before video format
     * reallocation so optional glass cannot starve the mandatory video ring. */
    if(glass_cache){sys_cache_free(glass_cache);glass_cache=NULL;}
    release_settings_cache();
    os_enter_critical();ui.video_valid=false;hub_ui_set_home(&ui,true,sys_time_get_ms(),false);os_exit_critical();
    redraw=true;
}
void usb_hub_stream_start(void)
{os_enter_critical();if(!ui.stream_alive&&!ui.music)ui.user_home=false;os_exit_critical();}
void usb_hub_stream_stop(void)
{
    os_enter_critical();hub_ui_set_home(&ui,true,sys_time_get_ms(),!ui.music);ui.user_home=ui.music;ui.stream_alive=false;os_exit_critical();
    redraw=true;
}
void usb_hub_note_video(void)
{os_enter_critical();ui.last_video_ms=sys_time_get_ms();ui.stream_alive=true;os_exit_critical();}
static void rotation(uint8_t value)
{
    if(value<4&&value!=ui.rotation){
        ui.rotation=value;ui.pressed=HUB_NONE;ui.dragging=false;ui.ball_revision++;
    }
}
void usb_hub_command(uint8_t cmd,uint8_t val)
{
    bool changed=false;
    os_enter_critical();
    switch(cmd){
    case 0x32:changed=val<4&&val!=ui.rotation;rotation(val);break;
    case 0x33:changed=!ui.host_alive;ui.host_alive=true;ui.last_host_ms=sys_time_get_ms();break;
    case 0x34:if(val<24)clock_hour=val;break;
    case 0x35:if(val<60)clock_minute=val;break;
    case 0x36:if(val<60){ui.clock_seconds=clock_hour*3600U+clock_minute*60U+val;ui.clock_at_ms=sys_time_get_ms();ui.clock_valid=true;changed=true;}break;
    default:break;
    }
    os_exit_critical();if(changed)redraw=true;
}
/* Atomic six-byte HID OUT control. Independent of video bulk transfers. */
static void receive_control(void)
{
    for(int i=0;i<4;i++){
        uint8_t p[6];int count=gadget_hid_read(p,6,0,0);if(count<=0)break;
        if(count!=6||p[0]!=0xa2||p[5]!=(uint8_t)(0x5a^p[0]^p[1]^p[2]^p[3]^p[4]))continue;
        uint32_t now=sys_time_get_ms();bool ack=false;
        os_enter_critical();
        if(p[1]==1&&p[2]<24&&p[3]<60&&p[4]<60){
            ui.clock_seconds=p[2]*3600U+p[3]*60U+p[4];ui.clock_at_ms=now;ui.clock_valid=true;
            clock_sync_count++;ack=true;ui.host_alive=true;ui.last_host_ms=now;
        }else if(p[1]==3&&p[2]<=2&&p[3]==0&&p[4]==0){
            hub_ui_action(&ui,p[2]==1?HUB_MUSIC:p[2]==2?HUB_MUSIC_RETURN:HUB_MUSIC_HOME,now);
            redraw=true;
        }else if(p[1]==2&&(p[2]<=100||p[2]==255)&&(p[3]<=1||p[3]==255)&&p[4]<4){
            ui.host_alive=true;ui.last_host_ms=now;
            if(ui.pressed!=HUB_SLIDER_VOLUME&&(uint32_t)(now-ui.volume_edit_ms)>600){
                ui.volume_valid=p[2]<=100;if(ui.volume_valid)ui.volume=p[2];
            }
            if(p[3]<=1)ui.muted=p[3]!=0;
            rotation(p[4]);
        }
        os_exit_critical();
        if(ack)(void)host_report(0x41,p[4],true);
    }
}
bool usb_hub_touch(bool down,int x,int y)
{
    uint8_t action=0;bool consumed;
    hub_ui_t snap;bool try_theme=false;uint32_t now=sys_time_get_ms();
    os_enter_critical();
    if(!display){os_exit_critical();return false;}
    snap=ui;
    try_theme=ui.home&&!ui.settings&&!ui.music&&!ui.dragging&&hub_ui_amount(&ui,now)==256;
    os_exit_critical();
    if(try_theme){
        int lx,ly;hub_ui_from_panel(&snap,x,y,&lx,&ly);
        if(hub_theme_touch(&snap,down,lx,ly,now)){
            if(hub_theme_touch_redraw())redraw=true;
            return true;
        }
    }
    os_enter_critical();
    if(!display){os_exit_critical();return false;}
    uint32_t rev=ui.volume_revision;uint8_t pressed=ui.pressed;
    consumed=hub_ui_touch(&ui,down,x,y,&action);
    if(consumed&&(pressed==HUB_SLIDER_DIM||pressed==HUB_SLIDER_VOLUME||
                  ui.pressed==HUB_SLIDER_DIM||ui.pressed==HUB_SLIDER_VOLUME)){
        slider_seen=true;slider_at=sys_time_get_ms();
    }
    if(ui.volume_revision!=rev||pressed==HUB_SLIDER_VOLUME||ui.pressed==HUB_SLIDER_VOLUME)
        ui.volume_edit_ms=sys_time_get_ms();
    if(action){uint8_t next=(head+1)%HUB_ACTIONS;if(next!=tail){actions[head]=action;head=next;}}
    os_exit_critical();return consumed;
}
static void ball_pixel(fb_layer_config_t *c,int x,int y,uint32_t rgb)
{
    if(x<0||y<0||x>=c->width||y>=c->height)return;
    if(c->format==FB_PIXEL_FORMAT_NV12){
        unsigned r=(rgb>>16)&255,g=(rgb>>8)&255,b=rgb&255;
        ((uint8_t*)c->y.addr)[y*c->y.stride_bytes+x]=(uint8_t)(16+(66*r+129*g+25*b+128)/256);
        if(!(x&1)&&!(y&1)){
            uint8_t *uv=(uint8_t*)c->uv.addr+(y/2)*c->uv.stride_bytes+x;
            uv[0]=(uint8_t)(128+(-38*(int)r-74*(int)g+112*(int)b+128)/256);
            uv[1]=(uint8_t)(128+(112*(int)r-94*(int)g-18*(int)b+128)/256);
        }
    }else if(c->format==FB_PIXEL_FORMAT_RGB565){
        uint16_t *row=(uint16_t*)((uint8_t*)c->rgb.addr+y*c->rgb.stride_bytes);
        row[x]=(uint16_t)(((rgb>>8)&0xf800)|((rgb>>5)&0x7e0)|((rgb>>3)&31));
    }else{
        uint32_t *row=(uint32_t*)((uint8_t*)c->rgb.addr+y*c->rgb.stride_bytes);row[x]=rgb;
    }
}
static void dim_video(fb_layer_config_t *c,unsigned level)
{
    if(level==100)return;
    if(c->format==FB_PIXEL_FORMAT_RGB565){
        if(c->rgb.stride_bytes==c->width*2U){
            uint16_t *p=(uint16_t*)c->rgb.addr;
            hub_ui_copy_brightness(p,p,(uint32_t)c->width*c->height,level,100);
        }else for(unsigned y=0;y<c->height;y++){
            uint16_t *p=(uint16_t*)((uint8_t*)c->rgb.addr+y*c->rgb.stride_bytes);
            hub_ui_copy_brightness(p,p,c->width,level,100);
        }
        return;
    }
    uint8_t lut[256];
    if(c->format==FB_PIXEL_FORMAT_NV12){
        for(unsigned i=0;i<256;i++)lut[i]=(uint8_t)(i<=16?i:16+(i-16)*level/100);
        for(unsigned y=0;y<c->height;y++){
            uint8_t *p=(uint8_t*)c->y.addr+y*c->y.stride_bytes;
            for(unsigned x=0;x<c->width;x++)p[x]=lut[p[x]];
        }
        for(int i=0;i<256;i++)lut[i]=(uint8_t)(128+(i-128)*(int)level/100);
        for(unsigned y=0;y<c->height/2;y++){
            uint8_t *p=(uint8_t*)c->uv.addr+y*c->uv.stride_bytes;
            for(unsigned x=0;x<c->width;x++)p[x]=lut[p[x]];
        }
    }else{
        for(unsigned i=0;i<256;i++)lut[i]=(uint8_t)(i*level/100);
        for(unsigned y=0;y<c->height;y++){
            uint8_t *p=(uint8_t*)c->rgb.addr+y*c->rgb.stride_bytes;
            for(unsigned x=0;x<c->width;x++,p+=4){p[0]=lut[p[0]];p[1]=lut[p[1]];p[2]=lut[p[2]];}
        }
    }
}
static int clip(int v){return v<0?0:v>255?255:v;}
static uint16_t read565(const fb_layer_config_t *c,int x,int y)
{
    if(c->format==FB_PIXEL_FORMAT_RGB565)
        return ((uint16_t*)((uint8_t*)c->rgb.addr+y*c->rgb.stride_bytes))[x];
    int r,g,b;
    if(c->format==FB_PIXEL_FORMAT_NV12){
        int yy=((uint8_t*)c->y.addr)[y*c->y.stride_bytes+x]-16;
        uint8_t *uv=(uint8_t*)c->uv.addr+(y/2)*c->uv.stride_bytes+(x&~1);
        int u=(int)uv[0]-128,v=(int)uv[1]-128;
        r=clip((298*yy+409*v+128)>>8);g=clip((298*yy-100*u-208*v+128)>>8);b=clip((298*yy+516*u+128)>>8);
    }else{
        uint32_t v=((uint32_t*)((uint8_t*)c->rgb.addr+y*c->rgb.stride_bytes))[x];
        r=(v>>16)&255;g=(v>>8)&255;b=v&255;
    }
    return (uint16_t)(((r>>3)<<11)|((g>>2)<<5)|(b>>3));
}
static void draw_ball(fb_layer_config_t *cfg,const hub_ui_t *snap)
{
    int cx,cy,r;hub_ui_ball(snap,&cx,&cy,&r);
    for(int y=-r;y<=r;y++)for(int x=-r;x<=r;x++){
        int d=x*x+y*y;if(d>r*r)continue;
        uint32_t col=hub_theme_ball_color(x,y,r);
        int px,py;hub_ui_to_panel(snap,cx+x,cy+y,&px,&py);ball_pixel(cfg,px,py,col);
    }
}
bool usb_hub_video(fb_layer_config_t *cfg)
{
    hub_ui_t snap;uint32_t now=sys_time_get_ms();
    os_enter_critical();snap=ui;os_exit_critical();
    candidate_background_ready=!hub_theme_is_opaque()&&
        (!has_latest||(uint32_t)(now-background_at)>=BACK_PERIOD_MS);
    if(candidate_background_ready){
        for(int y=0;y<BACK_H;y++)for(int x=0;x<BACK_W;x++)
            candidate_background[y*BACK_W+x]=read565(cfg,x*4+2,y*4+2<854?y*4+2:853);
    }
    dim_video(cfg,snap.brightness);
    int cx,cy,r,px,py;hub_ui_ball(&snap,&cx,&cy,&r);hub_ui_to_panel(&snap,cx,cy,&px,&py);
    candidate_overlay.x=px-27;candidate_overlay.y=py-27;
    candidate_overlay.brightness=snap.brightness;candidate_overlay.ball_revision=snap.ball_revision;
    for(int y=0;y<PATCH_SIDE;y++)for(int x=0;x<PATCH_SIDE;x++)
        candidate_overlay.patch[y*PATCH_SIDE+x]=read565(cfg,px-27+x,py-27+y);
    draw_ball(cfg,&snap);
    bool transition=snap.transition_to==0&&hub_ui_amount(&snap,now)>0;
    return displayed_home&&((snap.home&&snap.user_home)||transition);
}
void usb_hub_accept_video(const fb_layer_config_t *cfg,bool hidden)
{
    bool first=!has_latest;
    latest=*cfg;latest_overlay=candidate_overlay;has_latest=true;last_fresh_ms=sys_time_get_ms();
    if(candidate_background_ready){
        if(first||memcmp(background,candidate_background,sizeof(background))!=0){
            hub_ui_copy_pixels(background,candidate_background,BACK_W*BACK_H);background_revision++;
        }
        background_at=last_fresh_ms;background_samples++;
    }
    os_enter_critical();ui.video_valid=true;
    if(!ui.user_home&&ui.home)hub_ui_set_home(&ui,false,last_fresh_ms,false);
    os_exit_critical();if(!hidden)displayed_home=false;
}
const void *usb_hub_take_restored_video(void)
{const void *p=restored_video;restored_video=NULL;return p;}
static uint16_t scale565(uint16_t v,unsigned num,unsigned den)
{
    if(num==den)return v;
    unsigned r=((v>>11)&31)*num/den,g=((v>>5)&63)*num/den,b=(v&31)*num/den;
    return (uint16_t)(((r>31?31:r)<<11)|((g>63?63:g)<<5)|(b>31?31:b));
}
static uint16_t yuv_pixel(int luma,int red,int green,int blue)
{
    unsigned r=(unsigned)clip((luma+red)>>8),g=(unsigned)clip((luma+green)>>8),b=(unsigned)clip((luma+blue)>>8);
    return (uint16_t)(((r>>3)<<11)|((g>>2)<<5)|(b>>3));
}
static void copy_live_background(uint16_t *dst,const hub_ui_t *snap)
{
    const unsigned w=480,h=854;
    if(latest.format==FB_PIXEL_FORMAT_NV12){
        /* One luma lookup per pixel; reuse chroma terms across each 2x2 block.
         * A 1 KiB fixed table replaces per-pixel multiplies, not a frame cache. */
        static int32_t luma[256];static bool ready;
        if(!ready){for(int i=0;i<256;i++)luma[i]=298*(i-16);ready=true;}
        for(unsigned y=0;y<h;y+=2){
            const uint8_t *a=(const uint8_t*)latest.y.addr+y*latest.y.stride_bytes,*b=a+latest.y.stride_bytes;
            const uint8_t *uv=(const uint8_t*)latest.uv.addr+(y/2)*latest.uv.stride_bytes;
            uint16_t *out=dst+y*w,*next=out+w;
            for(unsigned x=0;x<w;x+=2){
                int u=(int)uv[x]-128,v=(int)uv[x+1]-128;
                int r=409*v+128,g=-100*u-208*v+128,bl=516*u+128;
                out[x]=yuv_pixel(luma[a[x]],r,g,bl);out[x+1]=yuv_pixel(luma[a[x+1]],r,g,bl);
                next[x]=yuv_pixel(luma[b[x]],r,g,bl);next[x+1]=yuv_pixel(luma[b[x+1]],r,g,bl);
            }
        }
    }else if(latest.format==FB_PIXEL_FORMAT_RGB565){
        for(unsigned y=0;y<h;y++)hub_ui_copy_pixels(dst+y*w,(const uint16_t*)((const uint8_t*)latest.rgb.addr+y*latest.rgb.stride_bytes),w);
    }else{
        for(unsigned y=0;y<h;y++){
            const uint32_t *row=(const uint32_t*)((const uint8_t*)latest.rgb.addr+y*latest.rgb.stride_bytes);
            for(unsigned x=0;x<w;x++){uint32_t v=row[x];dst[y*w+x]=(uint16_t)(((v>>8)&0xf800)|((v>>5)&0x07e0)|((v>>3)&0x001f));}
        }
    }
    /* Remove the already-composited old orb using the saved video pixels.
     * Never modify the retained video buffer or the active scanout buffer. */
    int x0=latest_overlay.x<0?0:latest_overlay.x,y0=latest_overlay.y<0?0:latest_overlay.y;
    int x1=latest_overlay.x+PATCH_SIDE,y1=latest_overlay.y+PATCH_SIDE;
    if(x1>(int)w)x1=w;
    if(y1>(int)h)y1=h;
    if(x0<x1)for(int y=y0;y<y1;y++)memcpy(dst+y*w+x0,latest_overlay.patch+(y-latest_overlay.y)*PATCH_SIDE+x0-latest_overlay.x,(size_t)(x1-x0)*2);
    if(snap->brightness!=latest_overlay.brightness)hub_ui_copy_brightness(dst,dst,w*h,snap->brightness,latest_overlay.brightness);
}
static void make_background(uint16_t *dst,const hub_ui_t *snap,bool full)
{
    if(!has_latest){for(int i=0;i<480*854;i++)dst[i]=0x1924;return;}
    if(!full){
        for(int y=0;y<BACK_H;y++)for(int x=0;x<BACK_W;x++){
            uint16_t v=scale565(background[y*BACK_W+x],snap->brightness,100);
            for(int dy=0;dy<4&&y*4+dy<854;dy++){
                uint16_t *p=dst+(y*4+dy)*480+x*4;p[0]=p[1]=p[2]=p[3]=v;
            }
        }
    }else copy_live_background(dst,snap);
}
static bool hold_settings(const hub_ui_t *snap,uint32_t now)
{
    bool recent;os_enter_critical();recent=slider_seen&&(uint32_t)(now-slider_at)<SLIDER_SETTLE_MS;os_exit_critical();
    bool held=snap->touching&&(snap->pressed==HUB_SLIDER_DIM||snap->pressed==HUB_SLIDER_VOLUME);
    return (held||recent)&&snap->settings&&hub_ui_amount(snap,now)==256&&
        hub_ui_settings_amount(snap,now)==256&&settings_cache.valid&&
        settings_cache.pixels&&settings_cache.rotation==snap->rotation;
}
static void record_ui_present(uint32_t render_us)
{
    os_enter_critical();
    ui_submitted++;
    ui_render_total_us+=render_us;
    if(render_us>ui_render_max_us)ui_render_max_us=render_us;
    os_exit_critical();
}

#ifdef HUB_BENCH
static bool bench_busy(void)
{
    os_enter_critical();bool busy=bench_capturing;os_exit_critical();
    return busy;
}

const uint16_t *usb_hub_bench_acquire(hub_ui_t *frame)
{
    const uint16_t *pixels=NULL;
    os_enter_critical();
    if(display&&bench_visible&&ui.home&&!ui.music&&!ui.stream_alive&&!bench_capturing){
        bench_capturing=true;
        pixels=bench_visible;
        *frame=ui;
        frame->rotation=bench_rotation;
    }
    os_exit_critical();
    return pixels;
}

void usb_hub_bench_release(void)
{
    os_enter_critical();bench_capturing=false;os_exit_critical();
}

bool usb_hub_bench_touch(int x,int y)
{
    hub_ui_t snapshot;int w,h,px,py;
    os_enter_critical();snapshot=ui;os_exit_critical();
    hub_ui_size(&snapshot,&w,&h);
    if(x<0||x>=w||y<0||y>=h)return false;
    hub_ui_to_panel(&snapshot,x,y,&px,&py);
    bool down=usb_hub_touch(true,px,py);
    bool up=usb_hub_touch(false,px,py);
    return down&&up;
}

static void bench_presented(const uint16_t *pixels,const hub_ui_t *s)
{
    os_enter_critical();bench_visible=pixels;bench_rotation=s->rotation;os_exit_critical();
}
#endif

static error_code_t submit_ui(const hub_ui_t *snap,bool page,uint32_t now,bool allow_cache_alloc)
{
    uint64_t begin=sys_time_get_us();uint16_t *out=buffers[draw_index];
    hub_retained_frame_t *frame=&retained[draw_index];
    if(snap->music){
        frame->valid=false;
        release_settings_cache();
        if(glass_cache){sys_cache_free(glass_cache);glass_cache=NULL;glass_valid=glass_attempted=false;}
        hub_music_render(snap,out,now);
        fb_layer_config_t mc={0};mc.source=FB_LAYER_SOURCE_MEMORY;mc.format=FB_PIXEL_FORMAT_RGB565;
        mc.width=480;mc.height=854;mc.rgb.addr=out;mc.rgb.stride_bytes=960;
        ui_render_us=(uint32_t)(sys_time_get_us()-begin);error_code_t mr=present(&mc);
        if(mr==IM_OK){draw_index=(draw_index+1)%HUB_BUFFERS;displayed_home=true;record_ui_present(ui_render_us);}else ui_errors++;
        draw_at=now;redraw=mr!=IM_OK;return mr;
    }
    const uint16_t *material=NULL;unsigned amount=hub_ui_amount(snap,now);
    bool hold=page&&allow_cache_alloc&&hold_settings(snap,now);
    bool closing=page&&!snap->home&&amount>0;
    settings_cache.defer_refresh=hold;
    bool modal=page&&hub_ui_settings_amount(snap,now)>0;
    if(hub_theme.settings_glass&&modal&&!settings_attempted&&allow_cache_alloc){
        settings_cache.pixels=sys_cache_aligned_malloc(HUB_SETTINGS_PIXELS*2U);settings_attempted=true;
    }else if(!modal&&!snap->settings)release_settings_cache();
    if(hub_theme.home_glass&&page&&amount&&has_latest&&!glass_attempted){
        glass_cache=sys_cache_aligned_malloc(480U*854U*2U);glass_attempted=true;
    }
    if(page&&amount&&has_latest&&glass_cache){
        bool dirty=!glass_valid||glass_revision!=background_revision||glass_brightness!=snap->brightness;
        if(dirty&&!hold&&!closing&&(!glass_valid||(uint32_t)(now-glass_at)>=BACK_PERIOD_MS)){
            uint64_t start=sys_time_get_us();
            glass_valid=hub_ui_prepare_glass(snap,background,glass_cache);
            glass_us=(uint32_t)(sys_time_get_us()-start);if(glass_us>glass_max_us)glass_max_us=glass_us;
            if(glass_valid){glass_revision=background_revision;glass_brightness=snap->brightness;glass_builds++;}
            glass_at=now;
        }else if(glass_valid)glass_reuses++;
        if(glass_valid)material=glass_cache;
    }
    /* During reveal/return, uncovered pixels come from the current full-size
     * video, never the quarter-size glass thumbnail. Settled glass keeps 5 Hz
     * sampling; closing reuses its old material to prioritize the transition. */
    bool modal_hit=page&&amount==256&&hub_ui_settings_amount(snap,now)==256&&
        settings_cache.pixels&&settings_cache.valid&&settings_cache.rotation==snap->rotation&&
        (hold||(uint32_t)(now-settings_cache.at_ms)<BACK_PERIOD_MS);
    bool opaque_skip=page&&amount==256&&hub_theme_is_opaque();
    fb_layer_config_t cfg={0};cfg.source=FB_LAYER_SOURCE_MEMORY;cfg.format=FB_PIXEL_FORMAT_RGB565;
    cfg.width=480;cfg.height=854;cfg.rgb.addr=out;cfg.rgb.stride_bytes=960;
    if(!page||!hub_theme_render_retained(snap,out,now,frame)){
        frame->valid=false;
        if(!modal_hit&&!opaque_skip&&(!material||amount<256))make_background(out,snap,!page||amount<256);
        if(page)hub_ui_render_materials(snap,out,now,material,&settings_cache);
        else draw_ball(&cfg,snap);
    }
    ui_render_us=(uint32_t)(sys_time_get_us()-begin);
    if(hold){
        glass_deferred++;drag_frames++;drag_render_us=ui_render_us;
        if(drag_render_us>drag_max_us)drag_max_us=drag_render_us;
    }
    error_code_t ret=present(&cfg);
    if(ret==IM_OK){draw_index=(draw_index+1)%HUB_BUFFERS;displayed_home=true;record_ui_present(ui_render_us);hub_theme_on_present((uint32_t)(sys_time_get_us()-begin));}
    else{frame->valid=false;ui_errors++;}
#ifdef HUB_BENCH
    if(ret==IM_OK)bench_presented(out,snap);
#endif
    bool native_modal=!hub_theme.settings_glass&&hub_theme_can_skip_idle();
    settled_settings_presented=ret==IM_OK&&page&&amount==256&&snap->settings&&
        hub_ui_settings_amount(snap,now)==256&&(settings_cache.valid||native_modal);
    if(settled_settings_presented){
        shown_volume=snap->volume;shown_brightness=snap->brightness;shown_rotation=snap->rotation;
        shown_muted=snap->muted;shown_volume_valid=snap->volume_valid;
        shown_pressed=snap->pressed;shown_settings_ms=snap->settings_ms;
    }
    draw_at=now;redraw=ret!=IM_OK;
    return ret;
}
error_code_t usb_hub_prepare_config(void)
{
    if(!display)return IM_ERR_NOT_READY;
#ifdef HUB_BENCH
    if(bench_busy())return IM_ERR_NOT_READY;
#endif
    usb_hub_invalidate_video();
    hub_ui_t snap;os_enter_critical();snap=ui;os_exit_critical();
    /* First submit selects an owned UI plane. The second waits for its frame
     * boundary too, retiring any previously selected/prefetched video plane.
     * The three UI buffers stay allocated across video format changes. */
    for(int i=0;i<2;i++){
        error_code_t ret=submit_ui(&snap,true,sys_time_get_ms(),false);
        if(ret!=IM_OK)return ret;
    }
    return IM_OK;
}
void usb_hub_tick(void)
{
    if(!display)return;
#ifdef HUB_BENCH
    if(bench_busy())return;
#endif
    receive_control();uint32_t now=sys_time_get_ms();
    if(!hello_at||(uint32_t)(now-hello_at)>=2000){(void)host_report(0x7f,3,false);hello_at=now;}
    bool changed=false;
    for(;;){
        uint8_t action=0;os_enter_critical();
        if(tail!=head){action=actions[tail];tail=(tail+1)%HUB_ACTIONS;hub_ui_action(&ui,action,now);}
        os_exit_critical();if(!action)break;changed=true;
        if(action>=HUB_VOL_DOWN&&action<=HUB_CUSTOM){
            bool sent=host_report(action,1,true);os_enter_critical();ui.host_result=sent?1:2;os_exit_critical();
        }
    }
    usb_perf_osd_t metrics;usb_perf_osd(&metrics);hub_ui_t snap;
    os_enter_critical();hub_ui_advance(&ui,now);
    if(ui.host_alive&&(uint32_t)(now-ui.last_host_ms)>3500){ui.host_alive=false;ui.volume_valid=false;}
    if(ui.stream_alive&&(uint32_t)(now-ui.last_video_ms)>2500){
        ui.stream_alive=false;ui.user_home=ui.music;hub_ui_set_home(&ui,true,now,!ui.music);changed=true;
    }
    ui.cpu_x10=metrics.cpu_busy_x10;ui.heap_free=metrics.heap_free;ui.submit_x10=metrics.submit_fps_x10;
    ui.payload_bytes_s=metrics.payload_bytes_s;ui.cpu_valid=metrics.cpu_valid;ui.heap_valid=metrics.heap_valid;ui.rates_valid=metrics.rates_valid;
    snap=ui;os_exit_critical();
    uint8_t ms=(uint8_t)((snap.music?1:0)|(snap.rotation<<1));
    if(!snap.music&&music_was_active)hub_music_reset();
    music_was_active=snap.music;
    /* The display tick shares the USB receiver. Periodic status retries
     * must leave it free to present frames even when HID IN is busy. */
    if(ms!=music_state_sent||(uint32_t)(now-music_state_at)>=1500U){
        if(host_report(0x42,ms,false)){music_state_sent=ms;music_state_at=now;}
    }
    if(snap.volume_revision!=volume_sent_revision&&(uint32_t)(now-volume_sent_ms)>=60){
        if(host_report(0x40,snap.volume,false))volume_sent_revision=snap.volume_revision;
        volume_sent_ms=now;
    }
    unsigned amount=hub_ui_amount(&snap,now);bool page=snap.home||amount>0;
    unsigned period=hub_theme_frame_period(&snap,now);
    if(!period)period=HUB_PERIOD_MS;
    /* Re-evaluate even on skipped frames, so releasing a stationary slider
     * cannot leave the hold latched forever. Keep caches' real build times. */
    settings_cache.defer_refresh=page&&hold_settings(&snap,now);
    if(!page||(!snap.settings&&!hub_ui_settings_amount(&snap,now)))release_settings_cache();
    bool overlay_dirty=has_latest&&(snap.ball_revision!=latest_overlay.ball_revision||snap.brightness!=latest_overlay.brightness);
    if(!page&&!overlay_dirty){
        if(displayed_home&&has_latest){
            if(present(&latest)==IM_OK){displayed_home=false;restored_video=latest.format==FB_PIXEL_FORMAT_NV12?latest.y.addr:latest.rgb.addr;}
            else ui_errors++;
        }
        return;
    }
    /* While fresh video arrives, its new frame already follows the dragged orb.
     * Only compose a full-resolution replacement when that stream is static. */
    if(!page&&(uint32_t)(now-last_fresh_ms)<60)return;
    bool theme_dirty=page&&hub_theme_needs_redraw();
    if(!changed&&!redraw&&!theme_dirty&&displayed_home&&page&&!snap.settings&&!snap.music&&amount==256&&hub_theme_can_skip_idle()){
        ui_idle_skips++;return;
    }
    if(!changed&&!redraw&&!theme_dirty&&displayed_home&&(uint32_t)(now-draw_at)<period)return;
    /* DSI continues scanning the displayed buffer. A settled, unchanged modal
     * needs no replacement until its 5 Hz backdrop is due. Compare controls,
     * not timestamps/metrics, and only reuse a successfully presented frame. */
    if(!changed&&!redraw&&displayed_home&&page&&snap.settings&&amount==256&&
       hub_ui_settings_amount(&snap,now)==256&&settled_settings_presented&&
       ((!hub_theme.settings_glass&&hub_theme_can_skip_idle())||
        (settings_cache.valid&&settings_cache.rotation==snap.rotation&&
         (settings_cache.defer_refresh||(uint32_t)(now-settings_cache.at_ms)<BACK_PERIOD_MS)))&&
       shown_rotation==snap.rotation&&shown_volume==snap.volume&&shown_brightness==snap.brightness&&
       shown_muted==snap.muted&&shown_volume_valid==snap.volume_valid&&shown_pressed==snap.pressed&&
       shown_settings_ms==snap.settings_ms){ui_idle_skips++;return;}
    (void)submit_ui(&snap,page,now,true);
}
void usb_hub_print_status(void)
{
    hub_ui_t s;uint64_t sampled_at,render_total;uint32_t submit_count,render_max;
    os_enter_critical();s=ui;render_total=ui_render_total_us;submit_count=ui_submitted;
    render_max=ui_render_max_us;sampled_at=sys_time_get_us();os_exit_critical();
    im_shell_printf("MUSIC active=%u seq=%lu cache_B=%lu rejects=%lu\r\n",s.music,(unsigned long)hub_music_sequence(),(unsigned long)hub_music_memory(),(unsigned long)hub_music_errors());
    im_shell_printf("HUB theme=%s theme_version=%s api=%u\r\n",hub_theme.id,hub_theme.version,HUB_THEME_API);
    im_shell_printf("HUB v" HUB_CORE_VERSION " home=%u settings=%u rotate=%u dim=%u vol=%u valid=%u host=%u clock=%u sync=%lu\r\n",
        s.home,s.settings,s.rotation*90,s.brightness,s.volume,s.volume_valid,s.host_alive,s.clock_valid,(unsigned long)clock_sync_count);
    im_shell_printf("HUB ui_submit=%lu ui_error=%lu render_us=%lu ball=%u,%u\r\n",
        (unsigned long)submit_count,(unsigned long)ui_errors,(unsigned long)ui_render_us,s.ball_nx,s.ball_ny);
    im_shell_printf("HUB ui_at_us=%llu ui_render_total_us=%llu ui_render_max_us=%lu settings_idle_skips=%lu\r\n",
        (unsigned long long)sampled_at,(unsigned long long)render_total,(unsigned long)render_max,
        (unsigned long)ui_idle_skips);
    im_shell_printf("HUB drag_frames=%lu render_us=%lu max_us=%lu glass_deferred=%lu hold=%u\r\n",
        (unsigned long)drag_frames,(unsigned long)drag_render_us,(unsigned long)drag_max_us,
        (unsigned long)glass_deferred,settings_cache.defer_refresh);
    im_shell_printf("HUB glass=%s period_ms=200 sampled=%lu built=%lu reused=%lu build_us=%lu max_us=%lu cache_B=%lu\r\n",
        glass_cache?(glass_valid?"cached":"waiting"):(glass_attempted?"fallback":"waiting"),(unsigned long)background_samples,
        (unsigned long)glass_builds,(unsigned long)glass_reuses,(unsigned long)glass_us,(unsigned long)glass_max_us,
        (unsigned long)(glass_cache?480U*854U*2U:0));
    im_shell_printf("HUB settings_glass=%s period_ms=200 built=%lu reused=%lu build_us=%lu max_us=%lu cache_B=%lu\r\n",
        settings_cache.pixels?(settings_cache.valid?"cached":"waiting"):(settings_attempted?"fallback":"off"),
        (unsigned long)settings_cache.builds,(unsigned long)settings_cache.reuses,
        (unsigned long)settings_cache.build_us,(unsigned long)settings_cache.max_us,
        (unsigned long)(settings_cache.pixels?HUB_SETTINGS_PIXELS*2U:0));
    hub_theme_print_status();
}
