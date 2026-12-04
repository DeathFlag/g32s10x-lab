#include "display.h"
#include "graphics_lab_clocks.h"
#include "graphics_lab_2d.h"
#include "scene.h"

#include "im_config.h"
#include "im_log.h"
#include "im_shell.h"
#include "os/os.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { BENCH_LIMIT=96, SIM_STEP_US=40000 };

static uint16_t captured[LAB_SHOT_WIDTH*LAB_SHOT_HEIGHT];
static DEFINE_MUTEX(render_lock);
static unsigned app_status;
static uint32_t draw_errors,simulation_last,simulation_accumulated;
static unsigned paused;
static int steering;
static uint32_t pose;

static void identity(void)
{
    im_shell_printf("GLAB identity=1.0.0 hash=%s width=%u height=%u lcd_hz=%u\n",
        LAB_IDENTITY,LAB_WIDTH,LAB_HEIGHT,(unsigned)CONFIG_LCD_TFT050_V30A05T_REFRESH_HZ);
}

static int draw_current(void)
{
    uint16_t *const pixels=lab_display_back();
    if(!pixels)return -1;
    lab_draw_stats_t statistics;
    const uint32_t start=lab_now_us();
    const int rc=lab_scene_draw(pixels,LAB_WIDTH,LAB_HEIGHT,lab_display_stride(),
                                pose,steering,paused,GRAPHICS3D_INCREMENTAL,&statistics);
    const uint32_t elapsed=lab_now_us()-start;
    if(rc){
        __atomic_add_fetch(&draw_errors,1U,__ATOMIC_RELAXED);
        lab_display_release();
        return rc;
    }
    return lab_display_present(elapsed);
}

static void update_pose(void)
{
    const uint32_t now=lab_now_us();
    if(!paused){
        const uint32_t elapsed=now-simulation_last;
        if(elapsed<=250000U)simulation_accumulated+=elapsed;
        const uint32_t steps=simulation_accumulated/SIM_STEP_US;
        simulation_accumulated-=steps*SIM_STEP_US;
        pose=(pose+steps)%36000u;
    }
    simulation_last=now;
}

static void renderer(void *arg)
{
    (void)arg;
    lab_scene_init();
    if(lab_display_init(true)){
        __atomic_store_n(&app_status,2U,__ATOMIC_RELEASE);
        IM_LOGE("GLAB display init failed");
        return;
    }
    os_mutex_lock(&render_lock);
    simulation_last=lab_now_us();
    identity();
    __atomic_store_n(&app_status,1U,__ATOMIC_RELEASE);
    os_mutex_unlock(&render_lock);
    for(;;){
        os_mutex_lock(&render_lock);
        lab_display_touch(&steering,&paused);
        update_pose();
        const int rc=draw_current();
        os_mutex_unlock(&render_lock);
        os_msleep(rc?40u:1u);
    }
}

static int by_duration(const void *a,const void *b)
{
    uint32_t left=*(const uint32_t *)a,right=*(const uint32_t *)b;
    return (left>right)-(left<right);
}

static unsigned number(const char *text,unsigned max)
{
    char *end;
    unsigned long value=strtoul(text,&end,10);
    return text==end || *end || value>max?max+1u:(unsigned)value;
}

static uint32_t checksum(uint32_t hash,const uint16_t *pixels,unsigned width,unsigned height,unsigned stride)
{
    for(unsigned y=0;y<height;y++){
        for(unsigned x=0;x<width;x++)hash=(hash^pixels[x])*16777619u;
        pixels+=stride;
    }
    return hash;
}

static int bench(const char *name,unsigned frames)
{
    if(!frames || frames>BENCH_LIMIT)return -1;
    const bool reference=strcmp(name,"ref")==0;
    if(!reference && strcmp(name,"opt")!=0)return -1;
    const int mode=reference?GRAPHICS3D_REFERENCE:GRAPHICS3D_INCREMENTAL;
    uint32_t samples[BENCH_LIMIT],geometry[BENCH_LIMIT],raster[BENCH_LIMIT],compose[BENCH_LIMIT];
    uint32_t total=0,triangles=0,pixels=0,hash=2166136261u;
    unsigned done=0;
    int rc=0;
    os_mutex_lock(&render_lock);
    const uint32_t stride=lab_display_stride();
    uint16_t *target=lab_display_wait_idle()?NULL:lab_display_back();
    lab_draw_stats_t stats;
    /* Warm the same path before collecting timings. */
    rc=target?lab_scene_draw(target,LAB_WIDTH,LAB_HEIGHT,stride,0,0,0,mode,&stats):-1;
    for(;!rc && done<frames;done++){
        const uint32_t start=lab_now_us();
        const uint32_t frame=37u+done*23u;
        const int steer=(int)((done*17u)%125u)-62;
        rc=lab_scene_draw(target,LAB_WIDTH,LAB_HEIGHT,stride,frame,steer,0,mode,&stats);
        const uint32_t elapsed=lab_now_us()-start;
        if(rc)break;
        samples[done]=elapsed;
        geometry[done]=stats.geometry_us;
        raster[done]=stats.raster_us;
        compose[done]=stats.compose_us;
        total+=elapsed;
        triangles+=stats.raster.submitted_triangles;
        pixels+=stats.raster.depth_passed_pixels;
        hash=checksum(hash,target,LAB_WIDTH,LAB_HEIGHT,stride);
    }
    if(target)lab_display_release();
    simulation_last=lab_now_us();
    os_mutex_unlock(&render_lock);
    qsort(samples,done,sizeof(samples[0]),by_duration);
    qsort(geometry,done,sizeof(geometry[0]),by_duration);
    qsort(raster,done,sizeof(raster[0]),by_duration);
    qsort(compose,done,sizeof(compose[0]),by_duration);
    const unsigned p95=done?(95u*done+99u)/100u-1u:0u;
    im_shell_printf("GLAB bench mode=%s samples=%u draw_p50_us=%u draw_p95_us=%u total_us=%u "
                    "compose_p50_us=%u geometry_p50_us=%u raster_p50_us=%u "
                    "triangles=%u pixels=%u hash=%08x rc=%d\n",name,done,
                    done?(unsigned)samples[done/2u]:0,done?(unsigned)samples[p95]:0,(unsigned)total,
                    done?(unsigned)compose[done/2u]:0,done?(unsigned)geometry[done/2u]:0,
                    done?(unsigned)raster[done/2u]:0,(unsigned)triangles,(unsigned)pixels,
                    (unsigned)hash,rc);
    return rc;
}

static int fps(unsigned ms)
{
    if(ms<250u || ms>30000u)return -1;
    uint32_t draws[LAB_DISPLAY_HISTORY],pans[LAB_DISPLAY_HISTORY];
    lab_display_state_t before,after;
    const uint32_t draw_errors_begin=__atomic_load_n(&draw_errors,__ATOMIC_RELAXED);
    lab_display_measure(&before,0,NULL,NULL,0);
    os_msleep(ms);
    const unsigned count=lab_display_measure(&after,before.presented,draws,pans,LAB_DISPLAY_HISTORY);
    qsort(draws,count,sizeof(draws[0]),by_duration);
    qsort(pans,count,sizeof(pans[0]),by_duration);
    const unsigned p95=count?(95u*count+99u)/100u-1u:0u;
    const unsigned errors=(unsigned)(after.errors-before.errors)+
        (unsigned)(__atomic_load_n(&draw_errors,__ATOMIC_RELAXED)-draw_errors_begin);
    im_shell_printf("GLAB fps elapsed_us=%u submitted=%u presented=%u scans=%u draw_p50_us=%u "
                    "draw_p95_us=%u present_p50_us=%u errors=%u\n",
                    (unsigned)(after.time_us-before.time_us),(unsigned)(after.submitted-before.submitted),
                    (unsigned)(after.presented-before.presented),(unsigned)(after.scans-before.scans),
                    count?(unsigned)draws[count/2u]:0,count?(unsigned)draws[p95]:0,
                    count?(unsigned)pans[count/2u]:0,errors);
    return errors?-1:0;
}

static int shot(void)
{
    static const char digits[]="0123456789abcdef";
    os_mutex_lock(&render_lock);
    const int rc=lab_display_wait_idle()?-1:lab_display_capture(captured);
    simulation_last=lab_now_us();
    os_mutex_unlock(&render_lock);
    if(rc)return rc;
    uint32_t hash=2166136261u;
    im_shell_printf("FRAME begin width=%u height=%u rgb=565\n",LAB_SHOT_WIDTH,LAB_SHOT_HEIGHT);
    for(unsigned y=0;y<LAB_SHOT_HEIGHT;y++){
        const uint16_t *row=captured+y*LAB_SHOT_WIDTH;
        for(unsigned x=0;x<LAB_SHOT_WIDTH;){
            const unsigned start=x,limit=x+64u<LAB_SHOT_WIDTH?x+64u:LAB_SHOT_WIDTH;
            char payload[64u*6u+1u];
            unsigned next=0;
            while(x<limit){
                unsigned run=1u;
                const uint16_t color=row[x];
                while(x+run<limit && row[x+run]==color)run++;
                payload[next++]=digits[(run>>4)&15u];
                payload[next++]=digits[run&15u];
                for(int shift=12;shift>=0;shift-=4)payload[next++]=digits[(color>>shift)&15u];
                for(unsigned n=0;n<run;n++)hash=(hash^color)*16777619u;
                x+=run;
            }
            payload[next]='\0';
            im_shell_printf("FRAME row=%u start=%u data=%s\n",y,start,payload);
        }
    }
    im_shell_printf("FRAME end checksum=%08x\n",(unsigned)hash);
    return 0;
}

static int shell_command(int argc,char **argv,void *context)
{
    (void)context;
    const char *sub=argc>1?argv[1]:"identity";
    if(strcmp(sub,"identity")==0){identity();return 0;}
    const unsigned ready=__atomic_load_n(&app_status,__ATOMIC_ACQUIRE);
    if(ready!=1u){im_shell_printf("GLAB unavailable display=%u\n",ready);return -1;}
    if(strcmp(sub,"fps")==0)return fps(argc>2?number(argv[2],30000):3000u);
    if(strcmp(sub,"bench")==0)return bench(argc>2?argv[2]:"opt",argc>3?number(argv[3],BENCH_LIMIT):24u);
    if(strcmp(sub,"shot")==0)return shot();
    if(strcmp(sub,"panel")==0){
        lab_display_state_t state;
        lab_display_measure(&state,0,NULL,NULL,0);
        im_shell_printf("GLAB panel hz=%u scans=%u submitted=%u presented=%u errors=%u "
                         "time_us=%u buffers=%u mode=%s fence=%s site_confirmed=%u site_fallback=%u last_site=%08x\n",
            (unsigned)CONFIG_LCD_TFT050_V30A05T_REFRESH_HZ,(unsigned)state.scans,
            (unsigned)state.submitted,(unsigned)state.presented,
            (unsigned)state.errors+(unsigned)__atomic_load_n(&draw_errors,__ATOMIC_RELAXED),
            (unsigned)state.time_us,state.buffers,state.asynchronous?"async":"sync",
            state.site_enabled?"site":"conservative",(unsigned)state.site_confirmed,
            (unsigned)state.site_fallback,(unsigned)state.last_site);
        return 0;
    }
    if(strcmp(sub,"clock")==0 || strcmp(sub,"bench2d")==0){
        os_mutex_lock(&render_lock);
        int rc=lab_display_wait_idle();
        if(!rc)rc=strcmp(sub,"clock")==0?graphics_lab_clock_command(argc-1,argv+1):
            graphics_lab_2d_command(argc-1,argv+1);
        simulation_last=lab_now_us();
        os_mutex_unlock(&render_lock);
        return rc;
    }
    if(strcmp(sub,"present")==0){
        int rc=0;
        os_mutex_lock(&render_lock);
        if(argc>2){
            const bool async=strcmp(argv[2],"async")==0;
            const bool site=strcmp(argv[2],"site")==0;
            if(async || strcmp(argv[2],"sync")==0)rc=lab_display_set_async(async);
            else if(site || strcmp(argv[2],"conservative")==0)rc=lab_display_set_site(site);
            else rc=-1;
        }
        lab_display_state_t state;
        lab_display_measure(&state,0,NULL,NULL,0);
        im_shell_printf("GLAB present mode=%s buffers=%u rc=%d fence=%s\n",
            state.asynchronous?"async":"sync",state.buffers,rc,
            state.site_enabled?"site":"conservative");
        simulation_last=lab_now_us();
        os_mutex_unlock(&render_lock);
        return rc;
    }
    if(strcmp(sub,"pose")==0 || strcmp(sub,"resume")==0){
        const unsigned frame=argc>2?number(argv[2],35999u):60u;
        if(frame>35999u)return -1;
        os_mutex_lock(&render_lock);
        int rc=lab_display_wait_idle();
        if(!rc && strcmp(sub,"pose")==0){
            pose=frame;
            paused=1;
            steering=0;
            simulation_accumulated=0;
            rc=draw_current();
            if(!rc)rc=lab_display_wait_idle();
        }else if(!rc){
            paused=0;
        }
        simulation_last=lab_now_us();
        im_shell_printf("GLAB pose frame=%u paused=%u rc=%d\n",(unsigned)pose,paused,rc);
        os_mutex_unlock(&render_lock);
        return rc;
    }
    im_shell_printf("usage: graphics_lab [identity|panel|bench ref|opt n|bench2d n|fps ms|shot|pose n|resume|present sync|async|site|conservative|clock profile]\n");
    return -1;
}

static const im_shell_command_t command={
    .name="graphics_lab",
    .usage="graphics_lab [identity|panel|bench|bench2d|fps|shot|pose|resume|present|clock]",
    .help="Rift Circuit graphics demonstration and measurement",
    .handler=shell_command,
    .user_ctx=NULL,
};

error_code_t im_shell_custom_commands_register(void)
{
    return im_shell_register_command(&command);
}

int main(void)
{
    os_mutex_init(&render_lock);
    IM_LOGI("graphics_lab: boot version=1.0.0 hash=%s",LAB_IDENTITY);
    return os_thread_create("graphics_lab",16384,renderer,NULL)?0:-1;
}
