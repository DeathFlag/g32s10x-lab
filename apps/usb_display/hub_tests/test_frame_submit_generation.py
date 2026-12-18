"""Exercise the SDK generation-counter DPU driver with deterministic IRQ mocks."""
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import uuid


def _mask_c(source):
    """Blank comments and literals so symbol checks only see real code."""
    chars = list(source)
    i = 0
    n = len(source)
    state = "code"
    while i < n:
        c = source[i]
        if state == "code":
            if c == "/" and i + 1 < n and source[i + 1] == "/":
                chars[i] = chars[i + 1] = " "
                i += 2
                state = "line"
                continue
            if c == "/" and i + 1 < n and source[i + 1] == "*":
                chars[i] = chars[i + 1] = " "
                i += 2
                state = "block"
                continue
            if c in ('"', "'"):
                chars[i] = " "
                state = "string" if c == '"' else "char"
        elif state == "line":
            if c == "\n":
                state = "code"
            else:
                chars[i] = " "
        elif state == "block":
            if c == "*" and i + 1 < n and source[i + 1] == "/":
                chars[i] = chars[i + 1] = " "
                i += 2
                state = "code"
                continue
            if c != "\n":
                chars[i] = " "
        else:  # string or character literal
            if c == "\\" and i + 1 < n:
                chars[i] = " "
                if source[i + 1] != "\n":
                    chars[i + 1] = " "
                i += 2
                continue
            if (state == "string" and c == '"') or (state == "char" and c == "'"):
                chars[i] = " "
                state = "code"
            elif c != "\n":
                chars[i] = " "
        i += 1
    return "".join(chars)


def _uses(code, name):
    return re.search(r"\b" + re.escape(name) + r"\b", code) is not None


def uses_generation_api(function):
    code = _mask_c(function)
    return any(
        _uses(code, name)
        for name in ("eod_generation", "done_waiter", "os_thread_waiter_wait_until")
    )


def _make_temp_dir():
    path = Path(tempfile.gettempdir()) / ("fb_dpu_generation_" + uuid.uuid4().hex)
    path.mkdir()
    return path


def run(function):
    code = _mask_c(function)
    defines = []
    feature = {
        "sys_time_get_us": "TEST_NEED_SYS_TIME_GET_US",
        "sys_time_delay_us": "TEST_NEED_SYS_DELAY",
        "os_critical_thread_cond_wait_timeout": "TEST_NEED_COND_WAIT",
        "os_thread_waiter_wait_until": "TEST_NEED_WAIT_UNTIL",
        "fb_dpu_alloc_mem": "TEST_NEED_ALLOC_MEM",
        "fb_dpu_make_internal_layer": "TEST_NEED_MAKE_LAYER",
        "fb_dpu_clean_memory_layer": "TEST_NEED_CLEAN_LAYER",
        "fb_dpu_retire_frame": "TEST_NEED_RETIRE",
        "hal_dpu_wait_slcd_idle": "TEST_NEED_SLCD_DRAIN",
        "hal_dpu_clear_irq_status": "TEST_NEED_CLEAR_IRQ",
        "hal_dpu_config_frame": "TEST_NEED_CONFIG",
        "hal_dpu_commit_frame": "TEST_NEED_COMMIT",
        "os_mutex_lock": "TEST_NEED_MUTEX",
        "os_mutex_unlock": "TEST_NEED_MUTEX",
        "os_enter_critical": "TEST_NEED_CRITICAL",
        "os_exit_critical": "TEST_NEED_CRITICAL",
    }
    for symbol, macro in feature.items():
        if _uses(code, symbol) and f"#define {macro}" not in defines:
            defines.append(f"#define {macro} 1")
    if any(
        _uses(code, symbol)
        for symbol in (
            "sys_time_get_us",
            "sys_time_delay_us",
            "os_critical_thread_cond_wait_timeout",
            "os_thread_waiter_wait_until",
        )
    ):
        defines.append("#define TEST_NEED_NOW 1")
    prefix = "\n".join(defines) + r'''
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
typedef int error_code_t;
typedef int os_thread_waiter_t;
typedef enum {FB_LAYER_SOURCE_MEMORY,FB_LAYER_SOURCE_IPU} fb_layer_source_t;
typedef struct {int unused;} fb_layer_config_t;
typedef struct {int interface;} panel_t;
typedef struct {void *dpux;bool is_open,is_enabled,user_config_enabled,frame_in_flight;
    int cfg_lock,submit_lock,done_cond;fb_layer_source_t input_source;
    uint64_t eod_generation;os_thread_waiter_t done_waiter;unsigned last_irq_status;panel_t *panel;
    fb_layer_config_t user_config;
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
static bool irq_consumed;
#ifdef TEST_NEED_NOW
static uint64_t now;
#endif
#ifdef TEST_NEED_MUTEX
static void os_mutex_lock(int *lock){assert(!*lock);*lock=1;locks++;}
static void os_mutex_unlock(int *lock){assert(*lock);*lock=0;locks--;}
#endif
#ifdef TEST_NEED_CRITICAL
static void os_enter_critical(void){critical++;}
static void os_exit_critical(void){assert(critical);critical--;}
#endif
#ifdef TEST_NEED_SYS_TIME_GET_US
static uint64_t sys_time_get_us(void){now+=100;return now;}
#endif
#ifdef TEST_NEED_SYS_DELAY
static int delay_calls;
static void sys_time_delay_us(unsigned us){
    assert(++delay_calls<1000);
    now+=us;
    if(signal_irq && !irq_consumed){irq_consumed=true;active->eod_generation++;}
}
#endif
#ifdef TEST_NEED_COND_WAIT
static int cond_calls;
static int os_critical_thread_cond_wait_timeout(int *c,unsigned ms){
    (void)c;(void)ms;assert(critical);assert(++cond_calls<100);
    now+=1000;
    if(signal_irq && !irq_consumed){irq_consumed=true;active->eod_generation++;}
    return 0;
}
#endif
#ifdef TEST_NEED_WAIT_UNTIL
typedef enum {WAIT_SIGNAL,WAIT_TIMEOUT_ZERO,WAIT_TIMEOUT_ERROR,WAIT_STALE,WAIT_SPURIOUS,WAIT_NEW_GEN_ERROR} wait_kind_t;
static wait_kind_t wait_kind=WAIT_SIGNAL;
static int wait_until_calls,wait_until_error=-5;
static int os_thread_waiter_wait_until(os_thread_waiter_t *waiter,uint64_t deadline_us){
    assert(active!=NULL);
    assert(waiter==&active->done_waiter);
    assert(active->submit_lock==1);
    assert(critical==0);
    assert(++wait_until_calls<16);
    switch(wait_kind){
    case WAIT_SIGNAL:
        if(signal_irq && !irq_consumed){irq_consumed=true;active->eod_generation++;}
        if(now<deadline_us)now+=1;else now=deadline_us;
        return 0;
    case WAIT_TIMEOUT_ZERO:
        if(now<deadline_us)now=deadline_us+1;else now+=1;
        return 0;
    case WAIT_TIMEOUT_ERROR:
        if(now<deadline_us)now=deadline_us+1;else now+=1;
        return wait_until_error;
    case WAIT_STALE:
        if(now<deadline_us)now=deadline_us+1;else now+=1;
        return 0;
    case WAIT_SPURIOUS:
        if(wait_until_calls==1){now+=1;return 0;}
        if(now<deadline_us)now=deadline_us+1;else now+=1;
        return 0;
    case WAIT_NEW_GEN_ERROR:
        if(now<deadline_us)now=deadline_us+1;else now+=1;
        active->eod_generation++;
        return wait_until_error;
    }
    return 0;
}
#endif
#ifdef TEST_NEED_ALLOC_MEM
static int fb_dpu_alloc_mem(fb_dpu_state_t *s){(void)s;return alloc_error;}
#endif
#ifdef TEST_NEED_MAKE_LAYER
static void fb_dpu_make_internal_layer(fb_dpu_state_t *s,uint32_t i,fb_layer_config_t *l){(void)s;(void)i;(void)l;}
#endif
#ifdef TEST_NEED_CLEAN_LAYER
static void fb_dpu_clean_memory_layer(fb_layer_config_t *l){(void)l;}
#endif
#ifdef TEST_NEED_RETIRE
static int fb_dpu_retire_frame(fb_dpu_state_t *s){(void)s;retired++;return wait_error;}
#endif
#ifdef TEST_NEED_SLCD_DRAIN
static int hal_dpu_wait_slcd_idle(void *d,unsigned us){(void)d;(void)us;drains++;return wait_error;}
#endif
#ifdef TEST_NEED_CLEAR_IRQ
static int hal_dpu_clear_irq_status(void *d,unsigned m){(void)d;(void)m;return 0;}
#endif
#ifdef TEST_NEED_CONFIG
static int hal_dpu_config_frame(void *d,fb_layer_config_t *l,unsigned w,unsigned h,bool stop,bool irq){
    (void)d;(void)l;(void)w;(void)h;(void)stop;(void)irq;configs++;return 0;}
#endif
#ifdef TEST_NEED_COMMIT
static int hal_dpu_commit_frame(void *d){(void)d;assert(active->frame_in_flight);commits++;return commit_error;}
#endif
'''
    suffix = r'''
static error_code_t fb_dpu_pan_display(fb_device_t *dev,uint32_t frame_index);
static int pan(fb_device_t *dev,uint32_t frame_index){
#ifdef TEST_NEED_SYS_DELAY
    delay_calls=0;
#endif
#ifdef TEST_NEED_COND_WAIT
    cond_calls=0;
#endif
#ifdef TEST_NEED_WAIT_UNTIL
    wait_until_calls=0;
#endif
    irq_consumed=false;
    return fb_dpu_pan_display(dev,frame_index);
}
int main(void){
    panel_t panel={3};fb_dpu_state_t state={.is_open=true,.is_enabled=true,.user_config_enabled=true,.panel=&panel};
    fb_device_t device={&state};active=&state;irq_consumed=false;
    for(int mode=2;mode<=3;mode++){
        panel.interface=mode;wait_error=0;commit_error=0;signal_irq=true;
#ifdef TEST_NEED_WAIT_UNTIL
        wait_kind=WAIT_SIGNAL;wait_until_calls=0;
#endif
        assert(pan(&device,0)==0&&locks==0&&critical==0);
        assert(commits==configs);
        assert(state.submit_lock==0&&state.cfg_lock==0);
        commit_error=-8;assert(pan(&device,0)==-8&&!state.frame_in_flight&&locks==0);
        assert(state.submit_lock==0&&state.cfg_lock==0&&critical==0);
        commit_error=0;signal_irq=false;
#ifdef TEST_NEED_WAIT_UNTIL
        wait_kind=WAIT_TIMEOUT_ZERO;wait_until_calls=0;
#endif
        assert(pan(&device,0)==IM_ERR_TIMEOUT&&locks==0);
        assert(state.submit_lock==0&&state.cfg_lock==0&&critical==0);
        state.is_enabled=false;assert(pan(&device,0)==IM_ERR_NOT_READY&&locks==0);state.is_enabled=true;
    }
    panel.interface=2;signal_irq=true;wait_error=-7;unsigned before=commits;
#ifdef TEST_NEED_WAIT_UNTIL
    wait_kind=WAIT_SIGNAL;wait_until_calls=0;
#endif
    assert(pan(&device,0)==-7&&commits==before&&locks==0);
    assert(state.submit_lock==0&&state.cfg_lock==0&&critical==0);
    wait_error=0;panel.interface=3;state.input_source=FB_LAYER_SOURCE_IPU;
#ifdef TEST_NEED_WAIT_UNTIL
    wait_kind=WAIT_SIGNAL;wait_until_calls=0;
#endif
    assert(pan(&device,0)==0&&commits==before&&locks==0);
    state.input_source=FB_LAYER_SOURCE_MEMORY;state.user_config_enabled=false;alloc_error=-9;
#ifdef TEST_NEED_WAIT_UNTIL
    wait_kind=WAIT_SIGNAL;wait_until_calls=0;
#endif
    assert(pan(&device,0)==-9&&locks==0);
    assert(retired&&drains);

    state.is_enabled=true;state.is_open=true;state.user_config_enabled=true;
    state.input_source=FB_LAYER_SOURCE_MEMORY;wait_error=0;commit_error=0;alloc_error=0;
    unsigned before_wrap;

    /* EOD generation wrap at 0xffffffffffffffff for EOD-capable modes. */
    signal_irq=true;
    for(int mode=2;mode<=3;mode++){
        panel.interface=mode;state.frame_in_flight=false;state.eod_generation=UINT64_MAX;
#ifdef TEST_NEED_WAIT_UNTIL
        wait_kind=WAIT_SIGNAL;wait_until_calls=0;
#endif
        before_wrap=commits;
        assert(pan(&device,0)==0);
        assert(state.eod_generation==0);
        assert(commits==before_wrap+1&&locks==0&&critical==0);
        assert(state.submit_lock==0&&state.cfg_lock==0);
#ifdef TEST_NEED_WAIT_UNTIL
        if(mode==2)assert(wait_until_calls==1);
#endif
    }

    /* Expired wake without a new EOD must time out and release locks. */
    panel.interface=2;signal_irq=false;state.frame_in_flight=false;state.eod_generation=7;
    before_wrap=commits;
#ifdef TEST_NEED_WAIT_UNTIL
    wait_kind=WAIT_STALE;wait_until_calls=0;
#endif
    assert(pan(&device,0)==IM_ERR_TIMEOUT);
    assert(state.eod_generation==7&&commits==before_wrap+1&&locks==0&&critical==0);
    assert(state.submit_lock==0&&state.cfg_lock==0);
#ifdef TEST_NEED_WAIT_UNTIL
    assert(wait_until_calls==1);
#endif

    /* No interrupt: a zero wait result at the deadline still times out. */
    state.frame_in_flight=false;state.eod_generation=7;before_wrap=commits;
#ifdef TEST_NEED_WAIT_UNTIL
    wait_kind=WAIT_TIMEOUT_ZERO;wait_until_calls=0;
#endif
    assert(pan(&device,0)==IM_ERR_TIMEOUT);
    assert(state.eod_generation==7&&commits==before_wrap+1&&locks==0&&critical==0);
    assert(state.submit_lock==0&&state.cfg_lock==0);
#ifdef TEST_NEED_WAIT_UNTIL
    assert(wait_until_calls==1);
#endif

#ifdef TEST_NEED_WAIT_UNTIL
    /* Early spurious wake without a new EOD must re-wait and then time out. */
    signal_irq=false;state.frame_in_flight=false;state.eod_generation=7;before_wrap=commits;
    wait_kind=WAIT_SPURIOUS;wait_until_calls=0;
    assert(pan(&device,0)==IM_ERR_TIMEOUT);
    assert(state.eod_generation==7&&commits==before_wrap+1&&locks==0&&critical==0);
    assert(state.submit_lock==0&&state.cfg_lock==0&&wait_until_calls==2);

    /* Non-zero waiter result without a new EOD times out and gives back locks. */
    state.frame_in_flight=false;state.eod_generation=7;before_wrap=commits;
    wait_kind=WAIT_TIMEOUT_ERROR;wait_until_error=-5;wait_until_calls=0;
    assert(pan(&device,0)==IM_ERR_TIMEOUT);
    assert(state.eod_generation==7&&commits==before_wrap+1&&locks==0&&critical==0);
    assert(state.submit_lock==0&&state.cfg_lock==0&&wait_until_calls==1);

    /* A new EOD generation still completes even if the waiter returns non-zero. */
    signal_irq=true;state.frame_in_flight=false;state.eod_generation=7;before_wrap=commits;
    wait_kind=WAIT_NEW_GEN_ERROR;wait_until_error=-4;wait_until_calls=0;
    assert(pan(&device,0)==0);
    assert(state.eod_generation==8&&commits==before_wrap+1&&locks==0&&critical==0);
    assert(state.submit_lock==0&&state.cfg_lock==0&&wait_until_calls==1);

    /* Commit failure after the waiter path releases every lock. */
    signal_irq=true;state.frame_in_flight=false;before_wrap=commits;
    wait_kind=WAIT_SIGNAL;wait_until_error=0;wait_until_calls=0;commit_error=-8;
    assert(pan(&device,0)==-8);
    assert(commits==before_wrap+1&&!state.frame_in_flight&&locks==0&&critical==0);
    assert(state.submit_lock==0&&state.cfg_lock==0&&wait_until_calls==0);
    commit_error=0;
#endif

    puts("DPU submit PASS: generation IRQ, TFT/SLCD/IPU, timeout/error paths, precommit ownership and lock release");
    return 0;
}
'''
    directory = _make_temp_dir()
    try:
        source = directory / "submit.c"
        source.write_text(prefix + "\n" + function + "\n" + suffix)
        executable = source.with_suffix("")
        subprocess.run(
            [
                "gcc",
                "-std=c11",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-fsanitize=undefined",
                str(source),
                "-o",
                str(executable),
            ],
            check=True,
        )
        subprocess.run([str(executable)], check=True, timeout=5)
    finally:
        shutil.rmtree(directory, ignore_errors=True)
