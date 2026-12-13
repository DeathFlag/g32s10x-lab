"""Execute the app board policy and actual SDK PWMA lifecycle against fake GPIO/HAL."""
from pathlib import Path
import re, subprocess, tempfile, hashlib

def run(src, sdk):
    adapter=sdk/'code/middleware/audio/audio_adapter/im_pwma_adapter.c'
    code=adapter.read_text()
    def function(name):
        return re.search(r'^static error_code_t '+name+r'\([^;]*?\)\n\{.*?^\}',code,re.M|re.S).group()
    board=re.sub(r'^#include.*\n','',(src/'usb_display_audio_board.c').read_text(),flags=re.M)
    mocks=r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include "sdk_error.h"
#define IM_LOGE(...) ((void)0)
#define IM_PWMA_START_TIMEOUT_US 100000U
#define IM_PWMA_STOP_TIMEOUT_US 10000U
enum {IM_PWMA_DATA_SIGNED=1,IM_PWMA_ENDIAN_LITTLE=0,IM_PWMA_LEVEL_LOW=0,
      IM_PWMA_INSTANCE_0=0,IM_AUDIO_STREAM_PLAYBACK=0,IM_AUDIO_TRANSFER_DMA=1,
      AUDIO_DIRECTION_PLAYBACK=0,AUDIO_CLOCK_DOMAIN_LOCAL_MTIME=1};
typedef int im_gpio_signal_t;
#define BOARD_AUDIO_POWER_EN 7
static bool amp,hal_running,no_first,first_seen;
static unsigned enabled,disabled;
static uint64_t now;
static error_code_t im_gpio_signal_enable(const im_gpio_signal_t *p)
{assert(*p==7&&hal_running&&first_seen);amp=true;enabled++;return IM_OK;}
static error_code_t im_gpio_signal_disable(const im_gpio_signal_t *p)
{assert(*p==7);amp=false;disabled++;return IM_OK;}
typedef struct {int data_type,endian,init_level,idle_level;uint32_t prescaler,period_threshold,module_clock_hz,volume_gain;bool volume_down;error_code_t(*speaker_enable_set)(void*,bool);void*speaker_user_data;} im_pwma_adapter_config_t;
typedef struct {int unused;} im_audio_controller_t;
typedef struct {im_audio_controller_t controller;im_pwma_adapter_config_t*config;} im_pwma_adapter_t;
typedef struct {int unused;} im_audio_dma_transport_t;
typedef struct {int unused;} im_g32s10_pdma_backend_t;
typedef struct {void *ops,*context;int transfer_mode;} im_audio_stream_transport_t;
typedef struct {const char*name;im_audio_controller_t*controller;int direction;im_audio_stream_transport_t*transport;int clock_domain_id;} audio_device_t;
typedef struct {audio_device_t*devices;unsigned device_count;} board_audio_config_t;
static int im_g32s10_pdma_backend_ops,im_audio_dma_transport_provider_ops;
static error_code_t im_pwma_adapter_register(im_pwma_adapter_t*a,int instance,im_pwma_adapter_config_t*c)
{assert(!amp&&instance==0&&c->data_type==1&&c->speaker_enable_set);a->config=c;return IM_OK;}
static error_code_t im_g32s10_pdma_backend_init(im_g32s10_pdma_backend_t*b){assert(b&&!amp);return IM_OK;}
static error_code_t im_audio_dma_transport_register(im_audio_dma_transport_t*t,im_audio_controller_t*c,int s,unsigned th,void*ops,void*b)
{assert(t&&c&&s==0&&th==0&&ops&&b&&!amp);return IM_OK;}
'''
    hal=r'''
typedef int im_audio_stream_t;
typedef int im_audio_transfer_mode_t;
typedef struct {bool is_first_wave,is_busy,is_working,is_dma_fifo_empty,is_dma_enabled,is_output_enabled,is_soft_reset_asserted;} hal_pwma_status_t;
typedef struct {bool dma_enable;} hal_pwma_dma_config_t;
static im_pwma_adapter_t*im_pwma_context_get(im_audio_controller_t*c){assert(c==&pwma.controller);return &pwma;}
static void*im_pwma_hal(im_pwma_adapter_t*a){return a;}
static uint64_t sys_time_get_us(void){return now;}
static void sys_time_delay_us(unsigned us){now+=us;}
static void sys_time_delay_ms(unsigned ms){assert(!amp);now+=ms*1000U;}
static error_code_t hal_pwma_clear_first_wave_flag(void*h){assert(h);first_seen=false;return IM_OK;}
static error_code_t hal_pwma_start(void*h){assert(h&&!amp);hal_running=true;now=0;return IM_OK;}
static error_code_t hal_pwma_stop(void*h){assert(h&&!amp);hal_running=false;return IM_OK;}
static error_code_t hal_pwma_get_status(void*h,hal_pwma_status_t*s){
    assert(h);
    /* post_stop also samples busy and working. Model a drained, idle FIFO. */
    *s=(hal_pwma_status_t){.is_first_wave=!no_first&&now>=30,.is_dma_fifo_empty=true};
    first_seen=s->is_first_wave;
    return IM_OK;
}
static error_code_t hal_pwma_configure_dma(void*h,const hal_pwma_dma_config_t*c){assert(h&&!amp&&!c->dma_enable);return IM_OK;}
'''
    main=r'''
int main(void){
    assert(board_audio_register()==IM_OK&&!amp&&disabled==1);
    assert(board_audio_register()==IM_OK&&disabled==1);
    assert(board_audio_config_get()->device_count==1);
    assert(im_pwma_start(&pwma.controller,0,1)==IM_OK&&amp&&enabled==1&&first_seen);
    assert(im_pwma_stop(&pwma.controller,0)==IM_OK&&!amp&&hal_running);
    assert(im_pwma_post_stop(&pwma.controller,0)==IM_OK&&!hal_running);
    no_first=true;
    assert(im_pwma_start(&pwma.controller,0,1)==IM_ERR_TIMEOUT&&!amp&&!hal_running&&enabled==1);
    puts("Audio power PASS: app playback-only registration starts muted, actual SDK FST_WAVE before enable, mute before PWM stop, timeout never unmutes");
}
'''
    funcs='\n'.join(function(n) for n in ('im_pwma_speaker_enable_set','im_pwma_start','im_pwma_stop','im_pwma_post_stop'))
    if 'im_audio_pdma_backend_t' in board:
        mocks=mocks.replace('im_g32s10_pdma', 'im_audio_pdma')
    with tempfile.TemporaryDirectory(prefix='g32_audio_power_') as td:
        p=Path(td);(p/'sdk_error.h').write_text((sdk/'code/include/common/im_error.h').read_text())
        (p/'test.c').write_text(mocks+board+hal+funcs+main)
        subprocess.run(['gcc','-std=c11','-O1','-g','-no-pie','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all',str(p/'test.c'),'-o',str(p/'test')],check=True)
        subprocess.run([str(p/'test')],check=True,timeout=10)
    print('PWMA lifecycle source SHA256:',hashlib.sha256(adapter.read_bytes()).hexdigest())
