#include "usb_display_spectrum.h"
#include <string.h>

#define FFT_N USB_AUDIO_SPECTRUM_SAMPLES
#define WINDOW_AGE_MS (3U * USB_AUDIO_SPECTRUM_PERIOD_MS)

void usb_audio_spectrum_append(usb_audio_spectrum_window_t *w, const int16_t *samples,
                               unsigned count, uint32_t now)
{
    if(!count)return;
    if(count>FFT_N){samples+=count-FFT_N;count=FFT_N;}
    unsigned first=FFT_N-w->next;
    if(first>count)first=count;
    memcpy(w->samples+w->next,samples,first*sizeof(*samples));
    memcpy(w->samples,samples+first,(count-first)*sizeof(*samples));
    w->next=(w->next+count)&(FFT_N-1);
    w->count+=count;
    if(w->count>FFT_N)w->count=FFT_N;
    w->at=now;
}

bool usb_audio_spectrum_copy(const usb_audio_spectrum_window_t *w, int16_t *out, uint32_t now)
{
    if(!w->count || (uint32_t)(now-w->at)>=WINDOW_AGE_MS)return false;
    unsigned first_at=(w->next+FFT_N-w->count)&(FFT_N-1);
    unsigned first=FFT_N-first_at;
    if(first>w->count)first=w->count;
    unsigned zeros=FFT_N-w->count;
    memset(out,0,zeros*sizeof(*out));
    memcpy(out+zeros,w->samples+first_at,first*sizeof(*out));
    memcpy(out+zeros+first,w->samples,(w->count-first)*sizeof(*out));
    return true;
}

/* Stages with 4, 8, ... 128 butterflies per group, laid out in Q15.
 * A stage starts at half-4, aligned for four signed 32-bit lanes.
 * The final cosine row also supplies the periodic Hann window. */
static _Alignas(16) const int32_t cosine[252]={
    32768,23170,0,-23170,
    32768,30274,23170,12540,0,-12540,-23170,-30274,
    32768,32138,30274,27246,23170,18205,12540,6393,
    0,-6393,-12540,-18205,-23170,-27246,-30274,-32138,
    32768,32610,32138,31357,30274,28899,27246,25330,
    23170,20788,18205,15447,12540,9512,6393,3212,
    0,-3212,-6393,-9512,-12540,-15447,-18205,-20788,
    -23170,-25330,-27246,-28899,-30274,-31357,-32138,-32610,
    32768,32729,32610,32413,32138,31786,31357,30853,
    30274,29622,28899,28106,27246,26320,25330,24279,
    23170,22006,20788,19520,18205,16846,15447,14010,
    12540,11039,9512,7962,6393,4808,3212,1608,
    0,-1608,-3212,-4808,-6393,-7962,-9512,-11039,
    -12540,-14010,-15447,-16846,-18205,-19520,-20788,-22006,
    -23170,-24279,-25330,-26320,-27246,-28106,-28899,-29622,
    -30274,-30853,-31357,-31786,-32138,-32413,-32610,-32729,
    32768,32758,32729,32679,32610,32522,32413,32286,
    32138,31972,31786,31581,31357,31114,30853,30572,
    30274,29957,29622,29269,28899,28511,28106,27684,
    27246,26791,26320,25833,25330,24812,24279,23732,
    23170,22595,22006,21403,20788,20160,19520,18868,
    18205,17531,16846,16151,15447,14733,14010,13279,
    12540,11793,11039,10279,9512,8740,7962,7180,
    6393,5602,4808,4011,3212,2411,1608,804,
    0,-804,-1608,-2411,-3212,-4011,-4808,-5602,
    -6393,-7180,-7962,-8740,-9512,-10279,-11039,-11793,
    -12540,-13279,-14010,-14733,-15447,-16151,-16846,-17531,
    -18205,-18868,-19520,-20160,-20788,-21403,-22006,-22595,
    -23170,-23732,-24279,-24812,-25330,-25833,-26320,-26791,
    -27246,-27684,-28106,-28511,-28899,-29269,-29622,-29957,
    -30274,-30572,-30853,-31114,-31357,-31581,-31786,-31972,
    -32138,-32286,-32413,-32522,-32610,-32679,-32729,-32758,
};

static _Alignas(16) const int32_t neg_sine[252]={
    0,-23170,-32768,-23170,
    0,-12540,-23170,-30274,-32768,-30274,-23170,-12540,
    0,-6393,-12540,-18205,-23170,-27246,-30274,-32138,
    -32768,-32138,-30274,-27246,-23170,-18205,-12540,-6393,
    0,-3212,-6393,-9512,-12540,-15447,-18205,-20788,
    -23170,-25330,-27246,-28899,-30274,-31357,-32138,-32610,
    -32768,-32610,-32138,-31357,-30274,-28899,-27246,-25330,
    -23170,-20788,-18205,-15447,-12540,-9512,-6393,-3212,
    0,-1608,-3212,-4808,-6393,-7962,-9512,-11039,
    -12540,-14010,-15447,-16846,-18205,-19520,-20788,-22006,
    -23170,-24279,-25330,-26320,-27246,-28106,-28899,-29622,
    -30274,-30853,-31357,-31786,-32138,-32413,-32610,-32729,
    -32768,-32729,-32610,-32413,-32138,-31786,-31357,-30853,
    -30274,-29622,-28899,-28106,-27246,-26320,-25330,-24279,
    -23170,-22006,-20788,-19520,-18205,-16846,-15447,-14010,
    -12540,-11039,-9512,-7962,-6393,-4808,-3212,-1608,
    0,-804,-1608,-2411,-3212,-4011,-4808,-5602,
    -6393,-7180,-7962,-8740,-9512,-10279,-11039,-11793,
    -12540,-13279,-14010,-14733,-15447,-16151,-16846,-17531,
    -18205,-18868,-19520,-20160,-20788,-21403,-22006,-22595,
    -23170,-23732,-24279,-24812,-25330,-25833,-26320,-26791,
    -27246,-27684,-28106,-28511,-28899,-29269,-29622,-29957,
    -30274,-30572,-30853,-31114,-31357,-31581,-31786,-31972,
    -32138,-32286,-32413,-32522,-32610,-32679,-32729,-32758,
    -32768,-32758,-32729,-32679,-32610,-32522,-32413,-32286,
    -32138,-31972,-31786,-31581,-31357,-31114,-30853,-30572,
    -30274,-29957,-29622,-29269,-28899,-28511,-28106,-27684,
    -27246,-26791,-26320,-25833,-25330,-24812,-24279,-23732,
    -23170,-22595,-22006,-21403,-20788,-20160,-19520,-18868,
    -18205,-17531,-16846,-16151,-15447,-14733,-14010,-13279,
    -12540,-11793,-11039,-10279,-9512,-8740,-7962,-7180,
    -6393,-5602,-4808,-4011,-3212,-2411,-1608,-804,
};

#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
#include <riscv_aie.h>
typedef aie_vint32_t spectrum_vec_t __attribute__((aligned(16), may_alias));
#define SPECTRUM_VECTOR 1
#elif defined(USB_AUDIO_SPECTRUM_VECTOR_TEST)
typedef int32_t spectrum_vec_t __attribute__((vector_size(16), aligned(16), may_alias));
#define SPECTRUM_VECTOR 1
#endif

static inline unsigned reverse_byte(unsigned i)
{
    i=((i&0x55U)<<1)|((i>>1)&0x55U);
    i=((i&0x33U)<<2)|((i>>2)&0x33U);
    return ((i&0x0fU)<<4)|(i>>4);
}

static inline void butterfly(int32_t *real, int32_t *imag, unsigned half, int32_t c, int32_t s)
{
    int32_t ar=real[0],ai=imag[0],br=real[half],bi=imag[half];
    int32_t tr=(c*br-s*bi)>>15,ti=(c*bi+s*br)>>15;
    real[0]=(ar+tr)>>1;imag[0]=(ai+ti)>>1;
    real[half]=(ar-tr)>>1;imag[half]=(ai-ti)>>1;
}

#ifdef SPECTRUM_VECTOR
static inline void butterfly_vector(spectrum_vec_t *real, spectrum_vec_t *imag, unsigned half,
                                    spectrum_vec_t c, spectrum_vec_t s)
{
    spectrum_vec_t ar=real[0],ai=imag[0],br=real[half],bi=imag[half];
    spectrum_vec_t tr=(c*br-s*bi)>>15,ti=(c*bi+s*br)>>15;
    real[0]=(ar+tr)>>1;imag[0]=(ai+ti)>>1;
    real[half]=(ar-tr)>>1;imag[half]=(ai-ti)>>1;
}
#endif

static uint8_t level(uint32_t power)
{
    /* Approximate log2 over ~57 dB. FFT peak power for a full-scale
     * bin-centred sine is around 2^22 with this window and normalization. */
    if(power<4)return 0;
    unsigned integer=31U-(unsigned)__builtin_clz(power);
    unsigned fraction=((power<<(31U-integer))>>23)&255U;
    unsigned scaled=((integer-2U)*256U+fraction)*255U/(19U*256U);
    return scaled>255U?255U:(uint8_t)scaled;
}

static inline __attribute__((always_inline))
void compute(const int16_t *samples, uint8_t *out, bool force_scalar)
{
    _Static_assert(FFT_N==256,"Hann table and bit reversal assume 256 samples");
    _Alignas(16) int32_t real[FFT_N],imag[FFT_N]={0};
    int32_t mean=0;
    for(unsigned i=0;i<FFT_N;i++)mean+=samples[i];
    mean/=(int32_t)FFT_N;
    for(unsigned i=0;i<FFT_N;i++){
        int32_t c=cosine[124U+(i&127U)];
        if(i&128U)c=-c;
        int32_t window=(32768-c)/2;
        /* Up to 2^14 magnitude on input after DC removal. Each stage
         * divides by two, leaving room for twiddle and sum rounding. */
        real[reverse_byte(i)]=(((int32_t)samples[i]-mean)*window)>>17;
    }
    for(unsigned i=0;i<FFT_N;i+=2U)butterfly(real+i,imag+i,1,32768,0);
    for(unsigned i=0;i<FFT_N;i+=4U){
        butterfly(real+i,imag+i,2,32768,0);
        butterfly(real+i+1,imag+i+1,2,0,-32768);
    }
    for(unsigned half=4;half<FFT_N;half*=2){
        const int32_t *c=cosine+half-4,*s=neg_sine+half-4;
#ifdef SPECTRUM_VECTOR
        if(!force_scalar){
            const spectrum_vec_t *vc=(const spectrum_vec_t *)c,*vs=(const spectrum_vec_t *)s;
            spectrum_vec_t *r=(spectrum_vec_t *)real,*q=(spectrum_vec_t *)imag;
            for(unsigned i=0;i<FFT_N/4U;i+=half/2U)
                for(unsigned j=0;j<half/4U;j++)
                    butterfly_vector(r+i+j,q+i+j,half/4U,vc[j],vs[j]);
        }else
#else
        (void)force_scalar;
#endif
        {
            for(unsigned i=0;i<FFT_N;i+=2U*half)
                for(unsigned j=0;j<half;j++)
                    butterfly(real+i+j,imag+i+j,half,c[j],s[j]);
        }
    }
    /* At 48 kHz bins are 187.5 Hz wide. Keep one bin per low band and
     * progressively pool more high bins (through 20.25 kHz). */
    static const uint8_t edges[]={1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,
                                  19,21,23,25,28,31,35,39,44,50,57,65,74,84,96,109};
    for(unsigned band=0;band<USB_AUDIO_SPECTRUM_BANDS;band++){
        uint32_t peak=0;
        for(unsigned bin=edges[band];bin<edges[band+1];bin++){
            uint32_t power=(uint32_t)(real[bin]*real[bin]+imag[bin]*imag[bin]);
            if(power>peak)peak=power;
        }
        out[band]=level(peak);
    }
}

void usb_audio_spectrum_compute(const int16_t *samples, uint8_t *out)
{
    compute(samples,out,false);
}

#ifdef USB_AUDIO_SPECTRUM_VECTOR_TEST
void usb_audio_spectrum_compute_scalar(const int16_t *samples, uint8_t *out)
{
    compute(samples,out,true);
}
#endif
