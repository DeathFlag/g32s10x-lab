#include "usb_display_hub.h"
#include "usb_display_input.h"
#include "ui/hub_theme.h"
#include "ui/core/hub_render.h"
#if !HUB_THEME_BUNDLE
#include "hub_theme_ball.h"
#endif
#include "usb_display_perf.h"
#include "usb_display_video_overlay.h"
#include "usb_display_audio.h"
#include "usb_display_spectrum.h"
#include "usb_display_library.h"
#include "im_cache.h"
#include "im_time.h"
#include "im_log.h"
#include "im_shell.h"
#include "os/os.h"
#include "board_lcd.h"
#include "usb_display_uac_compat.h"
#include USB_DISPLAY_UAC_HEADER
#include <string.h>
#include <stdlib.h>
#ifdef HUB_BENCH
#include "usb_display_bench.h"
#endif
#ifdef HUB_MUSIC_JPEGD
#include "im_jpegd.h"
#endif

_Static_assert(HUB_SPECTRUM_BANDS==USB_AUDIO_SPECTRUM_BANDS,"Shared UI and PCM spectrum layout");

#define HUB_BUFFERS 3
#define HUB_ACTIONS 16
#define HUB_PERIOD_MS 40U
#define BACK_PERIOD_MS 200U
#define SLIDER_SETTLE_MS 120U
#define BACK_W HUB_BACK_W
#define BACK_H HUB_BACK_H
#define ORB_SIDE (2 * HUB_BALL_RADIUS + 1)
#define PATCH_SIDE (ORB_SIDE + 1) /* Include the adjoining NV12 chroma sample. */
#define TOAST_MS 1500U
#define TOAST_FADE_MS 320U
static hub_ui_t ui;
static hub_edge_touch_t edge_touch;
#if HUB_THEME_BUNDLE
static const hub_theme_ops_t *pending_theme;
#endif
static fb_handle_t *display;
static uint16_t *buffers[HUB_BUFFERS];
static hub_retained_frame_t retained[HUB_BUFFERS];
static hub_music_frame_t music_shown_trace;
static hub_music_frame_t music_frames[HUB_BUFFERS],music_shown;
static uint32_t music_idle_skips,music_retained_frames;
static uint32_t spectrum_at,spectrum_last_us,spectrum_max_us,spectrum_samples;
static uint64_t spectrum_total_us;
static bool spectrum_checked;
static uint8_t draw_index;
static bool ui_retry;
static fb_layer_config_t latest;
static const void *restored_video;
static bool restore_failed;
static bool has_latest,displayed_home,redraw;
static uint8_t actions[HUB_ACTIONS],head,tail,clock_hour,clock_minute;
static uint32_t draw_at,ui_submitted,ui_errors,ui_render_us,hello_at,last_fresh_ms;
static uint64_t ui_render_total_us;
static uint32_t ui_render_max_us;
#ifdef HUB_BENCH
static const uint16_t *bench_visible;
static uint8_t bench_rotation;
static bool bench_music;
static bool bench_capturing;
static bool bench_video_requested;
static const uint16_t *bench_video_pixels;
static hub_ui_t bench_video_state;
#endif
static uint32_t bridge_at, input_generation, action_rejects;
static uint32_t volume_sent_revision,volume_sent_ms,clock_sync_count;
static bool light_on;
static bool music_was_active;
static uint8_t music_state_sent=255,music_rotation;
static uint32_t music_state_at,music_features_at;
#ifdef HUB_MUSIC_JPEGD
static uint32_t video_features_at;
#endif
static uint8_t music_features_sent;
typedef struct {
    usb_display_rect_t rect;
    uint32_t revision;
    _Alignas(4) uint8_t saved[USB_TOAST_PATCH_BYTES];
} toast_patch_t;
typedef struct {
    usb_display_rect_t orb;
    _Alignas(4) uint8_t saved_orb[PATCH_SIDE*PATCH_SIDE*4];
    toast_patch_t toast;
    const hub_theme_info_t *theme;
    uint8_t brightness;
    bool orb_hidden;
    uint32_t ball_revision;
} video_overlay_t;
static video_overlay_t overlays[2],*candidate_overlay=&overlays[0],*latest_overlay=&overlays[1];
static usb_display_rgb_slot_t *candidate_rgb_slot,*latest_rgb_slot;
static struct {
    uint8_t action,value;
    bool awaiting_video;
    uint32_t at_ms;
} video_toast;
static bool mute_known;
static struct {
    fb_layer_config_t cfg;
    toast_patch_t toast;
    uint32_t orb_revision;
    uint8_t brightness;
    bool valid;
} paused_video;
typedef struct {
    uint32_t rgb;
    uint16_t rgb565;
    uint8_t y,u,v;
} orb_pixel_t;
static struct {
    orb_pixel_t pixels[ORB_SIDE][ORB_SIDE];
    uint8_t inset[ORB_SIDE];
    uint8_t rotation;
    bool valid;
} orb;
static uint16_t candidate_background[BACK_W*BACK_H],background[BACK_W*BACK_H];
static bool candidate_background_ready,background_ready;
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
static uint32_t settings_revision;
static bool settings_has_video;
static uint32_t ui_idle_skips;
/* Touch callbacks publish these under the same critical section as ui. */
static bool slider_seen,slider_live;
static uint32_t slider_at,drag_frames,drag_render_us,drag_max_us,glass_deferred;

static void release_settings_cache(void)
{
    settled_settings_presented=false;
    if(settings_cache.pixels)sys_cache_free(settings_cache.pixels);
    settings_cache.pixels=NULL;settings_cache.valid=false;settings_cache.defer_refresh=false;settings_attempted=false;
}

#if HUB_THEME_BUNDLE
static void seed_theme_background(uint32_t now);
#endif
static bool host_report(uint8_t code,uint8_t value,bool wait);
static void show_toast(uint8_t action,uint8_t value,uint32_t now);

#if HUB_THEME_BUNDLE

static bool apply_pending_theme(uint32_t now)
{
    os_enter_critical();
    const hub_theme_ops_t *next=pending_theme;
    pending_theme=NULL;
    bool changed=next&&next!=hub_theme_active;
    if(changed){
        hub_theme_select(next);
        ui.pressed=HUB_NONE;
        ui.dragging=false;
        ui.transition_from=ui.transition_to;
        ui.settings_from=ui.settings_to;
        ui.ball_revision++;
    }
    os_exit_critical();
    if(!changed)return false;

    memset(retained,0,sizeof(retained));
    memset(music_frames,0,sizeof(music_frames));
    music_shown.ready=false;
    settings_cache.valid=settings_cache.defer_refresh=settled_settings_presented=false;
    settings_attempted=settings_cache.pixels!=NULL;
    if(glass_cache){sys_cache_free(glass_cache);glass_cache=NULL;}
    glass_valid=glass_attempted=background_ready=false;
    background_at=now-BACK_PERIOD_MS;
    if(hub_theme.home_glass&&has_latest)seed_theme_background(now);
    orb.valid=false;
    redraw=true;
    (void)host_report(0x45,strcmp(hub_theme.id,"steampunk")==0?1U:0U,false);
    return true;
}
#endif

bool usb_hub_set_theme(const char *id)
{
#if HUB_THEME_BUNDLE
    const hub_theme_ops_t *next=NULL;
    os_enter_critical();
    if(display){
        if(id&&!strcmp(id,"toggle"))
            next=hub_theme_active==&steampunk_ops?&endfield_ops:&steampunk_ops;
        else
            next=hub_theme_find(id);
        if(next)pending_theme=next;
    }
    bool ready=display&&next;
    os_exit_critical();
    if(ready)redraw=true;
    return ready;
#else
    (void)id;
    return false;
#endif
}

bool usb_hub_set_orb(int mode)
{
    uint32_t now=sys_time_get_ms();
    bool hidden=false;
    os_enter_critical();
    bool ready=display!=NULL;
    if(ready){
        bool target=mode==0?false:mode==1?true:!ui.orb_hidden;
        if(ui.orb_hidden!=target){
            ui.orb_hidden=target;
            ui.ball_revision++;
            show_toast(HUB_ORB_TOGGLE,ui.orb_hidden,now);
            redraw=true;
        }
        hidden=ui.orb_hidden;
    }
    os_exit_critical();
    if(ready)(void)host_report(0x46,hidden?1U:0U,false);
    return ready;
}

static bool host_report(uint8_t code,uint8_t value,bool wait)
{
    uint8_t report[6]={0x80,0x48,code,value,0x47,0x32};
    return gadget_hid_get_connect_status()>0 &&
        gadget_hid_write(report,6,wait,wait?20U:0U)==6;
}
#ifdef HUB_MUSIC_JPEGD
static uint16_t jpeg_pixel(int y,int r,int g,int b)
{
    int red=hub_clampi((y+r)>>8,0,255),green=hub_clampi((y+g)>>8,0,255),blue=hub_clampi((y+b)>>8,0,255);
    return (uint16_t)(((red>>3)<<11)|((green>>2)<<5)|(blue>>3));
}

static bool decode_music_jpeg(const uint8_t *jpeg,uint32_t size,uint16_t *rgb,void *unused)
{
    (void)unused;
    enum { WIDTH=480,HEIGHT=854,Y_BYTES=WIDTH*864,NV12_BYTES=Y_BYTES*3/2 };
    /* The media worker has a cache-aligned, writable next UI buffer.
     * Borrow it for JPEGD scratch and invalidate the content saved for it. */
    uint8_t *nv12=(uint8_t *)buffers[draw_index];
    if(!nv12||ui_retry)return false;
    retained[draw_index].valid=false;
    music_frames[draw_index].ready=false;
    error_code_t ret=im_jpegd_init(0U);
    bool owns_decoder=ret==IM_OK;
    if(ret==IM_OK||ret==IM_ERR_BUSY){
        im_jpegd_job_t job;
        im_jpegd_job_struct_init(&job);
        job.out_format=HAL_JPEGD_PIX_FMT_NV12;
        im_jpegd_frame_t frame={.jpeg_addr=jpeg,.jpeg_size=size,.dst_y_addr=nv12,.dst_buf_size=NV12_BYTES};
        ret=im_jpegd_decode(&job,&frame);
        if(ret==IM_OK&&(frame.width!=WIDTH||frame.height!=HEIGHT||frame.output_size!=NV12_BYTES))
            ret=IM_ERR_INVALID_PARAM;
    }
    if(owns_decoder)(void)im_jpegd_deinit();
    if(ret==IM_OK){
        /* JPEG uses full-range YCbCr. Each 2x2 block shares one UV pair. */
        for(unsigned y=0;y<HEIGHT;y+=2){
            const uint8_t *a=nv12+y*WIDTH,*b=a+WIDTH,*uv=nv12+Y_BYTES+(y/2)*WIDTH;
            uint16_t *out=rgb+y*WIDTH,*next=out+WIDTH;
            for(unsigned x=0;x<WIDTH;x+=2){
                int u=(int)uv[x]-128,v=(int)uv[x+1]-128;
                int red=359*v+128,green=-88*u-183*v+128,blue=454*u+128;
                out[x]=jpeg_pixel(a[x]*256,red,green,blue);
                out[x+1]=jpeg_pixel(a[x+1]*256,red,green,blue);
                next[x]=jpeg_pixel(b[x]*256,red,green,blue);
                next[x+1]=jpeg_pixel(b[x+1]*256,red,green,blue);
            }
        }
    }
    return ret==IM_OK;
}
#endif

static bool receive_music(const uint8_t *p,uint32_t size,uint32_t now)
{
#ifdef HUB_MUSIC_JPEGD
    return hub_music_receive(p,size,now,decode_music_jpeg,NULL);
#else
    return hub_music_receive(p,size,now,NULL,NULL);
#endif
}

void usb_hub_music_packet(const uint8_t *p,uint32_t size)
{
    bool active;
    os_enter_critical();
    active=size>=4&&(ui.music||(hub_theme.home_spectrum&&ui.home&&size==49U&&p[2]==4));
#ifdef HUB_LOCAL_MUSIC
    bool busy=ui.bridge_live;
    os_exit_critical();
    if(size>=20&&p[3]==3){
        uint32_t now=sys_time_get_ms();
        unsigned mask=busy?0x80:hub_sync_receive(p,size,now);
        if(mask&&mask!=0x80&&p[2]==6&&size>=41&&(p[36]&4)){
            os_enter_critical();
            if(ui.home&&!ui.settings&&!ui.music&&!ui.stream_alive){
                hub_ui_action(&ui,HUB_MUSIC,now);redraw=true;
            }
            os_exit_critical();
        }
        if(mask){
            uint8_t report[6]={0x80,0x53,p[12],p[13],(uint8_t)mask,3};
            (void)gadget_hid_write(report,6,1,20);
        }
        return;
    }
    if(size==49&&p[2]==4&&p[3]==1&&active)hub_sync_clear();
#else
    os_exit_critical();
#endif
    if(!active)return;
    bool ok=receive_music(p,size,sys_time_get_ms());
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
    glass_cache=NULL;glass_valid=glass_attempted=false;candidate_background_ready=background_ready=false;
    background_revision=glass_revision=glass_at=background_samples=0;
    glass_builds=glass_reuses=glass_us=glass_max_us=0;glass_brightness=0;
    memset(&settings_cache,0,sizeof(settings_cache));settings_cache.clock_us=sys_time_get_us;
    settings_cache.capacity=HUB_SETTINGS_PIXELS;settings_attempted=false;
    settled_settings_presented=false;ui_idle_skips=0;
    slider_seen=slider_live=false;slider_at=drag_frames=drag_render_us=drag_max_us=glass_deferred=0;
    hub_ui_init(&ui,w,h);display=fb;head=tail=draw_index=0;
    memset(retained,0,sizeof(retained));memset(music_frames,0,sizeof(music_frames));
    edge_touch=(hub_edge_touch_t){0};
    music_shown.ready=false;music_idle_skips=music_retained_frames=0;
    spectrum_checked=false;spectrum_at=spectrum_last_us=spectrum_max_us=spectrum_samples=0;spectrum_total_us=0;
    hub_music_reset();music_was_active=false;music_state_sent=music_features_sent=255;
    music_state_at=music_features_at=0;
#ifdef HUB_MUSIC_JPEGD
    video_features_at=0;
#endif
    has_latest=false;restored_video=NULL;restore_failed=false;displayed_home=false;ui_retry=false;redraw=true;draw_at=0;
    video_toast.action=HUB_NONE;mute_known=paused_video.valid=false;
    ui_submitted=ui_errors=ui_render_us=hello_at=last_fresh_ms=background_at=0;
    ui_render_total_us=0;ui_render_max_us=0;
#ifdef HUB_BENCH
    bench_visible=bench_video_pixels=NULL;bench_capturing=bench_video_requested=false;
#endif
    bridge_at=input_generation=action_rejects=0;
    volume_sent_revision=volume_sent_ms=clock_sync_count=0;light_on=false;
#if HUB_THEME_BUNDLE
    pending_theme=NULL;
    hub_theme_active=HUB_DEFAULT_THEME;
#endif
    hub_theme_start();
    return IM_OK;
}
void usb_hub_stop(void)
{
    hub_theme_stop();
    display=NULL;
#ifdef HUB_LOCAL_MUSIC
    hub_sync_clear();
#endif
    hub_music_reset();
    for(int i=0;i<HUB_BUFFERS;i++)if(buffers[i]){sys_cache_free(buffers[i]);buffers[i]=NULL;}
    if(glass_cache){sys_cache_free(glass_cache);glass_cache=NULL;}glass_valid=false;
    release_settings_cache();
    has_latest=false;restored_video=NULL;restore_failed=false;
}
void usb_hub_invalidate_video(void)
{
    bool retire_retry=has_latest&&ui_retry;
    has_latest=false;restored_video=NULL;restore_failed=false;glass_valid=glass_attempted=false;
    candidate_background_ready=background_ready=false;
    latest_rgb_slot=candidate_rgb_slot=NULL;
    latest=(fb_layer_config_t){0};
    paused_video.valid=false;
    paused_video.cfg=(fb_layer_config_t){0};
    settings_has_video=false;
    memset(retained,0,sizeof(retained));
    /* An unsuccessful pan may still be armed. Quarantine its slot instead
     * of resubmitting an old blended or paused frame after revocation. */
    if(retire_retry){
        draw_index=(draw_index+1)%HUB_BUFFERS;
        ui_retry=false;
    }
    /* The cache is CPU-only, never scanned out. Release it before video format
     * reallocation so optional glass cannot starve the mandatory video ring. */
    if(glass_cache){sys_cache_free(glass_cache);glass_cache=NULL;}
    release_settings_cache();
    os_enter_critical();ui.stream_alive=ui.video_valid=false;hub_ui_set_home(&ui,true,sys_time_get_ms(),false);os_exit_critical();
    redraw=true;
}
void usb_hub_stream_start(void)
{os_enter_critical();if(!ui.stream_alive&&!ui.music)ui.user_home=false;os_exit_critical();}
void usb_hub_stream_stop(void)
{
    usb_hub_invalidate_video();
    os_enter_critical();ui.user_home=ui.music;os_exit_critical();
}
void usb_hub_note_video(void)
{
    /* Empty PAN can maintain a committed frame, never create a session. */
    os_enter_critical();
    if(ui.video_valid&&ui.stream_alive&&(uint32_t)(sys_time_get_ms()-ui.last_video_ms)<2500U)
        ui.last_video_ms=sys_time_get_ms();
    os_exit_critical();
}
bool usb_hub_video_live(void){return ui.stream_alive;}
uint8_t usb_hub_get_rotation(void){return (uint8_t)(ui.rotation & 3U);}
bool usb_hub_video_expired(void)
{
    return ui.stream_alive&&(uint32_t)(sys_time_get_ms()-ui.last_video_ms)>=2500U;
}
static void rotation(uint8_t value)
{
    if(value<4&&value!=ui.rotation){
        ui.rotation=value;ui.pressed=HUB_NONE;ui.dragging=false;ui.ball_revision++;
    }
}

static void show_toast(uint8_t action,uint8_t value,uint32_t now)
{
    video_toast.action=action;
    video_toast.value=value;
    video_toast.at_ms=now;
    video_toast.awaiting_video=action==HUB_ORB_TOGGLE;
}

static uint32_t prepare_toast(const hub_ui_t *snap,uint32_t now)
{
    if(!video_toast.action||snap->home||hub_ui_amount(snap,now))return 0;
    if(video_toast.awaiting_video){
        video_toast.awaiting_video=false;
        video_toast.at_ms=now;
    }
    uint32_t age=now-video_toast.at_ms;
    if(age>=TOAST_MS){video_toast.action=HUB_NONE;return 0;}
    unsigned opacity=256;
    if(age>TOAST_MS-TOAST_FADE_MS){
        unsigned alpha=(TOAST_MS-age)*256U/TOAST_FADE_MS;
        opacity=(alpha+15U)&~15U;
    }
    return usb_display_toast_prepare(snap,video_toast.action,video_toast.value,opacity,
                                    strcmp(hub_theme.id,"steampunk")==0);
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
    case 0x36:if(val<60){hub_clock_set(&ui,clock_hour*3600U+clock_minute*60U+val,sys_time_get_ms());changed=true;}break;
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
        uint32_t now=sys_time_get_ms();bool ack=false,orb_ack=false;uint8_t orb_ack_val=0;
        os_enter_critical();
        if(p[1]==1&&p[2]<24&&p[3]<60&&p[4]<60){
            hub_clock_set(&ui,p[2]*3600U+p[3]*60U+p[4],now);
            clock_sync_count++;ack=true;redraw=true;
        }else if(p[1]==3&&p[2]<=2&&p[3]==0&&p[4]==0){
            hub_ui_action(&ui,p[2]==1?HUB_MUSIC:p[2]==2?HUB_MUSIC_RETURN:HUB_MUSIC_HOME,now);
            redraw=true;
        }else if(p[1]==2&&(p[2]<=100||p[2]==255)&&(p[3]<=1||p[3]==255)&&p[4]<4){
            bool change_source=ui.bridge_volume!=(p[2]<=100);
            if(change_source){
                volume_sent_revision=ui.volume_revision;
                if(ui.pressed==HUB_SLIDER_VOLUME)ui.pressed=HUB_NONE;
                redraw=true;
            }
            ui.host_alive=true;ui.last_host_ms=bridge_at=now;ui.bridge_live=true;
            ui.bridge_volume=p[2]<=100;
            if(change_source||(ui.pressed!=HUB_SLIDER_VOLUME&&(uint32_t)(now-ui.volume_edit_ms)>600)){
                if(!change_source&&!ui.home&&ui.volume_valid&&p[2]<=100&&ui.volume!=p[2])show_toast(HUB_VOL_UP,p[2],now);
                ui.volume_valid=p[2]<=100;if(ui.volume_valid)ui.volume=p[2];
            }
            if(p[3]<=1){
                if(!ui.home&&mute_known&&ui.muted!=(p[3]!=0))show_toast(HUB_MUTE,p[3],now);
                ui.muted=p[3]!=0;
                mute_known=true;
            }
            rotation(p[4]);
        }else if(p[1]==4&&p[2]>=20&&p[2]<=100&&p[3]==0&&p[4]==0){
            if(!ui.home&&ui.brightness!=p[2])show_toast(HUB_DIM_UP,p[2],now);
            ui.brightness=p[2];
        }else if(p[1]==5&&p[2]<=2&&p[3]==0&&p[4]==0){
#if HUB_THEME_BUNDLE
            const hub_theme_ops_t *next=p[2]==0?&endfield_ops:p[2]==1?&steampunk_ops:
                (hub_theme_active==&steampunk_ops?&endfield_ops:&steampunk_ops);
            pending_theme=next;
            redraw=true;
#endif
        }else if(p[1]==6&&p[2]<=2&&p[3]==0&&p[4]==0){
            bool target=p[2]==0?false:p[2]==1?true:!ui.orb_hidden;
            if(ui.orb_hidden!=target){
                ui.orb_hidden=target;
                ui.ball_revision++;
                show_toast(HUB_ORB_TOGGLE,ui.orb_hidden,now);
                redraw=true;
            }
            orb_ack=true;
            orb_ack_val=ui.orb_hidden?1U:0U;
        }
        os_exit_critical();
        if(ack)(void)host_report(0x41,p[4],true);
        if(orb_ack)(void)host_report(0x46,orb_ack_val,true);
    }
}
usb_hub_touch_route_t usb_hub_route_touch(bool down,int x,int y)
{
    uint8_t action=0;bool consumed;
    hub_ui_t snap;bool try_theme=false;uint32_t now=sys_time_get_ms();
    os_enter_critical();
    if(!display){os_exit_critical();return USB_HUB_TOUCH_PC;}
    snap=ui;
    try_theme=ui.home&&!ui.settings&&!ui.music&&!ui.dragging&&hub_ui_amount(&ui,now)==256;
    os_exit_critical();
    if(try_theme){
        int lx,ly;hub_ui_from_panel(&snap,x,y,&lx,&ly);
        if(hub_theme_touch(&snap,down,lx,ly,now)){
            if(hub_theme_touch_redraw())redraw=true;
            return USB_HUB_TOUCH_LOCAL;
        }
    }
    os_enter_critical();
    if(!display){os_exit_critical();return USB_HUB_TOUCH_PC;}
    bool continuing=ui.touching;
    uint32_t rev=ui.volume_revision;uint8_t pressed=ui.pressed;
    consumed=hub_ui_touch(&ui,down,x,y,&action);
    bool video=ui.pad||(ui.video_valid&&!ui.home&&hub_ui_amount(&ui,now)==0);
    if(continuing&&!video&&!consumed)consumed=ui.consumed=true;
    if(!down||!video||consumed)edge_touch.side=0;
    else if(!continuing)hub_ui_edge_begin(&edge_touch,&ui,x,y,now);
    else if(edge_touch.side){
        uint8_t gesture=hub_ui_edge_move(&edge_touch,&ui,x,y,now);
        if(gesture){
            consumed=ui.consumed=true;
            action=gesture;
        }
    }
    if(consumed&&(pressed==HUB_SLIDER_DIM||pressed==HUB_SLIDER_VOLUME||
                  ui.pressed==HUB_SLIDER_DIM||ui.pressed==HUB_SLIDER_VOLUME)){
        slider_seen=true;slider_at=sys_time_get_ms();
    }
    if(ui.volume_revision!=rev||pressed==HUB_SLIDER_VOLUME||ui.pressed==HUB_SLIDER_VOLUME)
        ui.volume_edit_ms=sys_time_get_ms();
    if(action){uint8_t next=(head+1)%HUB_ACTIONS;if(next!=tail){actions[head]=action;head=next;}else action_rejects++;}
    bool pending=edge_touch.side!=0;
    os_exit_critical();
    return pending?USB_HUB_TOUCH_WAIT:consumed?USB_HUB_TOUCH_LOCAL:USB_HUB_TOUCH_PC;
}

bool usb_hub_touch(bool down,int x,int y)
{
    return usb_hub_route_touch(down,x,y)==USB_HUB_TOUCH_LOCAL;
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
        for(unsigned i=0;i<256;i++)lut[i]=(uint8_t)(i*level/100);
        for(unsigned y=0;y<c->height;y++){
            uint8_t *p=(uint8_t*)c->y.addr+y*c->y.stride_bytes;
            for(unsigned x=0;x<c->width;x++)p[x]=lut[p[x]];
        }
        for(int i=0;i<256;i++)lut[i]=(uint8_t)(128+(i-128)*(int)level/100);
        for(unsigned y=0;y<c->height/2;y++){
            uint8_t *p=(uint8_t*)c->uv.addr+y*c->uv.stride_bytes;
            for(unsigned x=0;x<c->width;x++)p[x]=lut[p[x]];
        }
    }else if(c->format==FB_PIXEL_FORMAT_YUV422){
        uint8_t lut_uv[256];
        for(unsigned i=0;i<256;i++)lut[i]=(uint8_t)(i*level/100);
        for(int i=0;i<256;i++)lut_uv[i]=(uint8_t)(128+(i-128)*(int)level/100);
        for(unsigned y=0;y<c->height;y++){
            uint8_t *p=(uint8_t*)c->rgb.addr+y*c->rgb.stride_bytes;
            for(unsigned x=0;x<c->width;x++,p+=2){
                p[0]=lut[p[0]];
                p[1]=lut_uv[p[1]];
            }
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
        int yy=((uint8_t*)c->y.addr)[y*c->y.stride_bytes+x];
        uint8_t *uv=(uint8_t*)c->uv.addr+(y/2)*c->uv.stride_bytes+(x&~1);
        int u=(int)uv[0]-128,v=(int)uv[1]-128;
        r=clip((256*yy+359*v+128)>>8);g=clip((256*yy-88*u-183*v+128)>>8);b=clip((256*yy+454*u+128)>>8);
    }else if(c->format==FB_PIXEL_FORMAT_YUV422){
        const uint8_t *row=(const uint8_t*)c->rgb.addr+y*c->rgb.stride_bytes;
        const uint8_t *pair=row+(x&~1)*2;
        int yy=row[x*2];
        int u=(int)pair[1]-128,v=(int)pair[3]-128;
        r=clip((256*yy+359*v+128)>>8);g=clip((256*yy-88*u-183*v+128)>>8);b=clip((256*yy+454*u+128)>>8);
    }else{
        uint32_t v=((uint32_t*)((uint8_t*)c->rgb.addr+y*c->rgb.stride_bytes))[x];
        r=(v>>16)&255;g=(v>>8)&255;b=v&255;
    }
    return (uint16_t)(((r>>3)<<11)|((g>>2)<<5)|(b>>3));
}

#if HUB_THEME_BUNDLE
static bool patch_contains(usb_display_rect_t r,int x,int y)
{
    return x>=r.x&&x<r.x+r.width&&y>=r.y&&y<r.y+r.height;
}

static void seed_theme_background(uint32_t now)
{
    const video_overlay_t *overlay=latest_overlay;
    usb_display_rect_t ball=overlay->orb,toast_rect=overlay->toast.rect;
    fb_layer_config_t ball_base=usb_video_patch_view(&latest,ball,overlay->saved_orb);
    fb_layer_config_t toast_base=usb_video_patch_view(&latest,toast_rect,overlay->toast.saved);
    for(int y=0;y<BACK_H;y++)for(int x=0;x<BACK_W;x++){
        int px=x*4+2,py=hub_clampi(y*4+2,0,853);
        uint16_t pixel;
        if(patch_contains(ball,px,py))pixel=read565(&ball_base,px-ball.x,py-ball.y);
        else if(patch_contains(toast_rect,px,py))pixel=read565(&toast_base,px-toast_rect.x,py-toast_rect.y);
        else pixel=read565(&latest,px,py);
        background[y*BACK_W+x]=pixel;
    }
    hub_ui_copy_brightness(background,background,BACK_W*BACK_H,100,overlay->brightness);
    background_ready=true;
    background_revision++;
    background_samples++;
    background_at=now;
}
#endif
static void prepare_orb(const hub_ui_t *snap,int cx,int cy,int px,int py)
{
    if(orb.valid&&orb.rotation==snap->rotation)return;
    const int r=HUB_BALL_RADIUS;
    for(int row=0;row<ORB_SIDE;row++){
        int y=row-r,start=0;
        while((start-r)*(start-r)+y*y>r*r)start++;
        orb.inset[row]=(uint8_t)start;
        for(int x=start;x<ORB_SIDE-start;x++){
            int lx,ly;hub_ui_from_panel(snap,px+x-r,py+y,&lx,&ly);
            uint32_t rgb=hub_theme_ball_color(lx-cx,ly-cy,r);
            int red=(rgb>>16)&255,green=(rgb>>8)&255,blue=rgb&255;
            orb.pixels[row][x]=(orb_pixel_t){
                .rgb=rgb,.rgb565=(uint16_t)(((rgb>>8)&0xf800)|((rgb>>5)&0x7e0)|((rgb>>3)&31)),
                .y=(uint8_t)((77*red+150*green+29*blue+128)>>8),
                .u=(uint8_t)(128+((-43*red-85*green+128*blue+128)>>8)),
                .v=(uint8_t)(128+((128*red-107*green-21*blue+128)>>8)),
            };
        }
    }
    orb.rotation=snap->rotation;orb.valid=true;
}

static void draw_ball(fb_layer_config_t *cfg,const hub_ui_t *snap,video_overlay_t *save)
{
    if(save){
        save->orb=(usb_display_rect_t){0};
        save->ball_revision=snap->ball_revision;
        save->orb_hidden=snap->orb_hidden;
        save->theme=&hub_theme;
    }
    if(snap->orb_hidden)return;
    int cx,cy,r,px,py;hub_ui_ball(snap,&cx,&cy,&r);hub_ui_to_panel(snap,cx,cy,&px,&py);
    prepare_orb(snap,cx,cy,px,py);
    int left=px-r,top=py-r;
    if(save){
        /* The orb is kept 29 px from every side. Round out to whole chroma
         * blocks so its original Y and UV can be restored independently. */
        save->orb=(usb_display_rect_t){left&~1,top&~1,PATCH_SIDE,PATCH_SIDE};
        usb_video_patch_save(cfg,save->orb,save->saved_orb);
    }
    for(int row=0;row<ORB_SIDE;row++){
        int y=top+row;
        if(y<0||y>=cfg->height)continue;
        int start=hub_clampi(left+orb.inset[row],0,cfg->width);
        int end=hub_clampi(left+ORB_SIDE-orb.inset[row],start,cfg->width);
        const orb_pixel_t *pixels=orb.pixels[row];
        if(cfg->format==FB_PIXEL_FORMAT_NV12){
            uint8_t *luma=(uint8_t*)cfg->y.addr+y*cfg->y.stride_bytes;
            for(int x=start;x<end;x++)luma[x]=pixels[x-left].y;
            if(!(y&1)){
                uint8_t *uv=(uint8_t*)cfg->uv.addr+(y/2)*cfg->uv.stride_bytes;
                for(int x=start+(start&1);x<end&&x+1<cfg->width;x+=2){
                    uv[x]=pixels[x-left].u;
                    uv[x+1]=pixels[x-left].v;
                }
            }
        }else if(cfg->format==FB_PIXEL_FORMAT_YUV422){
            uint8_t *dst=(uint8_t*)cfg->rgb.addr+y*cfg->rgb.stride_bytes;
            for(int x=start;x<end;x++){
                const orb_pixel_t *px_col=&pixels[x-left];
                dst[x*2]=px_col->y;
                if(!(x&1)&&x+1<cfg->width){
                    dst[x*2+1]=px_col->u;
                    dst[x*2+3]=px_col->v;
                }else if(x==start&&x>0){
                    dst[(x-1)*2+1]=px_col->u;
                    dst[(x-1)*2+3]=px_col->v;
                }
            }
        }else if(cfg->format==FB_PIXEL_FORMAT_RGB565){
            uint16_t *dst=(uint16_t*)((uint8_t*)cfg->rgb.addr+y*cfg->rgb.stride_bytes);
            for(int x=start;x<end;x++)dst[x]=pixels[x-left].rgb565;
        }else{
            uint32_t *dst=(uint32_t*)((uint8_t*)cfg->rgb.addr+y*cfg->rgb.stride_bytes);
            for(int x=start;x<end;x++)dst[x]=pixels[x-left].rgb;
        }
    }
}

static void draw_toast(const fb_layer_config_t *cfg,uint32_t revision,toast_patch_t *patch)
{
    patch->rect=(usb_display_rect_t){0};
    patch->revision=0;
    if(!revision)return;
    usb_display_rect_t bounds=usb_display_toast_bounds();
    if(!usb_display_rect_valid(&bounds,cfg->width,cfg->height,100))return;
    patch->rect=bounds;
    patch->revision=revision;
    usb_video_patch_save(cfg,patch->rect,patch->saved);
    usb_display_toast_draw(cfg);
}

static void clean_rows(const uint8_t *p,unsigned stride,unsigned width,unsigned rows)
{
    for(unsigned y=0;y<rows;y++,p+=stride)sys_cache_data_clean_by_addr(p,width);
}

static void clean_patch(const fb_layer_config_t *frame,usb_display_rect_t r)
{
    if(!r.width)return;
    if(frame->format==FB_PIXEL_FORMAT_NV12){
        const uint8_t *y=(const uint8_t *)frame->y.addr+(unsigned)r.y*frame->y.stride_bytes+r.x;
        const uint8_t *uv=(const uint8_t *)frame->uv.addr+(unsigned)(r.y/2)*frame->uv.stride_bytes+r.x;
        clean_rows(y,frame->y.stride_bytes,r.width,r.height);
        clean_rows(uv,frame->uv.stride_bytes,r.width,r.height/2);
    }else{
        unsigned bpp=(frame->format==FB_PIXEL_FORMAT_RGB565||frame->format==FB_PIXEL_FORMAT_YUV422)?2U:4U;
        const uint8_t *rgb=(const uint8_t *)frame->rgb.addr+(unsigned)r.y*frame->rgb.stride_bytes+r.x*bpp;
        clean_rows(rgb,frame->rgb.stride_bytes,r.width*bpp,r.height);
    }
}

static void clean_overlay_change(const fb_layer_config_t *cfg,usb_display_rect_t old,usb_display_rect_t next)
{
    clean_patch(cfg,old);
    if(memcmp(&old,&next,sizeof(old)))clean_patch(cfg,next);
}

static void refresh_latest_overlay(const hub_ui_t *s,uint32_t stamp,bool change_orb)
{
    video_overlay_t *overlay=latest_overlay;
    if(!change_orb&&overlay->toast.revision==stamp)return;
    usb_display_rect_t prev_toast=overlay->toast.rect,prev_orb=overlay->orb;
    usb_video_patch_restore(&latest,prev_toast,overlay->toast.saved);
    if(change_orb){
        usb_video_patch_restore(&latest,prev_orb,overlay->saved_orb);
        draw_ball(&latest,s,overlay);
    }
    draw_toast(&latest,stamp,&overlay->toast);
    if(latest_rgb_slot){
        latest_rgb_slot->orb=overlay->orb;
        latest_rgb_slot->toast=overlay->toast.rect;
    }
    /* With no incoming frame, publish only the modified cache lines of
     * the existing descriptor. An offscreen plane is cleaned on present. */
    if(!displayed_home){
        if(change_orb)clean_overlay_change(&latest,prev_orb,overlay->orb);
        clean_overlay_change(&latest,prev_toast,overlay->toast.rect);
    }
}

static void refresh_paused_toast(uint32_t stamp)
{
    toast_patch_t *patch=&paused_video.toast;
    if(patch->revision==stamp)return;
    usb_display_rect_t previous=patch->rect;
    usb_video_patch_restore(&paused_video.cfg,previous,patch->saved);
    draw_toast(&paused_video.cfg,stamp,patch);
    clean_overlay_change(&paused_video.cfg,previous,patch->rect);
}
static uint32_t repair_rgb(fb_layer_config_t *cfg,const uint16_t *base,
                           usb_display_rect_t rect,unsigned level)
{
    uint32_t pixels=(uint32_t)rect.width*rect.height;
    uint16_t *out=cfg->rgb.addr;
    if(!pixels)return 0U;
    if(rect.width==cfg->width&&cfg->rgb.stride_bytes==cfg->width*2U){
        uint32_t start=(uint32_t)rect.y*cfg->width;
        hub_ui_copy_brightness(out+start,base+start,pixels,level,100U);
    }else{
        for(unsigned row=0;row<rect.height;row++){
            unsigned y=rect.y+row;
            uint16_t *dst=(uint16_t *)((uint8_t *)out+y*cfg->rgb.stride_bytes)+rect.x;
            hub_ui_copy_brightness(dst,base+y*cfg->width+rect.x,rect.width,level,100U);
        }
    }
    return pixels*2U;
}

static bool compose_video(fb_layer_config_t *cfg,const uint16_t *base,
                          usb_display_rgb_slot_t *slot,bool patch)
{
    hub_ui_t snap;uint32_t now=sys_time_get_ms();
    os_enter_critical();snap=ui;os_exit_critical();
    candidate_background_ready=(hub_theme.home_glass||!hub_theme_is_opaque())&&
        (!background_ready||(uint32_t)(now-background_at)>=BACK_PERIOD_MS);
    if(candidate_background_ready){
        for(int y=0;y<BACK_H;y++)for(int x=0;x<BACK_W;x++){
            unsigned px=x*4+2,py=y*4+2<854?y*4+2:853;
            candidate_background[y*BACK_W+x]=base?base[py*cfg->width+px]:read565(cfg,px,py);
        }
    }
    if(patch){
        uint32_t bytes;
        if(slot->valid&&slot->brightness==snap.brightness){
            bytes=repair_rgb(cfg,base,slot->damage,snap.brightness);
            bytes+=repair_rgb(cfg,base,slot->orb,snap.brightness);
            bytes+=repair_rgb(cfg,base,slot->toast,snap.brightness);
        }else{
            usb_display_rect_t frame={0,0,cfg->width,cfg->height};
            bytes=repair_rgb(cfg,base,frame,snap.brightness);
        }
        usb_perf_add(UP_RECT_COPY_BYTES,bytes);
    }else{
        dim_video(cfg,snap.brightness);
    }
    candidate_overlay->brightness=snap.brightness;
    draw_ball(cfg,&snap,candidate_overlay);
    draw_toast(cfg,prepare_toast(&snap,now),&candidate_overlay->toast);
    candidate_rgb_slot=slot;
    if(slot){
        *slot=(usb_display_rgb_slot_t){.orb=candidate_overlay->orb,.toast=candidate_overlay->toast.rect,
                                      .brightness=snap.brightness,.valid=true};
    }
    bool transition=snap.transition_to==0&&hub_ui_amount(&snap,now)>0;
    return displayed_home&&((snap.home&&snap.user_home)||transition);
}

bool usb_hub_video(fb_layer_config_t *cfg)
{
    return compose_video(cfg,NULL,NULL,false);
}

bool usb_hub_video_rgb(fb_layer_config_t *cfg,const uint16_t *base,
                       usb_display_rgb_slot_t *slot,bool patch)
{
    return compose_video(cfg,base,slot,patch);
}
void usb_hub_accept_video(const fb_layer_config_t *cfg,bool hidden)
{
    bool first=!has_latest;
    latest=*cfg;
    video_overlay_t *free_overlay=latest_overlay;
    latest_overlay=candidate_overlay;
    candidate_overlay=free_overlay;
    latest_rgb_slot=candidate_rgb_slot;
    has_latest=true;last_fresh_ms=sys_time_get_ms();
    if(candidate_background_ready){
        if(first||memcmp(background,candidate_background,sizeof(background))!=0){
            hub_ui_copy_pixels(background,candidate_background,BACK_W*BACK_H);background_revision++;
        }
        background_ready=true;background_at=last_fresh_ms;background_samples++;
    }
    os_enter_critical();ui.last_video_ms=last_fresh_ms;ui.stream_alive=ui.video_valid=true;
    if(!ui.user_home&&ui.home)hub_ui_set_home(&ui,false,last_fresh_ms,false);
    os_exit_critical();
    if(!hidden){displayed_home=false;paused_video.valid=false;}
}
const void *usb_hub_take_restored_video(bool *failed)
{
    const void *p=restored_video;
    *failed=restore_failed;
    restored_video=NULL;restore_failed=false;
    return p;
}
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

static void restore_background_patch(uint16_t *dst,usb_display_rect_t r,const void *saved)
{
    if(!r.width)return;
    fb_layer_config_t view=usb_video_patch_view(&latest,r,saved);
    for(unsigned y=0;y<r.height;y++){
        uint16_t *row=dst+(r.y+y)*480+r.x;
        if(view.format==FB_PIXEL_FORMAT_RGB565)
            hub_ui_copy_pixels(row,(const uint16_t *)view.rgb.addr+y*r.width,r.width);
        else for(unsigned x=0;x<r.width;x++)row[x]=read565(&view,(int)x,(int)y);
    }
}
static void copy_live_background(uint16_t *dst,const hub_ui_t *snap)
{
    const unsigned w=480,h=854;
    if(latest.format==FB_PIXEL_FORMAT_NV12){
        /* Full-range JFIF BT.601 YUV -> RGB565 matching the DPU CSC. */
        for(unsigned y=0;y<h;y+=2){
            const uint8_t *a=(const uint8_t*)latest.y.addr+y*latest.y.stride_bytes,*b=a+latest.y.stride_bytes;
            const uint8_t *uv=(const uint8_t*)latest.uv.addr+(y/2)*latest.uv.stride_bytes;
            uint16_t *out=dst+y*w,*next=out+w;
            for(unsigned x=0;x<w;x+=2){
                int u=(int)uv[x]-128,v=(int)uv[x+1]-128;
                int r=359*v+128,g=-88*u-183*v+128,bl=454*u+128;
                out[x]=yuv_pixel(a[x]*256,r,g,bl);out[x+1]=yuv_pixel(a[x+1]*256,r,g,bl);
                next[x]=yuv_pixel(b[x]*256,r,g,bl);next[x+1]=yuv_pixel(b[x+1]*256,r,g,bl);
            }
        }
    }else if(latest.format==FB_PIXEL_FORMAT_YUV422){
        for(unsigned y=0;y<h;y++){
            const uint8_t *src=(const uint8_t*)latest.rgb.addr+y*latest.rgb.stride_bytes;
            uint16_t *out=dst+y*w;
            for(unsigned x=0;x<w;x+=2,src+=4){
                int u=(int)src[1]-128,v=(int)src[3]-128;
                int r=359*v+128,g=-88*u-183*v+128,bl=454*u+128;
                out[x]=yuv_pixel(src[0]*256,r,g,bl);
                out[x+1]=yuv_pixel(src[2]*256,r,g,bl);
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
    /* Undo foreground layers in reverse order in the local RGB565 copy. */
    restore_background_patch(dst,latest_overlay->toast.rect,latest_overlay->toast.saved);
    restore_background_patch(dst,latest_overlay->orb,latest_overlay->saved_orb);
    if(snap->brightness!=latest_overlay->brightness)
        hub_ui_copy_brightness(dst,dst,w*h,snap->brightness,latest_overlay->brightness);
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

static bool settings_backdrop_reusable(const hub_ui_t *snap,uint32_t now,bool hold)
{
    if(!settings_cache.valid||settings_cache.rotation!=snap->rotation)return false;
    if(hub_theme.static_settings)return true;
    if(hold||(uint32_t)(now-settings_cache.at_ms)<BACK_PERIOD_MS)return true;
    bool video=has_latest;
    return settings_cache.brightness==snap->brightness&&settings_has_video==video&&
           (!video||settings_revision==background_revision);
}

#ifdef HUB_BENCH
bool usb_hub_bench_theme(const char *id)
{
#if HUB_THEME_BUNDLE
    const hub_theme_ops_t *next=hub_theme_find(id);
    os_enter_critical();
    bool ready=display&&next;
    if(ready)pending_theme=next;
    os_exit_critical();
    return ready;
#else
    (void)id;
    return false;
#endif
}

static bool bench_busy(void)
{
    os_enter_critical();bool busy=bench_capturing;os_exit_critical();
    return busy;
}

const uint16_t *usb_hub_bench_acquire(hub_ui_t *frame)
{
    const uint16_t *pixels=NULL;
    os_enter_critical();
    if(display&&bench_visible&&ui.home&&(!ui.stream_alive||ui.music)&&!bench_capturing){
        bench_capturing=true;
        pixels=bench_visible;
        *frame=ui;
        frame->rotation=bench_rotation;frame->music=bench_music;
    }
    os_exit_critical();
    return pixels;
}

void usb_hub_bench_release(void)
{
    os_enter_critical();
    bench_capturing=bench_video_requested=false;
    bench_video_pixels=NULL;
    os_exit_critical();
}

int usb_hub_bench_point(bool down,int x,int y)
{
    hub_ui_t snapshot;int w,h,px,py;
    os_enter_critical();snapshot=ui;os_exit_critical();
    hub_ui_size(&snapshot,&w,&h);
    if(x<0||x>=w||y<0||y>=h)return -1;
    hub_ui_to_panel(&snapshot,x,y,&px,&py);
    return usb_hub_route_touch(down,px,py);
}

bool usb_hub_bench_touch(int x,int y)
{
    int down=usb_hub_bench_point(true,x,y),up=usb_hub_bench_point(false,x,y);
    return down==USB_HUB_TOUCH_LOCAL&&up==USB_HUB_TOUCH_LOCAL;
}

bool usb_hub_bench_request_video(void)
{
    os_enter_critical();
    bool ready=display&&ui.video_valid&&!ui.home&&!bench_capturing&&!bench_video_requested;
    if(ready)bench_video_requested=true;
    os_exit_critical();
    return ready;
}

const uint16_t *usb_hub_bench_video_snapshot(hub_ui_t *state)
{
    os_enter_critical();
    const uint16_t *pixels=bench_video_pixels;
    if(pixels)*state=bench_video_state;
    os_exit_critical();
    return pixels;
}

static void bench_snapshot_video(void)
{
    os_enter_critical();
    if(!bench_video_requested){os_exit_critical();return;}
    hub_ui_t state=ui;
    os_exit_critical();
    if(!has_latest||ui_retry||(displayed_home&&!paused_video.valid)||hub_ui_amount(&state,sys_time_get_ms()))return;
    const fb_layer_config_t *cfg=paused_video.valid?&paused_video.cfg:&latest;
    /* Diagnostic only. Capture the composed plane in a free UI slot, which
     * is pinned while serial transmits, without pinning the video ring. */
    uint16_t *pixels=buffers[draw_index];
    retained[draw_index].valid=false;
    music_frames[draw_index].ready=false;
    for(int y=0;y<854;y++)
        for(int x=0;x<480;x++)pixels[y*480+x]=read565(cfg,x,y);
    os_enter_critical();
    if(bench_video_requested){
        bench_video_state=state;
        bench_video_pixels=pixels;
        bench_capturing=true;
        bench_video_requested=false;
    }
    os_exit_critical();
}

static void bench_presented(const uint16_t *pixels,const hub_ui_t *s)
{
    os_enter_critical();bench_visible=pixels;bench_rotation=s->rotation;bench_music=s->music;os_exit_critical();
}
#endif

static error_code_t submit_ui(const hub_ui_t *snap,bool page,uint32_t now,bool allow_cache_alloc)
{
    if(ui_retry){
        /* A timed-out pan can still become visible. Keep the exact pixels
         * immutable until a new frame boundary confirms the descriptor. */
        fb_layer_config_t retry={.source=FB_LAYER_SOURCE_MEMORY,.format=FB_PIXEL_FORMAT_RGB565,
            .width=480,.height=854,.rgb={.addr=buffers[draw_index],.stride_bytes=960}};
        error_code_t ret=present(&retry);
        if(ret!=IM_OK){ui_errors++;return ret;}
        ui_retry=false;displayed_home=true;
        paused_video.valid=false;
        draw_index=(draw_index+1)%HUB_BUFFERS;
    }
    uint64_t begin=sys_time_get_us();uint16_t *out=buffers[draw_index];
    hub_retained_frame_t *frame=&retained[draw_index];
    if(snap->music){
        hub_music_frame_t desired;
        hub_music_prepare(snap,now,&desired);
        os_enter_critical();
        ui.local_track=desired.local;music_shown_trace=desired;
        os_exit_critical();
        uint32_t elapsed=now-draw_at;
        if(music_shown.ready&&elapsed>=USB_AUDIO_SPECTRUM_PERIOD_MS)
            draw_at+=elapsed-elapsed%USB_AUDIO_SPECTRUM_PERIOD_MS;
        else draw_at=now;
        if(allow_cache_alloc&&!redraw&&displayed_home&&!hub_music_changed(&desired,&music_shown)){
            music_idle_skips++;return IM_OK;
        }
        frame->valid=false;
        release_settings_cache();
        if(glass_cache){sys_cache_free(glass_cache);glass_cache=NULL;glass_valid=glass_attempted=false;}
        hub_music_frame_t *prior=&music_frames[draw_index];
        bool reused=hub_music_render_frame(snap,out,&desired,prior);
        fb_layer_config_t mc={0};mc.source=FB_LAYER_SOURCE_MEMORY;mc.format=FB_PIXEL_FORMAT_RGB565;
        mc.width=480;mc.height=854;mc.rgb.addr=out;mc.rgb.stride_bytes=960;
        ui_render_us=(uint32_t)(sys_time_get_us()-begin);error_code_t mr=present(&mc);
        if(mr==IM_OK){
            *prior=music_shown=desired;
            music_retained_frames+=reused;
            draw_index=(draw_index+1)%HUB_BUFFERS;displayed_home=true;record_ui_present(ui_render_us);
            paused_video.valid=false;
#ifdef HUB_BENCH
            bench_presented(out,snap);
#endif
        }else{prior->ready=false;ui_retry=true;ui_errors++;}
        redraw=mr!=IM_OK;return mr;
    }
    music_frames[draw_index].ready=false;
    music_shown.ready=false;
    const uint16_t *material=NULL;unsigned amount=hub_ui_amount(snap,now);
    bool hold=page&&allow_cache_alloc&&hold_settings(snap,now);
    bool closing=page&&!snap->home&&amount>0;
    settings_cache.defer_refresh=hold;
    bool modal=page&&hub_ui_settings_amount(snap,now)>0;
    bool cache_settings=hub_theme.settings_glass||hub_theme.static_settings;
    if(cache_settings&&modal&&!settings_attempted&&allow_cache_alloc){
        settings_cache.pixels=sys_cache_aligned_malloc(HUB_SETTINGS_PIXELS*2U);settings_attempted=true;
    }else if(!modal&&!snap->settings)release_settings_cache();
    bool video_material=hub_theme.home_glass&&page&&amount&&has_latest&&background_ready;
    if(video_material&&!glass_attempted){
        glass_cache=sys_cache_aligned_malloc(480U*854U*2U);glass_attempted=true;
    }
    if(video_material&&glass_cache){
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
    bool modal_hit=modal&&amount==256&&hub_ui_settings_amount(snap,now)==256&&
        settings_backdrop_reusable(snap,now,hold);
    settings_cache.defer_refresh=hold||modal_hit;
    bool opaque_skip=page&&amount==256&&hub_theme_is_opaque();
    fb_layer_config_t cfg={0};cfg.source=FB_LAYER_SOURCE_MEMORY;cfg.format=FB_PIXEL_FORMAT_RGB565;
    cfg.width=480;cfg.height=854;cfg.rgb.addr=out;cfg.rgb.stride_bytes=960;
    uint32_t settings_builds=settings_cache.builds;
    if(!page||snap->desktop||!hub_theme_render_retained(snap,out,now,material,frame)){
        frame->valid=false;
        if(!modal_hit&&!opaque_skip&&(!material||amount<256))make_background(out,snap,!page||amount<256);
        if(page)hub_ui_render_materials(snap,out,now,material,&settings_cache);
        else{
            draw_ball(&cfg,snap,NULL);
            draw_toast(&cfg,prepare_toast(snap,now),&paused_video.toast);
        }
    }
    if(settings_cache.builds!=settings_builds){
        settings_revision=glass_valid?glass_revision:background_revision;
        settings_has_video=has_latest;
    }
    ui_render_us=(uint32_t)(sys_time_get_us()-begin);
    if(hold){
        glass_deferred++;drag_frames++;drag_render_us=ui_render_us;
        if(drag_render_us>drag_max_us)drag_max_us=drag_render_us;
    }
    error_code_t ret=present(&cfg);
    if(ret==IM_OK){
        draw_index=(draw_index+1)%HUB_BUFFERS;displayed_home=true;
        paused_video.valid=!page;
        if(!page){
            paused_video.cfg=cfg;
            paused_video.orb_revision=snap->ball_revision;
            paused_video.brightness=snap->brightness;
        }
        record_ui_present(ui_render_us);
        hub_theme_on_present((uint32_t)(sys_time_get_us()-begin));
    }
    else{frame->valid=false;ui_retry=true;ui_errors++;}
#ifdef HUB_BENCH
    if(ret==IM_OK)bench_presented(out,snap);
#endif
    bool native_modal=!hub_theme.settings_glass&&hub_theme_can_skip_idle();
    settled_settings_presented=ret==IM_OK&&page&&amount==256&&snap->settings&&
        hub_ui_settings_amount(snap,now)==256&&(settings_cache.valid||native_modal);
    if(settled_settings_presented||snap->desktop){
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
/* Called only by the media worker, which also owns the music state. */
bool usb_hub_music_has_live_motion(void)
{
    return music_was_active || ui.spectrum_active || slider_live;
}

static bool update_spectrum(hub_ui_t *snap,uint32_t now)
{
    if(!snap->home||snap->settings||(!snap->music&&!hub_theme.home_spectrum)){
        spectrum_checked=false;
        bool changed=snap->spectrum_active;
        snap->spectrum_active=snap->spectrum_local=false;
        return changed;
    }
    uint32_t elapsed=now-spectrum_at;
    if(spectrum_checked){
        if(elapsed<USB_AUDIO_SPECTRUM_PERIOD_MS)return false;
        spectrum_at+=elapsed-elapsed%USB_AUDIO_SPECTRUM_PERIOD_MS;
    }else spectrum_at=now;
    spectrum_checked=true;
    uint8_t levels[HUB_SPECTRUM_BANDS]={0};
    /* Prefer high-resolution 8192-pt PC spectrum (5.86 Hz bass bins, works on
     * headphones too); fall back to board local PCM FFT when PC spectrum is idle. */
    bool host=hub_music_host_spectrum(levels,now);
    bool local=false;
    if(!host){
        uint64_t began=sys_time_get_us();
        local=usb_display_audio_spectrum(levels);
        if(local){
            uint32_t cost=(uint32_t)(sys_time_get_us()-began);
            os_enter_critical();
            spectrum_last_us=cost;spectrum_total_us+=cost;spectrum_samples++;
            if(cost>spectrum_max_us)spectrum_max_us=cost;
            os_exit_critical();
        }
    }
    bool active=host||local;
#ifdef HUB_LOCAL_MUSIC
    if(!host){
        int selected=hub_sync_bands(levels,now);
        if(selected){local=false;active=selected>0;}
    }
#endif
    if(!active)memset(levels,0,sizeof(levels));
    bool changed=snap->spectrum_active!=active||snap->spectrum_local!=local||
                 memcmp(snap->spectrum,levels,sizeof(levels))!=0;
    snap->spectrum_active=active;snap->spectrum_local=local;memcpy(snap->spectrum,levels,sizeof(levels));
    return changed;
}

static void desktop_policy(uint32_t now)
{
    bool muted;
    int16_t db=usb_display_gain(&muted);
    os_enter_critical();
    if(ui.bridge_live&&now-bridge_at>=3500U){
        ui.bridge_live=ui.bridge_volume=false;
        if(ui.pressed==HUB_SLIDER_VOLUME)ui.pressed=HUB_NONE;
        volume_sent_revision=ui.volume_revision;
        redraw=true;
    }
    bool legacy=ui.pointer_mode==3||(!ui.pointer_mode&&ui.bridge_live&&!ui.pad);
    unsigned pointer=legacy?0:ui.pointer_mode==2?HUB_MOUSE:HUB_DIGITIZER;
    unsigned rotation_id=ui.rotation;
    os_exit_critical();
    uint32_t session=hub_input_policy(HUB_CONSUMER|HUB_KEYBOARD|pointer,rotation_id);
    os_enter_critical();
    bool disconnected=input_generation && input_generation!=session;
    if(input_generation!=session){
        if(input_generation){
            ui.host_alive=ui.bridge_live=ui.bridge_volume=false;
            ui.pressed=HUB_NONE;
            ui.consumed=ui.touching;
            tail=head;
            volume_sent_revision=ui.volume_revision;
            redraw=true;
        }
        input_generation=session;
    }
    if(ui.gain_db!=db||ui.gain_mute!=muted)redraw=true;
    ui.gain_db=db;ui.gain_mute=muted;
    if(!ui.bridge_volume&&ui.pressed!=HUB_SLIDER_VOLUME&&ui.volume_revision==volume_sent_revision){
        ui.volume_valid=true;
        ui.volume=(uint8_t)(100+db/128);
        ui.muted=muted;
    }
    os_exit_critical();
    if(disconnected)hub_music_invalidate();
#ifdef HUB_LOCAL_MUSIC
    if(disconnected||ui.bridge_live)hub_sync_clear();
#endif
}

/* A legacy music session owns transport while its status stream lives.
 * HID actions never fall back to a second copy on the vendor interface. */
static int desktop_action(uint8_t action,const hub_ui_t *s)
{
    if(action==HUB_SHOW_DESKTOP)return hub_input_tap(2,7,8);
    if(action==HUB_WIN_FILES||(action==HUB_FILES&&!s->bridge_live))
        return hub_input_tap(2,8,8);
    if(action==HUB_MUTE&&s->settings&&!s->desktop&&!s->bridge_volume){
        usb_display_gain_toggle();
        return 1;
    }
    if(action<HUB_VOL_DOWN||action>HUB_CUSTOM)return 1;
    bool old=s->bridge_live&&((s->bridge_volume&&s->settings&&!s->desktop&&action==HUB_MUTE)||
             (s->music&&action>=HUB_PLAY&&action<=HUB_NEXT)||
             action>=HUB_FILES||s->pointer_mode==3);
    if(!old){
        int rc=action==HUB_CUSTOM?hub_input_tap(2,0x73,0):hub_input_media(action);
        if(rc)return rc;
    }
    return host_report(action,1,false)?1:-2;
}

void usb_hub_tick(void)
{
    if(!display)return;
#ifdef HUB_BENCH
    if(bench_busy())return;
    bench_snapshot_video();
    if(bench_busy())return;
#endif
    if(usb_hub_video_expired())usb_hub_stream_stop();
    receive_control();uint32_t now=sys_time_get_ms();
    desktop_policy(now);
    if(!hello_at||(uint32_t)(now-hello_at)>=2000){(void)host_report(0x7f,3,false);hello_at=now;}
    bool changed=false;
    for(;;){
        os_enter_critical();
        if(tail==head){os_exit_critical();break;}
        uint8_t action=actions[tail];
        hub_ui_t source=ui;
        os_exit_critical();
        int sent=desktop_action(action,&source);
        if(sent==-2)break;
#ifdef HUB_LOCAL_MUSIC
        if(action>=HUB_LRC_EARLIER&&action<=HUB_ART_BRIGHT)hub_library_action(action);
#endif
        os_enter_critical();
        tail=(tail+1)%HUB_ACTIONS;
        ui.host_result=sent>0?1:2;
        {
#if HUB_THEME_BUNDLE
            if(action==HUB_THEME_SWITCH)
                pending_theme=hub_theme_active==&steampunk_ops?&endfield_ops:&steampunk_ops;
#endif
            hub_ui_action(&ui,action,now);
            if(action==HUB_ORB_TOGGLE)show_toast(action,ui.orb_hidden,now);
            if(!ui.home){
                if(action==HUB_NEXT||action==HUB_PREV)show_toast(action,0,now);
                if(action==HUB_DIM_UP||action==HUB_DIM_DOWN)show_toast(action,ui.brightness,now);
            }
        }
        os_exit_critical();
        changed=true;
        if(action==HUB_POINTER||action==HUB_DESK||action==HUB_PAD||action==HUB_OPEN||
           action==HUB_TURN||action==HUB_MUTE)desktop_policy(now);
    }
#if HUB_THEME_BUNDLE
    changed|=apply_pending_theme(now);
#endif
    usb_perf_osd_t metrics;usb_perf_osd(&metrics);hub_ui_t snap;
    os_enter_critical();hub_ui_advance(&ui,now);
    if(ui.host_alive&&(uint32_t)(now-ui.last_host_ms)>3500){ui.host_alive=false;mute_known=false;}
    ui.cpu_x10=metrics.cpu_busy_x10;ui.heap_free=metrics.heap_free;ui.submit_x10=metrics.submit_fps_x10;
    ui.payload_bytes_s=metrics.payload_bytes_s;ui.cpu_valid=metrics.cpu_valid;ui.heap_valid=metrics.heap_valid;ui.rates_valid=metrics.rates_valid;
    snap=ui;os_exit_critical();
    uint8_t ms=(uint8_t)((snap.music?1:0)|(snap.rotation<<1));
    if(!snap.music&&music_was_active)hub_music_reset();
    if(music_was_active&&music_rotation!=snap.rotation)hub_music_invalidate();
    music_rotation=snap.rotation;
    music_was_active=snap.music;
#ifdef HUB_LOCAL_MUSIC
    hub_library_tick(now,snap.music,snap.rotation);
    static uint32_t advertised;
    if(now-advertised>=1000U&&host_report(0x45,snap.bridge_live?0x83:3,false))advertised=now;
#endif
    bool spectrum_changed=update_spectrum(&snap,now);
    if(spectrum_changed){
        os_enter_critical();
        ui.spectrum_active=snap.spectrum_active;ui.spectrum_local=snap.spectrum_local;
        memcpy(ui.spectrum,snap.spectrum,sizeof(ui.spectrum));
        os_exit_critical();
    }
    /* Periodic status retries must leave the media worker free to present
     * frames even when HID IN is busy. */
    if(ms!=music_state_sent||(uint32_t)(now-music_state_at)>=1500U){
        if(host_report(0x42,ms,false)){music_state_sent=ms;music_state_at=now;}
    }
    uint8_t features=hub_theme.home_spectrum&&snap.home&&!snap.music&&!snap.settings?2U:0U;
#ifdef HUB_MUSIC_JPEGD
    features|=1U;
#endif
    if(features!=music_features_sent||(uint32_t)(now-music_features_at)>=1500U){
        if(host_report(0x43,features,false)){music_features_sent=features;music_features_at=now;}
    }
#ifdef HUB_MUSIC_JPEGD
    /* Separate report keeps the Stage 1 music feature vector intact. */
    if((!video_features_at||(uint32_t)(now-video_features_at)>=1000U)&&host_report(0x44,1U,false))
        video_features_at=now;
#endif
    if(snap.volume_revision!=volume_sent_revision&&(uint32_t)(now-volume_sent_ms)>=60){
        if(!snap.bridge_volume){
            usb_display_gain_set(snap.volume);
            volume_sent_revision=snap.volume_revision;
        }else if(host_report(0x40,snap.volume,false))volume_sent_revision=snap.volume_revision;
        volume_sent_ms=now;
    }
    unsigned amount=hub_ui_amount(&snap,now);bool page=snap.home||amount>0;
    unsigned period=hub_theme_frame_period(&snap,now);
    if(snap.music||snap.spectrum_active)period=USB_AUDIO_SPECTRUM_PERIOD_MS;
    else if(!period)period=HUB_PERIOD_MS;
    /* Re-evaluate even on skipped frames, so releasing a stationary slider
     * cannot leave the hold latched forever. Keep caches' real build times. */
    bool hold=page&&hold_settings(&snap,now);
    /* Both cached modals can follow the panel while the blur is held. */
    slider_live=hold;
    if(slider_live)period=18U;
    settings_cache.defer_refresh=hold;
    if(!page||(!snap.settings&&!hub_ui_settings_amount(&snap,now)))release_settings_cache();
    if(!page){
        if(!has_latest)return;
        uint32_t stamp=prepare_toast(&snap,now);
        bool orb_changed=snap.ball_revision!=latest_overlay->ball_revision;
        bool format_preserving=latest_overlay->brightness==snap.brightness&&
            (!orb_changed||snap.orb_hidden||latest_overlay->orb_hidden||latest_overlay->theme!=&hub_theme);
        bool paused=(uint32_t)(now-last_fresh_ms)>=60;
        if(format_preserving){
            if(paused||displayed_home)refresh_latest_overlay(&snap,stamp,orb_changed);
            if(displayed_home){
                if(present(&latest)==IM_OK){
                    displayed_home=paused_video.valid=false;
                    ui_retry=false;
                    restored_video=latest.format==FB_PIXEL_FORMAT_NV12?latest.y.addr:latest.rgb.addr;
                }else{ui_errors++;restore_failed=true;}
            }
            return;
        }
        /* The pre-existing paused brightness and orb-drag fallback owns an
         * RGB565 draw slot. Once valid, its Toast also changes only locally. */
        if(paused_video.valid&&paused_video.brightness==snap.brightness&&paused_video.orb_revision==snap.ball_revision){
            refresh_paused_toast(stamp);
            return;
        }
        if(!paused)return;
    }
    bool theme_dirty=page&&(hub_theme_needs_redraw()||(!snap.music&&spectrum_changed));
    if(snap.desktop&&!changed&&!redraw&&displayed_home&&shown_pressed==snap.pressed)return;
    if(!changed&&!redraw&&!theme_dirty&&displayed_home&&page&&!snap.settings&&!snap.music&&amount==256&&hub_theme_can_skip_idle()){
        ui_idle_skips++;return;
    }
    if(!changed&&!redraw&&!theme_dirty&&displayed_home&&(uint32_t)(now-draw_at)<period)return;
    /* DSI keeps scanning a settled modal. At most 5 Hz, admit a new backdrop
     * when the video source changes or a brightness edit has settled. */
    if(!changed&&!redraw&&displayed_home&&page&&snap.settings&&amount==256&&
       hub_ui_settings_amount(&snap,now)==256&&settled_settings_presented&&
       ((!hub_theme.settings_glass&&hub_theme_can_skip_idle())||
        settings_backdrop_reusable(&snap,now,hold))&&
       shown_rotation==snap.rotation&&shown_volume==snap.volume&&shown_brightness==snap.brightness&&
       shown_muted==snap.muted&&shown_volume_valid==snap.volume_valid&&shown_pressed==snap.pressed&&
       shown_settings_ms==snap.settings_ms){ui_idle_skips++;return;}
    (void)submit_ui(&snap,page,now,true);
}
void usb_hub_print_status(void)
{
    hub_ui_t s;uint64_t sampled_at,render_total,fft_total;uint32_t submit_count,render_max,fft_count,fft_us,fft_max;
    os_enter_critical();s=ui;render_total=ui_render_total_us;submit_count=ui_submitted;
    render_max=ui_render_max_us;sampled_at=sys_time_get_us();fft_total=spectrum_total_us;
    fft_count=spectrum_samples;fft_us=spectrum_last_us;fft_max=spectrum_max_us;os_exit_critical();
#ifdef HUB_LOCAL_MUSIC
    hub_library_status();
#endif
    os_enter_critical();hub_music_frame_t f=music_shown_trace;os_exit_critical();
    im_shell_printf("VIEW music_src=%s msg=%u art=%u lyric=%d play=%u elapsed=%lu length=%lu progress=%u bar=%u cap=%u\r\n",
        !s.music?"home":f.synced?"sync":f.local?"index":f.status==5?"local":"host",f.message,f.backdrop,f.line,f.playing,
        (unsigned long)f.elapsed_sec,(unsigned long)f.duration_sec,f.progress,f.bars[3],f.peaks[3]);
    im_shell_printf("MUSIC active=%u seq=%lu cache_B=%lu rejects=%lu\r\n",s.music,(unsigned long)hub_music_sequence(),(unsigned long)hub_music_memory(),(unsigned long)hub_music_errors());
    im_shell_printf("MUSIC retained=%lu idle_skips=%lu spectrum=%s fft_calls=%lu fft_us=%lu fft_avg_us=%llu fft_max_us=%lu\r\n",
        (unsigned long)music_retained_frames,(unsigned long)music_idle_skips,
        s.spectrum_local?"pcm":s.spectrum_active?"host":"idle",(unsigned long)fft_count,(unsigned long)fft_us,
        (unsigned long long)(fft_count?fft_total/fft_count:0),(unsigned long)fft_max);
    im_shell_printf("VIDEO alive=%u video_valid=%u latest=%u paused=%u background=%u glass=%u music=%u age_ms=%lu\r\n",
        s.stream_alive,s.video_valid,has_latest,paused_video.valid,background_ready,glass_valid,s.music,
        (unsigned long)(sys_time_get_ms()-s.last_video_ms));
    im_shell_printf("HUB theme=%s theme_version=%s api=%u\r\n",HUB_THEME_ID,HUB_THEME_VERSION,HUB_THEME_API);
    const hub_theme_info_t *theme=&hub_theme;
    im_shell_printf("HUB active_theme=%s active_version=%s orb=%s\r\n",
                    theme->id,theme->version,ui.orb_hidden?"off":"on");
    im_shell_printf("HUB toast=%u toast_value=%u toast_pending=%u\r\n",
                    video_toast.action,video_toast.value,video_toast.awaiting_video);
    im_shell_printf("HUB v" HUB_CORE_VERSION " home=%u settings=%u rotate=%u dim=%u vol=%u valid=%u host=%u clock=%u sync=%lu\r\n",
        s.home,s.settings,s.rotation*90,s.brightness,s.volume,s.volume_valid,s.host_alive,s.clock_valid,(unsigned long)clock_sync_count);
    im_shell_printf("DESK desktop=%u pad=%u mode=%u bridge=%u source=%s action_rejects=%lu time_s=%lu\r\n",
        s.desktop,s.pad,s.pointer_mode,s.bridge_live,s.bridge_volume?"PC":"HUB",(unsigned long)action_rejects,
        (unsigned long)((s.clock_seconds+hub_clock_elapsed(&s,(uint32_t)(sampled_at/1000))/1000)%86400));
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
