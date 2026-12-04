"""Exercise the production USB alternate-setting callback without hardware."""
from pathlib import Path
import re, subprocess, tempfile

def run(descriptor):
    body=re.search(r'^static int f_audio_set_alt\(.*?^\}',descriptor,re.M|re.S).group()
    mocks=r'''
#include <assert.h>
#include <stdio.h>
#include <errno.h>
struct usb_function {int unused;};
struct g_audio {unsigned rate;};
struct f_uac1 {struct g_audio g_audio;unsigned ac_intf,as_out_intf,as_in_intf,as_out_alt,as_in_alt;};
static struct f_uac1 device={.g_audio={48000},.ac_intf=1,.as_out_intf=2,.as_in_intf=3};
static int start_error,rate_error,starts,rates,stops,enabled;
static struct f_uac1 *func_to_uac1(struct usb_function *f){assert(f);return &device;}
static void u_audio_connect_status_update(struct g_audio *a,int value){assert(a==&device.g_audio&&value==1);}
static int u_audio_start_playback(struct g_audio *a){assert(a==&device.g_audio);starts++;if(start_error)return start_error;enabled=1;return 0;}
static int u_audio_set_rate_playback(struct g_audio *a){assert(a->rate==48000&&enabled);rates++;return rate_error;}
static void u_audio_stop_playback(struct g_audio *a){assert(a==&device.g_audio);stops++;enabled=0;}
static int u_audio_start_capture(struct g_audio *a){(void)a;assert(0);return -1;}
static void u_audio_stop_capture(struct g_audio *a){(void)a;assert(0);}
'''
    main=r'''
int main(void){struct usb_function f={0};
    /* No SET_CUR is required for a single-rate host. */
    assert(f_audio_set_alt(&f,2,1)==0&&starts==1&&rates==1&&enabled);
    assert(f_audio_set_alt(&f,2,0)==0&&stops==1&&!enabled);
    assert(f_audio_set_alt(&f,2,1)==0&&rates==2&&enabled);
    assert(f_audio_set_alt(&f,2,0)==0&&!enabled);
    start_error=-9;assert(f_audio_set_alt(&f,2,1)==-9&&rates==2&&!enabled);
    start_error=0;rate_error=-10;assert(f_audio_set_alt(&f,2,1)==-10&&rates==3&&!enabled);
    assert(f_audio_set_alt(&f,1,0)==0);
    assert(f_audio_set_alt(&f,1,1)==-EINVAL);
    assert(f_audio_set_alt(&f,2,2)==-EINVAL);
    assert(f_audio_set_alt(&f,9,0)==-EINVAL);
    puts("Audio ALT PASS: default rate, stop/restart and start/queue failure unwind");
}
'''
    with tempfile.TemporaryDirectory(prefix='g32_audio_alt_') as temp:
        c=Path(temp)/'alt.c';exe=Path(temp)/'alt';c.write_text(mocks+body+main)
        subprocess.run(['gcc','-std=c11','-O1','-g','-no-pie','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all',str(c),'-o',str(exe)],check=True)
        subprocess.run([str(exe)],check=True,timeout=10)
