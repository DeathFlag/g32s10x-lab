#include "usb_display_audio_pcm.h"
#include <stdbool.h>
#include <string.h>
#include "usb_display_audio_fir.h"
#ifdef HUB_LOCAL_MUSIC
#include "usb_display_library.h"
#endif

_Static_assert((USB_AUDIO_FIFO_FRAMES&(USB_AUDIO_FIFO_FRAMES-1U))==0U,"Power-of-two FIR ring");

void usb_audio_pcm_reset(usb_audio_pcm_t *p)
{
    p->dropped_frames += p->count;
    p->reset_discard_frames += p->count;
    p->head=p->count=p->phase=0;
    p->partial_count=0;
    p->correction=p->gain=0;
    p->silent_frames=0;
    p->tail_start=p->last_output;
    p->tail_left=p->last_output ? USB_AUDIO_TAIL_FRAMES : 0U;
    /* Erase only the 15 samples preceding the new head, not the whole FIFO. */
    memset(p->samples+USB_AUDIO_FIFO_FRAMES-USB_AUDIO_FIR_LEFT,0,
           USB_AUDIO_FIR_LEFT*sizeof(p->samples[0]));
}

void usb_audio_pcm_silence(usb_audio_pcm_t *p, int16_t *out, uint32_t frames)
{
    for(uint32_t i=0;i<frames;i++){
        p->last_output=p->tail_left ? p->tail_start*(int32_t)(--p->tail_left)/(int32_t)USB_AUDIO_TAIL_FRAMES : 0;
        out[i]=(int16_t)p->last_output;
    }
}

static void push_frame(usb_audio_pcm_t *p, const uint8_t *v)
{
    int32_t left=(int16_t)((uint16_t)v[0]|((uint16_t)v[1]<<8));
    int32_t right=(int16_t)((uint16_t)v[2]|((uint16_t)v[3]<<8));
#ifdef HUB_LOCAL_MUSIC
    hub_library_frame(left,right);
#endif
    if(p->count==USB_AUDIO_FIFO_CAPACITY){
        p->head=(p->head+1U)%USB_AUDIO_FIFO_FRAMES;
        p->count--;p->dropped_frames++;p->phase=0;
        p->overflow_frames++;
    }
    uint32_t at=(p->head+p->count)&(USB_AUDIO_FIFO_FRAMES-1U);
    int16_t mono=(int16_t)((left+right)/2);
    p->samples[at]=mono;
    if(at<USB_AUDIO_FIR_TAPS-1U)p->samples[at+USB_AUDIO_FIFO_FRAMES]=mono;
    p->count++;p->input_frames++;
}

/* The host vector build checks the same grouping and accumulation order as AIE. */
#if !defined(USB_AUDIO_FIR_SCALAR) && defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
#include <riscv_aie.h>
#define USB_AUDIO_FIR_VECTOR 1
typedef aie_vint16_t fir_vec16_t __attribute__((aligned(16), may_alias));
typedef aie_vint32_t fir_vec32_t;
/* G32S107 has widening multiply in vector registers, but its AIE
 * implementation traps on the extended sum-register instructions. */
static inline fir_vec32_t fir_products(fir_vec16_t v, fir_vec16_t c)
{
    return _aie_smulhe(v,c)+_aie_smulho(v,c);
}

static inline fir_vec16_t fir_load(const int16_t *v)
{
    return (fir_vec16_t)_aie_lavh((aie_vint16_t *)v,0);
}

static inline fir_vec16_t fir_coefficients(const int16_t *v)
{
    return *(const fir_vec16_t *)v;
}
#elif defined(USB_AUDIO_FIR_VECTOR_TEST)
#define USB_AUDIO_FIR_VECTOR 1
typedef int16_t fir_vec16_t __attribute__((vector_size(16)));
typedef int32_t fir_vec32_t __attribute__((vector_size(16)));

static inline fir_vec32_t fir_products(fir_vec16_t v, fir_vec16_t c)
{
    fir_vec32_t even={v[0],v[2],v[4],v[6]},odd={v[1],v[3],v[5],v[7]};
    return even*(fir_vec32_t){c[0],c[2],c[4],c[6]} +
            odd*(fir_vec32_t){c[1],c[3],c[5],c[7]};
}

static inline fir_vec16_t fir_load(const int16_t *v)
{
    fir_vec16_t samples;
    memcpy(&samples,v,sizeof(samples));
    return samples;
}

#define fir_coefficients fir_load
#endif

static inline __attribute__((always_inline))
int32_t fir_sample(const usb_audio_pcm_t *p, bool scalar)
{
    /* Integer phase is an exact identity, including full-scale samples. */
    if(!p->phase)return p->samples[p->head];
    const int16_t *v=p->samples+((p->head+USB_AUDIO_FIFO_FRAMES-USB_AUDIO_FIR_LEFT)&(USB_AUDIO_FIFO_FRAMES-1U));
    unsigned row=p->phase>>9, fraction=p->phase&511U;
    const int16_t *a=usb_audio_fir[row],*b=usb_audio_fir[row+1U];
    int32_t x=0,y=0;
#ifdef USB_AUDIO_FIR_VECTOR
    if(!scalar){
        _Static_assert(USB_AUDIO_FIR_TAPS == 32U,"Four vectors per FIR phase");
        fir_vec32_t vx={0},vy={0};
        #pragma GCC unroll 4
        for(unsigned i=0;i<USB_AUDIO_FIR_TAPS;i+=8U){
            /* The mirrored window is contiguous at any S16 alignment. */
            fir_vec16_t samples=fir_load(v+i);
            vx+=fir_products(samples,fir_coefficients(a+i));
            vy+=fir_products(samples,fir_coefficients(b+i));
        }
        x=vx[0]+vx[1]+vx[2]+vx[3];
        y=vy[0]+vy[1]+vy[2]+vy[3];
    }else
#else
    (void)scalar;
#endif
    {
        for(unsigned i=0;i<USB_AUDIO_FIR_TAPS;i++){
            x+=(int32_t)v[i]*a[i];y+=(int32_t)v[i]*b[i];
        }
    }
    /* Dot products fit int32 (generator verifies the absolute-sum bound).
     * Widen the single phase interpolation, round symmetrically to S16 units. */
    int64_t q=(int64_t)x*(512U-fraction)+(int64_t)y*fraction;
    return (int32_t)((q+(q>=0?4194304LL:-4194304LL))/8388608LL);
}

void usb_audio_pcm_push(usb_audio_pcm_t *p, const uint8_t *data, size_t bytes)
{
    if(p->partial_count){
        size_t n=4U-p->partial_count;if(n>bytes)n=bytes;
        memcpy(p->partial+p->partial_count,data,n);
        p->partial_count+=(uint8_t)n;data+=n;bytes-=n;
        if(p->partial_count==4){push_frame(p,p->partial);p->partial_count=0;}
    }
    while(bytes>=4){push_frame(p,data);data+=4;bytes-=4;}
    if(bytes){memcpy(p->partial,data,bytes);p->partial_count=(uint8_t)bytes;}
}

static inline __attribute__((always_inline))
uint32_t render_pcm(usb_audio_pcm_t *p, int16_t *out, uint32_t frames,
                    uint32_t dma_queued, bool scalar)
{
    /* The USB host and the PWMA crystal are independent clocks. Slowly adapt
     * consumption to the total local queue, rather than accumulating seconds
     * of delay or periodically dropping an entire audio block. +/-1495 ppm
     * is bounded; large stalls use the explicit XRUN recovery path. */
    int32_t desired=((int32_t)p->count+(int32_t)dma_queued-(int32_t)USB_AUDIO_QUEUE_TARGET)/4;
    if(desired>98)desired=98;
    if(desired< -98)desired=-98;
    if(p->correction<desired)p->correction++;
    if(p->correction>desired)p->correction--;
    uint32_t done=0,step=(uint32_t)(65536+p->correction);
    while(done<frames&&p->count>USB_AUDIO_FIR_RIGHT){
        int32_t value=fir_sample(p,scalar);
        /* Leading zero packets must not consume the fade before the first
         * audible sample. Re-arm after 100 ms of EXACT digital zero only;
         * never gate quiet music or reset the gain at a zero crossing. */
        if(value==0){
            if(p->silent_frames<USB_AUDIO_SILENCE_REARM)p->silent_frames++;
            if(p->silent_frames==USB_AUDIO_SILENCE_REARM)p->gain=0;
        }else p->silent_frames=0;
        if((value!=0||p->gain>0)&&p->gain<32768){p->gain+=69;if(p->gain>32768)p->gain=32768;}
        int32_t scaled=p->gain==32768?value:(int32_t)((int64_t)value*p->gain/32768);
        if(p->master_enabled){
            /* At most 1/480 full scale per frame, including mute/unmute. */
            int32_t diff=p->master_target-p->master_gain;
            p->master_gain+=diff>68?68:diff< -68?-68:diff;
            scaled=(int32_t)((int64_t)scaled*p->master_gain/32768);
        }
        if(scaled>32767){scaled=32767;p->limited_frames++;}
        if(scaled< -32768){scaled=-32768;p->limited_frames++;}
        uint32_t peak=(uint32_t)(scaled<0?-scaled:scaled);
        if(peak>p->output_peak)p->output_peak=peak;
        p->last_output=scaled;p->tail_left=0;
        out[done++]=(int16_t)p->last_output;
        p->phase+=step;
        uint32_t consumed=p->phase>>16;p->phase&=65535U;
        p->head=(p->head+consumed)%USB_AUDIO_FIFO_FRAMES;p->count-=consumed;
    }
    p->output_frames+=done;
    return done;
}


uint32_t usb_audio_pcm_render(usb_audio_pcm_t *p, int16_t *out,
                              uint32_t frames, uint32_t dma_queued)
{
    return render_pcm(p,out,frames,dma_queued,false);
}

#if defined(HUB_BENCH) || defined(USB_AUDIO_FIR_VECTOR_TEST)
__attribute__((optimize("no-tree-vectorize")))
uint32_t usb_audio_pcm_render_scalar(usb_audio_pcm_t *p, int16_t *out,
                                     uint32_t frames, uint32_t dma_queued)
{
    return render_pcm(p,out,frames,dma_queued,true);
}
#endif
