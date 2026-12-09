"""Exercise production RX batching/parser with owned USB packet mocks."""
from pathlib import Path
import re,subprocess,tempfile

def run(src):
    source=(src/'usb_display.c').read_text()
    def function(name):
        return re.search(r'^static (?:void|bool) '+name+r'\([^;]*?\)\n\{.*?^\}',source,re.M|re.S).group()
    defines='\n'.join(re.findall(r'^#define USB_DISPLAY_(?:PKT|TYPE|FMT)[^\n]+',(src/'usb_display.h').read_text(),re.M))
    mocks=r'''
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "usb_display_perf.h"
#define USB_DISPLAY_JPEG_MAX_BYTES 512U
#define USB_DISPLAY_RX_BATCH_MAX 16U
#define USB_DISPLAY_RX_TIMEOUT_MS 20U
#define USB_DISPLAY_BUF_COUNT 3U
#define HUB_MUSIC_TYPE 0x70U
#define IM_LOGI(...) ((void)0)
#define IM_LOGW(...) ((void)0)
struct display_buffer {uint32_t length,actual;uint8_t *buf;void *private_data;};
static struct {bool stop,cfg_ready,frame_has_data;unsigned format,jpeg_used,fb_buf_used,write_idx;
    int video_scan_idx;uint64_t frame_first_us;uint8_t *jpeg_buf,*fb_buf[3];} s_ud;
static struct display_buffer requests[128];
static unsigned ready,taken,returned,returned_ids[128],max_held,held,ticks,blocking,polls;
static unsigned events[128],nevents,stop_after_return;
static uint64_t counters[UP_COUNTER_COUNT],now;
static uint8_t jpeg[512],raw[3][512];
void usb_perf_add(usb_perf_counter_t c,uint64_t v){counters[c]+=v;}
void usb_perf_record(usb_perf_stage_t c,uint64_t v){(void)c;(void)v;}
static uint64_t sys_time_get_us(void){return ++now;}
static bool usb_display_is_mjpeg(void){return s_ud.format==3;}
static void usb_hub_note_video(void){}
static void usb_hub_music_packet(const uint8_t *p,uint32_t n){(void)p;(void)n;events[nevents++]=999;}
static void usb_hub_tick(void){ticks++;}
extern bool hub_theme_has_live_motion(void) __attribute__((weak));
static const void *usb_hub_take_restored_video(void){return NULL;}
static void os_msleep(unsigned ms){(void)ms;}
static void usb_display_present(void){
    counters[UP_PRESENT_REQUESTS]++;
    if(!s_ud.frame_has_data){counters[UP_REPEATS]++;return;}
    uint8_t *p=usb_display_is_mjpeg()?jpeg:raw[s_ud.write_idx];
    unsigned n=s_ud.jpeg_used;
    if(!usb_display_is_mjpeg()||(n>=4&&p[0]==0xff&&p[1]==0xd8&&p[n-2]==0xff&&p[n-1]==0xd9))
        events[nevents++]=p[2];
    else counters[UP_DECODE_ERROR]++;
    s_ud.frame_has_data=false;s_ud.jpeg_used=0;
}
static void usb_display_handle_cmd(uint8_t cmd,uint8_t val){
    (void)val;events[nevents++]=256+cmd;counters[UP_COMMANDS]++;
}
static int gadget_display_get_buffer(struct display_buffer *b,unsigned timeout){
    if(timeout){assert(timeout==20);blocking++;}else polls++;
    if(taken==ready){if(timeout)s_ud.stop=true;return -1;}
    *b=requests[taken++];held++;if(held>max_held)max_held=held;return 0;
}
static int gadget_display_put_buffer(struct display_buffer *b){
    unsigned id=(unsigned)(uintptr_t)b->private_data-1;
    assert(id<ready&&!returned_ids[id]&&held);returned_ids[id]++;returned++;held--;
    free(b->buf);memset(b,0,sizeof(*b));
    if(stop_after_return&&returned==stop_after_return)s_ud.stop=true;
    return 0;
}
'''
    main=r'''
static void reset(void){
    assert(!held);memset(&s_ud,0,sizeof(s_ud));memset(counters,0,sizeof(counters));
    memset(returned_ids,0,sizeof(returned_ids));ready=taken=returned=max_held=ticks=blocking=polls=nevents=stop_after_return=0;
    s_ud.cfg_ready=true;s_ud.format=3;s_ud.jpeg_buf=jpeg;s_ud.fb_buf_used=512;
    for(unsigned i=0;i<3;i++)s_ud.fb_buf[i]=raw[i];
}
static void packet(const uint8_t *p,unsigned n){
    assert(ready<128);uint8_t *copy=malloc(n);assert(copy);memcpy(copy,p,n);
    requests[ready]=(struct display_buffer){n,n,copy,(void*)(uintptr_t)(ready+1)};ready++;
}
static void raw_packet(unsigned off,const uint8_t *p,unsigned n){
    uint8_t buf[520]={0xaf,0x67};buf[2]=off>>16;buf[3]=off>>8;buf[4]=off;
    buf[5]=n>>16;buf[6]=n>>8;buf[7]=n;memcpy(buf+8,p,n);packet(buf,n+8);
}
static void pan(void){const uint8_t p[]={0xaf,0x66};packet(p,2);}
static void frame(unsigned id,bool split){
    uint8_t p[]={0xff,0xd8,id,0x31,0xff,0xd9};
    if(split){raw_packet(0,p,3);raw_packet(3,p+3,3);}else raw_packet(0,p,6);
    pan();
}
static void execute(void){
    usb_display_rx_thread(NULL);assert(returned==taken&&!held);
    assert(max_held<=16);for(unsigned i=0;i<taken;i++)assert(returned_ids[i]==1);
}
int main(void){
    reset();for(unsigned i=1;i<=8;i++)frame(i,false);execute();
    assert(nevents==1&&events[0]==8&&counters[UP_SUPERSEDED]==7&&counters[UP_PRESENT_REQUESTS]==8);
    assert(counters[UP_RX_BATCHES]==1&&max_held==16);
    reset();frame(1,true);frame(2,true);frame(3,true);execute();
    assert(nevents==1&&events[0]==3&&counters[UP_SUPERSEDED]==2);
    /* A newer incomplete JPEG cannot displace the newest complete frame. */
    reset();frame(1,false);uint8_t partial[]={0xff,0xd8,2};raw_packet(0,partial,3);execute();
    assert(nevents==1&&events[0]==1&&!counters[UP_SUPERSEDED]&&s_ud.frame_has_data&&s_ud.jpeg_used==3);
    /* Assembly spanning batches remains intact; only complete frames retire. */
    reset();for(unsigned i=1;i<=5;i++)frame(i,true);
    uint8_t six[]={0xff,0xd8,6,0x31,0xff,0xd9};raw_packet(0,six,3);raw_packet(3,six+3,3);pan();execute();
    assert(nevents==2&&events[0]==5&&events[1]==6&&counters[UP_SUPERSEDED]==4);
    /* Commands are hard ordering barriers, even between complete frames. */
    reset();frame(1,false);const uint8_t cmd[]={0xaf,0x20,0x31,1};packet(cmd,4);frame(2,false);frame(3,false);execute();
    assert(nevents==3&&events[0]==1&&events[1]==256+0x31&&events[2]==3&&counters[UP_SUPERSEDED]==1);
    /* Music upload/state packets are hard barriers too; never discarded as video backlog. */
    reset();frame(1,false);const uint8_t music[]={0xaf,0x70,4,1,0,0,0,0};packet(music,sizeof(music));frame(2,false);frame(3,false);execute();
    assert(nevents==3&&events[0]==1&&events[1]==999&&events[2]==3&&counters[UP_SUPERSEDED]==1);
    /* Missing chunk, malformed length, missing EOI: do not discard good data. */
    for(unsigned bad=0;bad<3;bad++){
        reset();frame(1,false);uint8_t p[]={0xff,0xd8,2,0x31,0,0};
        if(bad==0){raw_packet(0,p,3);raw_packet(4,p+3,3);}
        else if(bad==1){uint8_t q[]={0xaf,0x67,0,0,0,0,0,20,0xff,0xd8};packet(q,sizeof(q));}
        else raw_packet(0,p,6);
        pan();execute();assert(nevents>=1&&events[0]==1&&!counters[UP_SUPERSEDED]);
    }
    reset();s_ud.format=1;frame(1,false);frame(2,false);frame(3,false);execute();
    assert(nevents==3&&!counters[UP_SUPERSEDED]);
    reset();pan();frame(1,false);pan();execute();assert(nevents==1&&counters[UP_REPEATS]==2);
    reset();for(unsigned i=1;i<=40;i++)frame(i,false);execute();
    assert(nevents==5&&events[0]==8&&events[4]==40&&ticks==6&&blocking==6&&max_held==16);
    reset();for(unsigned i=1;i<=8;i++)frame(i,false);stop_after_return=1;execute();
    assert(returned==16&&!nevents);
    puts("Latest-frame PASS: backlog 8->1, split/partial JPEG, batch boundaries, commands, malformed input, raw formats, repeats, bounded drain and shutdown ownership");
}
'''
    names=('usb_display_handle_raw','usb_display_parse','usb_display_newer_jpeg','usb_display_process_batch','usb_display_rx_thread')
    with tempfile.TemporaryDirectory(prefix='g32_latest_') as directory:
        p=Path(directory);c=p/'test.c';exe=p/'test'
        c.write_text(defines+'\n'+mocks+'\n'.join(function(n) for n in names)+main)
        subprocess.run(['gcc','-std=c11','-O1','-g','-no-pie','-Wall','-Wextra','-Werror',
                        '-fsanitize=address,undefined','-fno-sanitize-recover=all','-I'+str(src),str(c),'-o',str(exe)],check=True)
        subprocess.run([str(exe)],check=True,timeout=15)

if __name__=='__main__':run(Path(__file__).resolve().parent.parent)
