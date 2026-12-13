#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include "usb_display_audio_pcm.h"

static void stereo(uint8_t *p,int16_t l,int16_t r)
{p[0]=(uint8_t)l;p[1]=(uint16_t)l>>8;p[2]=(uint8_t)r;p[3]=(uint16_t)r>>8;}
#ifdef USB_AUDIO_FIR_VECTOR_TEST
static void test_fir_identity(void)
{
    usb_audio_pcm_t reference={0}, vector;
    uint32_t rand=0x20164e09U;
    for(unsigned i=0;i<USB_AUDIO_FIFO_FRAMES;i++){
        rand=rand*1664525U+1013904223U;
        reference.samples[i]=(int16_t)(rand>>16);
    }
    memcpy(reference.samples+USB_AUDIO_FIFO_FRAMES,reference.samples,
           (USB_AUDIO_FIR_TAPS-1U)*sizeof(int16_t));
    vector=reference;
    /* Cycle every Q16 phase, cover each window alignment and the mirrored
     * region, and compare post-interpolation and saturation S16 output. */
    for(unsigned phase=0;phase<65536U;phase++){
        unsigned at=(phase ^ (phase>>3)) & 31U;
        vector.head=reference.head=at;
        vector.phase=reference.phase=phase;
        vector.gain=reference.gain=32768;
        vector.count=reference.count=USB_AUDIO_PERIOD+USB_AUDIO_FIR_RIGHT+1U;
        int16_t scalar_out,vector_out;
        assert(usb_audio_pcm_render(&vector,&vector_out,1,USB_AUDIO_DMA_TARGET)==1);
        assert(usb_audio_pcm_render_scalar(&reference,&scalar_out,1,USB_AUDIO_DMA_TARGET)==1);
        assert(vector_out==scalar_out);
    }
    puts("FIR scalar/vector PCM: 65536 phases, 0 differing output samples");
}
#endif

int main(void)
{
#ifdef USB_AUDIO_FIR_VECTOR_TEST
    test_fir_identity();
#endif
    usb_audio_pcm_t p={0};uint8_t data[4*5000];int16_t out[USB_AUDIO_PERIOD*2+2];
    int16_t left[]={INT16_MIN,INT16_MAX,32000,-32000,30000,0};
    int16_t right[]={INT16_MIN,INT16_MAX,0,0,-30000,0};
    for(unsigned i=0;i<6;i++)stereo(data+i*4,left[i],right[i]);
    /* Every possible packet split preserves interleaving and signed samples. */
    for(unsigned split=0;split<=24;split++){
        memset(&p,0,sizeof(p));usb_audio_pcm_push(&p,data,split);usb_audio_pcm_push(&p,data+split,24-split);
        assert(p.count==6&&p.partial_count==0);p.gain=32768;
        uint8_t zeros[64]={0};usb_audio_pcm_push(&p,zeros,sizeof(zeros));
        assert(usb_audio_pcm_render(&p,out,5,USB_AUDIO_QUEUE_TARGET-22)==5);
        for(unsigned i=0;i<5;i++)assert(out[i]==(left[i]+right[i])/2);
    }
    memset(&p,0,sizeof(p));
    for(unsigned i=0;i<5000;i++)stereo(data+i*4,(int16_t)i,(int16_t)i);
    usb_audio_pcm_push(&p,data,sizeof(data));
    assert(p.count==USB_AUDIO_FIFO_CAPACITY&&p.dropped_frames==5000-USB_AUDIO_FIFO_CAPACITY&&p.samples[p.head]==5000-USB_AUDIO_FIFO_CAPACITY);
    uint64_t dropped=p.dropped_frames;usb_audio_pcm_reset(&p);
    assert(!p.count&&!p.partial_count&&!p.phase&&!p.gain&&p.dropped_frames==dropped+USB_AUDIO_FIFO_CAPACITY);
    memset(&p,0,sizeof(p));
    for(unsigned i=0;i<600;i++)stereo(data+i*4,32767,32767);
    usb_audio_pcm_push(&p,data,2400);out[480]=12345;
    assert(usb_audio_pcm_render(&p,out,480,USB_AUDIO_QUEUE_TARGET-2200)==480&&out[480]==12345);
    assert(out[0]>0&&out[0]<200&&out[479]==32767);
    for(unsigned i=1;i<480;i++)assert(out[i]>=out[i-1]);


    /* UAC1 ramps live audio in both directions, even at full scale.
     * An actual mute must reach digital zero and leave the target intact. */
    memset(&p,0,sizeof(p));
    p.master_enabled=1;p.master_gain=32768;p.gain=32768;
    usb_audio_pcm_push(&p,data,2400);
    assert(usb_audio_pcm_render(&p,out,500,USB_AUDIO_QUEUE_TARGET-600)==500);
    for(unsigned i=1;i<500;i++)assert(out[i]<=out[i-1]&&out[i-1]-out[i]<=69);
    assert(out[499]==0&&p.master_gain==0);
    p.master_target=16384;usb_audio_pcm_push(&p,data,2400);
    assert(usb_audio_pcm_render(&p,out,500,USB_AUDIO_QUEUE_TARGET-p.count)==500);
    for(unsigned i=1;i<500;i++)assert(out[i]>=out[i-1]&&out[i]-out[i-1]<=69);
    assert(out[499]==16383&&p.master_gain==p.master_target);
    puts("UAC1 PCM PASS: full scale, mute ramp, silence, half gain and bounded slope");

    /* Long leading digital silence cannot consume the first-sound fade. */
    memset(&p,0,sizeof(p));memset(data,0,sizeof(data));
    for(unsigned period=0;period<24;period++){
        usb_audio_pcm_push(&p,data,256*4);
        usb_audio_pcm_render(&p,out,240,USB_AUDIO_QUEUE_TARGET-p.count);
        assert(p.gain==0);
    }
    usb_audio_pcm_reset(&p);
    for(unsigned i=0;i<600;i++)stereo(data+i*4,-32768,-32768);
    usb_audio_pcm_push(&p,data,600*4);
    assert(usb_audio_pcm_render(&p,out,480,USB_AUDIO_QUEUE_TARGET-p.count)==480);
    assert(out[0]<0&&out[0]>=-70&&out[479]==-32768);
    for(unsigned i=1;i<480;i++)assert(out[i]<=out[i-1]&&out[i-1]-out[i]<=70);
    /* Missing data ramps the last submitted value to exactly zero in 5 ms. */
    usb_audio_pcm_reset(&p);
    usb_audio_pcm_silence(&p,out,240);
    assert(out[0]>-32768&&out[0]<-32000&&out[239]==0);
    for(unsigned i=1;i<240;i++)assert(out[i]>=out[i-1]&&out[i]-out[i-1]<=137);
    usb_audio_pcm_silence(&p,out,240);for(unsigned i=0;i<240;i++)assert(out[i]==0);
    /* Once playing, a zero crossing or very quiet music is never gated. */
    memset(&p,0,sizeof(p));p.gain=32768;
    for(unsigned i=0;i<600;i++)stereo(data+i*4,i%2?1:0,i%2?1:0);
    usb_audio_pcm_push(&p,data,600*4);
    assert(usb_audio_pcm_render(&p,out,480,USB_AUDIO_QUEUE_TARGET-p.count)==480);
    assert(p.gain==32768);for(unsigned i=0;i<480;i++)assert(out[i]==(int)(i%2));
    /* 100 ms exact zero re-arms a later onset within the SAME USB stream. */
    memset(data,0,sizeof(data));usb_audio_pcm_reset(&p);p.gain=32768;
    for(unsigned period=0;period<22;period++){
        usb_audio_pcm_push(&p,data,256*4);
        usb_audio_pcm_render(&p,out,240,USB_AUDIO_QUEUE_TARGET-p.count);
    }
    assert(p.gain==0);

    for(int ppm=-1000;ppm<=1000;ppm+=1000){
        memset(&p,0,sizeof(p));p.gain=32768;
        for(unsigned i=0;i<1000;i++)stereo(data+i*4,1000,1000);
        usb_audio_pcm_push(&p,data,USB_AUDIO_DMA_TARGET*4);
        int64_t remainder=0;unsigned low=UINT_MAX,high=0;
        for(unsigned period=0;period<(120U*USB_AUDIO_RATE/USB_AUDIO_PERIOD);period++){
            remainder+=(int64_t)USB_AUDIO_PERIOD*(1000000+ppm);
            unsigned input=(unsigned)(remainder/1000000);remainder%=1000000;
            usb_audio_pcm_push(&p,data,input*4);
            unsigned made=usb_audio_pcm_render(&p,out,USB_AUDIO_PERIOD,USB_AUDIO_PERIOD);
            assert(made==USB_AUDIO_PERIOD&&p.dropped_frames==0);
            for(unsigned i=0;i<made;i++)assert(period==0||out[i]==1000);
            if(p.count<low)low=p.count;if(p.count>high)high=p.count;
        }
        assert(low>20&&high<USB_AUDIO_FIFO_FRAMES-50);
        printf("Clock drift %+d ppm: 120 seconds, fifo=%u..%u, correction=%d, no XRUN/drop\n",ppm,low,high,p.correction);
    }
    puts("Audio PCM PASS: all byte splits, stereo mix/signed extrema, bounded FIFO, guards, fade, reset and long drift adaptation");
    return 0;
}
