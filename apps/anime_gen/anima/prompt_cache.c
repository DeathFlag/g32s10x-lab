#include "prompt_cache.h"
#include "prompt_disk.h"
#include "anime_checkpoint.h"
#include "text.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int transfer(int fd,void *buffer,size_t left,int writing)
{
    unsigned char *p=buffer;
    while(left){
        size_t part=left>65536?65536:left;
        ssize_t n=writing?write(fd,p,part):read(fd,p,part);
        if(n<=0 || (size_t)n>part)return -1;
        p+=n;left-=(size_t)n;
    }
    return 0;
}

static void clear_entries(AnimaPromptCache *c)
{
    anima_identity_close(c);
    for(unsigned i=0;i<ANIMA_PROMPT_SLOTS;i++){
        free(c->entries[i].prompt);
        c->entries[i]=(AnimaPromptEntry){.slot=i+1};
    }
    c->count=0;
    c->spare=0;
}

void anima_prompt_cache_close(AnimaPromptCache *c)
{
    if(!c)return;
    clear_entries(c);
    anima_text_media_close(c->media);
    memset(c,0,sizeof(*c));
}

static void slot_path(char path[192],const char *directory,unsigned slot)
{
    if(slot)snprintf(path,192,"%s/ACTXT%02u.BIN",directory,slot);
    else snprintf(path,192,"%s/ACTEXT.BIN",directory);
}

static unsigned find_prompt(const AnimaPromptCache *c,const AnimeOptions *opt)
{
    for(unsigned i=0;i<c->count;i++){
        const AnimaPromptEntry *entry=&c->entries[i];
        if(entry->precision==opt->anima_text_precision && !strcmp(entry->prompt,opt->prompt))return i;
    }
    return c->count;
}

static void promote(AnimaPromptCache *c,unsigned i,AnimaPromptEntry entry)
{
    memmove(c->entries+1,c->entries,i*sizeof(entry));
    c->entries[0]=entry;
}

static void forget_entry(AnimaPromptCache *c,unsigned i)
{
    unsigned slot=c->entries[i].slot;
    free(c->entries[i].prompt);
    c->count--;
    memmove(c->entries+i,c->entries+i+1,(c->count-i)*sizeof(c->entries[0]));
    c->entries[c->count]=(AnimaPromptEntry){.slot=slot};
}

static AnImage *load_local(AnimaPromptCache *c,const AnimeOptions *opt,AnRun *r,uint32_t *context_hash)
{
    unsigned i=find_prompt(c,opt);
    if(i==c->count)return NULL;
    AnimaPromptEntry entry=c->entries[i];
    size_t bytes=(size_t)entry.rows*ANIMA_TEXT_WIDTH*sizeof(uint16_t);
    char path[192];
    slot_path(path,c->directory,entry.slot);
    struct stat st;
    if(stat(path,&st) || (uint64_t)st.st_size!=bytes){forget_entry(c,i);return NULL;}
    int fd=open(path,O_RDONLY);
    if(fd<0){forget_entry(c,i);return NULL;}
    AnImage *im=an_try_new_ram(r,1,entry.rows,ANIMA_TEXT_WIDTH);
    if(!im){close(fd);return NULL;}
    unsigned char extra;
    int failed=transfer(fd,im->ram,bytes,0) || read(fd,&extra,1)!=0;
    if(close(fd))failed=1;
    if(failed || anime_ck_checksum(2166136261U,im->ram,bytes)!=entry.checksum ||
       !anima_text_media_intact(c->media)){
        an_free(r,im);
        forget_entry(c,i);
        return NULL;
    }
    promote(c,i,entry);
    if(context_hash)*context_hash=entry.checksum;
    if(opt->progress)opt->progress(opt->user,"Anima reused text conditioning");
    printf("ANIMA text prompt cache hit rows=%u bytes=%u\n",entry.rows,(unsigned)bytes);
    return im;
}

static void store_local(AnimaPromptCache *c,const AnimeOptions *opt,const AnImage *im)
{
    if(!c || !im || !im->ram || im->height!=1 || !im->width || im->width>ANIMA_PROMPT_LIMIT ||
       im->channels!=ANIMA_TEXT_WIDTH || im->bytes!=(size_t)im->width*ANIMA_TEXT_WIDTH*sizeof(uint16_t) ||
       strcmp(c->directory,opt->directory) || !anima_text_media_intact(c->media))return;
    AnimaPromptEntry fresh={.slot=c->spare,.rows=im->width,.precision=opt->anima_text_precision};
    size_t len=strlen(opt->prompt)+1;
    fresh.prompt=malloc(len);
    if(!fresh.prompt)return;
    memcpy(fresh.prompt,opt->prompt,len);
    char path[192];
    slot_path(path,c->directory,c->spare);
    /* The spare file has no live entry. A full card or a short write leaves every prior hit usable. */
    int fd=open(path,O_WRONLY|O_CREAT|O_TRUNC,0600);
    if(fd<0){free(fresh.prompt);return;}
    int failed=transfer(fd,im->ram,im->bytes,1);
    if(close(fd))failed=1;
    if(failed || !anima_text_media_intact(c->media)){free(fresh.prompt);return;}
    fresh.checksum=anime_ck_checksum(2166136261U,im->ram,im->bytes);
    unsigned i=find_prompt(c,opt);
    if(i==ANIMA_PROMPT_SLOTS)i--;
    else if(i==c->count)c->count++;
    c->spare=c->entries[i].slot;
    free(c->entries[i].prompt);
    promote(c,i,fresh);
    printf("ANIMA text prompt cache saved rows=%u bytes=%u\n",fresh.rows,(unsigned)im->bytes);
}

AnImage *anima_prompt_load(AnimaPromptCache *c,const AnimeOptions *opt,AnRun *r,uint32_t *context_hash)
{
    if(!c || strlen(opt->directory)>=sizeof(c->directory))return NULL;
    int same=anima_text_media_prepare(&c->media,opt->directory);
    if(same!=1 || strcmp(c->directory,opt->directory)){
        clear_entries(c);
        strcpy(c->directory,opt->directory);
    }
    if(same<0)return NULL;
    AnImage *im=load_local(c,opt,r,context_hash);
    if(im)return im;
    im=anima_disk_prompt_load(c,opt,r,context_hash);
    if(im)store_local(c,opt,im);
    return im;
}

void anima_prompt_store(AnimaPromptCache *c,const AnimeOptions *opt,const AnImage *im)
{
    store_local(c,opt,im);
    if(c && im && im->ram && !strcmp(c->directory,opt->directory) && anima_text_media_intact(c->media))
        anima_disk_prompt_store(c,opt,im);
}
