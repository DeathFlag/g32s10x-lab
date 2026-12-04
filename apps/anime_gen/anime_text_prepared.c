#include "anime_text_prepared.h"
#include "anime_math.h"
#include "anime_panel.h"
#include "anima/prompt_cache.h"
#include <fcntl.h>
#include <limits.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { ROWS=64, HEADER_BYTES=512 };
static const char *const component_name[]={"qwen","adapter"};
typedef struct AnimeTextIndex { uint32_t first,offset,groups,depth; } Index;
typedef struct {
    char magic[4];
    uint32_t component,source_size,table_hash,entries,groups,size,format;
} Header;

/* The inputs to this XXH32 specialization are multiples of 16 bytes.
 * Independent lanes avoid a serial multiply on every input byte. */
static inline uint32_t rol(uint32_t x,unsigned n){return (x<<n)|(x>>(32-n));}
static inline uint32_t lane(uint32_t h,const uint8_t *p)
{
    uint32_t w;__builtin_memcpy(&w,p,sizeof(w));
    return rol(h+w*2246822519U,13)*2654435761U;
}
static uint32_t checksum(const void *data,size_t n,uint32_t seed)
{
    const uint8_t *p=__builtin_assume_aligned(data,sizeof(uint32_t));
    uint32_t a=seed+2654435761U+2246822519U,b=seed+2246822519U,c=seed,d=seed-2654435761U;
    for(size_t i=0;i<n;i+=16){
        a=lane(a,p+i);b=lane(b,p+i+4);c=lane(c,p+i+8);d=lane(d,p+i+12);
    }
    uint32_t h=rol(a,1)+rol(b,7)+rol(c,12)+rol(d,18)+(uint32_t)n;
    h=(h^(h>>15))*2246822519U;h=(h^(h>>13))*3266489917U;
    return h^(h>>16);
}
static uint32_t group_digest(const float *scales,const uint8_t *panel,unsigned depth)
{
    uint32_t h=checksum(panel,an_panel_bytes(ROWS,depth),checksum(scales,ROWS*sizeof(float),0));
    return h?h:1; /* zero denotes a group that has never been observed */
}
static void clear_digests(AnimeTextCache *cache)
{
    for(unsigned i=0;i<2;i++){
        free(cache->source[i].digest);cache->source[i].digest=NULL;
        cache->source[i].groups=0;cache->source[i].repair=0;
    }
}
void anime_text_cache_close(AnimeTextCache *cache)
{
    if(!cache)return;
    clear_digests(cache);anima_text_media_close(cache->media);cache->media=NULL;
}
int anime_text_cache_prepare(AnimeTextCache *cache,const char *directory)
{
    if(!cache)return -1;
    int rc=anima_projection_media_prepare(&cache->media,directory);
    if(rc!=1)clear_digests(cache);
    return rc<0?-1:0;
}
static unsigned block_size(unsigned depth){return ROWS*sizeof(float)+an_panel_bytes(ROWS,depth);}
static int layout(AnimeTextPrepared *p,Header *header,AnimeTextCache *cache,unsigned component,const AnimeModel *m)
{
    if(component>=2 || !m->count || !cache || !cache->media)return -1;
    p->index=calloc(m->count,sizeof(Index));
    if(!p->index)return -1;
    p->component=component;p->count=m->count;p->cache=cache;
    Header h={.magic={'T','Q','P','1'},.component=component,.source_size=m->size,.entries=m->count,.size=HEADER_BYTES,.format=1};
    h.table_hash=checksum(m->entries,(size_t)m->count*sizeof(*m->entries),0);
    for(unsigned i=0;i<m->count;i++){
        const AnimeWeight *w=m->entries+i;
        if(w->type!=ANIME_BF16 || w->ndim!=2 || w->dim[0]%ROWS || w->dim[1]%64 || w->dim[1]>4096 ||
           !strcmp(w->name,"embed_tokens.weight") || !strcmp(w->name,"embed.weight"))continue;
        unsigned n=w->dim[0]/ROWS,depth=w->dim[1];
        uint64_t end=h.size+(uint64_t)n*block_size(depth);
        if(end>=INT32_MAX)return -1;
        p->index[i]=(Index){h.groups,h.size,n,depth};h.groups+=n;h.size=(uint32_t)end;
    }
    if(!h.groups)return -1;
    if(cache->source[component].groups!=h.groups){
        uint32_t *digest=calloc(h.groups,sizeof(*digest));
        if(!digest)return -1;
        free(cache->source[component].digest);cache->source[component].digest=digest;
        cache->source[component].groups=h.groups;
    }
    *header=h;return 0;
}
static int make_path(char *out,size_t n,const char *dir,unsigned component,const char *extension)
{
    int used=snprintf(out,n,"%s/%s.%s",dir,component_name[component],extension);
    return used>=0 && (size_t)used<n?0:-1;
}
static int open_file(AnimeModel *file,const char *path,const Header *expected)
{
    Header got;file->fd=open(path,O_RDONLY);
    if(file->fd<0)return -1;
    if(lseek(file->fd,0,SEEK_END)!=(off_t)expected->size)goto bad;
    file->size=expected->size;
    if(anime_read(file,0,&got,sizeof(got)) || memcmp(&got,expected,sizeof(got)))goto bad;
#ifdef ANIME_TNPU
    file->fat_index=anime_fat_index(file->fd,0);
#endif
    return 0;
bad:
    anime_model_close(file);return -1;
}
int anime_text_prepared_open(AnimeTextPrepared *p,AnimeTextCache *cache,unsigned component,
                             const char *directory,const AnimeModel *source)
{
    Header expected;char path[224];
    if(layout(p,&expected,cache,component,source) || make_path(path,sizeof(path),directory,component,"tqp") ||
       open_file(&p->file,path,&expected)){
        anime_text_prepared_close(p);return -1;
    }
    return 0;
}
void anime_text_prepared_close(AnimeTextPrepared *p)
{
    free(p->index);anime_model_close(&p->file);
    *p=(AnimeTextPrepared){.file.fd=-1};
}
static const Index *group_index(AnimeTextPrepared *p,unsigned entry,unsigned row,unsigned depth)
{
    if(!p || entry>=p->count || row%ROWS)return NULL;
    const Index *x=p->index+entry;
    return x->depth==depth && row/ROWS<x->groups?x:NULL;
}
int anime_text_prepared_read(AnimeTextPrepared *p,unsigned entry,unsigned row,unsigned depth,uint8_t *block)
{
    const Index *x=group_index(p,entry,row,depth);
    if(!x)return 0;
    uint32_t expected=p->cache->source[p->component].digest[x->first+row/ROWS];
    if(!expected || !anima_text_media_intact(p->cache->media))return 0;
    unsigned size=block_size(depth);
    if(anime_read(&p->file,x->offset+(row/ROWS)*size,block,size) ||
       group_digest((const float *)(const void *)block,block+ROWS*sizeof(float),depth)!=expected){
        p->cache->source[p->component].repair=1;return -1;
    }
    return anima_text_media_intact(p->cache->media)?1:-1;
}
void anime_text_prepared_learn(AnimeTextPrepared *p,unsigned entry,unsigned row,unsigned depth,
                               const float *scales,const uint8_t *panel)
{
    const Index *x=group_index(p,entry,row,depth);
    if(x)p->cache->source[p->component].digest[x->first+row/ROWS]=group_digest(scales,panel,depth);
}

static int write_all(int fd,const void *data,size_t size)
{
    const uint8_t *p=data;
    while(size){
        ssize_t n=write(fd,p,size);
        if(n<=0 || (size_t)n>size)return -1;
        p+=n;size-=(size_t)n;
    }
    return 0;
}
static int owned_file(const char *path,const char magic[4],unsigned component)
{
    int fd=open(path,O_RDONLY);
    if(fd<0)return 0;
    Header h;int match=read(fd,&h,sizeof(h))==(ssize_t)sizeof(h) && !memcmp(h.magic,magic,4) &&
                       h.format==1 && h.component==component;
    close(fd);return match;
}
static int pack_file(AnimeTextCache *cache,const char *directory,unsigned component,AnimeBf16Int8 *table)
{
    char raw[224],final[224],temp[224];Header h;
    AnimeTextPrepared p={.file.fd=-1};AnimeModel source={.fd=-1};
    int fd=-1,created=0,rc=-1;uint16_t *bf=NULL;int8_t *codes=NULL;uint8_t *block=NULL;
    if(make_path(raw,sizeof(raw),directory,component,"anq") || make_path(final,sizeof(final),directory,component,"tqp") ||
       anime_model_open(&source,raw) ||
       layout(&p,&h,cache,component,&source))goto done;
    if(!cache->source[component].repair && !open_file(&p.file,final,&h)){
        printf("ANIMA textpack %s existing bytes=%u\n",component_name[component],(unsigned)h.size);rc=0;goto done;
    }
    struct stat st;
    if(!stat(final,&st) && !owned_file(final,"TQP1",component))goto done;
    unsigned max_depth=0;
    for(unsigned i=0;i<p.count;i++)if(p.index[i].depth>max_depth)max_depth=p.index[i].depth;
    bf=memalign(64,2*ROWS*max_depth);codes=memalign(64,ROWS*max_depth);block=memalign(64,block_size(max_depth));
    if(!bf || !codes || !block)goto done;
    /* An interrupted creation can leave an unmarked empty file. Leave it
     * in place, just as we would an unrelated file with that name. */
    static const char *const temps[]={"qtm","qt1","qt2","qt3"};
    for(unsigned i=0;i<sizeof(temps)/sizeof(*temps) && fd<0;i++){
        if(make_path(temp,sizeof(temp),directory,component,temps[i]))goto done;
        if(!stat(temp,&st)){
            if(!owned_file(temp,"TQT1",component) && !owned_file(temp,"TQP1",component))continue;
            if(unlink(temp))continue;
        }
        fd=open(temp,O_WRONLY|O_CREAT|O_EXCL,0600);
    }
    if(fd<0)goto done;
    created=1;
    uint8_t sector[HEADER_BYTES]={0};Header pending=h;memcpy(pending.magic,"TQT1",4);
    memcpy(sector,&pending,sizeof(pending));
    if(write_all(fd,sector,sizeof(sector)))goto done;
    for(unsigned i=0;i<p.count;i++){
        const Index *x=p.index+i;
        if(!x->groups)continue;
        unsigned depth=x->depth;
        for(unsigned j=0;j<x->groups;j++){
            unsigned row=j*ROWS;
            if(anime_read(&source,source.entries[i].offset+row*depth*2,bf,2*ROWS*depth))goto done;
            float *scales=(float *)(void *)block;uint8_t *panel=block+ROWS*sizeof(float);
            for(unsigned r=0;r<ROWS;r++)
                if(anime_bf16_int8_row(table,bf+r*depth,codes+r*depth,depth,scales+r))goto done;
            an_pack_weights(panel,codes,ROWS,depth);
            if(write_all(fd,block,block_size(depth)))goto done;
            anime_text_prepared_learn(&p,i,row,depth,scales,panel);
            if((x->first+j+1)%1024==0)printf("ANIMA textpack %s groups=%u/%u\n",component_name[component],(unsigned)x->first+j+1,(unsigned)h.groups);
        }
    }
    if(!anima_text_media_intact(cache->media) || lseek(fd,0,SEEK_SET)!=0 || write_all(fd,&h,sizeof(h)))goto done;
    int failed=close(fd);fd=-1;
    if(failed || open_file(&p.file,temp,&h))goto done;
    anime_model_close(&p.file);
    if(!stat(final,&st) && (!owned_file(final,"TQP1",component) || unlink(final)))goto done;
    if(rename(temp,final))goto done;
    created=0;rc=0;cache->source[component].repair=0;
    printf("ANIMA textpack %s ready groups=%u bytes=%u\n",component_name[component],(unsigned)h.groups,(unsigned)h.size);
done:
    if(fd>=0)close(fd);
    if(created)unlink(temp);
    free(block);free(codes);free(bf);anime_model_close(&source);anime_text_prepared_close(&p);
    return rc;
}
int anime_text_prepare_files(AnimeTextCache *cache,const char *directory)
{
    if(anime_text_cache_prepare(cache,directory))return -1;
    AnimeBf16Int8 *table=calloc(1,sizeof(*table));
    if(!table)return -1;
    int rc=pack_file(cache,directory,0,table);
    if(!rc)rc=pack_file(cache,directory,1,table);
    free(table);return rc;
}
