#include "anime_math.h"
#if (defined(ANIME_TNPU) && defined(__riscv_xingenicaie)) || defined(ANIME_HALF_HOST_CHECK)
#include "anime_half_aie.h"
#include "anime_panel.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { EXPAND_OK=1, NARROW_OK=2, WORDS=8192, ROW=2048 };
typedef union {float f[WORDS];uint16_t h[WORDS];} HalfOutput;
typedef struct {
    float x[WORDS],scale[ROW],bias[ROW];
    uint16_t h[WORDS];
    HalfOutput out[2];
} HalfTrial;

/* Odd multiplication permutes every binary16 encoding and mixes normal and
 * exceptional values within one vector. Vary the alignment of both buffers. */
static unsigned verify_lanes(void)
{
    unsigned ok=EXPAND_OK|NARROW_OK;
    uint32_t rng=0x40a72daeU;
    for(unsigned first=0;first<65536 && ok;first+=4){
        uint16_t raw[5],result[5];
        uint16_t *h=raw+((first>>2)&1U),*codes=result+((first>>3)&1U);
        float ref[4],buf[7],f[4],*expanded=buf+((first>>2)&3U);
        for(unsigned j=0;j<4;j++){
            h[j]=(uint16_t)((first+j)*16999U+12347U);
            ref[j]=anime_float(h[j]);
        }
        if(ok&EXPAND_OK){
            an_ordered_expand_four(h,expanded);
            for(unsigned j=0;j<4;j++)if(memcmp(ref+j,expanded+j,sizeof(float))){
                printf("ANIMA ordered expand mismatch half=%04x lane=%u\n",(unsigned)h[j],j);
                ok&=~EXPAND_OK;break;
            }
        }
        for(unsigned edge=0;edge<5 && (ok&NARROW_OK);edge++){
            for(unsigned j=0;j<4;j++){
                unsigned mag=h[j]&0x7fffU;f[j]=ref[j];
                if(edge==4){
                    rng^=rng<<13;rng^=rng>>17;rng^=rng<<5;
                    __builtin_memcpy(f+j,&rng,4);
                }else if(edge && mag<0x7c00U){
                    float mid=mag==0x7bffU?copysignf(65520.f,ref[j]):
                        .5f*(ref[j]+anime_float((uint16_t)(h[j]+1)));
                    f[j]=edge==1?mid:nextafterf(mid,edge==2?-INFINITY:INFINITY);
                }
            }
            aie_vfloat32_t v;__builtin_memcpy(&v,f,sizeof(v));an_ordered_narrow_four(v,codes);
            for(unsigned j=0;j<4;j++)if(codes[j]!=anime_half(f[j])){
                uint32_t bits;__builtin_memcpy(&bits,f+j,4);
                printf("ANIMA ordered narrow mismatch bits=%08lx lane=%u\n",(unsigned long)bits,j);
                ok&=~NARROW_OK;break;
            }
        }
    }
    return ok;
}

static float sample(uint32_t *state,float divisor)
{
    *state=*state*1664525U+1013904223U;
    return (float)((int)(*state>>16)-32768)/divisor;
}

static void fill_trial(HalfTrial *t)
{
    uint32_t seed=0x17314db2U;
    for(unsigned j=0;j<ROW;j++){t->scale[j]=sample(&seed,19453.f);t->bias[j]=sample(&seed,5189.f);}
    for(unsigned i=0;i<WORDS;i++){
        t->x[i]=sample(&seed,1761.f);t->h[i]=anime_half(sample(&seed,2713.f));
    }
    /* Include cancellation, signed zeros, subnormals, infinities and NaNs in
     * the same rows as ordinary network activations. */
    static const uint16_t edge_h[]={0,0x8000,1,0x8001,0x03ff,0x0402,0x7bff,0xfbff,0x7c00,0xfc00,0x7e43,0xfe21};
    for(unsigned i=0;i<sizeof(edge_h)/sizeof(edge_h[0]);i++){
        t->h[i]=edge_h[i];t->x[i+16]=anime_float(edge_h[i]);
    }
    for(unsigned i=64;i<128;i++){
        volatile float product=anime_float(t->h[i])*t->scale[i];
        t->x[i]=-product;
    }
}

static void run_rows(HalfTrial *t,unsigned op,unsigned n,HalfOutput *out)
{
    for(unsigned at=0;at<WORDS;at+=n)switch(op){
    case AN_HALF_EXPAND:an_unpack_half(t->h+at,out->f+at,n);break;
    case AN_HALF_NARROW:an_pack_half(t->x+at,out->h+at,n);break;
    case AN_HALF_SCALE:an_pack_scaled_half(t->x+at,out->h+at,n,1.0721983f);break;
    case AN_HALF_GATE:an_add_gated_half(out->f+at,t->h+at,t->scale,n);break;
    case AN_HALF_MODULATE:an_modulate_half(t->x+at,out->h+at,n,.316737f,.937514f,t->scale,t->bias);break;
    }
}

static uint64_t middle(uint64_t a,uint64_t b,uint64_t c)
{
    if(a>b){uint64_t tmp=a;a=b;b=tmp;}
    if(b>c)b=c;
    return a>b?a:b;
}

static int time_shape(HalfTrial *t,unsigned op,unsigned n,int *selected)
{
    uint64_t times[2][3]={{0}};
    unsigned bit=an_half_bit(op,n),wins=0;
    size_t bytes=WORDS*((op==AN_HALF_EXPAND || op==AN_HALF_GATE)?sizeof(float):sizeof(uint16_t));
    *selected=0;
    an_half_install(bit,bit);
    for(unsigned rep=0;rep<3;rep++){
        for(unsigned turn=0;turn<2;turn++){
            unsigned on=(rep+turn)&1U;HalfOutput *out=t->out+on;
            an_half_allow(on?AN_HALF_CHECKED:AN_HALF_STOCK);
            if(op==AN_HALF_GATE)memcpy(out->f,t->x,sizeof(t->x));
            unsigned before=an_half_calls();
            uint64_t start=an_conv_clock();
            run_rows(t,op,n,out);
            times[on][rep]=an_conv_clock()-start;
            if(an_half_calls()-before!=(on?WORDS/n:0))return 0;
        }
        if(memcmp(&t->out[0],&t->out[1],bytes)){
            printf("ANIMA ordered shape mismatch op=%u n=%u\n",op,n);return 0;
        }
        wins+=times[1][rep]<times[0][rep];
    }
    uint64_t a=middle(times[0][0],times[0][1],times[0][2]);
    uint64_t b=middle(times[1][0],times[1][1],times[1][2]);
    *selected=a && b && wins>=2 && b*100<a*99;
    printf("ANIMA ordered op=%u n=%u stock_us=%lu ordered_us=%lu wins=%u enabled=%d\n",
           op,n,(unsigned long)a,(unsigned long)b,wins,*selected);
    return 1;
}

static int verify_native_expand(void)
{
    for(unsigned first=0;first<65536;first+=8){
        uint16_t hbuf[15],*h=hbuf+((first>>3)&7U);
        float fbuf[11],*f=fbuf+((first>>3)&3U),ref[8];
        for(unsigned j=0;j<8;j++){h[j]=(uint16_t)((first+j)*16999U+12347U);ref[j]=anime_float(h[j]);}
        an_native_expand_eight(h,f);
        if(memcmp(ref,f,sizeof(ref)))return 0;
    }
    return 1;
}

static void tune_native_expand(HalfTrial *t)
{
    static const unsigned widths[]={8,32,40,64,80,128,160,256,320,512,640,768,1024,1280,2048};
    int previous=an_half_allow(AN_HALF_AUTO),checked=verify_native_expand();
    unsigned selected=0;
    if(t && checked)for(unsigned i=0;i<sizeof(widths)/sizeof(widths[0]);i++){
        unsigned n=widths[i],bit=an_native_expand_bit(n),words=WORDS/n*n,wins=0;
        uint64_t times[2][3];
        int same=1;
        for(unsigned rep=0;rep<3;rep++){
            for(unsigned turn=0;turn<2;turn++){
                unsigned fast=(rep+turn)&1U;
                an_native_expand_select(fast?bit:0);
                uint64_t start=an_conv_clock();
                for(unsigned j=0;j<words;j+=n)an_unpack_half(t->h+j,t->out[fast].f+j,n);
                times[fast][rep]=an_conv_clock()-start;
            }
            if(memcmp(t->out[0].f,t->out[1].f,words*sizeof(float)))same=0;
            wins+=times[1][rep]<times[0][rep];
        }
        uint64_t a=middle(times[0][0],times[0][1],times[0][2]),b=middle(times[1][0],times[1][1],times[1][2]);
        unsigned enable=same && wins>=2 && b*100U<a*97U;
        if(enable)selected|=bit;
        printf("SOTE native expand n=%u same=%d before_us=%lu after_us=%lu selected=%u\n",
               n,same,(unsigned long)a,(unsigned long)b,enable);
    }
    an_native_expand_select(selected);an_half_allow(previous);
    printf("SOTE native expand checked=%d selected=%u\n",checked,selected);
}

void an_tune_ordered_half(void)
{
    static const unsigned widths[AN_HALF_SIZES]={8,64,128,512,1024,2048};
    int previous=an_half_allow(AN_HALF_STOCK);
    an_native_expand_select(0);an_half_install(0,0);
    unsigned codec=verify_lanes(),checked=0,enabled=0;
    HalfTrial *t=codec?malloc(sizeof(*t)):NULL;
    if(t){
        fill_trial(t);
        for(unsigned op=0;op<AN_HALF_OPS;op++){
            unsigned needed=op==AN_HALF_EXPAND || op==AN_HALF_GATE?EXPAND_OK:NARROW_OK;
            if(!(codec&needed))continue;
            for(unsigned i=0;i<AN_HALF_SIZES;i++){
                unsigned bit=an_half_bit(op,widths[i]);int faster=0;
                if(time_shape(t,op,widths[i],&faster)){
                    checked|=bit;
                    if(faster)enabled|=bit;
                }
            }
        }
    }
    an_half_install(checked,enabled);an_half_allow(previous);
    tune_native_expand(t);free(t);
    printf("ANIMA ordered codec=%u checked=%u enabled=%u\n",codec,checked,enabled);
}
#else
void an_tune_ordered_half(void){}
#endif
