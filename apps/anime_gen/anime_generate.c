#include "anime_generate.h"
#include "anime_checkpoint.h"
#include "anime_graph.h"
#include "anime_upscale.h"
#include "anima/spectral.h"
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static double uniform(uint32_t *seed)
{
    uint32_t s=*seed?*seed:1;
    s^=s<<13;s^=s>>17;s^=s<<5;*seed=s;
    return ((double)(s>>8)+.5)/16777216.0;
}

void anime_noise(uint32_t *state,float *out,size_t n)
{
    for(size_t i=0;i<n;i+=2) {
        double radius=sqrt(-2.0*log(uniform(state))),angle=6.2831853071795864769*uniform(state);
        out[i]=(float)(radius*cos(angle));
        if(i+1<n)out[i+1]=(float)(radius*sin(angle));
    }
}

static unsigned timestep(unsigned i,unsigned count)
{
    return (50-i*50/count)*20-1;
}

static float alpha(unsigned t)
{
    double first=sqrt(.00085), last=sqrt(.012),prod=1;
    for(unsigned i=0;i<=t;i++) {
        double beta=first+(last-first)*i/999;
        prod*=1-beta*beta;
    }
    return (float)prod;
}

void anime_lcm(unsigned step,unsigned count,float *latent,const float *eps,const float *noise,unsigned n)
{
    unsigned t=timestep(step,count);
    float a=alpha(t),s=sqrtf(1-a),ia=1/sqrtf(a);
    float st=t*10.0f,cs=.25f/(st*st+.25f),co=st/sqrtf(st*st+.25f);
    float ap=step+1<count?alpha(timestep(step+1,count)):1;
    float sa=sqrtf(ap),sb=sqrtf(1-ap);
    for(unsigned j=0;j<n;j++) {
        float den=(latent[j]-s*eps[j])*ia*co+cs*latent[j];
        latent[j]=step+1<count && noise?sa*den+sb*noise[j]:den;
    }
}

static AnImage *from_nchw(AnRun *r,const float *src,unsigned h,unsigned w,unsigned c,float gain)
{
    AnImage *x=an_new(r,h,w,c);
    uint16_t *row=malloc(w*c*2);
    if(!x || !row){an_error(r,"input workspace");free(row);return NULL;}
    for(unsigned y=0;y<h;y++) {
        for(unsigned col=0;col<w;col++)for(unsigned z=0;z<c;z++)
            row[col*c+z]=anime_half(src[(z*h+y)*w+col]*gain);
        if(an_write(r,x,y*w*c,w*c,row))break;
    }
    free(row);return x;
}

static int to_nchw(AnRun *r,const AnImage *x,float *dst)
{
    if(!x || r->error)return -1;
    unsigned h=x->height,w=x->width,c=x->channels;
    uint16_t *row=malloc(w*c*2);
    if(!row){an_error(r,"output workspace");return -1;}
    for(unsigned y=0;y<h && !r->error;y++) {
        if(an_read(r,x,y*w*c,w*c,row))break;
        for(unsigned col=0;col<w;col++)for(unsigned z=0;z<c;z++)
            dst[(z*h+y)*w+col]=anime_float(row[col*c+z]);
    }
    free(row);return r->error?-1:0;
}

typedef struct { AnRun *run;const AnImage *image;uint16_t *half;int rgb; } DecodedRows;

static int decoded_bytes(void *context,unsigned y,uint8_t *line)
{
    DecodedRows *s=context;
    unsigned w=s->image->width;
    if(an_read(s->run,s->image,y*w*3,w*3,s->half))return -1;
    for(unsigned x=0;x<w;x++)for(unsigned c=0;c<3;c++){
        float z=(anime_float(s->half[3*x+(s->rgb?c:2-c)])+1)*127.5f;
        if(!isfinite(z))return -1;
        line[3*x+c]=(uint8_t)(z<0?0:z>255?255:(int)(z+.5f));
    }
    return 0;
}

int an_save_output(AnRun *r,const char *path,const AnImage *image,int upscale)
{
    if(r->error || !image || image->channels!=3 || (upscale && image->width!=image->height))return -1;
    DecodedRows rows={r,image,malloc(image->width*6),upscale};
    if(!rows.half)return -1;
    int rc=upscale?anime_upscale_512(path,image->width,decoded_bytes,&rows):
                   anime_bmp_rows(path,image->width,image->height,decoded_bytes,&rows);
    free(rows.half);return rc;
}

int an_save_bmp(AnRun *r,const char *path,const AnImage *image)
{
    return an_save_output(r,path,image,0);
}

static void progress(const AnimeOptions *opt,const char *msg)
{
    if(opt->progress)opt->progress(opt->user,msg);
}

static void trace(const AnimeOptions *opt,const char *name,const float *data,size_t count)
{
    if(opt->trace)opt->trace(opt->user,name,data,count);
}

static void stats(AnimeResult *result,const AnRun *r)
{
    if(result->peak_feature_bytes<r->high_water)result->peak_feature_bytes=r->high_water;
    result->spill_reads+=r->spill_reads;result->spill_writes+=r->spill_writes;
}

static int open_sote(AnimeModel *model,const char *dir,const char *name)
{
    char path[220];
    snprintf(path,sizeof(path),"%s/%s.tnq",dir,name);
    if(!anime_model_open(model,path))return 0;
    snprintf(path,sizeof(path),"%s/%s.anq",dir,name);
    return anime_model_open(model,path);
}

int anime_generate(const AnimeOptions *opt,AnimeResult *result)
{
    char file[220],scratch[192],label[48];
    AnimeModel model={.fd=-1};
    AnRun run;
    int started=0,ret=-1;
    memset(result,0,sizeof(*result));
    if(!opt || !opt->directory || !opt->prompt || !opt->output || opt->size<64 ||
       opt->size>512 || opt->size%64 || opt->steps<1 || opt->steps>8 ||
       (opt->sote_mixed && (opt->size!=512 || opt->steps!=4)) ||
       (opt->sdxs && (opt->steps!=1 || opt->sote_mixed || !opt->tiny_preview ||
          (opt->upscale_512 && opt->size!=256 && opt->size!=384))) ||
       strlen(opt->directory)>145){strcpy(result->error,"invalid generation options");return -1;}
    unsigned side=opt->size/8,n=4*side*side;
    uint32_t seed=opt->seed;
    float *condition=malloc(77*768*sizeof(float)),*latent=malloc(n*4),*eps=malloc(n*4),*noise=malloc(n*4);
    uint16_t ids[77];
    const char *failure="inference buffers";
    if(!condition || !latent || !eps || !noise)goto done;
    snprintf(scratch,sizeof(scratch),"%s/ANWORK.TMP",opt->directory);
    AnimeCheckpoint checkpoint;
    if(!opt->sdxs)anime_ck_init(&checkpoint,opt,opt->sote_mixed?ANIME_CK_SOTE_MIXED:ANIME_CK_SOTE);
    if(opt->sote_mixed){
        checkpoint.early_steps=SOTE_LOW_STEPS-1;
        checkpoint.early_count=4*SOTE_LOW_SIDE*SOTE_LOW_SIDE;
    }
    unsigned start=opt->sdxs?0:anime_ck_load(&checkpoint,latent,n,&seed);
    if(start==opt->steps)goto decode;
    snprintf(file,sizeof(file),"%s/clip.bpe",opt->directory);
    progress(opt,"CLIP tokenizer");
    failure="CLIP tokenizer";
    if(anime_tokenize(file,opt->prompt,ids))goto done;
    snprintf(file,sizeof(file),"%s/clip.anq",opt->directory);
    progress(opt,"CLIP text encoder");failure="CLIP text encoder";
    if(anime_model_open(&model,file) || anime_clip(&model,ids,condition))goto done;
    result->weight_bytes+=model.bytes_read;anime_model_close(&model);
    trace(opt,"text",condition,77*768);
    if(!start){
        anime_noise(&seed,latent,n);
        if(opt->sote_mixed && sote_spectral_noise(latent)){failure="project initial noise";goto done;}
        trace(opt,"noise",latent,opt->sote_mixed?checkpoint.early_count:n);
    }
    failure="open U-Net weights";
    if(open_sote(&model,opt->directory,"unet"))goto done;
    if(an_begin(&run,&model,scratch,opt->resident_budget))goto done;
    started=1;run.sote=1;run.progress=opt->progress;run.user=opt->user;
    run.scratch_capacity=opt->size*opt->size*192U;
    AnImage *text=an_new(&run,1,77,768);
    if(!text)goto done;
    for(unsigned i=0;i<77;i++) {
        uint16_t word[768];
        for(unsigned j=0;j<768;j++)word[j]=anime_half(condition[i*768+j]);
        if(an_write(&run,text,i*768,768,word))goto done;
    }
    free(condition);condition=NULL;
    SoteTextProjections projected={.text=text};
    if(!opt->sdxs && !opt->sote_mixed && opt->steps-start>1)run.sote_text=&projected;
    for(unsigned i=start;i<opt->steps;i++) {
        int low=opt->sote_mixed && i<SOTE_LOW_STEPS;
        unsigned current_side=low?SOTE_LOW_SIDE:side;
        unsigned current_n=4*current_side*current_side;
        if(opt->sote_mixed)printf("SOTE mixed step=%u/%u pixels=%u\n",i+1,opt->steps,current_side*8);
        snprintf(label,sizeof(label),"%s %u/%u",opt->sdxs?"SDXS Euler":"Denoise",i+1,opt->steps);progress(opt,label);
        /* The trailing Euler schedule starts at 999 and ends at zero sigma. */
        float sigma=0.f,input_gain=1.f;
        if(opt->sdxs){
            float a=alpha(999);
            sigma=sqrtf((1.f-a)/a);
            input_gain=sigma/sqrtf(sigma*sigma+1.f);
        }
        AnImage *input=from_nchw(&run,latent,current_side,current_side,4,input_gain);
        run.profile_outer=!opt->sdxs && i==0 && current_side==64;
        AnImage *pred=opt->sdxs?an_sdxs_unet(&run,input,text):an_unet(&run,input,text,timestep(i,opt->steps));
        failure="U-Net inference";
        if(to_nchw(&run,pred,eps))goto done;
        an_free(&run,pred);
        snprintf(label,sizeof(label),"epsilon%u",i);trace(opt,label,eps,current_n);
        if(i+1<opt->steps)anime_noise(&seed,noise,n);
        if(opt->sdxs){
            for(unsigned j=0;j<current_n;j++)latent[j]=latent[j]*sigma-eps[j]*sigma;
        }else if(low && i+1==SOTE_LOW_STEPS){
            /* Lift the clean prediction; the next step gets fresh noise at 512. */
            anime_lcm(i,opt->steps,latent,eps,NULL,current_n);
            if(sote_spectral_lift(latent)){failure="expand denoised latent";goto done;}
            float next=alpha(timestep(i+1,opt->steps)),sa=sqrtf(next),sb=sqrtf(1-next);
            for(unsigned j=0;j<n;j++)latent[j]=sa*latent[j]+sb*noise[j];
            current_n=n;
        }else{
            if(low && sote_spectral_noise(noise)){failure="project step noise";goto done;}
            anime_lcm(i,opt->steps,latent,eps,noise,current_n);
        }
        snprintf(label,sizeof(label),"latent%u",i);trace(opt,label,latent,current_n);
        if(!opt->sdxs)anime_ck_save(&checkpoint,i+1,latent,current_n,seed);
    }
    if(run.sote_text)printf("SOTE saved text pairs=%u reused_projections=%u\n",projected.count,projected.reused);
    stats(result,&run);an_end(&run);started=0;
    result->weight_bytes+=model.bytes_read;anime_model_close(&model);
decode:
    free(condition);condition=NULL;
    free(noise);noise=NULL;free(eps);eps=NULL;
    progress(opt,opt->sdxs?"SDXS Tiny decoder":opt->tiny_preview?"TAESD preview":"VAE decoder");
    failure=opt->tiny_preview?"open TAESD preview weights":"open VAE weights";
    if(open_sote(&model,opt->directory,opt->tiny_preview?"taesd":"vae") ||
       an_begin(&run,&model,scratch,opt->resident_budget))goto done;
    started=1;run.sote=1;run.progress=opt->progress;run.user=opt->user;
    run.scratch_capacity=opt->size*opt->size*(opt->tiny_preview?400U:1280U);
    run.profile_outer=opt->size==512 && !opt->tiny_preview;
    AnImage *input=from_nchw(&run,latent,side,side,4,opt->tiny_preview?1.f:1.0f/.18215f);
    AnImage *img=opt->tiny_preview?an_tiny_vae(&run,input):an_vae(&run,input);
    failure="write output BMP";
    if(an_save_output(&run,opt->output,img,opt->sdxs && opt->upscale_512))goto done;
    if(!opt->sdxs)anime_ck_finish(&checkpoint);
    ret=0;
done:
    if(ret)snprintf(result->error,sizeof(result->error),"%s",started && run.error ? run.reason:failure);
    if(started){stats(result,&run);an_end(&run);}
    result->weight_bytes+=model.bytes_read;
    anime_model_close(&model);
    free(condition);free(latent);free(eps);free(noise);
    return ret;
}
