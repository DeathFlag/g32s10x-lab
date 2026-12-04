#include "generate.h"
#include "anime_checkpoint.h"
#if defined(ANIME_PREPARED_TEXT) || defined(ANIME_PREPARED_TEXT_HOST_CHECK)
#include "anime_text_prepared.h"
#define AN_PREPARED_TEXT 1
#endif
#include "anime_graph.h"
#include "dit.h"
#include "tokens.h"
#include "prompt_cache.h"
#include "prompt_disk.h"
#include "mixed_cache.h"
#include "panel_worker.h"
#include "spectral.h"
#include "vae.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef ANIME_TNPU
extern unsigned anime_tnpu_jobs(void);
#endif

static void progress(const AnimeOptions *opt,const char *label)
{
    if(opt->progress)opt->progress(opt->user,label);
}

static void trace(const AnimeOptions *opt,const char *label,const float *x,size_t n)
{
    if(opt->trace)opt->trace(opt->user,label,x,n);
}

unsigned anima_mixed_low_steps(AnimaMixedSchedule mode,unsigned pixels,unsigned steps)
{
    if(pixels!=ANIMA_SPD_HIGH*8)return 0;
    if(mode==ANIMA_MIXED_EIGHT && steps==8)return ANIMA_SPD_SWITCH;
    if(mode==ANIMA_MIXED_SHORT && steps==6)return 4;
    if(mode==ANIMA_MIXED_SHORT && steps==4)return 3;
    return 0;
}

static unsigned sampling_tick(const AnimeOptions *opt,unsigned i)
{
    if(opt->anima_progressive==ANIMA_MIXED_SHORT && opt->steps==4){
        static const unsigned ticks[]={1000,875,625,250,0};
        return ticks[i];
    }
    if(opt->anima_projected && opt->steps==3){
        static const unsigned ticks[]={1000,625,250,0};
        return ticks[i];
    }
    if(opt->anima_fast_six || (opt->anima_progressive==ANIMA_MIXED_SHORT && opt->steps==6)){
        /* Six evaluations keep the first two original updates and the last prediction. */
        static const unsigned ticks[]={1000,875,750,500,250,125,0};
        return ticks[i];
    }
    return 1000-i*1000/opt->steps;
}

static float sigma_from_tick(unsigned tick)
{
    float t=(float)tick/1000.0f;
    return 3.0f*t/(1.0f+2.0f*t);
}

static inline float euler_update(float state,float dt,float velocity)
{
    return state+dt*velocity;
}

typedef struct {const AnimeOptions *opt;unsigned index;} Step;
static void show_step(void *user,const char *phase)
{
    Step *step=user;
    char label[88];
    if(!strncmp(phase,"Anima ",6))phase+=6;
    snprintf(label,sizeof(label),"Anima %u/%u  %s",step->index,step->opt->steps,phase);
    progress(step->opt,label);
}

static AnImage *encode(const AnimeOptions *opt,AnRun *r,uint64_t *bytes,uint32_t *context_hash,unsigned *complete_panels,
                       AnimaPromptCache *capture)
{
    AnimaTokens ids;
    char path[228];
    float *source=NULL,*target=NULL;
    AnimeBf16Int8 *convert=NULL;
    AnimeModel m={.fd=-1};
#ifdef AN_PREPARED_TEXT
    AnimeTextPrepared prepared={.file.fd=-1};
    AnimeTextCache *cache=NULL;
#endif
    AnImage *out=NULL;
    if(complete_panels)*complete_panels=0;
    const char *failure="Anima tokenizers";
    snprintf(path,sizeof(path),"%s/tokens.bin",opt->directory);
    progress(opt,failure);
    if(anima_tokenize(path,opt->prompt,&ids))goto done;
    source=malloc((size_t)ids.nq*1024*4);
    target=malloc((size_t)ids.nt*1024*4);
    if(!source || !target){failure="Anima text memory";goto done;}
    if(opt->anima_text_precision){
        convert=calloc(1,sizeof(*convert));
        if(!convert){failure="Anima INT8 workspace";goto done;}
        convert->use_panels=opt->anima_text_panels;
    }
    snprintf(path,sizeof(path),"%s/qwen.anq",opt->directory);
    failure="Anima Qwen3 text encoder";progress(opt,failure);
    if(anime_model_open(&m,path))goto done;
    anima_identity_watch(capture,&m,0);
    m.bf16_int8=convert;
#ifdef AN_PREPARED_TEXT
    if(convert && convert->use_panels && opt->anima_prepared_text &&
       !anime_text_cache_prepare(opt->anima_prepared_text,opt->directory)){
        cache=opt->anima_prepared_text;
        if(!anime_text_prepared_open(&prepared,cache,0,opt->directory,&m))convert->prepared=&prepared;
    }
#endif
#ifdef ANIME_TNPU
    unsigned before_jobs=anime_tnpu_jobs();
#endif
    if(anima_qwen(&m,ids.qwen,ids.nq,source))goto done;
#ifdef ANIME_TNPU
    unsigned after_qwen=anime_tnpu_jobs();
#endif
    unsigned qwen_matrices=convert?convert->matrices:0;
    trace(opt,"qwen",source,(size_t)ids.nq*1024);
#ifdef AN_PREPARED_TEXT
    if(convert){convert->prepared=NULL;convert->prepared_bytes+=prepared.file.bytes_read;}
    anime_text_prepared_close(&prepared);
#endif
    *bytes+=m.bytes_read;anime_model_close(&m);
    snprintf(path,sizeof(path),"%s/adapter.anq",opt->directory);
    failure="Anima text adapter";progress(opt,failure);
    if(anime_model_open(&m,path))goto done;
    anima_identity_watch(capture,&m,1);
    if(opt->anima_text_precision==ANIMA_TEXT_INT8_BOTH)m.bf16_int8=convert;
#ifdef AN_PREPARED_TEXT
    if(m.bf16_int8 && cache && !anime_text_prepared_open(&prepared,cache,1,opt->directory,&m))convert->prepared=&prepared;
#endif
    if(anima_adapter(&m,source,ids.nq,ids.t5,ids.nt,target))goto done;
#ifdef ANIME_TNPU
    if(convert)printf("ANIMA INT8 text jobs qwen=%u adapter=%u\n",after_qwen-before_jobs,anime_tnpu_jobs()-after_qwen);
#endif
    if(convert)printf("ANIMA INT8 text mode=%u qwen_matrices=%u adapter_matrices=%u\n",
                      (unsigned)opt->anima_text_precision,qwen_matrices,(unsigned)convert->matrices-qwen_matrices);
    if(convert && convert->use_panels)
        printf("ANIMA INT8 text panels matrices=%u groups=%u fallbacks=%u reused_bytes=%llu\n",
               convert->panel_matrices,convert->panel_groups,convert->panel_fallbacks,
               (unsigned long long)convert->reused_input_bytes);
    if(complete_panels && convert && !convert->panel_fallbacks)*complete_panels=convert->panel_matrices;
    trace(opt,"context",target,(size_t)ids.nt*1024);
    out=an_new(r,1,ids.nt,1024);
    uint16_t row[1024];
    for(unsigned p=0;p<ids.nt;p++) {
        for(unsigned j=0;j<1024;j++)row[j]=anime_half(target[p*1024+j]);
        if(context_hash)*context_hash=anime_ck_checksum(*context_hash,row,sizeof(row));
        if(an_write(r,out,p*1024,1024,row)){out=NULL;break;}
    }
done:
#ifdef AN_PREPARED_TEXT
    if(convert){
        convert->prepared_bytes+=prepared.file.bytes_read;
        *bytes+=convert->prepared_bytes;
        if(cache)printf("ANIMA prepared text groups=%u errors=%u bytes=%llu\n",
                        convert->prepared_groups,convert->prepared_misses,(unsigned long long)convert->prepared_bytes);
    }
    anime_text_prepared_close(&prepared);
#endif
    *bytes+=m.bytes_read;anime_model_close(&m);free(convert);free(source);free(target);
    if(!out)an_error(r,failure);
    return out;
}

#ifdef ANIME_TNPU
int anima_block_benchmark(const AnimeOptions *opt)
{
    char scratch[192];
    snprintf(scratch,sizeof(scratch),"%s/ABENCH.TMP",opt->directory);
    AnRun r;
    if(an_begin(&r,NULL,scratch,opt->resident_budget))return -1;
    r.progress=opt->progress;r.user=opt->user;r.scratch_capacity=opt->size*opt->size*640U;
    unsigned side=opt->size/8,n=side*side*16;
    float *latent=malloc(n*4);
    uint64_t bytes=0;
    AnImage *ctx=encode(opt,&r,&bytes,NULL,NULL,NULL);
    int rc=-1;
    if(latent && ctx){
        if(opt->anima_dit_budget)r.budget=opt->anima_dit_budget;
        anima_noise(opt->seed,latent,n);
        if(opt->attention_benchmark)rc=anima_compare_attention(&r,opt->directory,latent,side,ctx);
        else if(opt->state_benchmark)rc=anima_compare_state(&r,opt->directory,latent,side,ctx);
        else if(opt->input_pack_benchmark)rc=anima_compare_input(&r,opt->directory,latent,side,ctx);
        else rc=anima_compare_dit(&r,opt->directory,latent,side,ctx);
    }
    if(rc)printf("ANIMA block error %s\n",r.reason);
    free(latent);an_end(&r);return rc;
}
#endif

static int open_decoder(AnimeModel *model,const char *directory,const char *name)
{
    char raw[228];
    snprintf(raw,sizeof(raw),"%s/%s.anq",directory,name);
#if defined(ANIME_TNPU) || defined(ANIME_PANEL_HOST_CHECK)
    char packed[228];struct stat source;
    snprintf(packed,sizeof(packed),"%s/%s.tnq",directory,name);
    if(!stat(raw,&source) && !anime_model_open(model,packed)){
        if(model->source_size==(uint32_t)source.st_size && model->source_stamp==(uint32_t)source.st_mtime)
            return 0;
        anime_model_close(model);
    }
#endif
    return anime_model_open(model,raw);
}

static int decode_output(AnRun *r,const AnimeOptions *opt,const float *latent,uint64_t *weight_bytes)
{
    r->eager_decoder=opt->decoder_whole_maps;
    AnimeModel vae={.fd=-1};
    const char *label=opt->anima_decoder==ANIMA_VAE_TAEW_FULL?"Anima TAEW full decoder":
                      opt->anima_decoder==ANIMA_VAE_TAEW_SINGLE?"Anima TAEW single decoder":"Anima VAE decoder";
    progress(opt,label);
    if(open_decoder(&vae,opt->directory,opt->anima_decoder?"taew":"vae")){an_error(r,"open Anima VAE");return -1;}
    r->model=&vae;
    if(vae.source_size)printf("ANIMA decoder packed layout bytes=%u\n",(unsigned)vae.size);
    unsigned side=opt->size/8;
    AnImage *image=opt->anima_decoder?an_taew_vae(r,latent,side,opt->anima_decoder==ANIMA_VAE_TAEW_FULL):
                                     anima_decode(r,latent,side);
    if(image && !r->error && opt->upscale_512)progress(opt,"Anima upscale to 512");
    int rc=!image || r->error || an_save_output(r,opt->output,image,opt->upscale_512);
    if(rc)an_error(r,"save Anima image");
    *weight_bytes+=vae.bytes_read;
    r->model=NULL;anime_model_close(&vae);
    return rc?-1:0;
}

int anima_decoder_benchmark(const AnimeOptions *opt,AnimeResult *result)
{
    memset(result,0,sizeof(*result));
    if(opt->size!=512 || (unsigned)opt->anima_decoder>ANIMA_VAE_TAEW_SINGLE)return -1;
    const unsigned n=64*64*16;
    char path[228];
    snprintf(path,sizeof(path),"%s/DWORK.TMP",opt->directory);
    AnRun r;
    if(an_begin(&r,NULL,path,opt->resident_budget))return -1;
    r.scratch_capacity=opt->size*opt->size*640U;r.progress=opt->progress;r.user=opt->user;
    snprintf(path,sizeof(path),"%s/dectest.f32",opt->directory);
    float *latent=malloc(n*sizeof(*latent));
    FILE *f=fopen(path,"rb");
    int rc=-1;
    if(f && latent && fread(latent,sizeof(*latent),n,f)==n && fgetc(f)==EOF && !ferror(f)){
        fclose(f);f=NULL;
        rc=decode_output(&r,opt,latent,&result->weight_bytes);
    }else an_error(&r,"read 512 test latent");
    if(f)fclose(f);
    if(rc)snprintf(result->error,sizeof(result->error),"%s",r.reason);
    result->peak_feature_bytes=r.high_water;result->spill_reads=r.spill_reads;result->spill_writes=r.spill_writes;
    an_end(&r);free(latent);return rc;
}

static AnImage *draw_condition(const AnimeOptions *opt,AnRun *r,uint64_t *bytes,uint32_t *hash)
{
    /* A trace caller needs both intermediate FP32 text outputs. */
    AnimaPromptCache *cache=opt->anima_cold_eight || opt->trace?NULL:opt->anima_prompt_cache;
    AnImage *condition=anima_prompt_load(cache,opt,r,hash);
    if(condition)return condition;
    condition=encode(opt,r,bytes,hash,NULL,cache);
    anima_identity_end_capture(cache);
    if(condition)anima_prompt_store(cache,opt,condition);
    return condition;
}

#if defined(__riscv_xingenicaie) || defined(ANIMA_PAIR_EMULATE)
typedef struct {
    const AnimeOptions *original;
    uint64_t (*now)(void);
    uint64_t start[2],duration[2];
    float *reference[2];
    size_t words[2];
    unsigned pass,differences[2],seen;
    int failed;
} PairCheck;

static void pair_phase(void *user,const char *phase)
{
    PairCheck *check=user;
    progress(check->original,phase);
    if(!strcmp(phase,"Anima Qwen3 text encoder"))check->start[0]=check->now();
    if(!strcmp(phase,"Anima text adapter"))check->start[1]=check->now();
}

static void pair_capture(void *user,const char *label,const float *x,size_t words)
{
    PairCheck *c=user;
    unsigned part=!strcmp(label,"qwen")?0:1;
    if(part && strcmp(label,"context"))return;
    c->duration[part]=c->now()-c->start[part];
    c->seen|=1U<<part;
    if(!c->pass){
        c->words[part]=words;c->reference[part]=malloc(words*sizeof(float));
        if(c->reference[part])memcpy(c->reference[part],x,words*sizeof(float));
        else c->failed=1;
    }else if(c->reference[part] && c->words[part]==words){
        for(size_t i=0;i<words;i++)c->differences[part]+=memcmp(x+i,c->reference[part]+i,sizeof(float))!=0;
    }else c->failed=1;
}

int anima_text_pair_benchmark(const AnimeOptions *opt,uint64_t (*now)(void))
{
    if(!opt || !now)return -1;
    char path[192];snprintf(path,sizeof(path),"%s/ATPAIR.TMP",opt->directory);
    AnRun r;
    if(an_begin(&r,NULL,path,opt->resident_budget))return -1;
    PairCheck c={.original=opt,.now=now};
    AnimeOptions test=*opt;
    test.progress=pair_phase;test.trace=pair_capture;test.user=&c;
    int previous=anima_text_policy(ANIMA_TEXT_STOCK),rc=-1,wrong=0;
    AnImage *gold=NULL;
    static const unsigned policies[]={ANIMA_TEXT_STOCK,ANIMA_TEXT_PAIRED,ANIMA_TEXT_AUTO};
    static const char *const names[]={"stock","paired","auto"};
    for(c.pass=0;c.pass<3;c.pass++){
        c.seen=0;c.differences[0]=c.differences[1]=0;
        anima_text_policy(policies[c.pass]);
        uint64_t bytes=0;
        unsigned before=anima_text_paired_matrices();
        AnImage *image=encode(&test,&r,&bytes,NULL,NULL,NULL);
        if(!image || !image->ram || !bytes || c.failed || c.seen!=3 ||
           (c.pass && image->bytes!=gold->bytes)){an_free(&r,image);goto done;}
        unsigned half=0;
        if(!c.pass)gold=image;
        else for(size_t i=0;i<image->bytes/sizeof(uint16_t);i++)half+=image->ram[i]!=gold->ram[i];
        printf("ANIMA textpair mode=%s qwords=%u cwords=%u qdiff=%u cdiff=%u hdiff=%u q_us=%llu adapter_us=%llu paired_matrices=%u weight_bytes=%llu\n",
               names[c.pass],(unsigned)c.words[0],(unsigned)c.words[1],c.differences[0],c.differences[1],half,
               (unsigned long long)c.duration[0],(unsigned long long)c.duration[1],anima_text_paired_matrices()-before,
               (unsigned long long)bytes);
        if(c.pass)an_free(&r,image);
        if(c.differences[0] || c.differences[1] || half){wrong=1;goto done;}
    }
    rc=0;
done:
    anima_text_policy(wrong?ANIMA_TEXT_STOCK:previous);
    an_free(&r,gold);free(c.reference[0]);free(c.reference[1]);an_end(&r);
    return rc;
}
#endif

int anima_prompt_benchmark(const AnimeOptions *opt,uint64_t (*now)(void))
{
    if(!opt->anima_prompt_cache || !now)return -1;
    anima_prompt_cache_close(opt->anima_prompt_cache);
    char path[192];snprintf(path,sizeof(path),"%s/ACTEST.TMP",opt->directory);
    AnRun r;
    if(an_begin(&r,NULL,path,opt->resident_budget))return -1;
    uint64_t cold_bytes=0,warm_bytes=0,start=now();
    AnImage *cold=draw_condition(opt,&r,&cold_bytes,NULL);
    uint64_t mid=now();
    AnImage *warm=cold?draw_condition(opt,&r,&warm_bytes,NULL):NULL;
    uint64_t end=now();
    int rc=-1;
    if(cold && warm && cold->ram && warm->ram && cold->bytes==warm->bytes){
        unsigned mismatch=0;
        for(unsigned i=0;i<cold->bytes/sizeof(uint16_t);i++)if(cold->ram[i]!=warm->ram[i])mismatch++;
        printf("ANIMA prompt compare rows=%u bytes=%u mismatches=%u cold_ms=%u warm_ms=%u cold_weight_MiB=%u warm_weight_bytes=%u\n",
               cold->width,(unsigned)cold->bytes,mismatch,(unsigned)((mid-start)/1000),(unsigned)((end-mid)/1000),
               (unsigned)(cold_bytes>>20),(unsigned)warm_bytes);
        rc=mismatch || !cold_bytes || warm_bytes?-1:0;
    }
    an_end(&r);return rc;
}

#if defined(ANIME_TNPU) || defined(ANIME_TEXT_PANEL_HOST_CHECK)
int anima_text_panel_benchmark(const AnimeOptions *opt,uint64_t (*now)(void),int *prefer_shared)
{
    if(!opt || !opt->directory || !opt->prompt || !now || !prefer_shared)return -1;
    *prefer_shared=0;
    char path[192];snprintf(path,sizeof(path),"%s/ATPBEN.TMP",opt->directory);
    AnRun r;
    if(an_begin(&r,NULL,path,opt->resident_budget))return -1;
    AnimeOptions test=*opt;
    test.anima_text_precision=ANIMA_TEXT_INT8_BOTH;
    uint64_t elapsed[4]={0},reference_bytes=0;
    AnImage *reference=NULL;
    unsigned verified=0;
    int rc=-1;
    for(unsigned i=0;i<4;i++){
        /* Reverse the order for the second pair to expose ordering effects. */
        test.anima_text_panels=i==1 || i==2;
        uint64_t read=0,begin=now();
        unsigned matrices=0;
        AnImage *im=encode(&test,&r,&read,NULL,&matrices,NULL);
        elapsed[i]=now()-begin;
        if(!im || !im->ram || !read || !elapsed[i])goto done;
        if(!i){reference=im;reference_bytes=read;}
        if(im->bytes!=reference->bytes || im->width!=reference->width || read!=reference_bytes)goto done;
        unsigned mismatch=memcmp(reference->ram,im->ram,im->bytes)!=0;
        printf("ANIMA text panel trial=%u shared=%u us=%llu rows=%u bytes=%u mismatch=%u matrices=%u\n",
               i+1,(unsigned)test.anima_text_panels,(unsigned long long)elapsed[i],
               im->width,(unsigned)im->bytes,mismatch,matrices);
        if(mismatch)goto done;
        if(test.anima_text_panels && matrices)verified++;
        if(i)an_free(&r,im);
    }
    *prefer_shared=verified==2 && elapsed[1]<elapsed[0] && elapsed[2]<elapsed[3];
    printf("ANIMA text panel result verified=%u prefer_shared=%u hash=%08lx\n",
           verified,(unsigned)*prefer_shared,(unsigned long)anime_ck_checksum(2166136261U,reference->ram,reference->bytes));
    rc=0;
done:
    an_end(&r);
    return rc;
}
#endif

int anima_generate(const AnimeOptions *opt,AnimeResult *result)
{
    memset(result,0,sizeof(*result));
    unsigned low_steps=opt?anima_mixed_low_steps(opt->anima_progressive,opt->size,opt->steps):0;
    unsigned first_pixels=opt?opt->anima_first_pixels:0;
    if(first_pixels==1)first_pixels=256;
    unsigned first_side=first_pixels/8;
    if(!opt || !opt->directory || strlen(opt->directory)>145 || !opt->prompt || !opt->output ||
       opt->size<64 || opt->size>1024 || opt->size%16 || !opt->steps || opt->steps>12 ||
       (opt->anima_projected && !anima_projected_supported(opt->size,opt->steps)) ||
       (first_pixels && (first_pixels%8 || !anima_preview_grids_supported(first_side,opt->size/8) ||
                         !opt->anima_projected || opt->steps!=2)) ||
       (opt->anima_text_panels && !opt->anima_text_precision) ||
       (unsigned)opt->anima_text_precision>ANIMA_TEXT_INT8_BOTH ||
       (opt->upscale_512 && opt->size!=256 && opt->size!=320 && opt->size!=384) ||
       (opt->anima_progressive && (!low_steps || opt->anima_projected || opt->anima_fast_six)) ||
       (opt->anima_fast_six && opt->steps!=6) || (unsigned)opt->anima_decoder>ANIMA_VAE_TAEW_SINGLE) {
        strcpy(result->error,"Anima generation arguments");return -1;
    }
    char temp[192],label[60];
    snprintf(temp,sizeof(temp),"%s/AWORK.TMP",opt->directory);
    AnRun r;
    if(an_begin(&r,NULL,temp,opt->resident_budget)){strcpy(result->error,"Anima scratch path");return -1;}
    r.buffered_state=opt->buffered_state;
    r.staged_attention=opt->staged_attention;
    r.progress=opt->progress;r.user=opt->user;
    r.scratch_capacity=opt->size*opt->size*640U;
    unsigned side=opt->size/8,n=side*side*16;
    unsigned seed_words=opt->anima_projected?ANIMA_SPD_CHANNELS*ANIMA_SPD_HIGH*ANIMA_SPD_HIGH:n;
    float *latent=malloc(seed_words*sizeof(*latent)),*v=NULL,*first_seed=NULL;
    AnimeModel times={.fd=-1};
    uint32_t time_identity=0;
    int rc=-1;
    if(!latent){an_error(&r,"Anima latent buffers");goto done;}
    if(opt->anima_progressive && anima_spectral_open(&times,opt->directory,&time_identity)){
        an_error(&r,"Anima missing or incompatible spd.anq");goto done;
    }
    AnimeCheckpoint checkpoint={0};
    /* A diagnostic cold run leaves the user's interrupted draw and preview intact. */
    if(!(opt->steps==8 && opt->anima_cold_eight))
        anime_ck_init(&checkpoint,opt,opt->anima_progressive==ANIMA_MIXED_SHORT?ANIME_CK_ANIMA_SHORT_MIXED:
                      opt->anima_progressive?ANIME_CK_ANIMA_PROGRESSIVE:
                      first_side?ANIME_CK_ANIMA_COARSE_FIRST:
                      opt->anima_projected?ANIME_CK_ANIMA_PROJECTED:
                      opt->anima_fast_six?ANIME_CK_ANIMA_FAST_SIX:ANIME_CK_ANIMA);
    if(opt->anima_progressive){
        checkpoint.early_steps=low_steps;
        checkpoint.early_count=ANIMA_SPD_CHANNELS*ANIMA_SPD_LOW*ANIMA_SPD_LOW;
        checkpoint.encoding_bytes=anime_ck_checksum(checkpoint.encoding_bytes,&time_identity,sizeof(time_identity));
        if(opt->anima_progressive==ANIMA_MIXED_SHORT){
            /* A future change to the grid or ticks must invalidate a saved short draw. */
            uint32_t boundary=low_steps;
            checkpoint.encoding_bytes=anime_ck_checksum(checkpoint.encoding_bytes,&boundary,sizeof(boundary));
            for(unsigned i=0;i<=opt->steps;i++){
                uint32_t tick=sampling_tick(opt,i);
                checkpoint.encoding_bytes=anime_ck_checksum(checkpoint.encoding_bytes,&tick,sizeof(tick));
            }
        }
    }
    uint32_t rng=opt->seed;
    unsigned start=anime_ck_load(&checkpoint,latent,n,&rng);
    AnImage *condition=NULL;
    AnimaTextCache text_cache={0};
    if(opt->anima_projected){
        if(!start){
            snprintf(label,sizeof(label),"Anima project 512 seed to %u",opt->size);
            progress(opt,label);
#ifdef ANIME_TNPU
            uint64_t projection_start=an_conv_clock();
#endif
            anima_noise(opt->seed,latent,seed_words);
            if(first_side){
                first_seed=malloc(ANIMA_SPD_CHANNELS*first_side*first_side*sizeof(float));
                if(!first_seed || anima_preview_seeds(latent,first_seed,first_side,side)){an_error(&r,"Anima preview seed grids");goto done;}
            }else if(anima_spectral_project(latent,side)){an_error(&r,"Anima spectral reduction");goto done;}
#ifdef ANIME_TNPU
            printf("ANIMA projected noise_us=%llu\n",(unsigned long long)(an_conv_clock()-projection_start));
#endif
            trace(opt,"noise",latent,n);
        }
        /* Only the reduced prefix is live during text encoding, denoising and decoding. */
        float *reduced=realloc(latent,n*sizeof(*latent));
        if(reduced)latent=reduced;
    }
    if(start==opt->steps)goto decode;
    v=malloc(n*sizeof(*v));
    if(!v){an_error(&r,"Anima latent buffers");goto done;}
    uint32_t context_hash=2166136261U;
    int refine=checkpoint.opt && !opt->anima_progressive &&
               ((opt->anima_fast_six && start<3) || (opt->steps==8 && !start));
    AnimaMixedCache *mixed=checkpoint.opt && low_steps && !opt->trace?opt->anima_mixed_cache:NULL;
    if(mixed && !anima_mixed_cache_prepare(mixed,opt,time_identity,&result->mixed))mixed=NULL;
    /* An ordinary power-loss record has its own identity rules. Only publish
     * a cross-schedule branch taken from fresh noise or our verified state. */
    int publish=!start;
    condition=draw_condition(opt,&r,&result->weight_bytes,refine || mixed?&context_hash:NULL);
    if(!condition)goto done;
    if(refine && !start && opt->steps==8 &&
       anime_refine_load(&checkpoint,latent,n,condition->width,context_hash))start=3;
    if(mixed){
        unsigned hit=anima_mixed_cache_load(mixed,opt,condition->width,context_hash,start,v,&result->mixed);
        if(hit){
            float *old=latent;latent=v;v=old;start=hit;publish=1;
            if(start==opt->steps)goto decode;
        }
    }
    if(opt->steps-start>1 && (uint64_t)28*2*condition->width*2048*2<=r.scratch_capacity/2)
        r.text_cache=&text_cache;
    if(!start && !opt->anima_projected) {
        anima_noise(opt->seed,latent,n);
        trace(opt,"noise",latent,n);
        if(opt->anima_progressive && anima_spectral_reduce(latent)){an_error(&r,"Anima spectral reduction");goto done;}
    }
    Step step={opt,0};r.progress=show_step;r.user=&step;
    r.group_weights=opt->anima_group_weights;
    r.prefetch_output=opt->anima_prefetch_output;
    if(opt->anima_async_weights || r.group_weights)r.panel_worker=anima_panel_worker_open(&result->panel_io);
    if(opt->anima_dit_budget)r.budget=opt->anima_dit_budget;
    for(unsigned i=start;i<opt->steps;i++) {
        step.index=i+1;
        unsigned tick=sampling_tick(opt,i),next=sampling_tick(opt,i+1);
        float sigma=sigma_from_tick(tick),next_sigma=sigma_from_tick(next);
        unsigned grid=side;
        snprintf(label,sizeof(label),"Anima Euler %u/%u",i+1,opt->steps);progress(opt,label);
        if(opt->anima_progressive){
            if(i<low_steps){
                grid=ANIMA_SPD_LOW;
                r.budget=opt->resident_budget;
            }else{
                if(i==low_steps){
                    anima_noise(opt->seed+10000U,v,n);
                    if(anima_spectral_expand(latent,v)){an_error(&r,"Anima spectral expansion");goto done;}
                }
                r.budget=opt->anima_dit_budget?opt->anima_dit_budget:opt->resident_budget;
                r.anima_times=&times;
                sigma=anima_spectral_sigma(i-low_steps);
                next_sigma=i+1==opt->steps?0.f:anima_spectral_sigma(i+1-low_steps);
            }
            printf("ANIMA progressive step=%u pixels=%u\n",i+1,grid*8);
            if(opt->anima_progressive==ANIMA_MIXED_SHORT)
                printf("ANIMA short mixed step=%u tick=%u next=%u\n",i+1,tick,next);
        }
        float dt=next_sigma-sigma;
        if(first_seed)grid=first_side;
        unsigned count=grid*grid*16;
        if(opt->anima_projected)printf("ANIMA projected step=%u tick=%u next=%u\n",i+1,tick,next);
        if(first_side)printf("ANIMA preview step=%u pixels=%u\n",i+1,grid*8);
        if(opt->anima_fast_six)printf("ANIMA fast-six step=%u tick=%u next=%u\n",i+1,tick,next);
        if(anima_dit_step(&r,opt->directory,first_seed?first_seed:latent,grid,sigma,condition,v,&result->weight_bytes)) {
            an_error(&r,"Anima denoiser");goto done;
        }
        if(first_seed){
            /* Effective velocity on the final grid keeps next_sigma of the fine
             * seed and adds (1-next_sigma) of the lifted clean prediction. */
            for(unsigned j=0;j<count;j++)first_seed[j]-=v[j];
            if(anima_preview_lift(first_seed,v,first_side,side)){an_error(&r,"Anima preview clean projection");goto done;}
            free(first_seed);first_seed=NULL;
            count=n;
            for(unsigned j=0;j<count;j++)v[j]=latent[j]-v[j];
        }
        snprintf(label,sizeof(label),"velocity%u",i);trace(opt,label,v,count);
        int branch=refine && opt->anima_fast_six && i==2;
        int second=mixed && publish && opt->steps==4 && i==1;
        int third=mixed && publish && opt->steps==6 && i==2;
        float original_dt=sigma_from_tick(second?750:625)-sigma;
        for(unsigned j=0;j<count;j++) {
            float state=latent[j],velocity=v[j];
            latent[j]=euler_update(state,dt,velocity);
            /* Once traced, the velocity buffer is free until the next DiT step. */
            if(branch || second || third)v[j]=euler_update(state,original_dt,velocity);
            if(!isfinite(latent[j])){an_error(&r,"nonfinite Anima latent");goto done;}
        }
        snprintf(label,sizeof(label),"latent%u",i);trace(opt,label,latent,count);
        if(branch)anime_refine_save(&checkpoint,v,n,condition->width,context_hash);
        if(second || third)anima_mixed_cache_save(mixed,second?ANIMA_MIX_SECOND:ANIMA_MIX_THIRD,
                                                 opt,condition->width,context_hash,v,&result->mixed);
        anime_ck_save(&checkpoint,i+1,latent,count,rng);
    }
    if(mixed && publish)anima_mixed_cache_save(mixed,ANIMA_MIX_FINAL,opt,condition->width,context_hash,latent,&result->mixed);
decode:
    anima_panel_worker_close(&r.panel_worker);
    if(opt->anima_group_weights)
        printf("ANIMA output prefetch planned=%u used=%u bytes=%llu\n",r.output_planned,r.output_used,
               (unsigned long long)r.output_prefetched_bytes);
    for(unsigned i=0;i<28;i++){
        an_free(&r,text_cache.layer[i][0]);an_free(&r,text_cache.layer[i][1]);
    }
    if(text_cache.stored)printf("ANIMA text KV stored=%u reused=%u\n",text_cache.stored,text_cache.hits);
    an_free(&r,condition);free(v);v=NULL;
    r.budget=opt->resident_budget;
    r.progress=opt->progress;r.user=opt->user;
    if(decode_output(&r,opt,latent,&result->weight_bytes))goto done;
    anime_ck_finish(&checkpoint);
    rc=0;
done:
    if(rc)snprintf(result->error,sizeof(result->error),"%s",r.reason);
    result->peak_feature_bytes=r.high_water;
    anima_panel_worker_close(&r.panel_worker);
    if(opt->anima_group_weights)
        printf("ANIMA grouped weights slabs=%u allocation_fallbacks=%u\n",r.grouped_weight_slabs,r.group_alloc_fallbacks);
    if(opt->anima_async_weights || opt->anima_group_weights){
        const AnimaPanelIoStats *io=&result->panel_io;
        printf("ANIMA weight reader requests=%u ready=%u errors=%u bytes=%llu read_us=%llu wait_us=%llu\n",
               io->requests,io->ready,io->errors,(unsigned long long)io->bytes,
               (unsigned long long)io->read_us,(unsigned long long)io->wait_us);
    }
    result->spill_reads=r.spill_reads;result->spill_writes=r.spill_writes;
    result->weight_bytes+=times.bytes_read;
    result->state_traffic=r.state_traffic;
    result->attention_traffic=r.attention_traffic;
    if(opt->anima_mixed_cache && opt->anima_progressive)
        printf("ANIMA mixed cache work reused=%u read=%u written=%u guard_us=%llu io_us=%llu\n",
               result->mixed.reused_steps,(unsigned)result->mixed.read_bytes,(unsigned)result->mixed.write_bytes,
               (unsigned long long)result->mixed.guard_us,(unsigned long long)result->mixed.io_us);
    anime_model_close(&times);an_end(&r);free(latent);free(v);free(first_seed);
    return rc;
}
