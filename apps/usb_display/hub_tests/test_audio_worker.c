#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "usb_display_audio.c"

struct audio_stream { int unused; } fake_stream;
static audio_device_t fake_device;
static uint32_t clock_ms,usb_available,dma_queued;
static unsigned opens,closes,starts,writes,init_calls,task_fail,open_fail,close_fail,mode;
static uint32_t first_start,last_start,first_nonzero,total_written;
static unsigned host_started,wait_elapsed,wait_ready_after;
static int saw_standby;
static int critical,core,opened,running,hw_state,finished,changed_session;
static void advance(unsigned ms)
{
    clock_ms+=ms;
    if(mode==99){wait_elapsed+=ms;if(wait_ready_after&&wait_elapsed>=wait_ready_after)status.warming=false;return;}
    if(!host_started&&mode!=7&&mode!=10&&status.running&&!status.warming){playback_start(48000);host_started=1;}
    if(mode==10&&!changed_session&&clock_ms>=100){playback_start(48000);changed_session=1;}
    if(mode==10&&changed_session==1&&clock_ms>=200){playback_stop();playback_start(48000);changed_session=2;usb_available=0;}
    if(request.wanted&&!(mode==1&&clock_ms>=600&&clock_ms<670))usb_available+=48*ms*4;
    if(usb_available>8192)usb_available=8192; /* Actual USB ring drops old data. */
    if(running){
        if(dma_queued<48*ms){dma_queued=0;running=0;hw_state=AUDIO_STREAM_STATE_XRUN;}
        else dma_queued-=48*ms;
    }
    if(mode==2&&!changed_session&&clock_ms>=600){
        playback_stop();playback_start(48000);usb_available=0;changed_session=1;
    }
    if(mode==9&&!changed_session&&clock_ms>=600){hw_state=AUDIO_STREAM_STATE_XRUN;running=0;changed_session=1;}
    if(mode==7&&!changed_session&&clock_ms>=200){playback_start(48000);changed_session=1;}
    if(mode==8&&!changed_session&&clock_ms>=600){playback_stop();usb_available=0;changed_session=1;}
    if(mode==8&&changed_session==1&&clock_ms>=1100){playback_start(48000);changed_session=2;}
    if(!request.wanted&&running)saw_standby=1;
    if(clock_ms>=2900&&!finished){playback_stop();finished=1;}
    if(clock_ms>=3000)request.exit=true;
    assert(clock_ms<3100);
}
void os_enter_critical(void){critical++;}
void os_exit_critical(void){assert(critical>0);critical--;}
thread_ptr_t os_thread_create(const char *name,unsigned bytes,void(*fn)(void*),void *arg)
{assert(name&&bytes>=4096&&fn==audio_worker&&!arg);return task_fail?NULL:(void*)1;}
void os_thread_set_priority(thread_ptr_t thread,os_priority_id p){assert(thread&&p==OS_priority_high);}
int os_thread_join(thread_ptr_t thread,void **out){assert(thread);(void)out;return 0;}
void os_msleep(unsigned ms){assert(!critical);advance(ms);}
uint64_t sys_time_get_us(void){static uint64_t tick;return (uint64_t)clock_ms*1000+(tick++%10);}
uint32_t sys_time_get_ms(void){return clock_ms;}
int im_shell_printf(const char *fmt,...){(void)fmt;return 0;}
bool audio_is_initialized(void){return core!=0;}
error_code_t audio_init(void){assert(!critical);init_calls++;core=1;return IM_OK;}
error_code_t audio_deinit(void){assert(!critical&&!opened);core=0;return IM_OK;}
error_code_t audio_device_get(const char *name,audio_device_t **out)
{assert(core&&!critical&&!strcmp(name,"pwma-playback"));*out=&fake_device;return IM_OK;}
error_code_t audio_stream_open(audio_device_t *device,const audio_stream_open_config_t *cfg,audio_stream_t **out)
{
    assert(device==&fake_device&&!critical&&!opened);opens++;
    assert(cfg->stream.format.sample_rate==48000&&cfg->stream.format.sample_width==16&&cfg->stream.format.channels==1);
    assert(cfg->stream.period_frames==256&&cfg->stream.period_count==6&&cfg->stream.min_start_frames==512);
    assert(cfg->buffer.data==dma_ring&&cfg->buffer.data_bytes==sizeof(dma_ring)&&!((uintptr_t)dma_ring&(IM_CACHE_MAX_LINE_SIZE_BYTES-1U)));
    if(open_fail){open_fail--;*out=NULL;return IM_ERR_HARDWARE;}
    total_written=0;opened=1;*out=&fake_stream;hw_state=AUDIO_STREAM_STATE_PREPARED;dma_queued=0;return IM_OK;
}
error_code_t audio_stream_close(audio_stream_t *s)
{
    assert(s==&fake_stream&&opened&&!critical);
    if(close_fail){close_fail--;return IM_ERR_HARDWARE;}
    closes++;opened=running=0;dma_queued=0;return IM_OK;
}
error_code_t audio_stream_start(audio_stream_t *s)
{assert(s==&fake_stream&&opened&&!critical&&dma_queued>=512);if(!starts)first_start=clock_ms;last_start=clock_ms;starts++;running=1;hw_state=AUDIO_STREAM_STATE_RUNNING;return IM_OK;}
error_code_t audio_stream_state_get(const audio_stream_t *s,audio_stream_state_t *out)
{assert(s==&fake_stream&&opened&&!critical);*out=hw_state;return IM_OK;}
error_code_t audio_stream_delay_get(const audio_stream_t *s,audio_delay_info_t *out)
{assert(s==&fake_stream&&opened&&!critical);memset(out,0,sizeof(*out));out->queued_frames=dma_queued;return IM_OK;}
error_code_t audio_stream_write(audio_stream_t *s,const void *buf,uint32_t frames,uint32_t *out)
{
    assert(s==&fake_stream&&opened&&!critical&&frames<=USB_AUDIO_PERIOD);
    uint32_t n=frames;if((mode==3||mode==10)&&n>120)n=120;
    assert(dma_queued+n<=DMA_PERIODS*USB_AUDIO_PERIOD);
    const int16_t *samples=buf;
    for(unsigned i=0;i<n;i++){
        if(total_written+i<USB_AUDIO_BOOT_FRAMES){
            /* Detect skipped/repeated startup samples through partial writes
             * and USB generation races. Waveform properties tested separately. */
            assert(samples[i]==usb_audio_boot_sample(total_written+i));
        }else{
            assert(samples[i]>=-10&&samples[i]<=1100);
            if(samples[i]){
                assert(starts&&clock_ms-last_start>=USB_AUDIO_BOOT_FRAMES/48);
                if(!first_nonzero)first_nonzero=clock_ms;
            }
        }
    }
    total_written+=n;dma_queued+=n;*out=n;writes++;return IM_OK;
}
error_code_t audio_stream_wait(audio_stream_t *s,uint32_t mask,uint32_t timeout,uint32_t *out)
{assert(s==&fake_stream&&opened&&!critical&&mask&&timeout<=2);advance(timeout);*out=0;return IM_ERR_TIMEOUT;}
int gadget_uac1_playback_read(u8 *buf,u32 cap)
{
    assert(!critical);unsigned n=usb_available<cap?usb_available:cap;n-=n%4;
    for(unsigned i=0;i<n;i+=4){buf[i]=0xe8;buf[i+1]=3;buf[i+2]=0xe8;buf[i+3]=3;}
    usb_available-=n;
    if(mode==4&&!changed_session&&n){playback_stop();playback_start(48000);usb_available=0;changed_session=1;}
    return (int)n;
}
static void reset(unsigned scenario)
{
    assert(!stream&&!worker&&!opened&&!core);
    clock_ms=usb_available=dma_queued=0;opens=closes=starts=writes=init_calls=0;
    host_started=total_written=wait_elapsed=wait_ready_after=0;
    first_start=last_start=first_nonzero=0;saw_standby=0;task_fail=open_fail=close_fail=0;finished=changed_session=running=0;mode=scenario;
}
int main(void)
{
    const struct uac1_params *p=usb_display_audio_params();
    assert(p->p_chmask==3&&p->p_ssize==2&&p->p_srate_num==1&&p->p_srates[0]==48000&&!p->c_chmask&&p->p_feature==3&&p->p_feature_callback);
    uint8_t pair[2]={0,0};
    assert(master_control(2,0x82,pair,2)==2&&pair[1]==206);
    assert(master_control(2,0x84,pair,2)==2&&pair[0]==128&&!pair[1]);
    pair[0]=128;pair[1]=250;
    assert(master_control(2,1,pair,2)==2&&master_db==-1408);
    assert(master_control(1,1,pair,1)<0);
    pair[0]=1;assert(master_control(1,1,pair,1)==1&&gain_target(master_db,master_muted)==0);
    pair[0]=0;assert(master_control(1,1,pair,1)==1&&master_db==-1408);
    usb_display_gain_set(100);assert(gain_target(master_db,false)==32768);
    assert(p->start_playback_callback(44100)<0&&!request.wanted);
    reset(0);task_fail=1;assert(usb_display_audio_start()==IM_ERR_NO_MEMORY&&!worker);task_fail=0;
    reset(99);worker=(void*)1;status.running=true;status.warming=true;status.error=0;request.exit=false;
    wait_ready_after=10;assert(usb_display_audio_wait_ready(20)&&wait_elapsed==10);
    status.warming=true;wait_elapsed=0;wait_ready_after=0;assert(!usb_display_audio_wait_ready(12)&&wait_elapsed==12);
    status.error=IM_ERR_HARDWARE;wait_elapsed=0;assert(!usb_display_audio_wait_ready(20)&&wait_elapsed==0);
    status.error=0;status.warming=true;clock_ms=UINT32_MAX-4;wait_ready_after=10;
    assert(usb_display_audio_wait_ready(20)&&wait_elapsed==10);
    request.exit=true;assert(!usb_display_audio_wait_ready(20));request.exit=false;
    worker=NULL;assert(!usb_display_audio_wait_ready(20));
    for(unsigned scenario=0;scenario<11;scenario++){
        reset(scenario);assert(usb_display_audio_start()==IM_OK);assert(usb_display_audio_start()==IM_OK);
        if(scenario==5)open_fail=2;
        if(scenario==6)close_fail=2;
        audio_worker(NULL);usb_display_audio_stop();
        assert(!stream&&!worker&&!opened&&!core&&!status.running&&!status.error&&starts&&writes&&first_nonzero&&saw_standby);
        assert(status.input_frames&&status.output_frames&&closes);
        if(scenario==0)assert(status.xruns==0&&opens==1&&status.gaps==0&&status.gap_fill==0);
        if(scenario==1)assert(status.xruns==0&&opens==1&&status.gaps==1&&status.gap_fill>0);
        if(scenario==2||scenario==4)assert(changed_session&&opens==1);
        if(scenario==5)assert(opens>=3);
        assert(status.idle_fill&&status.warm_fill&&status.render_calls);
        if(scenario==8)assert(status.gaps==0&&status.gap_fill==0);
        if(scenario==9)assert(status.xruns==1&&opens==2&&starts==2);
        if(scenario==7)assert(first_start<20&&first_nonzero>=200&&opens==1);
        if(scenario==8)assert(changed_session==2&&opens==1&&starts==1&&status.xruns==0);
        if(scenario==0)assert(status.overflow_frames==0&&status.dropped_frames<USB_AUDIO_FIFO_FRAMES);
        if(scenario==10)assert(changed_session==2&&opens==1&&starts==1);
        printf("Audio worker scenario %u PASS: opens=%u closes=%u starts=%u xruns=%u\n",scenario,opens,closes,starts,status.xruns);
    }
    puts("Audio worker PASS: startup bias, bounded/wrap-safe enumeration barrier, USB session races, partial writes, cold startup/zero pre-roll, standby/pause/gap without restart, open/close failures, cleanup and no capture");
    return 0;
}
