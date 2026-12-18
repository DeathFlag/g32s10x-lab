/* UAC1 speaker: USB callbacks publish intent; one worker owns audio/DMA. */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "im_config.h"
#include "im_cache.h"
#include "im_log.h"
#include "im_shell.h"
#include "im_time.h"
#include "os/os.h"
#include "audio/audio.h"
#include "usb_display_uac_compat.h"
#include USB_DISPLAY_UAC_HEADER
#include "usb_display_audio.h"
#include "usb_display_audio_pcm.h"
#include "usb_display_spectrum.h"
#ifdef HUB_LOCAL_MUSIC
#include "usb_display_library.h"
#endif
#include "usb_display_audio_boot.h"

#define DMA_PERIODS 6U
#define USB_READ_BYTES 1024U

_Static_assert((USB_AUDIO_PERIOD * sizeof(int16_t)) % IM_CACHE_MAX_LINE_SIZE_BYTES == 0U,
               "Every audio DMA period must be cache-line aligned");

static thread_ptr_t worker;
static struct { bool wanted, exit; uint32_t generation; } request;
static audio_stream_t *stream;
static bool owns_core;
static int16_t dma_ring[USB_AUDIO_PERIOD*DMA_PERIODS] __attribute__((aligned(IM_CACHE_MAX_LINE_SIZE_BYTES)));
static int16_t output[USB_AUDIO_PERIOD];
static uint8_t usb_bytes[USB_READ_BYTES];
static usb_audio_pcm_t pcm;
static usb_audio_spectrum_window_t spectrum;
static struct {
    bool requested, running, warming;
    int error;
    const char *open_step;
    uint32_t opens, xruns, read_errors, fifo_frames, dma_frames, local_delay_us;
    int32_t correction_ppm;
    uint64_t usb_bytes, input_frames, output_frames, dropped_frames;
    uint64_t overflow_frames, reset_discard_frames, limited_frames;
    uint64_t gap_fill, prefill_fill, idle_fill, warm_fill, render_us;
    uint32_t gaps, render_calls, render_max_us, output_peak;
    uint32_t boot_frames_queued, boot_cycles;
} status;

static void publish(bool active, bool playing, int error, uint32_t queued)
{
    os_enter_critical();
    status.requested=active;status.running=playing;status.error=error;
    status.fifo_frames=pcm.count;status.dma_frames=queued;
    status.local_delay_us=(pcm.count+queued)*1000000U/USB_AUDIO_RATE;
    status.correction_ppm=pcm.correction*1000000/65536;
    status.input_frames=pcm.input_frames;status.output_frames=pcm.output_frames;
    status.dropped_frames=pcm.dropped_frames;
    status.overflow_frames=pcm.overflow_frames;
    status.reset_discard_frames=pcm.reset_discard_frames;
    status.limited_frames=pcm.limited_frames;status.output_peak=pcm.output_peak;
    os_exit_critical();
}

static int playback_start(u32 rate)
{
    os_enter_critical();
    request.wanted=(rate==USB_AUDIO_RATE);request.generation++;spectrum.count=0;
    os_exit_critical();
    return rate==USB_AUDIO_RATE?0:-EINVAL;
}
static void playback_stop(void)
{
    os_enter_critical();request.wanted=false;request.generation++;spectrum.count=0;os_exit_critical();
}
static void audio_connect(int connected)
{
    if(!connected)playback_stop();
}
/* Master volume: -50..0 dB, 0.5 dB resolution. USB publishes targets
 * only. Keep the bias warmup and the PCM tail in the worker's domain. */
static int16_t master_db;
static bool master_muted;
static uint32_t feature_sets,feature_gets;

int16_t usb_display_gain(bool *muted)
{
    os_enter_critical();
    int16_t db=master_db;
    *muted=master_muted;
    os_exit_critical();
    return db;
}

void usb_display_gain_set(unsigned level)
{
    if(level>100)return;
    os_enter_critical();
    master_db=((int)level-100)*128;
    os_exit_critical();
}

void usb_display_gain_toggle(void)
{
    os_enter_critical();
    master_muted=!master_muted;
    os_exit_critical();
}

static int master_control(uint8_t cs,uint8_t op,void *buf,uint16_t n)
{
    uint8_t *b=buf;
    if(!buf||(cs!=1&&cs!=2)||n!=cs)return -EINVAL;
    if(op==1){
        int16_t db=cs==2?(int16_t)(b[0]|(b[1]<<8)):0;
        if(cs==1&&b[0]>1)return -EINVAL;
        if(db>0)db=0;
        if(db< -50*256)db=-50*256;
        os_enter_critical();
        if(cs==1)master_muted=b[0]!=0;
        else master_db=-((-db+64)/128)*128;
        feature_sets++;
        os_exit_critical();
    }else{
        if(op<0x81||op>(cs==1?0x81:0x84))return -EINVAL;
        os_enter_critical();
        int16_t v=op==0x82?-50*256:op==0x83?0:op==0x84?128:master_db;
        b[0]=cs==1?master_muted:(uint8_t)v;
        if(cs==2)b[1]=(uint16_t)v>>8;
        feature_gets++;
        os_exit_critical();
    }
    return n;
}

static int32_t gain_target(int16_t db,bool mute)
{
    /* Q15 lookup, rounded amplitude 10^(dB/20). */
    static const uint16_t gain[]={
        32768,30935,29205,27571,26029,24573,23198,21900,20675,19519,
        18427,17396,16423,15504,14637,13818,13045,12315,11627,10976,
        10362,9783,9235,8719,8231,7771,7336,6925,6538,6172,
        5827,5501,5193,4903,4629,4370,4125,3894,3677,3471,
        3277,3093,2920,2757,2603,2457,2320,2190,2068,1952,
        1843,1740,1642,1550,1464,1382,1305,1232,1163,1098,
        1036,978,924,872,823,777,734,693,654,617,
        583,550,519,490,463,437,413,389,368,347,
        328,309,292,276,260,246,232,219,207,195,
        184,174,164,155,146,138,130,123,116,110,
        104,
    };
    return mute?0:gain[-db/128];
}

static u32 rates[]={USB_AUDIO_RATE};
static USB_DISPLAY_UAC_PARAMS params={
    .p_chmask=0x03U, .p_ssize=2U, .p_srate_num=1U, .p_srates=rates,
    .p_srate=USB_AUDIO_RATE,
    .p_feature=3U, .p_feature_callback=master_control, .start_playback_callback=playback_start,
    .stop_playback_callback=playback_stop,
    .c_chmask=0U, .c_ssize=2U, .buffer_size_ms=32U, .connect_cb=audio_connect,
};
USB_DISPLAY_UAC_PARAMS *usb_display_audio_params(void){return &params;}

static error_code_t close_stream(void)
{
    if(!stream)return IM_OK;
    error_code_t ret=audio_stream_close(stream);
    if(ret==IM_OK)stream=NULL;
    /* On failure retain the handle and static DMA memory for cleanup retry. */
    return ret;
}
static void set_open_step(const char *step)
{
    os_enter_critical();status.open_step=step;os_exit_critical();
}
static error_code_t open_stream(void)
{
    error_code_t ret;audio_device_t *device=NULL;
    if(!audio_is_initialized()){
        set_open_step("core_init");
        ret=audio_init();if(ret!=IM_OK)return ret;owns_core=true;
    }
    set_open_step("device_get");
    ret=audio_device_get("pwma-playback",&device);if(ret!=IM_OK)return ret;
    audio_stream_open_config_t config={
        .stream={.format={.sample_rate=IM_AUDIO_SAMPLE_RATE_48000_HZ,
            .sample_width=IM_AUDIO_SAMPLE_WIDTH_16_BITS,.channels=1U},
            .period_frames=USB_AUDIO_PERIOD,.period_count=DMA_PERIODS,
            .min_start_frames=USB_AUDIO_DMA_TARGET},
        .buffer={.data=dma_ring,.data_bytes=sizeof(dma_ring)},
    };
    set_open_step("stream_open");
    ret=audio_stream_open(device,&config,&stream);
    if(ret==IM_OK){
        os_enter_critical();status.opens++;status.open_step="ready";os_exit_critical();
        IM_LOGI("usb_audio: PWMA/DMA 48000 Hz mono, USB stereo S16LE");
    }
    return ret;
}

static void audio_worker(void *unused)
{
    (void)unused;
    uint32_t generation=UINT32_MAX,retry_at=0,pending=0,sent=0;
    uint32_t boot_generated=0,boot_written=0,valid_pending=0;
    int16_t last_queued=0;
    bool playing=false,feeding=false,warmed=false,gap=false;int error=0,last_error=0;
    for(;;){
        bool active,exit;uint32_t current;
        os_enter_critical();active=request.wanted;exit=request.exit;current=request.generation;os_exit_critical();
        if(exit)break;
        uint32_t now=sys_time_get_ms();
        if(current!=generation){
            /* Keep the zero carrier alive across host start/stop/rate callbacks.
             * Fade from the last actually queued sample, not an unwritten block. */
            /* A host callback must not truncate an in-flight bias-ramp block. */
            if(warmed)pending=sent=0;
            feeding=gap=false;pcm.last_output=warmed?last_queued:0;
            usb_audio_pcm_reset(&pcm);generation=current;
#ifdef HUB_LOCAL_MUSIC
            hub_library_gap();
#endif
        }
        if(error||(stream==NULL)){
            if((int32_t)(now-retry_at)<0){os_msleep(5U);continue;}
            error=close_stream();
            if(error==IM_OK)error=open_stream();
            if(error){
                if(error!=last_error)IM_LOGE("usb_audio: sink unavailable ret=%d",error);
                last_error=error;retry_at=now+500U;publish(active,false,error,0);os_msleep(5U);continue;
            }
            last_error=0;playing=feeding=warmed=gap=false;pending=sent=0;last_queued=0;
            boot_generated=boot_written=0;
            os_enter_critical();status.boot_cycles++;status.boot_frames_queued=0;status.warming=true;os_exit_critical();
            pcm.last_output=0;usb_audio_pcm_reset(&pcm);
            os_enter_critical();spectrum.count=0;os_exit_critical();
        }

        /* Bound each drain so a busy USB source cannot monopolize the CPU. */
        for(unsigned i=0;active&&i<4;i++){
            int n=USB_DISPLAY_UAC_PLAYBACK_READ(usb_bytes,sizeof(usb_bytes));
            if(n<=0){
                if(n<0){os_enter_critical();status.read_errors++;os_exit_critical();}
                break;
            }
            os_enter_critical();bool same=request.generation==generation&&!request.exit;os_exit_critical();
            if(!same)break;
            usb_audio_pcm_push(&pcm,usb_bytes,(unsigned)n);
#ifdef HUB_LOCAL_MUSIC
            hub_library_commit(now);
#endif
            os_enter_critical();status.usb_bytes+=(unsigned)n;os_exit_critical();
            if((unsigned)n<sizeof(usb_bytes))break;
        }
        os_enter_critical();bool same=request.generation==generation&&!request.exit;os_exit_critical();
        if(!same)continue;
        audio_stream_state_t state;
        error=audio_stream_state_get(stream,&state);
        if(error==IM_OK&&(state==AUDIO_STREAM_STATE_XRUN||state==AUDIO_STREAM_STATE_ERROR)){
            os_enter_critical();status.xruns++;os_exit_critical();error=IM_ERR_HARDWARE;
        }
        audio_delay_info_t delay={0};
        if(error==IM_OK)error=audio_stream_delay_get(stream,&delay);
        if(error){
            playing=feeding=false;retry_at=now;publish(active,false,error,0);os_msleep(1U);continue;
        }

        /* Completion follows actual DMA consumption, not wall time or merely
         * filling a pending buffer. The final 60 ms are already zero PCM. */
        if(playing&&!warmed&&boot_written>=USB_AUDIO_BOOT_FRAMES+delay.queued_frames){
            warmed=true;last_queued=0;pcm.last_output=0;usb_audio_pcm_reset(&pcm);
            IM_LOGI("usb_audio: bias soft-start ready (60+240+60 ms)");
        }
        bool warming=!warmed;
        os_enter_critical();status.warming=warming;os_exit_critical();
        /* Complete bias startup before USB music. Idle and pauses keep zero
         * DMA running: no repeated analog bias jumps. Recovery discards data
         * accumulated during warmup, then returns to the ~21 ms queue target. */
        if(active&&!warming&&!feeding&&pcm.count+delay.queued_frames>=USB_AUDIO_QUEUE_TARGET+USB_AUDIO_FIR_RIGHT+1U){
            feeding=true;gap=false;
        }
        for(unsigned i=0;i<2&&delay.queued_frames<USB_AUDIO_DMA_TARGET;i++){
            if(sent==pending){
                uint32_t frames=USB_AUDIO_DMA_TARGET-delay.queued_frames;
                if(frames>USB_AUDIO_PERIOD)frames=USB_AUDIO_PERIOD;
                pending=0U;sent=0;valid_pending=0;
                if(warming){
                    for(uint32_t j=0;j<frames;j++)output[j]=usb_audio_boot_sample(boot_generated+j);
                    if(boot_generated<USB_AUDIO_BOOT_FRAMES){
                        boot_generated+=frames;
                        if(boot_generated>USB_AUDIO_BOOT_FRAMES)boot_generated=USB_AUDIO_BOOT_FRAMES;
                    }
                    pending=frames;
                    os_enter_critical();status.warm_fill+=frames;os_exit_critical();
                }else if(feeding){
                    uint64_t started=sys_time_get_us();
                    bool muted;
                    int16_t db=usb_display_gain(&muted);
                    pcm.master_target=gain_target(db,muted);
                    pcm.master_enabled=true;
                    pending=usb_audio_pcm_render(&pcm,output,frames,delay.queued_frames);
                    uint32_t cost=(uint32_t)(sys_time_get_us()-started);
                    valid_pending=pending;
                    os_enter_critical();status.render_calls++;status.render_us+=cost;
                    if(cost>status.render_max_us)status.render_max_us=cost;
                    os_exit_critical();
                }
                if(feeding&&pending<frames){
                    feeding=false;gap=true;usb_audio_pcm_reset(&pcm);
#ifdef HUB_LOCAL_MUSIC
                    hub_library_gap();
#endif
                    os_enter_critical();status.gaps++;os_exit_critical();
                }
                if(pending<frames){
                    uint32_t fill=frames-pending;
                    usb_audio_pcm_silence(&pcm,output+pending,fill);
                    /* Generated concealment/zero frames, not DMA-played frames.
                     * Startup/intentional pauses are not starvation events. */
                    os_enter_critical();
                    if(warming)status.warm_fill+=fill;
                    else if(!active)status.idle_fill+=fill;
                    else if(gap)status.gap_fill+=fill;
                    else status.prefill_fill+=fill;
                    os_exit_critical();
                }
                pending=frames;
            }
            if(sent==pending)break;
            uint32_t written=0;
            error=audio_stream_write(stream,output+sent,pending-sent,&written);
            if(error)break;
            if(written){
                last_queued=output[sent+written-1U];
                if(sent<valid_pending){
                    unsigned valid=valid_pending-sent;
                    if(valid>written)valid=written;
                    uint32_t queued_at=sys_time_get_ms();
                    os_enter_critical();
                    if(request.wanted&&request.generation==generation&&!request.exit)
                        usb_audio_spectrum_append(&spectrum,output+sent,valid,queued_at);
                    os_exit_critical();
                }
            }
            sent+=written;delay.queued_frames+=written;
            if(warming){
                boot_written+=written;
                os_enter_critical();status.boot_frames_queued=boot_written;os_exit_critical();
            }
            if(!written)break;
        }
        if(error==IM_OK&&!playing&&delay.queued_frames>=USB_AUDIO_DMA_TARGET){
            error=audio_stream_start(stream);playing=(error==IM_OK);
        }
        publish(active,playing,error,delay.queued_frames);
        if(error){retry_at=now;os_msleep(1U);continue;}
        if(playing){
            uint32_t events=0;
            error_code_t wait=audio_stream_wait(stream,AUDIO_EVENT_PERIOD_DONE|AUDIO_EVENT_XRUN|AUDIO_EVENT_ERROR,2U,&events);
            if(wait!=IM_OK&&wait!=IM_ERR_TIMEOUT){error=wait;retry_at=now;}
        }else os_msleep(1U);
    }
    for(unsigned i=0;i<3;i++){error=close_stream();if(error==IM_OK)break;os_msleep(2U);}
    if(!stream&&owns_core){
        error_code_t ret=audio_deinit();if(ret==IM_OK)owns_core=false;else error=ret;
    }
    usb_audio_pcm_reset(&pcm);publish(false,false,error,0);
    if(error)IM_LOGE("usb_audio: cleanup retained resources ret=%d",error);
}

error_code_t usb_display_audio_start(void)
{
    if(worker)return IM_OK;
    os_enter_critical();memset(&request,0,sizeof(request));memset(&status,0,sizeof(status));spectrum.count=0;os_exit_critical();
    memset(&pcm,0,sizeof(pcm));
    status.warming=true;
    worker=os_thread_create("usb_speaker",4096U,audio_worker,NULL);
    if(!worker)return IM_ERR_NO_MEMORY;
    os_thread_set_priority(worker,OS_priority_high);
    return IM_OK;
}
bool usb_display_audio_wait_ready(uint32_t timeout_ms)
{
    uint32_t started=sys_time_get_ms();
    for(;;){
        os_enter_critical();
        bool ready=status.running&&!status.warming&&status.error==0;
        bool failed=status.error!=0||request.exit;
        os_exit_critical();
        if(failed||!worker)return false;
        if(ready)return true;
        if((uint32_t)(sys_time_get_ms()-started)>=timeout_ms)return false;
        os_msleep(2U);
    }
}
void usb_display_audio_stop(void)
{
    if(!worker)return;
    os_enter_critical();request.exit=true;request.wanted=false;request.generation++;os_exit_critical();
    (void)os_thread_join(worker,NULL);worker=NULL;
}
void usb_display_audio_print_status(void)
{
    os_enter_critical();__typeof__(status) s=status;os_exit_critical();
    bool muted;
    int db=usb_display_gain(&muted);
    im_shell_printf("MASTER db256=%d mute=%u sets=%lu gets=%lu\r\n",db,muted,
                    (unsigned long)feature_sets,(unsigned long)feature_gets);
    im_shell_printf("AUDIO UAC1 stereo16/48000 -> PWMA mono16/48000 requested=%u running=%u error=%d open_step=%s warming=%u boot=soft_bias boot_cycles=%lu boot_queued=%lu\r\n",s.requested,s.running,s.error,s.open_step?s.open_step:"idle",s.warming,(unsigned long)s.boot_cycles,(unsigned long)s.boot_frames_queued);
    im_shell_printf("AUDIO usb_B=%llu input=%llu rendered=%llu dropped=%llu opens=%lu xruns=%lu read_errors=%lu\r\n",
        (unsigned long long)s.usb_bytes,(unsigned long long)s.input_frames,(unsigned long long)s.output_frames,
        (unsigned long long)s.dropped_frames,(unsigned long)s.opens,(unsigned long)s.xruns,(unsigned long)s.read_errors);
    im_shell_printf("AUDIO fifo=%lu dma=%lu local_queue_us=%lu adapt_ppm=%ld volume=UAC1 guard=zero_carrier resampler=fir32; end_to_end=unmeasured\r\n",
        (unsigned long)s.fifo_frames,(unsigned long)s.dma_frames,(unsigned long)s.local_delay_us,(long)s.correction_ppm);
    im_shell_printf("AUDIO gaps=%lu gap_fill=%llu prefill_fill=%llu idle_fill=%llu warm_fill=%llu (generated frames)\r\n",
        (unsigned long)s.gaps,(unsigned long long)s.gap_fill,(unsigned long long)s.prefill_fill,
        (unsigned long long)s.idle_fill,(unsigned long long)s.warm_fill);
    im_shell_printf("AUDIO fifo_overflow=%llu reset_discard=%llu limited=%llu peak=%lu/32768\r\n",
        (unsigned long long)s.overflow_frames,(unsigned long long)s.reset_discard_frames,
        (unsigned long long)s.limited_frames,(unsigned long)s.output_peak);
    im_shell_printf("AUDIO render_calls=%lu avg_us=%llu max_us=%lu us_per_256=%llu (wall time, includes preemption)\r\n",
        (unsigned long)s.render_calls,(unsigned long long)(s.render_calls?s.render_us/s.render_calls:0),
        (unsigned long)s.render_max_us,(unsigned long long)(s.output_frames?s.render_us*256U/s.output_frames:0));
}

bool usb_display_audio_spectrum(uint8_t *levels)
{
    int16_t window[USB_AUDIO_SPECTRUM_SAMPLES];
    os_enter_critical();
    uint32_t generation=request.generation;
    bool active=request.wanted&&!request.exit&&usb_audio_spectrum_copy(&spectrum,window,sys_time_get_ms());
    os_exit_critical();
    if(!active)return false;
    usb_audio_spectrum_compute(window,levels);
    os_enter_critical();
    bool same=request.generation==generation&&!request.exit;
    os_exit_critical();
    return same;
}
