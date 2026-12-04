#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "usb_display_audio_pcm.h"

static unsigned input_index;
static void push_tone(usb_audio_pcm_t *p,unsigned count,double hz)
{
    uint8_t bytes[513*4];assert(count<=513);
    for(unsigned i=0;i<count;i++){
        int16_t v=(int16_t)lrint(12000*sin(6.283185307179586*hz*input_index++/48000));
        bytes[4*i]=bytes[4*i+2]=(uint16_t)v&255;
        bytes[4*i+1]=bytes[4*i+3]=(uint16_t)v>>8;
    }
    usb_audio_pcm_push(p,bytes,count*4);
}
static double power(double hz,unsigned phase)
{
    usb_audio_pcm_t p={0};int16_t out[256];input_index=0;
    push_tone(&p,513,hz);p.phase=phase;p.gain=32768;
    double energy=0;
    for(unsigned block=0;block<97;block++){
        assert(p.count==513);
        assert(usb_audio_pcm_render(&p,out,256,511)==256);
        assert(p.phase==phase&&p.correction==0);
        if(block)for(unsigned i=0;i<256;i++)energy+=(double)out[i]*out[i];
        push_tone(&p,256,hz);
    }
    assert(!p.overflow_frames&&!p.limited_frames);
    return energy/(96*256);
}
int main(void)
{
    double frequencies[]={1000,5000,10000,15000,18000,20000};
    unsigned phases[]={0,1,511,512,8191,16384,32768,49151,65000,65535};
    for(unsigned f=0;f<sizeof(frequencies)/sizeof(*frequencies);f++){
        double reference=power(frequencies[f],0),worst=0,half=0;
        for(unsigned k=0;k<sizeof(phases)/sizeof(*phases);k++){
            double db=10*log10(power(frequencies[f],phases[k])/reference);
            if(fabs(db)>fabs(worst))worst=db;
            if(phases[k]==32768)half=db;
            assert(fabs(db)<0.10);
        }
        printf("FIR frequency %.0f Hz: half-phase=%+.4f dB, worst tested phase=%+.4f dB\n",frequencies[f],half,worst);
    }
    /* Both drift limits cross every table boundary and the phase wrap many
     * times. Compare actual output with the continuous 20 kHz test signal. */
    for(int drift=-98;drift<=98;drift+=196){
        usb_audio_pcm_t stream={0};int16_t block_out[256];input_index=0;
        push_tone(&stream,513,20000);stream.gain=32768;stream.correction=drift;
        uint64_t position=0;double error=0,signal=0;
        for(unsigned block=0;block<120;block++){
            unsigned queued=(unsigned)((int)USB_AUDIO_QUEUE_TARGET+4*drift-(int)stream.count);
            assert(usb_audio_pcm_render(&stream,block_out,256,queued)==256&&stream.correction==drift);
            for(unsigned i=0;i<256;i++){
                double expected=12000*sin(6.283185307179586*20000*(double)position/(48000*65536.0));
                if(block){double d=block_out[i]-expected;error+=d*d;signal+=expected*expected;}
                position+=(uint32_t)(65536+drift);
            }
            push_tone(&stream,513-stream.count,20000);
        }
        double residual=10*log10(error/signal);
        assert(residual< -60&&!stream.limited_frames&&!stream.overflow_frames);
        printf("FIR moving-phase %+d Q16 drift: 20 kHz residual %.2f dB relative to signal\n",drift,residual);
    }
    /* Reconstructed peaks above S16 must saturate, never wrap in sign. */
    usb_audio_pcm_t p={0};uint8_t bytes[4096];int16_t out[512];
    for(unsigned i=0;i<1024;i++){
        int16_t v=i<256?32767:-32768;
        bytes[i*4]=bytes[i*4+2]=(uint16_t)v&255;
        bytes[i*4+1]=bytes[i*4+3]=(uint16_t)v>>8;
    }
    usb_audio_pcm_push(&p,bytes,sizeof(bytes));p.phase=32768;p.gain=32768;
    assert(usb_audio_pcm_render(&p,out,512,0)==512);
    assert(p.limited_frames>0&&p.output_peak==32768);
    assert(out[128]==32767&&out[384]==-32768);
    /* Capacity preserves past history and reports overflow separately from reset. */
    usb_audio_pcm_reset(&p);
    for(unsigned i=0;i<5;i++)usb_audio_pcm_push(&p,bytes,sizeof(bytes));
    assert(p.count==USB_AUDIO_FIFO_CAPACITY&&p.overflow_frames==5120-USB_AUDIO_FIFO_CAPACITY);
    assert(p.dropped_frames==p.overflow_frames+p.reset_discard_frames);
    puts("FIR quality PASS: 1-20 kHz/10 phase positions, many ring wraps, saturating full-scale reconstruction, separate overflow/reset counters");
    return 0;
}
