#include "display.h"
#include "effects.h"
#include "graphics_lab_clocks.h"
#include "scene.h"
#include "squad_hud.h"
#include "squad_models.h"
#include "squad_students.h"
#include "squad_render.h"
#ifdef SQUAD_EXPERIMENTAL_CLOCKS
#include "squad_clocks.h"
#endif

#include "im_config.h"
#include "im_log.h"
#include "im_shell.h"
#include "os/os.h"

#include <stdlib.h>
#include <string.h>

enum { TICK_US = 1000000/SQUAD_STEP_HZ };
static DEFINE_MUTEX(render_lock);
static squad_sim_t sim;
static squad_render_stats_t profile;
static showcase_fx_stats_t glow;
static uint16_t captured[LAB_SHOT_WIDTH*LAB_SHOT_HEIGHT];
static uint32_t last, accrued, errors, rendered, transitions, orders, hardware_taps, tnpu_frames, cpu_frames;
static unsigned ready;
static uint32_t v0_frames, cpu_particle_frames;
static bool paused, touch_held, cpu_only;
static int clock_result;

uint32_t squad_now_us(void)
{
    return lab_now_us();
}

static void identity(void)
{
    im_shell_printf("GLAB identity=1.0.0 hash=%s width=%u height=%u lcd_hz=%u app=glassline clock_profile=%u\n",
        SQUAD_IDENTITY,SQUAD_WIDTH,SQUAD_HEIGHT,(unsigned)CONFIG_LCD_TFT050_V30A05T_REFRESH_HZ,
        (unsigned)SQUAD_CLOCK_PROFILE);
}

static void start_glow(const squad_light_t *lights,unsigned count,uint32_t frame)
{
    showcase_fx_light_t sources[SQUAD_LIGHTS];
    for (unsigned i=0;i<count;++i)
        sources[i]=(showcase_fx_light_t){lights[i].x,lights[i].y,lights[i].strength,lights[i].warm};
    showcase_fx_begin(sources,count,frame,cpu_only?SHOWCASE_FX_CPU:SHOWCASE_FX_ACCEL);
}

static void finish_glow(uint16_t *pixels,unsigned stride)
{
    showcase_fx_finish(pixels,stride,&glow);
    if (profile.light_count) {
        tnpu_frames+=glow.tnpu_completed!=0;
        cpu_frames+=glow.tnpu_completed==0;
    }
}

static int draw(void)
{
    uint16_t *pixels=lab_display_back();
    if (!pixels) return -1;
    const uint32_t start=squad_now_us();
    const int rc=squad_render(pixels,lab_display_stride(),&sim,&profile,start_glow,finish_glow,!cpu_only);
    if (rc) {
        lab_display_release();
        return rc;
    }
    v0_frames+=profile.v0_rendered;
    cpu_particle_frames+=profile.cpu_particles;
    ++rendered;
    return lab_display_present(squad_now_us()-start);
}

static bool tap(unsigned x,unsigned y)
{
    unsigned target;
    if (sim.phase==SQUAD_VICTORY || sim.phase==SQUAD_DEFEAT)
        return false;
    if (squad_hud_select(x,y,&target)) {
        sim.selected=(uint8_t)target;
        return true;
    }
    float goal_x,goal_z;
    if (!squad_screen_ground(&sim,x,y,&goal_x,&goal_z) ||
        !squad_sim_command(&sim,sim.selected,goal_x,goal_z))
        return false;
    ++orders;
    return true;
}

static void read_touch(void)
{
    unsigned x,y;
    bool released;
    for (unsigned i=0;i<16 && lab_display_touch_event(&x,&y,&released);++i) {
        if (released) {
            touch_held=false;
            continue;
        }
        if (!touch_held) {
            ++hardware_taps;
            (void)tap(x,y);
        }
        touch_held=true;
    }
}

static void update(void)
{
    const uint32_t now=squad_now_us();
    const uint32_t elapsed=now-last;
    last=now;
    if (paused) return;
    accrued+=elapsed<1000000U?elapsed:1000000U;
    while (accrued>=TICK_US) {
        const unsigned phase=sim.phase;
        accrued-=TICK_US;
        squad_sim_step(&sim);
        if (phase!=sim.phase) ++transitions;
    }
}

static void render_thread(void *arg)
{
    (void)arg;
#ifdef SQUAD_EXPERIMENTAL_CLOCKS
    clock_result=squad_clocks_apply();
#else
    if (SQUAD_CLOCK_PROFILE==1) {
        char *args[]={"clock","both-fast"};
        clock_result=graphics_lab_clock_command(2,args);
    }
#endif
    if (squad_students_init()) {
        __atomic_store_n(&ready,3U,__ATOMIC_RELEASE);
        IM_LOGE("SQUAD invalid student asset package");
        return;
    }
    const bool mpll_panel = SQUAD_CLOCK_PROFILE >= 2 && clock_result == 0;
    if (lab_display_init_clocked(true,mpll_panel)) {
        __atomic_store_n(&ready,2U,__ATOMIC_RELEASE);
        IM_LOGE("SQUAD display init failed");
        return;
    }
#ifdef SQUAD_EXPERIMENTAL_CLOCKS
    if (squad_clocks_validate_panel(mpll_panel))
        IM_LOGE("SQUAD LCD pixel clock validation failed");
#endif
    squad_sim_init(&sim);
    identity();
    last=squad_now_us();
    __atomic_store_n(&ready,1U,__ATOMIC_RELEASE);
    for (;;) {
        os_mutex_lock(&render_lock);
        read_touch();
        update();
        const int rc=draw();
        if (rc) __atomic_add_fetch(&errors,1U,__ATOMIC_RELAXED);
        os_mutex_unlock(&render_lock);
        os_msleep(rc?40U:1U);
    }
}

static int dump_frame(void)
{
    static const char digit[]="0123456789abcdef";
    os_mutex_lock(&render_lock);
    const int rc=lab_display_wait_idle()?-1:lab_display_capture(captured);
    last=squad_now_us();
    os_mutex_unlock(&render_lock);
    if (rc) return rc;
    uint32_t hash=2166136261U;
    im_shell_printf("FRAME begin width=%u height=%u rgb=565\n",LAB_SHOT_WIDTH,LAB_SHOT_HEIGHT);
    for (unsigned y=0;y<LAB_SHOT_HEIGHT;++y) {
        const uint16_t *row=captured+y*LAB_SHOT_WIDTH;
        for (unsigned x=0;x<LAB_SHOT_WIDTH;) {
            const unsigned first=x,limit=x+64U<LAB_SHOT_WIDTH?x+64U:LAB_SHOT_WIDTH;
            char out[64*6+1];
            unsigned next=0;
            while (x<limit) {
                unsigned run=1;
                const unsigned pixel=row[x];
                while (x+run<limit && row[x+run]==pixel) ++run;
                out[next++]=digit[(run>>4)&15U];
                out[next++]=digit[run&15U];
                for (int shift=12;shift>=0;shift-=4) out[next++]=digit[(pixel>>shift)&15U];
                for (unsigned i=0;i<run;++i) hash=(hash^pixel)*16777619U;
                x+=run;
            }
            out[next]=0;
            im_shell_printf("FRAME row=%u start=%u data=%s\n",y,first,out);
        }
    }
    im_shell_printf("FRAME end checksum=%08x\n",(unsigned)hash);
    return 0;
}

static int by_time(const void *p,const void *q)
{
    const uint32_t a=*(const uint32_t *)p,b=*(const uint32_t *)q;
    return (a>b)-(a<b);
}

static int measure(unsigned ms)
{
    if (ms<250 || ms>30000) return -1;
    uint32_t draws[LAB_DISPLAY_HISTORY],pans[LAB_DISPLAY_HISTORY];
    lab_display_state_t before,after;
    const uint32_t old_errors=__atomic_load_n(&errors,__ATOMIC_RELAXED);
    lab_display_measure(&before,0,NULL,NULL,0);
    os_msleep(ms);
    const unsigned n=lab_display_measure(&after,before.presented,draws,pans,LAB_DISPLAY_HISTORY);
    qsort(draws,n,sizeof(draws[0]),by_time);
    qsort(pans,n,sizeof(pans[0]),by_time);
    const uint32_t new_errors=after.errors-before.errors+
        __atomic_load_n(&errors,__ATOMIC_RELAXED)-old_errors;
    const unsigned p95=n?(n*95U+99U)/100U-1U:0U;
    im_shell_printf("GLAB fps elapsed_us=%u submitted=%u presented=%u scans=%u draw_p50_us=%u "
        "draw_p95_us=%u present_p50_us=%u errors=%u\n",
        (unsigned)(after.time_us-before.time_us),(unsigned)(after.submitted-before.submitted),
        (unsigned)(after.presented-before.presented),(unsigned)(after.scans-before.scans),
        n?(unsigned)draws[n/2]:0,n?(unsigned)draws[p95]:0,n?(unsigned)pans[n/2]:0,(unsigned)new_errors);
    return new_errors?-1:0;
}

static int panel(bool check)
{
    if (check) {
        lab_display_probe_t p={0};
        const int rc=lab_display_probe(&p);
        im_shell_printf("GLAB screen op=check host_power=%u video=%u hline=%u phy=%08x "
            "int0=%08x int1=%08x rc=%d\n",(unsigned)p.host_power,(unsigned)p.video_mode,
            (unsigned)p.hline,(unsigned)p.phy,(unsigned)p.int0,(unsigned)p.int1,rc);
        return rc;
    }
    lab_display_state_t state;
    lab_display_measure(&state,0,NULL,NULL,0);
    im_shell_printf("GLAB panel hz=%u scans=%u submitted=%u presented=%u errors=%u time_us=%u "
        "buffers=%u mode=%s fence=%s site_confirmed=%u site_fallback=%u last_site=%08x\n",
        (unsigned)CONFIG_LCD_TFT050_V30A05T_REFRESH_HZ,(unsigned)state.scans,
        (unsigned)state.submitted,(unsigned)state.presented,(unsigned)(state.errors+errors),
        (unsigned)state.time_us,state.buffers,state.asynchronous?"async":"sync",
        state.site_enabled?"site":"conservative",(unsigned)state.site_confirmed,
        (unsigned)state.site_fallback,(unsigned)state.last_site);
    return 0;
}

static void print_status(void)
{
    const squad_actor_t *a=&sim.allies[sim.selected];
    const squad_order_t *ord=&sim.orders[sim.selected];
    im_shell_printf("SQUAD frame=%u cycle=%u wave=%u phase=%u phase_ticks=%u camera_q8=%u fade=%u "
        "selected=%u x_mm=%d z_mm=%d order_x_mm=%d order_z_mm=%d order_hold=%u orders=%u "
        "touches=%u transitions=%u rendered=%u paused=%u clock_rc=%d\n",
        (unsigned)sim.frame,(unsigned)sim.cycle,(unsigned)sim.wave,(unsigned)sim.phase,
        (unsigned)sim.phase_ticks,(unsigned)(sim.camera.chase*255.f),(unsigned)sim.fade,
        (unsigned)sim.selected,(int)(a->x*1000.f),(int)(a->z*1000.f),
        (int)(ord->x*1000.f),(int)(ord->z*1000.f),(unsigned)ord->hold,(unsigned)orders,
        (unsigned)hardware_taps,(unsigned)transitions,(unsigned)rendered,paused,clock_result);
    im_shell_printf("SQUAD render background_us=%u arena_us=%u actors_us=%u effects_us=%u hud_us=%u "
        "triangles=%u pixels=%u tnpu_frames=%u cpu_fx_frames=%u fx_submit_us=%u "
        "fx_collect_us=%u fx_composite_us=%u\n",(unsigned)profile.background_us,
        (unsigned)profile.arena_us,(unsigned)profile.actors_us,(unsigned)profile.effects_us,
        (unsigned)profile.hud_us,(unsigned)profile.raster.rasterized_triangles,
        (unsigned)profile.raster.depth_passed_pixels,(unsigned)tnpu_frames,(unsigned)cpu_frames,
        (unsigned)glow.submit_us,(unsigned)glow.collect_us,(unsigned)glow.composite_us);
    im_shell_printf("SQUAD particles v0_frames=%u reference_frames=%u submit_us=%u ready_us=%u worker_cycles=%u\n",
        (unsigned)v0_frames,(unsigned)cpu_particle_frames,(unsigned)profile.particle_timing.submit_us,
        (unsigned)profile.particle_timing.ready_us,(unsigned)profile.particle_timing.worker_cycles);
}

static unsigned parse(const char *arg,unsigned max)
{
    char *end;
    const unsigned long num=strtoul(arg,&end,10);
    return *arg && !*end && num<=max ? (unsigned)num:max+1;
}

static int shell(int argc,char **argv,void *context)
{
    (void)context;
    const char *sub=argc>1?argv[1]:"identity";
    if (!strcmp(sub,"identity")) { identity();return 0; }
    if (__atomic_load_n(&ready,__ATOMIC_ACQUIRE)!=1U) {
        im_shell_printf("GLAB unavailable display=%u clock_rc=%d\n",ready,clock_result);
        return -1;
    }
    if (!strcmp(sub,"fps")) return measure(argc==3?parse(argv[2],30000):3000U);
    if (!strcmp(sub,"shot")) return dump_frame();
    if (!strcmp(sub,"panel")) return panel(argc==3 && !strcmp(argv[2],"check"));
    int rc=0;
    os_mutex_lock(&render_lock);
    if (!strcmp(sub,"status")) print_status();
    else if (!strcmp(sub,"resume")) {
        if (paused) last=squad_now_us();
        paused=false;
    }
    else if (!strcmp(sub,"pause")) paused=true;
    else if (!strcmp(sub,"present") && argc==3) {
        if (strcmp(argv[2],"sync") && strcmp(argv[2],"async")) rc=-1;
        else rc=lab_display_set_async(!strcmp(argv[2],"async"));
        im_shell_printf("SQUAD present mode=%s rc=%d\n",argv[2],rc);
    }
    else if (!strcmp(sub,"pose") && argc==3) {
        const unsigned tick=parse(argv[2],2000);
        if (tick>2000) rc=-1;
        else {
            paused=true;
            accrued=0;
            squad_sim_init(&sim);
            for (unsigned i=0;i<tick;++i) squad_sim_step(&sim);
            rc=draw();
            if (!rc) rc=lab_display_wait_idle();
            im_shell_printf("GLAB pose frame=%u paused=1 rc=%d\n",tick,rc);
        }
    } else if (!strcmp(sub,"tap") && argc==4) {
        rc=tap(parse(argv[2],SQUAD_WIDTH-1),parse(argv[3],SQUAD_HEIGHT-1))?0:-1;
        im_shell_printf("SQUAD tap x=%s y=%s selected=%u rc=%d\n",
            argv[2],argv[3],(unsigned)sim.selected,rc);
    } else if (!strcmp(sub,"engines")) {
        if (argc==3 && !strcmp(argv[2],"cpu")) cpu_only=true;
        else if (argc==3 && !strcmp(argv[2],"auto")) cpu_only=false;
        else if (argc!=2) rc=-1;
        im_shell_printf("SQUAD engines mode=%s tnpu_frames=%u cpu_frames=%u rc=%d\n",
            cpu_only?"cpu":"auto",(unsigned)tnpu_frames,(unsigned)cpu_frames,rc);
    } else if (!strcmp(sub,"clock") && argc==2) {
#ifdef SQUAD_EXPERIMENTAL_CLOCKS
        squad_clock_status_t clock={0};
        rc=squad_clocks_read(&clock);
        im_shell_printf("GLAB clock active=%s v1_hz=%u l2_hz=%u v0_hz=%u psram_hz=%u "
            "h1_hz=%u h2_hz=%u pclk_hz=%u sfc_hz=%u apll_hz=%u mpll_hz=%u lcd_hz=%u "
            "lcd_mpll=%u apply_rc=%d rollback_rc=%d rc=%d\n",clock.name,
            (unsigned)clock.v1_hz,(unsigned)clock.l2_hz,(unsigned)clock.v0_hz,
            (unsigned)clock.psram_hz,(unsigned)clock.h1_hz,(unsigned)clock.h2_hz,
            (unsigned)clock.pclk_hz,(unsigned)clock.sfc_hz,(unsigned)clock.apll_hz,
            (unsigned)clock.mpll_hz,(unsigned)clock.lcd_hz,clock.lcd_mpll,clock.apply_rc,
            clock.rollback_rc,rc);
#else
        rc=graphics_lab_clock_command(1,argv+1);
#endif
    } else {
        im_shell_printf("graphics_squad [identity|status|fps ms|panel check|shot|pose tick|tap x y|"
            "pause|resume|engines auto|cpu|clock]\n");
        rc=-1;
    }
    os_mutex_unlock(&render_lock);
    return rc;
}

static const im_shell_command_t command={
    .name="graphics_squad",.usage="graphics_squad [status|fps|shot|tap|pause|resume]",
    .help="Glassline Operations live graphics demonstration",.handler=shell,.user_ctx=NULL
};
static const im_shell_command_t compatibility={
    .name="graphics_lab",.usage="graphics_lab [identity|panel|fps|shot]",
    .help="Glassline display diagnostics",.handler=shell,.user_ctx=NULL
};

error_code_t im_shell_custom_commands_register(void)
{
    const error_code_t rc=im_shell_register_command(&command);
    return rc==IM_OK?im_shell_register_command(&compatibility):rc;
}

int main(void)
{
    os_mutex_init(&render_lock);
    IM_LOGI("graphics_squad: boot hash=%s",SQUAD_IDENTITY);
    return os_thread_create("graphics_squad",24576,render_thread,NULL)?0:-1;
}
