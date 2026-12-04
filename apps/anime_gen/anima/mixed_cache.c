#ifndef ANIME_TNPU
#define _POSIX_C_SOURCE 200809L
#endif
#include "mixed_cache.h"
#include "anime_checkpoint.h"
#include "anime_panel.h"
#include "spectral.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static uint64_t now_us(void)
{
#ifdef ANIME_TNPU
    return an_conv_clock();
#else
    struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);
    return (uint64_t)t.tv_sec*1000000+(uint64_t)t.tv_nsec/1000;
#endif
}

static void forget(AnimaMixedEntry *entry){free(entry->prompt);memset(entry,0,sizeof(*entry));}

void anima_mixed_cache_close(AnimaMixedCache *c)
{
    if(!c)return;
    for(unsigned i=0;i<ANIMA_MIX_SLOTS;i++)forget(c->entry+i);
    anima_text_media_close(c->media);memset(c,0,sizeof(*c));
}

int anima_mixed_cache_prepare(AnimaMixedCache *c,const AnimeOptions *opt,uint32_t identity,AnimaMixedStats *stats)
{
    if(!c || strlen(opt->directory)>=sizeof(c->directory))return 0;
    uint64_t begin=now_us();
    int same=anima_mixed_media_prepare(&c->media,opt->directory);
    if(same!=1 || strcmp(c->directory,opt->directory) || c->spectral_identity!=identity){
        for(unsigned i=0;i<ANIMA_MIX_SLOTS;i++)forget(c->entry+i);
        strcpy(c->directory,opt->directory);c->spectral_identity=identity;
    }
    stats->guard_us+=now_us()-begin;
    return same>=0;
}

static unsigned payload_bytes(unsigned slot)
{
    unsigned side=slot==ANIMA_MIX_FINAL?ANIMA_SPD_HIGH:ANIMA_SPD_LOW;
    return side*side*ANIMA_SPD_CHANNELS*sizeof(float);
}

static void filename(const AnimaMixedCache *c,unsigned slot,unsigned bank,char name[192])
{
    static const char label[]="23F";
    snprintf(name,192,"%s/AMX%c%c.BIN",c->directory,label[slot],bank?'B':'A');
}

static int transfer(int fd,void *data,unsigned len,int writing,AnimaMixedStats *stats)
{
    unsigned char *p=data;
    while(len){
        unsigned part=len>65536?65536:len;
        ssize_t n=writing?write(fd,p,part):read(fd,p,part);
        if(n<=0 || (size_t)n>part)return -1;
        if(writing)stats->write_bytes+=(unsigned)n;else stats->read_bytes+=(unsigned)n;
        p+=n;len-=(unsigned)n;
    }
    return 0;
}

static int read_entry(AnimaMixedCache *c,unsigned slot,const AnimeOptions *opt,unsigned rows,uint32_t hash,
                      float *spare,AnimaMixedStats *stats)
{
    AnimaMixedEntry *e=c->entry+slot;
    if(!e->prompt || e->seed!=opt->seed || e->rows!=rows || e->context_hash!=hash ||
       (slot==ANIMA_MIX_FINAL && e->steps!=opt->steps) || strcmp(e->prompt,opt->prompt))return 0;
    char path[192];filename(c,slot,e->bank,path);
    unsigned bytes=payload_bytes(slot);unsigned char extra;
    int fd=open(path,O_RDONLY);
    if(fd<0){forget(e);return 0;}
    int failed=transfer(fd,spare,bytes,0,stats) || read(fd,&extra,1)!=0;
    if(close(fd))failed=1;
    if(failed || anime_ck_checksum(2166136261U,spare,bytes)!=e->checksum){forget(e);return 0;}
    return anima_text_media_intact(c->media);
}

unsigned anima_mixed_cache_load(AnimaMixedCache *c,const AnimeOptions *opt,unsigned rows,uint32_t hash,
                                unsigned start,float *spare,AnimaMixedStats *stats)
{
    if(!c || !anima_text_media_intact(c->media))return 0;
    uint64_t begin=now_us();
    unsigned step=0;
    if(read_entry(c,ANIMA_MIX_FINAL,opt,rows,hash,spare,stats))step=opt->steps;
    else if(opt->steps==8 && start<=3 && read_entry(c,ANIMA_MIX_THIRD,opt,rows,hash,spare,stats))step=3;
    else if(opt->steps>=6 && start<=2 && read_entry(c,ANIMA_MIX_SECOND,opt,rows,hash,spare,stats))step=2;
    stats->io_us+=now_us()-begin;stats->reused_steps=step;
    if(step)printf("ANIMA mixed cache resumed step %u/%u\n",step,opt->steps);
    return step;
}

void anima_mixed_cache_save(AnimaMixedCache *c,unsigned slot,const AnimeOptions *opt,unsigned rows,
                           uint32_t hash,const float *latent,AnimaMixedStats *stats)
{
    if(!c || slot>=ANIMA_MIX_SLOTS || !anima_text_media_intact(c->media))return;
    uint64_t begin=now_us();AnimaMixedEntry *e=c->entry+slot;
    size_t len=strlen(opt->prompt)+1;char *prompt=malloc(len);
    if(!prompt)return;
    memcpy(prompt,opt->prompt,len);
    unsigned bytes=payload_bytes(slot),bank=e->prompt?!e->bank:0;
    char path[192];filename(c,slot,bank,path);
    int fd=open(path,O_CREAT|O_TRUNC|O_WRONLY,0600);
    int failed=fd<0 || transfer(fd,(void *)latent,bytes,1,stats) || fsync(fd);
    if(fd>=0 && close(fd))failed=1;
    if(!failed && anima_text_media_intact(c->media)){
        uint32_t checksum=anime_ck_checksum(2166136261U,latent,bytes);
        free(e->prompt);
        *e=(AnimaMixedEntry){.prompt=prompt,.seed=opt->seed,.context_hash=hash,.checksum=checksum,
                             .rows=rows,.steps=opt->steps,.bank=bank};
    }else free(prompt);
    stats->io_us+=now_us()-begin;
}
