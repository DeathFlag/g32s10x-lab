"""Exercise the SDK generation-counter DPU driver with deterministic IRQ mocks."""
import subprocess
import tempfile
from pathlib import Path


def run(function):
    mock=r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
typedef int error_code_t;
typedef enum {FB_LAYER_SOURCE_MEMORY,FB_LAYER_SOURCE_IPU} fb_layer_source_t;
typedef struct {int unused;} fb_layer_config_t;
typedef struct {int interface;} panel_t;
typedef struct {void *dpux;bool is_open,is_enabled,user_config_enabled,frame_in_flight;
    int cfg_lock,submit_lock,done_cond;fb_layer_source_t input_source;
    uint64_t eod_generation;unsigned last_irq_status;panel_t *panel;fb_layer_config_t user_config;
    struct {void *fb_mem;unsigned width,height,frame_count;} info;} fb_dpu_state_t;
typedef struct {void *user_ctx;} fb_device_t;
#define IM_OK 0
#define IM_ERR_NOT_READY -1
#define IM_ERR_TIMEOUT -2
#define LCD_PANEL_IF_SLCD 2
#define DPU_IRQ_MASK_ALL 0xffff
#define FB_DPU_SLCD_DRAIN_US 1000
#define FB_DPU_PAN_WAIT_MS 5
#define IM_CHECK_SCOPE_STATE 0
#define IM_LOGE(...) ((void)0)
#define IM_PARAM_CHECK(x) assert(x)
#define IM_STATE_CHECK_RETURN(scope,condition,error) do{if(!(condition))return error;}while(0)
static fb_dpu_state_t *active;
static unsigned commits,configs,retired,drains,critical;
static int wait_error,commit_error,alloc_error,locks;
static bool signal_irq=true;
static uint64_t now;
static void os_mutex_lock(int *lock){assert(!*lock);*lock=1;locks++;}
static void os_mutex_unlock(int *lock){assert(*lock);*lock=0;locks--;}
static void os_enter_critical(void){critical++;}
static void os_exit_critical(void){assert(critical);critical--;}
static uint64_t sys_time_get_us(void){now+=100;return now;}
static void sys_time_delay_us(unsigned us){now+=us;if(signal_irq)active->eod_generation++;}
static int os_critical_thread_cond_wait_timeout(int *c,unsigned ms){(void)c;(void)ms;assert(critical);if(signal_irq)active->eod_generation++;now+=1000;return 0;}
static int fb_dpu_alloc_mem(fb_dpu_state_t *s){(void)s;return alloc_error;}
static void fb_dpu_make_internal_layer(fb_dpu_state_t *s,uint32_t i,fb_layer_config_t *l){(void)s;(void)i;(void)l;}
static void fb_dpu_clean_memory_layer(fb_layer_config_t *l){(void)l;}
static int fb_dpu_retire_frame(fb_dpu_state_t *s){(void)s;retired++;return wait_error;}
static int hal_dpu_wait_slcd_idle(void *d,unsigned us){(void)d;(void)us;drains++;return wait_error;}
static int hal_dpu_clear_irq_status(void *d,unsigned m){(void)d;(void)m;return 0;}
static int hal_dpu_config_frame(void *d,fb_layer_config_t *l,unsigned w,unsigned h,bool stop,bool irq){
    (void)d;(void)l;(void)w;(void)h;(void)stop;(void)irq;configs++;return 0;}
static int hal_dpu_commit_frame(void *d){(void)d;assert(active->frame_in_flight);commits++;return commit_error;}
'''
    main=r'''
int main(void){
    panel_t panel={3};fb_dpu_state_t state={.is_open=true,.is_enabled=true,.user_config_enabled=true,.panel=&panel};
    fb_device_t device={&state};active=&state;
    for(int mode=2;mode<=3;mode++){
        panel.interface=mode;wait_error=0;commit_error=0;signal_irq=true;
        assert(fb_dpu_pan_display(&device,0)==0&&locks==0&&critical==0);
        assert(commits==configs);
        commit_error=-8;assert(fb_dpu_pan_display(&device,0)==-8&&!state.frame_in_flight&&locks==0);
        commit_error=0;signal_irq=false;assert(fb_dpu_pan_display(&device,0)==IM_ERR_TIMEOUT&&locks==0);
        state.is_enabled=false;assert(fb_dpu_pan_display(&device,0)==IM_ERR_NOT_READY&&locks==0);state.is_enabled=true;
    }
    panel.interface=2;signal_irq=true;wait_error=-7;unsigned before=commits;
    assert(fb_dpu_pan_display(&device,0)==-7&&commits==before&&locks==0);
    wait_error=0;panel.interface=3;state.input_source=FB_LAYER_SOURCE_IPU;
    assert(fb_dpu_pan_display(&device,0)==0&&commits==before&&locks==0);
    state.input_source=FB_LAYER_SOURCE_MEMORY;state.user_config_enabled=false;alloc_error=-9;
    assert(fb_dpu_pan_display(&device,0)==-9&&locks==0);
    assert(retired&&drains);
    puts("DPU submit PASS: generation IRQ, TFT/SLCD/IPU, timeout/error paths, precommit ownership and lock release");
}
'''
    with tempfile.TemporaryDirectory() as directory:
        source=Path(directory)/'submit.c'
        source.write_text(mock+function+main)
        executable=source.with_suffix('')
        subprocess.run(['gcc','-std=c11','-Wall','-Wextra','-Werror','-fsanitize=undefined',str(source),'-o',str(executable)],check=True)
        subprocess.run([str(executable)],check=True,timeout=5)
