#include "anime_speed.h"
#include <stdio.h>

/* A literal time is based on complete device draws. Other options use stage
 * measurements from this board and explicitly display an estimated range. */
#define SOTE(px,n,g,tiny,eta) {px,SPEED_SOTE,n,g,0,tiny,0,eta}
#define QUICK(px,n,g,eta) {px,SPEED_QUICK,n,g,ANIMA_VAE_TAEW_SINGLE,0,0,eta}
#define MIX(n,g,dec,eta) {512,SPEED_MIXED,n,g,dec,0,0,eta}
#define NATIVE(px,n,dec,six,eta) {px,SPEED_NATIVE,n,GRID_NATIVE,dec,0,six,eta}
#define SDXS(px,g,eta) {px,SPEED_SDXS,1,g,0,1,0,eta}
#define NATIVE_SIZE(px,three,six,eight) \
    NATIVE(px,3,ANIMA_VAE_TAEW_SINGLE,0,three), NATIVE(px,6,ANIMA_VAE_TAEW_FULL,1,six), \
    NATIVE(px,2,ANIMA_VAE_ORIGINAL,0,NULL), NATIVE(px,3,ANIMA_VAE_ORIGINAL,0,NULL), \
    NATIVE(px,4,ANIMA_VAE_ORIGINAL,0,NULL), NATIVE(px,6,ANIMA_VAE_ORIGINAL,0,NULL), \
    NATIVE(px,6,ANIMA_VAE_ORIGINAL,1,NULL), NATIVE(px,8,ANIMA_VAE_ORIGINAL,0,eight), \
    NATIVE(px,10,ANIMA_VAE_ORIGINAL,0,NULL), NATIVE(px,12,ANIMA_VAE_ORIGINAL,0,NULL)

const AnimeSpeedPreset anime_speeds[]={
    SOTE(512,4,GRID_NATIVE,0,"约37分12秒"), SOTE(512,6,GRID_NATIVE,0,NULL), SOTE(512,8,GRID_NATIVE,0,NULL),
    SOTE(256,2,GRID_NATIVE,1,"约4分"), SOTE(256,3,GRID_NATIVE,1,NULL), SOTE(256,4,GRID_NATIVE,1,NULL),
    SOTE(512,4,GRID_SOTE_MIXED,1,NULL), SOTE(512,4,GRID_NATIVE,1,NULL),
    SOTE(128,1,GRID_NATIVE,0,NULL),

    QUICK(256,2,GRID_FIRST_224,"约5~7分"), QUICK(320,2,GRID_FIRST_192,NULL),
    QUICK(320,2,GRID_FIRST_224,NULL), QUICK(320,2,GRID_COARSE_FIRST,NULL),
    QUICK(256,2,GRID_UPSCALE,NULL), QUICK(256,3,GRID_UPSCALE,NULL),
    QUICK(320,2,GRID_UPSCALE,NULL), QUICK(320,3,GRID_UPSCALE,NULL),
    QUICK(384,2,GRID_UPSCALE,NULL), QUICK(384,3,GRID_UPSCALE,NULL),
    QUICK(256,2,GRID_PROJECTED,"约10~15分"), QUICK(256,3,GRID_PROJECTED,NULL),
    QUICK(320,2,GRID_PROJECTED,"约15~21分"), QUICK(320,3,GRID_PROJECTED,NULL),
    QUICK(384,2,GRID_PROJECTED,"约20~25分"), QUICK(384,3,GRID_PROJECTED,"约29~36分"),

    MIX(4,GRID_SHORT_MIXED,ANIMA_VAE_TAEW_SINGLE,NULL), MIX(4,GRID_SHORT_MIXED,ANIMA_VAE_TAEW_FULL,NULL),
    MIX(4,GRID_SHORT_MIXED,ANIMA_VAE_ORIGINAL,NULL), MIX(6,GRID_SHORT_MIXED,ANIMA_VAE_TAEW_SINGLE,NULL),
    MIX(6,GRID_SHORT_MIXED,ANIMA_VAE_TAEW_FULL,NULL), MIX(6,GRID_SHORT_MIXED,ANIMA_VAE_ORIGINAL,NULL),
    MIX(8,GRID_PROGRESSIVE,ANIMA_VAE_TAEW_SINGLE,NULL), MIX(8,GRID_PROGRESSIVE,ANIMA_VAE_TAEW_FULL,NULL),
    MIX(8,GRID_PROGRESSIVE,ANIMA_VAE_ORIGINAL,"约1时48分"),

    NATIVE(128,1,ANIMA_VAE_ORIGINAL,0,NULL),
    NATIVE_SIZE(256,NULL,NULL,NULL), NATIVE_SIZE(320,NULL,NULL,NULL),
    NATIVE_SIZE(384,"约30~35分",NULL,NULL), NATIVE_SIZE(448,NULL,"约1时37分",NULL),
    NATIVE_SIZE(512,NULL,NULL,"约2时46分"), NATIVE_SIZE(768,NULL,NULL,NULL), NATIVE_SIZE(1024,NULL,NULL,NULL),

    SDXS(256,GRID_UPSCALE,"约1分11秒"), SDXS(384,GRID_UPSCALE,"约2分10秒"), SDXS(512,GRID_NATIVE,"约3分19秒"),
    SDXS(256,GRID_NATIVE,NULL), SDXS(384,GRID_NATIVE,NULL)
};
const unsigned anime_speed_count=sizeof(anime_speeds)/sizeof(anime_speeds[0]);

unsigned anime_speed_model(const AnimeSpeedPreset *p)
{
    return p->group==SPEED_SOTE?MODEL_SOTE:p->group==SPEED_SDXS?MODEL_SDXS:MODEL_ANIMA;
}

const char *anime_speed_model_name(unsigned model)
{
    return model==MODEL_SOTE?"SoteMix":model==MODEL_SDXS?"SDXS Anime":"Anima-Turbo";
}

const char *anime_speed_missing(const AnimeSpeedPreset *p,unsigned assets)
{
    unsigned model=anime_speed_model(p);
    unsigned required=model==MODEL_SOTE?SPEED_HAS_SOTE:model==MODEL_SDXS?SPEED_HAS_SDXS:SPEED_HAS_ANIMA;
    if(!(assets&required))return "缺少模型";
    if(model==MODEL_SOTE && p->tiny && !(assets&SPEED_HAS_TINY))return "缺少 TAESD";
    if(p->decoder && !(assets&SPEED_HAS_TAEW))return "缺少 TAEW";
    if(p->group==SPEED_MIXED && !(assets&SPEED_HAS_SPD))return "缺少 SPD";
    return NULL;
}

unsigned anime_speed_default(unsigned assets)
{
    if(assets&SPEED_HAS_SOTE)return 0;
    for(unsigned i=0;i<anime_speed_count;i++){
        const AnimeSpeedPreset *p=anime_speeds+i;
        if(p->size!=512 || p->grid!=GRID_NATIVE || p->decoder)continue;
        if(p->group==SPEED_NATIVE && p->steps==8 && (assets&SPEED_HAS_ANIMA))return i;
        if(p->group==SPEED_SDXS && (assets&SPEED_HAS_SDXS))return i;
    }
    return 0;
}

/* G32S107 seconds per denoiser pass, original decoder, full TAEW and single
 * TAEW respectively. The 768/1024 rows extrapolate the 512 measurements
 * using image-token and attention work; their uncertainty is wider. */
typedef struct {unsigned px,step,original,full,single;} StageTime;
static const StageTime stages[]={
    {128,167,40,12,8}, {256,278,140,42,24}, {320,390,220,63,36},
    {384,520,320,81,52}, {448,895,435,106,75}, {512,1132,564,140,100},
    {768,2800,1500,320,225}, {1024,5600,3100,570,400}
};

static void estimate(const AnimeSpeedPreset *p,unsigned *low,unsigned *high)
{
    unsigned s=0,setup=16,spread=10;
    if(p->group==SPEED_SOTE){
        unsigned step=p->size==512?396:p->size==256?104:43;
        unsigned decode=p->tiny?(p->size==512?63:16):(p->size==512?635:65);
        s=setup+(p->grid==GRID_SOTE_MIXED?2*104+2*396:p->steps*step)+decode;
        if(p->size==128)spread=40;
    }else if(p->group==SPEED_SDXS){
        unsigned net=p->size==512?120:p->size==384?71:38;
        unsigned decode=p->size==512?63:p->size==384?35:16;
        s=setup+net+decode+(p->grid==GRID_UPSCALE?3:0);
        spread=15;
    }else{
        const StageTime *t=stages;
        while(t->px!=p->size && t+1<stages+sizeof(stages)/sizeof(stages[0]))t++;
        unsigned decode=p->decoder==ANIMA_VAE_TAEW_SINGLE?t->single:
                        p->decoder==ANIMA_VAE_TAEW_FULL?t->full:t->original;
        unsigned sample=p->steps*t->step;
        setup=300;
        if(p->group==SPEED_MIXED){
            unsigned low_steps=p->steps==8?6:p->steps==6?4:3;
            sample=low_steps*555+(p->steps-low_steps)*1132;
        }else if(p->grid==GRID_FIRST_192 || p->grid==GRID_FIRST_224 || p->grid==GRID_COARSE_FIRST){
            sample=(p->grid==GRID_FIRST_192?201:p->grid==GRID_FIRST_224?250:255)+365;
            setup=140;
        }else if(p->grid==GRID_UPSCALE && p->size==256 && p->steps==2)setup=140;
        s=sample+decode;
        spread=p->size>512?35:10;
        /* Text conditioning is cheaper when the same prompt is reused. */
        *low=s*(100-spread)/100;
        *high=(s+setup)*(100+spread)/100;
        return;
    }
    *low=s*(100-spread)/100;
    *high=s*(100+spread)/100;
}

static void estimated_text(const AnimeSpeedPreset *p,char *out,size_t n)
{
    unsigned lo,hi;
    estimate(p,&lo,&hi);
    if(hi>=4*3600){
        unsigned a=(lo+900)/1800,b=(hi+900)/1800;
        snprintf(out,n,"估%u%s~%u%s小时",a/2,a%2?".5":"",b/2,b%2?".5":"");
    }else if(hi<180){
        snprintf(out,n,"估%u~%u秒",lo/5*5,(hi+4)/5*5);
    }else{
        unsigned a=(lo+30)/60,b=(hi+30)/60;
        if(a==b)snprintf(out,n,"估%u分",a);
        else snprintf(out,n,"估%u~%u分",a,b);
    }
}

void anime_speed_label(const AnimeSpeedPreset *p,char *out,size_t n)
{
    char name[88],time[64];
    const char *decoder=p->decoder==ANIMA_VAE_TAEW_SINGLE?"轻解":p->decoder==ANIMA_VAE_TAEW_FULL?"快解":"原画";
    if(p->group==SPEED_MIXED || p->grid==GRID_SOTE_MIXED){
        snprintf(name,sizeof(name),"%s %u→512 / %u步",p->grid==GRID_SOTE_MIXED?"混合":decoder,
                 p->grid==GRID_SOTE_MIXED?256:384,p->steps);
    }else if(p->grid==GRID_FIRST_192 || p->grid==GRID_FIRST_224 || p->grid==GRID_COARSE_FIRST){
        unsigned first=p->grid==GRID_FIRST_192?192:p->grid==GRID_FIRST_224?224:256;
        snprintf(name,sizeof(name),"%u→%u→512 / 2步",first,p->size);
    }else if(p->grid==GRID_UPSCALE){
        snprintf(name,sizeof(name),"放大 %u→512 / %u步",p->size,p->steps);
    }else{
        const char *mode=p->group==SPEED_SDXS?"原生":p->grid==GRID_PROJECTED?"构图":p->tiny?"预览":decoder;
        snprintf(name,sizeof(name),"%s %u / %s%u步",mode,p->size,p->fast_six?"快速":"",p->steps);
    }
    if(!p->time)estimated_text(p,time,sizeof(time));
    snprintf(out,n,"%s（%s）",name,p->time?p->time:time);
}
