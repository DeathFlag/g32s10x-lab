#include "anime_checkpoint.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef ANIME_TNPU
#include "dfs_device.h"
#endif

#ifndef ANIMA_PREFIX_BUILD_ID
#define ANIMA_PREFIX_BUILD_ID "host " __VERSION__ " " __DATE__ " " __TIME__
#endif

/* Two alternating slots retain the previous valid step across a short write.
 * Increment the format when changing noise, sampling math or packed weights. */
enum { MAGIC=0x31434e41U, FORMAT=1, CHUNK=16384 };
typedef struct {
    uint32_t magic,format,model,encoding_bytes,size,steps,seed,step,count,rng,prompt_len;
} Header;

const char *anime_ck_build_id(void){return ANIMA_PREFIX_BUILD_ID;}

uint32_t anime_ck_checksum(uint32_t h,const void *data,size_t count)
{
    const unsigned char *p=data;
    for(size_t i=0;i<count;i++)h=(h^p[i])*16777619U;
    return h;
}

static int exact(int fd,void *buffer,size_t n,int writing)
{
    unsigned char *p=buffer;
    while(n) {
        size_t part=n>CHUNK?CHUNK:n;
        ssize_t k=writing?write(fd,p,part):read(fd,p,part);
        if(k<=0 || (size_t)k>part)return -1;
        p+=k;n-=(size_t)k;
    }
    return 0;
}

static void slot_name(const AnimeCheckpoint *ck,unsigned slot,char path[192])
{
    const char *name=ck->model==ANIME_CK_ANIMA_COARSE_FIRST?
                     (ck->opt->size==256?"G22425":ck->opt->anima_first_pixels==192?"ACF192":
                      ck->opt->anima_first_pixels==224?"ACF224":"ACFINE"):
                     ck->model==ANIME_CK_ANIMA_SHORT_MIXED?(ck->opt->steps==4?"ACSPD4":"ACSPD6"):
                     ck->model==ANIME_CK_SOTE_MIXED?"ACSMIX":
                     ck->model==ANIME_CK_ANIMA_PROGRESSIVE?"ACSPD":
                     ck->model==ANIME_CK_ANIMA_PROJECTED?"ACPROJ":
                     ck->model==ANIME_CK_ANIMA_FAST_SIX?"ACSIX":"ACSTEP";
    const char *precision=ck->opt->anima_text_precision==ANIMA_TEXT_INT8_QWEN?"Q":
                          ck->opt->anima_text_precision==ANIMA_TEXT_INT8_BOTH?"B":"";
    snprintf(path,192,"%s/%s%s%u.BIN",ck->opt->directory,name,precision,slot);
}

void anime_ck_init(AnimeCheckpoint *ck,const AnimeOptions *opt,unsigned model)
{
    memset(ck,0,sizeof(*ck));
    if(!opt->resume || strlen(opt->prompt)>4096)return;
    char path[192];
    int sote=model==ANIME_CK_SOTE || model==ANIME_CK_SOTE_MIXED;
    snprintf(path,sizeof(path),"%s/%s",opt->directory,sote?"clip.anq":"qwen.anq");
    struct stat info;
    if(stat(path,&info) || info.st_size<=0 || (uint64_t)info.st_size>UINT32_MAX)return;
    ck->opt=opt;ck->model=model;ck->encoding_bytes=(uint32_t)info.st_size;
    if(model==ANIME_CK_ANIMA_PROGRESSIVE || model==ANIME_CK_ANIMA_PROJECTED || model==ANIME_CK_ANIMA_COARSE_FIRST ||
       model==ANIME_CK_ANIMA_SHORT_MIXED || model==ANIME_CK_SOTE_MIXED)
        ck->encoding_bytes=anime_ck_checksum(ck->encoding_bytes,ANIMA_PREFIX_BUILD_ID,sizeof(ANIMA_PREFIX_BUILD_ID));
    if(!sote && opt->anima_text_precision){
        uint32_t precision=opt->anima_text_precision;
        ck->encoding_bytes=anime_ck_checksum(ck->encoding_bytes,&precision,sizeof(precision));
    }
    if(model==ANIME_CK_ANIMA_COARSE_FIRST && (opt->anima_first_pixels==192 || opt->anima_first_pixels==224))
        ck->encoding_bytes=anime_ck_checksum(ck->encoding_bytes,&opt->anima_first_pixels,sizeof(opt->anima_first_pixels));
}

/* A failed resume must not turn an older build's slot into scratch space.
 * Distinguish ENOENT from media errors on both the host and SDK DFS. */
static int missing_file(void)
{
#ifdef ANIME_TNPU
    return im_dfs_get_errno()==-IM_ERR_NOT_FOUND;
#else
    return errno==ENOENT;
#endif
}

static int compatible(const AnimeCheckpoint *ck,const Header *h)
{
    return h->magic==MAGIC && h->format==FORMAT && h->model==ck->model &&
           h->encoding_bytes==ck->encoding_bytes;
}

/* Keep the existing alternating-slot policy inside a compatible build.
 * Unknown, truncated and unreadable headers are never taken as empty slots. */
static int writable_slot(const AnimeCheckpoint *ck,const char *path)
{
    Header h;
    int fd=open(path,O_RDONLY);
    if(fd<0) {
        if(missing_file())return 1;
    } else {
        int ok=!exact(fd,&h,sizeof(h),0) && compatible(ck,&h);
        if(!close(fd) && ok)return 1;
    }
    printf("ANIME checkpoint incompatible or unreadable, preserved %s\n",path);
    return 0;
}

static int matching(const AnimeCheckpoint *ck,const Header *h,unsigned count)
{
    const AnimeOptions *opt=ck->opt;
    return compatible(ck,h) && h->size==opt->size &&
           h->steps==opt->steps && h->seed==opt->seed && h->step && h->step<=h->steps &&
           h->count && h->count<=count && h->count==(h->step<=ck->early_steps?ck->early_count:count) &&
           h->prompt_len==strlen(opt->prompt);
}

unsigned anime_ck_load(const AnimeCheckpoint *ck,float *latent,unsigned count,uint32_t *rng)
{
    if(!ck->opt)return 0;
    Header h[2]={{0},{0}};
    int fd[2]={-1,-1};
    for(unsigned s=0;s<2;s++) {
        char path[192];
        slot_name(ck,s,path);fd[s]=open(path,O_RDONLY);
        if(fd[s]<0)continue;
        if(exact(fd[s],&h[s],sizeof(Header),0) || !compatible(ck,h+s)) {
            printf("ANIME checkpoint incompatible or unreadable, preserved %s\n",path);
            h[s].step=0;
        } else if(!matching(ck,h+s,count) || (h[s].step&1U)!=s)h[s].step=0;
    }
    unsigned first=h[1].step>h[0].step,loaded=0;
    for(unsigned i=0;i<2 && !loaded;i++) {
        unsigned s=first^i;
        if(!h[s].step)continue;
        size_t pos=0;
        char buf[128];
        while(pos<h[s].prompt_len) {
            size_t n=h[s].prompt_len-pos;
            if(n>sizeof(buf))n=sizeof(buf);
            if(exact(fd[s],buf,n,0) || memcmp(buf,ck->opt->prompt+pos,n))break;
            pos+=n;
        }
        uint32_t saved;
        size_t bytes=(size_t)h[s].count*sizeof(float);
        if(pos!=h[s].prompt_len || exact(fd[s],latent,bytes,0) ||
           exact(fd[s],&saved,sizeof(saved),0))continue;
        uint32_t sum=anime_ck_checksum(2166136261U,h+s,sizeof(Header));
        sum=anime_ck_checksum(sum,ck->opt->prompt,pos);
        if(anime_ck_checksum(sum,latent,bytes)!=saved)continue;
        loaded=h[s].step;*rng=h[s].rng;
    }
    for(unsigned s=0;s<2;s++)if(fd[s]>=0)close(fd[s]);
    if(loaded)printf("ANIME checkpoint resumed step %u/%u\n",loaded,ck->opt->steps);
    return loaded;
}

void anime_ck_save(const AnimeCheckpoint *ck,unsigned step,const float *latent,unsigned count,uint32_t rng)
{
    if(!ck->opt)return;
    const AnimeOptions *opt=ck->opt;
    Header h={MAGIC,FORMAT,ck->model,ck->encoding_bytes,opt->size,opt->steps,opt->seed,
              step,count,rng,(uint32_t)strlen(opt->prompt)};
    char path[192];
    slot_name(ck,step&1U,path);
    if(!writable_slot(ck,path))return;
    int fd=open(path,O_CREAT|O_TRUNC|O_WRONLY,0600);
    uint32_t sum=anime_ck_checksum(2166136261U,&h,sizeof(h));
    sum=anime_ck_checksum(sum,opt->prompt,h.prompt_len);
    sum=anime_ck_checksum(sum,latent,(size_t)count*sizeof(float));
    int failed=fd<0 || exact(fd,&h,sizeof(h),1) || exact(fd,(void *)opt->prompt,h.prompt_len,1) ||
               exact(fd,(void *)latent,(size_t)count*sizeof(float),1) || exact(fd,&sum,sizeof(sum),1) || fsync(fd);
    if(fd>=0 && close(fd))failed=1;
    printf("ANIME checkpoint %s step %u/%u\n",failed?"write failed":"saved",step,opt->steps);
}

void anime_ck_finish(const AnimeCheckpoint *ck)
{
    if(!ck->opt)return;
    for(unsigned s=0;s<2;s++) {
        char path[192];slot_name(ck,s,path);
        if(writable_slot(ck,path))unlink(path);
    }
}

/* The prefix contains the *eight-step* latent after evaluation three. Ordinary
 * recovery files retain their original ABI and never read this slot. */
enum { REFINE_MAGIC=0x31524641U, RAW_FILES=5, ASSET_SLOTS=9, FINGERPRINT_CHUNK=65536 };
typedef struct {
    uint32_t magic,size,seed,count,prompt_len,context_rows,context_hash;
    char build[96];
} RefineHeader;
typedef struct { uint32_t bytes,hash,source_stamp; } RefineAsset;

static int fingerprint_file(const char *path,unsigned char *buf,RefineAsset *asset,
                            int optional,uint32_t *stamp)
{
    struct stat st;
    if(stat(path,&st)){
        return optional && missing_file()?0:-1;
    }
    if(st.st_size<=0 || (uint64_t)st.st_size>UINT32_MAX)return -1;
    int fd=open(path,O_RDONLY);
    if(fd<0)return -1;
    asset->bytes=(uint32_t)st.st_size;
    if(stamp)*stamp=(uint32_t)st.st_mtime;
    uint32_t h=2166136261U;
    for(uint32_t left=asset->bytes;left;){
        size_t part=left>FINGERPRINT_CHUNK?FINGERPRINT_CHUNK:left;
        if(exact(fd,buf,part,0)){close(fd);return -1;}
        h=anime_ck_checksum(h,buf,part);
        left-=(uint32_t)part;
    }
    asset->hash=h;
    return close(fd)?-1:1;
}

static int refine_assets(const AnimeOptions *opt,RefineAsset assets[ASSET_SLOTS])
{
    static const char *const raw[RAW_FILES]={"pre.anq","dit0.anq","dit1.anq","dit2.anq","dit3.anq"};
    unsigned char *buf=malloc(FINGERPRINT_CHUNK);
    if(!buf)return -1;
    if(opt->progress)opt->progress(opt->user,"Anima verify refinement weights");
    memset(assets,0,ASSET_SLOTS*sizeof(*assets));
    char path[192];uint64_t bytes=0;int rc=-1;
    for(unsigned i=0;i<RAW_FILES;i++){
        snprintf(path,sizeof(path),"%s/%s",opt->directory,raw[i]);
        uint32_t stamp;
        if(fingerprint_file(path,buf,assets+i,0,&stamp)<0)goto done;
        bytes+=assets[i].bytes;
#if defined(ANIME_TNPU) || defined(ANIME_PANEL_HOST_CHECK)
        if(i){
            /* The denoiser may select a packed layout by the raw shard's mtime.
             * Cover both byte streams and the switch that chooses the layout. */
            RefineAsset *panel=assets+RAW_FILES+i-1;
            snprintf(path,sizeof(path),"%s/dit%u.tnq",opt->directory,i-1);
            int present=fingerprint_file(path,buf,panel,1,NULL);
            if(present<0)goto done;
            if(present){panel->source_stamp=stamp;bytes+=panel->bytes;}
        }
#endif
    }
    rc=0;
    printf("ANIMA refinement verified model %lu MiB\n",(unsigned long)(bytes>>20));
done:
    free(buf);return rc;
}

static int refine_header(const AnimeCheckpoint *ck,unsigned count,unsigned rows,uint32_t hash,
                         RefineHeader *out,char path[192])
{
    if(!ck->opt)return -1;
    const AnimeOptions *opt=ck->opt;
    RefineHeader h={.magic=REFINE_MAGIC,.size=opt->size,.seed=opt->seed,.count=count,
                    .prompt_len=(uint32_t)strlen(opt->prompt),.context_rows=rows,
                    .context_hash=hash,.build=ANIMA_PREFIX_BUILD_ID};
    *out=h;
    snprintf(path,192,"%s/ACREFINE.BIN",opt->directory);
    return 0;
}

void anime_refine_save(const AnimeCheckpoint *ck,const float *latent,unsigned count,
                       unsigned rows,uint32_t hash)
{
    RefineHeader h;RefineAsset assets[ASSET_SLOTS];char path[192];
    if(ck->model!=ANIME_CK_ANIMA_FAST_SIX || refine_header(ck,count,rows,hash,&h,path))return;
    int failed=1;
    RefineHeader old;
    int prev=open(path,O_RDONLY);
    int safe;
    if(prev<0)safe=missing_file();
    else {
        safe=!exact(prev,&old,sizeof(old),0) && old.magic==h.magic &&
             !memcmp(old.build,h.build,sizeof(h.build));
        if(close(prev))safe=0;
    }
    if(!safe) {
        printf("ANIMA refinement incompatible or unreadable, preserved %s\n",path);
        return;
    }
    if(refine_assets(ck->opt,assets))goto done;
    int fd=open(path,O_CREAT|O_TRUNC|O_WRONLY,0600);
    if(fd<0)goto done;
    const char *prompt=ck->opt->prompt;
    size_t bytes=(size_t)count*sizeof(*latent);
    uint32_t sum=anime_ck_checksum(2166136261U,&h,sizeof(h));
    sum=anime_ck_checksum(sum,prompt,h.prompt_len);
    sum=anime_ck_checksum(sum,assets,sizeof(assets));
    sum=anime_ck_checksum(sum,latent,bytes);
    failed=exact(fd,&h,sizeof(h),1) || exact(fd,(void *)prompt,h.prompt_len,1) ||
           exact(fd,assets,sizeof(assets),1) || exact(fd,(void *)latent,bytes,1) ||
           exact(fd,&sum,sizeof(sum),1) || fsync(fd);
    if(close(fd))failed=1;
done:
    printf("ANIMA refinement %s 3/8\n",failed?"cache unavailable":"saved");
}

int anime_refine_load(const AnimeCheckpoint *ck,float *latent,unsigned count,
                      unsigned rows,uint32_t hash)
{
    RefineHeader expected,h;char path[192];
    if(ck->model!=ANIME_CK_ANIMA || !ck->opt || ck->opt->steps!=8 ||
       refine_header(ck,count,rows,hash,&expected,path))return 0;
    int fd=open(path,O_RDONLY);
    if(fd<0)return 0;
    int ok=0;RefineAsset saved[ASSET_SLOTS],current[ASSET_SLOTS];uint32_t stored;
    if(exact(fd,&h,sizeof(h),0) || memcmp(&h,&expected,sizeof(h)))goto done;
    uint32_t sum=anime_ck_checksum(2166136261U,&h,sizeof(h));
    for(unsigned pos=0;pos<h.prompt_len;){
        char part[128];unsigned n=h.prompt_len-pos;
        if(n>sizeof(part))n=sizeof(part);
        if(exact(fd,part,n,0) || memcmp(part,ck->opt->prompt+pos,n))goto done;
        sum=anime_ck_checksum(sum,part,n);pos+=n;
    }
    size_t bytes=(size_t)count*sizeof(*latent);
    if(exact(fd,saved,sizeof(saved),0) || exact(fd,latent,bytes,0) ||
       exact(fd,&stored,sizeof(stored),0))goto done;
    unsigned char extra;
    if(read(fd,&extra,1)!=0)goto done;
    sum=anime_ck_checksum(sum,saved,sizeof(saved));
    if(anime_ck_checksum(sum,latent,bytes)!=stored)goto done;
    if(refine_assets(ck->opt,current) || memcmp(saved,current,sizeof(saved)))goto done;
    ok=1;
done:
    close(fd);
    if(ok)printf("ANIMA refinement resumed step 3/8\n");
    return ok;
}
