#include "usb_display_spectrum.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define N USB_AUDIO_SPECTRUM_SAMPLES
#define B USB_AUDIO_SPECTRUM_BANDS
#define PI 3.14159265358979323846

static void tone(int16_t *out, double bin, double gain, int dc)
{
    for(unsigned i=0;i<N;i++)
        out[i]=(int16_t)(dc+lround(gain*sin(2*PI*bin*i/N+0.23)));
}

static unsigned peak_band(const uint8_t *levels)
{
    unsigned max=0;
    for(unsigned i=1;i<B;i++)if(levels[i]>levels[max])max=i;
    return max;
}

static void validate_window(void)
{
    int16_t samples[N+17], snap[N];
    usb_audio_spectrum_window_t w={0};
    for(unsigned i=0;i<N+17;i++)samples[i]=(int16_t)(i+1);
    const uint32_t before_wrap=UINT32_MAX-19U;
    assert(!usb_audio_spectrum_copy(&w,snap,before_wrap));
    usb_audio_spectrum_append(&w,samples,32,before_wrap);
    assert(usb_audio_spectrum_copy(&w,snap,before_wrap));
    for(unsigned i=0;i<N-32;i++)assert(snap[i]==0);
    assert(!memcmp(snap+N-32,samples,32*sizeof(*snap)));
    usb_audio_spectrum_append(&w,samples+32,N-15,before_wrap+1U);
    assert(usb_audio_spectrum_copy(&w,snap,0)&&!memcmp(snap,samples+17,sizeof(snap)));
    assert(!usb_audio_spectrum_copy(&w,snap,51));
    usb_audio_spectrum_append(&w,samples,N+17,55);
    assert(usb_audio_spectrum_copy(&w,snap,55)&&!memcmp(snap,samples+17,sizeof(snap)));

    uint8_t levels[B];
    tone(samples,6,20000,0);
    usb_audio_spectrum_append(&w,samples,N,56);
    assert(usb_audio_spectrum_copy(&w,snap,56));
    usb_audio_spectrum_compute(snap,levels);
    assert(peak_band(levels)==5);
    tone(samples,38,20000,0);
    usb_audio_spectrum_append(&w,samples,N,57);
    assert(usb_audio_spectrum_copy(&w,snap,57));
    usb_audio_spectrum_compute(snap,levels);
    assert(peak_band(levels)==23);
}

int main(void)
{
    validate_window();
    int16_t samples[N];
    uint8_t levels[B];
    const unsigned bins[B]={1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,18,20,22,24,27,30,
                            33,37,41,47,53,60,69,78,89,101};
    for(unsigned b=0;b<B;b++){
        tone(samples,bins[b],20000,10000);
        usb_audio_spectrum_compute(samples,levels);
        assert(peak_band(levels)==b&&levels[b]>220);
        for(unsigned i=0;i<B;i++)if(i+1<b||i>b+1)assert(levels[i]<55);
        uint8_t loud=levels[b];
        tone(samples,bins[b],2000,-10000);
        usb_audio_spectrum_compute(samples,levels);
        assert(peak_band(levels)==b);
        /* 20 dB separation on the ~57 dB, 8-bit display scale. */
        assert(loud-levels[b]>=73&&loud-levels[b]<=91);
    }
    for(unsigned i=0;i<N;i++)samples[i]=INT16_MIN;
    usb_audio_spectrum_compute(samples,levels);
    for(unsigned i=0;i<B;i++)assert(levels[i]==0);
#ifdef USB_AUDIO_SPECTRUM_VECTOR_TEST
    uint32_t random=1;
    for(unsigned round=0;round<128;round++){
        uint8_t scalar[B];
        for(unsigned i=0;i<N;i++){
            random=random*1664525U+1013904223U;
            samples[i]=(int16_t)(random>>16);
        }
        usb_audio_spectrum_compute_scalar(samples,scalar);
        usb_audio_spectrum_compute(samples,levels);
        assert(!memcmp(scalar,levels,B));
    }
#endif
    puts("Spectrum PASS: all 32 tone bands, dynamic level, DC rejection, latest PCM immediately visible, expiry and timer wrap");
    return 0;
}
