#include "anime_ops.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

void an_error(AnRun *run,const char *operation)
{
    if(!run->error)snprintf(run->reason,sizeof(run->reason),"%s",operation);
    run->error=1;
}

int an_begin(AnRun *run,AnimeModel *model,const char *scratch,size_t budget)
{
    memset(run,0,sizeof(*run));
    run->scratch=-1;
    if(strlen(scratch)>=sizeof(run->scratch_name))return -1;
    strcpy(run->scratch_name,scratch);
    run->model=model;
    run->budget=budget;
    return 0;
}

static void discard_prefix(AnRun *r)
{
    r->resident-=r->prefix_words*2;
    free(r->prefix);r->prefix=NULL;r->prefix_words=0;r->prefix_valid=0;r->prefix_dirty=0;r->cached_image=NULL;
}

void an_free(AnRun *run,AnImage *im)
{
    if(!im || !im->live)return;
    if(--im->refs)return;
    if(run->group_moments && run->group_moments->source==im)run->group_moments->source=NULL;
    if(run->cached_image==im)discard_prefix(run);
    if(im->ram){free(im->ram);run->resident-=im->bytes;}
    memset(im,0,sizeof(*im));
}

AnImage *an_keep(AnImage *im)
{
    if(im)++im->refs;
    return im;
}

void an_end(AnRun *run)
{
    for(unsigned i=0;i<AN_MAX_IMAGES;i++) {
        if(run->images[i].live)run->images[i].refs=1;
        an_free(run,run->images+i);
    }
    if(run->scratch>=0) {
#ifdef ANIME_TNPU
        anime_fat_unindex(run->scratch,run->fat_index);
#endif
        close(run->scratch);
    }
    if(run->scratch_created)unlink(run->scratch_name);
    free(run->gate_factor);run->gate_factor=NULL;
    run->scratch=-1;
}

/* Only one descriptor is kept for intermediates. Freed ranges are reused even
 * across the long-lived skip connections and the large decoder feature maps. */
static int disk_range(AnRun *run,AnImage *im)
{
    if(run->scratch<0) {
        run->scratch=open(run->scratch_name,O_CREAT|O_TRUNC|O_RDWR,0600);
        if(run->scratch<0)return -1;
        run->scratch_created=1;
#ifdef ANIME_TNPU
        if(run->scratch_capacity)run->fat_index=anime_fat_index(run->scratch,run->scratch_capacity);
#endif
    }
    uint32_t at=0;
    for(;;) {
        uint32_t next=at;
        if((uint64_t)at+im->bytes>0x70000000U)return -1;
        for(unsigned i=0;i<AN_MAX_IMAGES;++i) {
            AnImage *other=run->images+i;
            if(other==im || !other->live || !other->spilled)continue;
            if(at<other->offset+other->bytes && at+im->bytes>other->offset) {
                uint32_t after=(other->offset+other->bytes+511)&~511U;
                if(after>next)next=after;
            }
        }
        if(next==at)break;
        at=next;
    }
    im->offset=at;
#ifdef ANIME_TNPU
    if(run->fat_index && at+im->bytes>run->scratch_capacity) {
        anime_fat_unindex(run->scratch,run->fat_index);run->fat_index=NULL;
    }
#endif
    im->spilled=1;
    return 0;
}

enum { DISK_ONLY, PREFER_RAM, RAM_ONLY };

static AnImage *new_image(AnRun *run,unsigned h,unsigned w,unsigned c,int placement)
{
    uint64_t size=(uint64_t)h*w*c*2;
    if(run->error)return NULL;
    if(!size || size>0x40000000U){if(placement!=RAM_ONLY)an_error(run,"feature dimensions");return NULL;}
    for(unsigned i=0;i<AN_MAX_IMAGES;i++) {
        AnImage *im=run->images+i;
        if(im->live)continue;
        im->live=1;im->refs=1;im->height=h;im->width=w;im->channels=c;im->bytes=(uint32_t)size;
        if(placement!=DISK_ONLY && run->resident<=run->budget && size<=run->budget-run->resident)
            im->ram=malloc(im->bytes);
        if(im->ram) {
            run->resident+=im->bytes;
            if(run->resident>run->high_water)run->high_water=run->resident;
        } else if(placement==RAM_ONLY) {
            an_free(run,im);return NULL;
        } else if(disk_range(run,im)) {
            an_error(run,"reserve SD scratch area");
            an_free(run,im);
            return NULL;
        }
        return im;
    }
    if(placement!=RAM_ONLY)an_error(run,"active feature limit");
    return NULL;
}

AnImage *an_new(AnRun *run,unsigned h,unsigned w,unsigned c)
{
    return new_image(run,h,w,c,PREFER_RAM);
}

AnImage *an_try_new_ram(AnRun *run,unsigned h,unsigned w,unsigned c)
{
    return new_image(run,h,w,c,RAM_ONLY);
}

AnImage *an_new_disk(AnRun *run,unsigned h,unsigned w,unsigned c)
{
    return new_image(run,h,w,c,DISK_ONLY);
}

static int disk_io(AnRun *r,uint32_t at,void *buffer,uint32_t bytes,int writing)
{
    if(lseek(r->scratch,(off_t)at,SEEK_SET)!=(off_t)at)return -1;
    unsigned char *p=buffer;
    while(bytes) {
        unsigned chunk=bytes>65536 ? 65536 : bytes;
        ssize_t n=writing ? write(r->scratch,p,chunk) : read(r->scratch,p,chunk);
        if(n<=0)return -1;
        bytes-=(uint32_t)n;p+=n;
        if(writing)r->spill_writes+=(unsigned)n;else r->spill_reads+=(unsigned)n;
    }
    return 0;
}

/* A saved, immutable projection is optional. If staging it fails, its
 * caller can recompute from the original weights in the same draw. */
AnImage *an_try_load_spilled(AnRun *r,const AnImage *saved)
{
    if(!saved || !saved->live || !saved->spilled || saved->ram || r->cached_image==saved)
        return NULL;
    AnImage *stage=an_try_new_ram(r,saved->height,saved->width,saved->channels);
    if(stage && disk_io(r,saved->offset,stage->ram,saved->bytes,0)){
        an_free(r,stage);
        return NULL;
    }
    return stage;
}

int an_try_spill(AnRun *r,AnImage *im)
{
    if(!im || r->error)return -1;
    if(im->spilled)return r->cached_image==im?an_release_prefix(r):0;
    if(disk_range(r,im) || disk_io(r,im->offset,im->ram,im->bytes,1)) {
        im->spilled=0;im->offset=0;return -1;
    }
    free(im->ram);im->ram=NULL;r->resident-=im->bytes;
    return 0;
}

/* Keep an initial region of one streamed feature. The disk remains the
 * authoritative store for its tail. A failed eviction keeps all dirty words
 * in RAM until the caller can retry or dispose of the whole feature. */
void an_cache_prefix(AnRun *r,AnImage *im,unsigned bytes)
{
    if(r->cached_image || !im || !im->spilled || !bytes || bytes%512 || bytes>im->bytes ||
       r->resident>r->budget || bytes>r->budget-r->resident)return;
    uint16_t *p=malloc(bytes);
    if(!p)return;
    if(disk_io(r,im->offset,p,bytes,0)){free(p);return;}
    r->cached_image=im;r->prefix=p;r->prefix_words=bytes/2;r->prefix_valid=bytes/2;r->resident+=bytes;
    if(r->resident>r->high_water)r->high_water=r->resident;
}

/* Fresh convolution output is filled in pixel order. Only the written prefix
 * is authoritative; a read beyond it still goes to the backing store. */
void an_cache_fresh_prefix(AnRun *r,AnImage *im,unsigned limit)
{
    if(!limit || !r->group_moments || r->cached_image || !im || !im->spilled || im->ram ||
       im->width<256 || im->bytes<=r->budget || r->resident>=r->budget)return;
    size_t available=r->budget-r->resident;
    unsigned bytes=(available<limit?(unsigned)available:limit)&~511U;
    if(!bytes)return;
    uint16_t *data=malloc(bytes);
    if(!data)return;
    r->cached_image=im;r->prefix=data;r->group_moments->fresh_prefixes++;r->prefix_words=bytes/2;r->prefix_valid=0;r->prefix_dirty=0;
    r->resident+=bytes;
    if(r->resident>r->high_water)r->high_water=r->resident;
}

int an_release_prefix(AnRun *r)
{
    if(!r->cached_image)return 0;
    if(r->prefix_dirty && disk_io(r,r->cached_image->offset,r->prefix,r->prefix_valid*2,1))return -1;
    discard_prefix(r);return 0;
}

void *an_work_alloc(AnRun *r,size_t bytes)
{
    void *p=malloc(bytes);
    if(!p && r->cached_image && !an_release_prefix(r))p=malloc(bytes);
    return p;
}

int an_spill(AnRun *r,AnImage *im)
{
    if(!an_try_spill(r,im))return 0;
    an_error(r,"write skip connection to SD");return -1;
}

static int range_ok(const AnImage *im,uint32_t pos,uint32_t count)
{
    return im && im->live && pos<=im->bytes/2 && count<=im->bytes/2-pos;
}

int an_read(AnRun *r,const AnImage *im,uint32_t pos,uint32_t count,uint16_t *out)
{
    if(r->error)return -1;
    if(!range_ok(im,pos,count)){an_error(r,"read feature bounds");return -1;}
    if(im->ram) {memcpy(out,im->ram+pos,count*2);return 0;}
    if(im==r->cached_image && pos<r->prefix_valid){
        unsigned cached=r->prefix_valid-pos<count?r->prefix_valid-pos:count;
        memcpy(out,r->prefix+pos,cached*2);
        pos+=cached;count-=cached;out+=cached;
        if(!count)return 0;
    }
    if(disk_io(r,im->offset+2*pos,out,2*count,0)){an_error(r,"read feature from SD");return -1;}
    return 0;
}

int an_write(AnRun *r,AnImage *im,uint32_t pos,uint32_t count,const uint16_t *in)
{
    if(r->error)return -1;
    if(!range_ok(im,pos,count)){an_error(r,"write feature bounds");return -1;}
    if(count && r->group_moments && r->group_moments->source==im)r->group_moments->source=NULL;
    if(im->ram){memcpy(im->ram+pos,in,count*2);return 0;}
    if(count && im==r->cached_image && pos<=r->prefix_valid && pos<r->prefix_words){
        unsigned cached=r->prefix_words-pos<count?r->prefix_words-pos:count;
        memcpy(r->prefix+pos,in,cached*2);r->prefix_dirty=1;
        if(pos+cached>r->prefix_valid)r->prefix_valid=pos+cached;
        pos+=cached;count-=cached;in+=cached;
        if(!count)return 0;
    }
    if(disk_io(r,im->offset+2*pos,(void *)in,2*count,1)){an_error(r,"write feature to SD");return -1;}
    return 0;
}
