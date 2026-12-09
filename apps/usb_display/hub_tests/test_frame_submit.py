"""Extract and execute the production DPU submit function with hardware mocks."""
from pathlib import Path
import re
import subprocess
import tempfile

def run(sdk):
    source=(sdk/'code/middleware/fb/src/fb_dpu_g32s10.c').read_text()
    function=re.search(r'^static error_code_t fb_dpu_pan_display\([^;]*?\)\n\{.*?^\}',source,re.M|re.S).group()
    if 'eod_generation' in function:
        from test_frame_submit_generation import run as test_generation
        test_generation(function)
        return
    mocks=r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
typedef int error_code_t;
typedef struct {int unused;} fb_layer_config_t;
typedef struct {int interface;} panel_t;
typedef struct {void *dpux;bool is_enabled,user_config_enabled,frame_in_flight;
    unsigned last_irq_status;panel_t *panel;fb_layer_config_t user_config;
    struct {unsigned width,height,frame_count;} info;} fb_dpu_state_t;
typedef struct {void *user_ctx;} fb_device_t;
#define IM_OK 0
#define IM_ERR_NOT_READY -1
#define LCD_PANEL_IF_SLCD 2
#define DPU_IRQ_MASK_ALL 0xffff
#define IM_CHECK_SCOPE_STATE 0
#define IM_PARAM_CHECK(x) assert(x)
#define IM_STATE_CHECK_RETURN(scope,condition,error) do{if(!(condition))return error;}while(0)
static int waits,configs,commits,wait_error,commit_error;
static void fb_dpu_make_internal_layer(fb_dpu_state_t *s,uint32_t i,fb_layer_config_t *l){(void)s;(void)i;(void)l;}
static void fb_dpu_clean_memory_layer(fb_layer_config_t *l){(void)l;}
static int fb_dpu_wait_frame_end(fb_dpu_state_t *s){(void)s;waits++;return wait_error;}
static int hal_dpu_clear_irq_status(void *d,unsigned m){(void)d;(void)m;assert(waits>0);return 0;}
static int hal_dpu_config_frame(void *d,fb_layer_config_t *l,unsigned w,unsigned h,bool stop,bool irq){
    (void)d;(void)l;(void)w;(void)h;(void)stop;(void)irq;assert(waits>0);configs++;return 0;}
static int hal_dpu_commit_frame(void *d){(void)d;commits++;return commit_error;}
static void os_enter_critical(void){}
static void os_exit_critical(void){}
'''
    main=r'''
int main(void){
    panel_t panel={3};fb_dpu_state_t state={.is_enabled=true,.user_config_enabled=true,.panel=&panel};
    fb_device_t dev={&state};
    for(int mode=2;mode<=3;mode++){
        panel.interface=mode;waits=configs=commits=0;wait_error=-7;
        assert(fb_dpu_pan_display(&dev,0)==-7);assert(waits==1&&configs==0&&commits==0);
        wait_error=0;waits=0;assert(fb_dpu_pan_display(&dev,0)==0);
        assert(configs==1&&commits==1&&state.frame_in_flight);
#ifdef CONFIG_MIDDLEWARE_FB_DPU_NONBLOCK
        assert(waits==1);
#else
        assert(waits==(mode==2?1:2));
#endif
        commit_error=-8;assert(fb_dpu_pan_display(&dev,0)==-8);assert(!state.frame_in_flight);commit_error=0;
    }
    return 0;
}
'''
    with tempfile.TemporaryDirectory() as d:
        p=Path(d)/'submit.c';p.write_text(mocks+function+main)
        for nonblock in (True,False):
            cmd=['gcc','-std=c11','-Wall','-Wextra','-Werror','-fsanitize=undefined',str(p),'-o',str(Path(d)/'test')]
            if nonblock:cmd.append('-DCONFIG_MIDDLEWARE_FB_DPU_NONBLOCK')
            subprocess.run(cmd,check=True);subprocess.run([str(Path(d)/'test')],check=True)
    print('DPU: SLCD/DSI wait before descriptor changes, timeout abort, commit failure, blocking/nonblocking PASS')
