"""Exercise production format switching with live panel/buffer lifetime mocks."""
from pathlib import Path
import re,subprocess,tempfile

def run(src):
    body=re.search(r'^static error_code_t usb_display_apply_config\(void\)\n\{.*?^\}',(src/'usb_display.c').read_text(),re.M|re.S).group()
    mocks=r'''
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "usb_display_frame.h"
typedef int error_code_t;
#define IM_OK 0
#define IM_ERR_UNSUPPORTED -1
#define IM_ERR_NO_MEMORY -2
#define CONFIG_MIDDLEWARE_JPEGD 1
#define USB_DISPLAY_BUF_COUNT 3
#define USB_DISPLAY_JPEGD_ALIGN_W 16
#define USB_DISPLAY_JPEGD_ALIGN_H 16
#define USB_DISPLAY_FMT_AUTO 4
#define UP_ALLOC_ERROR 2
#define UP_REJECT 1
#define IM_LOGW(...) ((void)0)
#define IM_LOGE(...) ((void)0)
#define IM_LOGI(...) ((void)0)
static struct {unsigned req_w,req_h,panel_w,panel_h,format,nv12_stride,nv12_uv_offset,nv12_total,yuyv_stride,yuyv_total;
    unsigned fb_buf_cap,stride,fb_buf_used,write_idx;int video_scan_idx;
    bool jpegd_inited,frame_has_data,cfg_ready,video_fence_required,latest_rgb_valid;void *fb;uint8_t *fb_buf[3],*rgb_base;
    usb_display_rgb_slot_t rgb_slots[3];} s_ud;
static bool retired,fail_fence;static int power_cycles,fences,allocations;
static void usb_perf_add(int c,int n){(void)c;(void)n;}
static void *sys_cache_aligned_malloc(unsigned n){return malloc(n);}
static void usb_display_reset_assembly(void){s_ud.frame_has_data=false;}
static bool usb_display_is_mjpeg(void){return s_ud.format==3;}
static unsigned usb_display_align_up(unsigned n,unsigned a){return (n+a-1)/a*a;}
static unsigned usb_display_bpp(unsigned f){return f==1?4:2;}
static int usb_display_jpeg_buf_ensure(void){assert(retired);return 0;}
static int im_jpegd_init(unsigned n){(void)n;return 0;}
static int usb_hub_prepare_config(void){fences++;if(fail_fence)return -9;retired=true;return 0;}
/* Kept in the harness so the previous implementation compiles and fails this regression. */
static void usb_hub_invalidate_video(void){}
static int fb_disable(void *fb){(void)fb;power_cycles++;return 0;}
static int fb_enable(void *fb){(void)fb;return 0;}
static int usb_display_buf_reserve(unsigned n){
    assert(retired);allocations++;
    for(int i=0;i<3;i++){free(s_ud.fb_buf[i]);s_ud.fb_buf[i]=malloc(n);assert(s_ud.fb_buf[i]);memset(s_ud.fb_buf[i],0x7b,n);}
    s_ud.fb_buf_cap=n;return 0;
}
'''
    main=r'''
int main(void){
    s_ud.panel_w=s_ud.req_w=480;s_ud.panel_h=s_ud.req_h=854;
    const unsigned formats[]={3,0,1,3,3,4};
    for(unsigned i=0;i<sizeof(formats)/sizeof(formats[0]);i++){
        s_ud.format=formats[i];retired=false;int before=fences;
        assert(usb_display_apply_config()==0);assert(power_cycles==0&&fences==before+1&&retired&&s_ud.cfg_ready);
        if(s_ud.format==3||s_ud.format==USB_DISPLAY_FMT_AUTO){
            assert(s_ud.yuyv_stride==960&&s_ud.yuyv_total==960*856);
            assert(s_ud.nv12_total==480*864*3/2&&s_ud.fb_buf_used>=s_ud.yuyv_total);
        }
        assert(s_ud.video_scan_idx==-1&&s_ud.write_idx==0);
        for(int b=0;b<3;b++)for(unsigned x=0;x<s_ud.fb_buf_used;x++)assert(s_ud.fb_buf[b][x]==0);
    }
    for(int b=0;b<3;b++)memset(s_ud.fb_buf[b],0x7b,s_ud.fb_buf_used);
    void *old=s_ud.fb_buf[0];int old_alloc=allocations;retired=false;fail_fence=true;
    assert(usb_display_apply_config()==-9);assert(s_ud.fb_buf[0]==old&&allocations==old_alloc);
    for(int b=0;b<3;b++)for(unsigned x=0;x<s_ud.fb_buf_used;x++)assert(s_ud.fb_buf[b][x]==0x7b);
    for(int b=0;b<3;b++)free(s_ud.fb_buf[b]);
    free(s_ud.rgb_base);
    puts("Reconfigure PASS: first start/restart/RGB-JPEG changes keep panel live; failed retirement preserves old buffers");
}
'''
    with tempfile.TemporaryDirectory(prefix='g32_reconfigure_') as directory:
        tmp=Path(directory);c=tmp/'test.c';exe=tmp/'test';c.write_text(mocks+body+main)
        subprocess.run(['gcc','-std=c11','-O1','-g','-no-pie','-fsanitize=address,undefined','-fno-sanitize-recover=all',
                        '-I',str(src),str(c),'-o',str(exe)],check=True)
        subprocess.run([str(exe)],check=True,timeout=15)

if __name__=='__main__':
    import sys
    run(Path(sys.argv[1]) if len(sys.argv)>1 else Path(__file__).resolve().parent.parent)
