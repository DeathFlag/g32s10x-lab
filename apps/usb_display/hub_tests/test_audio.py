"""Native execution of production PCM/worker with synthetic USB and DMA only."""
from pathlib import Path
import re
import os
import subprocess
import tempfile
from test_audio_alt import run as test_alt
from test_audio_pdma import run as test_pdma
from test_audio_power import run as test_power

MOCK = r'''
#ifndef AUDIO_TEST_MOCK_H
#define AUDIO_TEST_MOCK_H
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <errno.h>
#include "sdk_error.h"
#include "sdk_cache_geometry.h"
#define IM_LOGI(...) ((void)0)
#define IM_LOGE(...) ((void)0)
typedef void *thread_ptr_t;
typedef enum {OS_priority_high=3} os_priority_id;
void os_enter_critical(void);void os_exit_critical(void);void os_msleep(unsigned);
thread_ptr_t os_thread_create(const char*,unsigned,void(*)(void*),void*);
void os_thread_set_priority(thread_ptr_t,os_priority_id);
int os_thread_join(thread_ptr_t,void**);
uint64_t sys_time_get_us(void);uint32_t sys_time_get_ms(void);int im_shell_printf(const char*,...);
typedef uint32_t u32;typedef uint8_t u8;
struct uac1_params {
    u32 p_chmask,p_ssize,p_srate_num,*p_srates,p_srate,p_feature;
    int (*p_feature_callback)(uint8_t,uint8_t,void*,uint16_t);
    int (*start_playback_callback)(u32);void (*stop_playback_callback)(void);
    u32 c_chmask,c_ssize,buffer_size_ms;void (*connect_cb)(int);
};
int gadget_uac1_playback_read(u8*,u32);
typedef struct audio_stream audio_stream_t;
typedef struct {int unused;} audio_device_t;
typedef enum {AUDIO_STREAM_STATE_PREPARED,AUDIO_STREAM_STATE_RUNNING,
              AUDIO_STREAM_STATE_XRUN,AUDIO_STREAM_STATE_ERROR} audio_stream_state_t;
typedef struct {uint32_t queued_frames;} audio_delay_info_t;
typedef struct {
    struct {struct {unsigned sample_rate,sample_width,channels;} format;
        uint32_t period_frames,period_count,min_start_frames;} stream;
    struct {void *data;uint32_t data_bytes;} buffer;
} audio_stream_open_config_t;
#define IM_AUDIO_SAMPLE_RATE_48000_HZ 48000
#define IM_AUDIO_SAMPLE_WIDTH_16_BITS 16
#define AUDIO_EVENT_PERIOD_DONE 1
#define AUDIO_EVENT_XRUN 2
#define AUDIO_EVENT_ERROR 4
bool audio_is_initialized(void);
error_code_t audio_init(void);error_code_t audio_deinit(void);
error_code_t audio_device_get(const char*,audio_device_t**);
error_code_t audio_stream_open(audio_device_t*,const audio_stream_open_config_t*,audio_stream_t**);
error_code_t audio_stream_close(audio_stream_t*);error_code_t audio_stream_start(audio_stream_t*);
error_code_t audio_stream_state_get(const audio_stream_t*,audio_stream_state_t*);
error_code_t audio_stream_delay_get(const audio_stream_t*,audio_delay_info_t*);
error_code_t audio_stream_write(audio_stream_t*,const void*,uint32_t,uint32_t*);
error_code_t audio_stream_wait(audio_stream_t*,uint32_t,uint32_t,uint32_t*);
#endif
'''

def run(src):
    src=Path(src);sdk=Path(os.environ['IM_SDK_ROOT'])
    tests=Path(__file__).resolve().parent
    with tempfile.TemporaryDirectory(prefix='g32_audio_tests_') as temp:
        tmp=Path(temp);(tmp/'audio_test_mock.h').write_text(MOCK)
        (tmp/'sdk_error.h').write_text((sdk/'code/include/common/im_error.h').read_text())
        cache=(sdk/'code/include/common/im_cache.h').read_text()
        (tmp/'sdk_cache_geometry.h').write_text(re.search(r'^#define IM_CACHE_MAX_LINE_SIZE_BYTES .*$',cache,re.M).group()+'\n')
        for name in ('im_config.h','im_error.h','im_cache.h','im_log.h','im_shell.h','im_time.h','os/os.h','audio/audio.h','usb/gadget_display_uac1_hid.h'):
            p=tmp/name;p.parent.mkdir(parents=True,exist_ok=True);p.write_text('#include "audio_test_mock.h"\n')
        flags=['gcc','-std=c11','-O1','-g','-no-pie','-Wall','-Wextra','-Werror','-Wno-misleading-indentation',
               '-fsanitize=address,undefined','-fno-sanitize-recover=all','-I'+str(tmp),'-I'+str(src)]
        for extra in ([],['-DUSB_AUDIO_SPECTRUM_VECTOR_TEST=1']):
            exe=tmp/'library'
            subprocess.run(flags+extra+[str(tests/'test_library.c'),str(src/'usb_display_library.c'),
                                        str(src/'usb_display_spectrum.c'),'-lm','-o',str(exe)],check=True)
            subprocess.run([str(exe)],check=True,timeout=20)
        for name in ('pcm','worker','quality','boot','spectrum'):
            exe=tmp/name
            subprocess.run(flags+[str(tests/('test_audio_'+name+'.c')),str(src/'usb_display_audio_pcm.c'),str(src/'usb_display_spectrum.c'),'-lm','-o',str(exe)],check=True)
            subprocess.run([str(exe)],check=True,timeout=45)
        for name in ('pcm','worker','quality','spectrum'):
            exe=tmp/('vector_'+name)
            subprocess.run(flags+['-DUSB_AUDIO_FIR_VECTOR_TEST=1','-DUSB_AUDIO_SPECTRUM_VECTOR_TEST=1',str(tests/('test_audio_'+name+'.c')),
                                  str(src/'usb_display_audio_pcm.c'),str(src/'usb_display_spectrum.c'),'-lm','-o',str(exe)],check=True)
            subprocess.run([str(exe)],check=True,timeout=45)
    # Verify the delivered composite descriptor, not a separate UAC example.
    sdk=Path(os.environ['IM_SDK_ROOT'])
    desc=(sdk/'code/middleware/usb/gadget/display_uac1_hid/f_uac1.c').read_text()
    out=re.search(r'static struct usb_endpoint_descriptor as_out_ep_desc = \{(.*?)\};',desc,re.S).group(1)
    assert 'USB_ENDPOINT_SYNC_ADAPTIVE' in out and 'USB_ENDPOINT_SYNC_ASYNC' not in out
    assert 'memcpy(&as_out_ep_fs_desc, &as_out_ep_desc, sizeof(as_out_ep_desc))' in desc
    assert 'as_out_ep_fs_desc.bInterval = 1;' in desc
    assert '[STR_IO_OUT_OT].s = "G32 Speaker"' in desc
    test_alt(desc)
    test_pdma(src,sdk)
    test_power(src,sdk)
    print('Audio descriptor PASS: adaptive stereo sink, no phantom feedback/capture, full/high-speed consistency')

if __name__=='__main__':
    run(Path(__file__).resolve().parent.parent)
