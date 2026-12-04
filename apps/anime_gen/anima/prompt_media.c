#ifndef ANIME_TNPU
#define _POSIX_C_SOURCE 200809L
#endif
#include "prompt_cache.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { TEXT_SET, MIXED_SET, PREPARED_TEXT_SET, SET_COUNT };
static const char *const text_files[]={"tokens.bin","qwen.anq","adapter.anq"};
static const char *const mixed_files[]={"pre.anq","dit0.anq","dit1.anq","dit2.anq","dit3.anq",
    "spd.anq","tokens.bin","qwen.anq","adapter.anq","dit0.tnq","dit1.tnq","dit2.tnq","dit3.tnq"};
enum { TEXT_FILES=sizeof(text_files)/sizeof(*text_files), MIXED_FILES=sizeof(mixed_files)/sizeof(*mixed_files),
       FIRST_OPTIONAL_PANEL=9 };
static unsigned file_count(unsigned set){return set==MIXED_SET?MIXED_FILES:TEXT_FILES;}

#ifdef ANIME_TNPU
#include "ffconf.h"
#include "ff.h"
#include "diskio.h"
#define HAVE_DIR_STRUCTURE
#include "dfs_fs.h"
#include "dfs_file.h"
#include "dfs_device.h"
#include "os/os.h"
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    DWORD *chain;
    uint32_t drive,mount,base,sectors,bytes,stamp;
} FileMap;
typedef struct { uint32_t first,last; } SectorSpan;

struct AnimaTextMedia {
    FileMap file[MIXED_FILES];
    SectorSpan *spans;
    unsigned count,set;
    int dirty;
};

/* FatFs and its SD driver agree on drive-relative sector numbers. The critical
 * section protects only the small index, never disk I/O or allocation. */
static AnimaTextMedia *watched[SET_COUNT];

void anima_text_media_changed(void)
{
    os_enter_critical();
    for(unsigned i=0;i<SET_COUNT;i++)if(watched[i])watched[i]->dirty=1;
    os_exit_critical();
}

void anima_mixed_media_changed(void)
{
    os_enter_critical();
    if(watched[MIXED_SET])watched[MIXED_SET]->dirty=1;
    os_exit_critical();
}

static void mark_write(AnimaTextMedia *m,BYTE drive,LBA_t sector,UINT count)
{
    if(m && !m->dirty && drive==m->file[0].drive){
        unsigned lo=0,hi=m->count;
        while(lo<hi){
            unsigned mid=lo+(hi-lo)/2;
            if(m->spans[mid].last<sector)lo=mid+1;else hi=mid;
        }
        if(lo<m->count && m->spans[lo].first<=(uint64_t)sector+count-1)m->dirty=1;
    }
}

static void track_write(BYTE drive,LBA_t sector,UINT count)
{
    if(!count)return;
    os_enter_critical();
    for(unsigned i=0;i<SET_COUNT;i++)mark_write(watched[i],drive,sector,count);
    os_exit_critical();
}
DRESULT __real_disk_write(BYTE,const BYTE *,LBA_t,UINT);
DRESULT __wrap_disk_write(BYTE drive,const BYTE *data,LBA_t sector,UINT count)
{
    track_write(drive,sector,count);
    DRESULT rc=__real_disk_write(drive,data,sector,count);
    track_write(drive,sector,count);
    return rc;
}

FRESULT __real_f_mount(FATFS *,const TCHAR *,BYTE);
FRESULT __wrap_f_mount(FATFS *fs,const TCHAR *path,BYTE opt)
{
    anima_text_media_changed();
    FRESULT rc=__real_f_mount(fs,path,opt);
    anima_text_media_changed();
    return rc;
}

static int read_map(const char *path,FileMap *m,int optional,int stamp)
{
    int fd=open(path,O_RDONLY);
    if(fd<0)return optional && im_dfs_get_errno()==-IM_ERR_NOT_FOUND?0:-1;
    if(stamp){
        struct stat st;
        if(stat(path,&st)){close(fd);return -1;}
        m->stamp=(uint32_t)st.st_mtime;
    }
    DWORD *table=anime_fat_index(fd,0);
    struct dfs_fd *node=fd_get(fd);
    if(node && table){
        FIL *file=node->data;
        if(file && file->cltbl==table && f_size(file)>0 && (uint64_t)f_size(file)<=UINT32_MAX &&
           table[0]>=4 && table[0]<=8192 && !(table[0]&1U) && table[table[0]-1]==0){
            FATFS *fs=file->obj.fs;
            m->drive=fs->pdrv;m->mount=fs->id;m->base=fs->database;
            m->sectors=fs->csize;m->bytes=(uint32_t)f_size(file);
            m->chain=table;file->cltbl=NULL;table=NULL;
        }
    }
    if(node)fd_put(node);
    if(table)anime_fat_unindex(fd,table);
    int failed=close(fd);
    return !failed && m->chain?0:-1;
}

static int compare_spans(const void *a,const void *b)
{
    uint32_t x=((const SectorSpan *)a)->first,y=((const SectorSpan *)b)->first;
    return (x>y)-(x<y);
}

static int make_index(AnimaTextMedia *m)
{
    unsigned count=0;
    for(unsigned i=0;i<file_count(m->set);i++)if(m->file[i].chain)count+=(m->file[i].chain[0]-2)/2;
    SectorSpan *v=malloc((size_t)count*sizeof(*v));
    if(!v)return -1;
    m->spans=v;
    for(unsigned i=0;i<file_count(m->set);i++){
        FileMap *f=m->file+i;
        if(!f->chain)continue;
        if(f->drive!=m->file[0].drive || !f->sectors)return -1;
        for(unsigned j=1;j+1<f->chain[0]-1;j+=2){
            uint32_t length=f->chain[j],cluster=f->chain[j+1];
            if(cluster<2 || !length)return -1;
            uint64_t first=f->base+(uint64_t)(cluster-2)*f->sectors;
            uint64_t last=first+(uint64_t)length*f->sectors-1;
            if(last>UINT32_MAX)return -1;
            v[m->count++]=(SectorSpan){(uint32_t)first,(uint32_t)last};
        }
    }
    if(m->count!=count)return -1;
    qsort(v,count,sizeof(*v),compare_spans);
    unsigned used=0;
    for(unsigned i=0;i<count;i++){
        if(used && (uint64_t)v[i].first<=(uint64_t)v[used-1].last+1){
            if(v[i].last>v[used-1].last)v[used-1].last=v[i].last;
        }else v[used++]=v[i];
    }
    m->count=used;return 0;
}

static int same_maps(const AnimaTextMedia *a,const AnimaTextMedia *b)
{
    if(a->set!=b->set)return 0;
    for(unsigned i=0;i<file_count(a->set);i++){
        const FileMap *x=a->file+i,*y=b->file+i;
        if(!x->chain || !y->chain){if(x->chain!=y->chain)return 0;continue;}
        if(x->drive!=y->drive || x->mount!=y->mount || x->base!=y->base ||
           x->sectors!=y->sectors || x->bytes!=y->bytes || x->stamp!=y->stamp || x->chain[0]!=y->chain[0] ||
           memcmp(x->chain,y->chain,x->chain[0]*sizeof(*x->chain)))return 0;
    }
    return 1;
}

void anima_text_media_close(AnimaTextMedia *m)
{
    if(!m)return;
    os_enter_critical();
    if(watched[m->set]==m)watched[m->set]=NULL;
    os_exit_critical();
    for(unsigned i=0;i<file_count(m->set);i++)free(m->file[i].chain);
    free(m->spans);free(m);
}

int anima_text_media_intact(AnimaTextMedia *m)
{
    os_enter_critical();
    int valid=m && watched[m->set]==m && !m->dirty;
    os_exit_critical();
    return valid;
}

static int prepare(AnimaTextMedia **state,const char *directory,unsigned set)
{
    AnimaTextMedia *m=calloc(1,sizeof(*m)),*previous=*state;
    if(!m)goto fail;
    m->set=set;
    const char *const *files=set==MIXED_SET?mixed_files:text_files;
    for(unsigned i=0;i<file_count(set);i++){
        char path[192];snprintf(path,sizeof(path),"%s/%s",directory,files[i]);
        if(read_map(path,m->file+i,set==MIXED_SET && i>=FIRST_OPTIONAL_PANEL,set==MIXED_SET && i>=1 && i<=4))goto fail;
    }
    if(previous && same_maps(m,previous) && anima_text_media_intact(previous)){
        anima_text_media_close(m);return 1;
    }
    if(make_index(m))goto fail;
    os_enter_critical();
    if(watched[set])watched[set]->dirty=1;
    watched[set]=m;
    os_exit_critical();
    *state=m;anima_text_media_close(previous);return 0;
fail:
    anima_text_media_close(m);anima_text_media_close(previous);*state=NULL;return -1;
}
#else
#include <sys/stat.h>
#ifdef __linux__
#include <sys/inotify.h>
#include <unistd.h>
#endif
typedef struct {dev_t device;ino_t inode;off_t size;struct timespec changed;} FileState;
struct AnimaTextMedia {
    char directory[146];unsigned set;FileState file[MIXED_FILES];
#ifdef __linux__
    int events,dir_watch,dirty;
#endif
};

/* A Linux filesystem can stamp multiple writes with the same clock tick.
 * Watch the inodes as well as name replacement, including optional panels. */
static int events_clean(AnimaTextMedia *m)
{
#ifdef __linux__
    char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
    const char *const *names=m->set==MIXED_SET?mixed_files:text_files;
    while(!m->dirty){
        ssize_t n=read(m->events,buf,sizeof(buf));
        if(n<0 && errno==EINTR)continue;
        if(n<0 && (errno==EAGAIN || errno==EWOULDBLOCK))return 1;
        if(n<=0){m->dirty=1;break;}
        for(ssize_t off=0;off<n;){
            const struct inotify_event *e=(const void *)(buf+off);
            if(e->wd!=m->dir_watch || !e->len)m->dirty=1;
            else for(unsigned i=0;i<file_count(m->set);i++)if(!strcmp(e->name,names[i]))m->dirty=1;
            off+=(ssize_t)sizeof(*e)+e->len;
        }
    }
    return 0;
#else
    (void)m;return 1;
#endif
}

static int watch_files(AnimaTextMedia *m)
{
#ifdef __linux__
    m->events=inotify_init1(IN_NONBLOCK|IN_CLOEXEC);
    if(m->events<0)return -1;
    m->dir_watch=inotify_add_watch(m->events,m->directory,IN_CREATE|IN_DELETE|IN_MOVED_FROM|IN_MOVED_TO|IN_MOVE_SELF|IN_DELETE_SELF);
    if(m->dir_watch<0)return -1;
    const char *const *names=m->set==MIXED_SET?mixed_files:text_files;
    for(unsigned i=0;i<file_count(m->set);i++)if(m->file[i].size){
        char path[192];snprintf(path,sizeof(path),"%s/%s",m->directory,names[i]);
        if(inotify_add_watch(m->events,path,IN_MODIFY|IN_ATTRIB|IN_MOVE_SELF|IN_DELETE_SELF)<0)return -1;
    }
#else
    (void)m;
#endif
    return 0;
}

static int collect(AnimaTextMedia *m,const char *dir,unsigned set)
{
    if(strlen(dir)>=sizeof(m->directory))return -1;
    strcpy(m->directory,dir);m->set=set;
    const char *const *files=set==MIXED_SET?mixed_files:text_files;
    for(unsigned i=0;i<file_count(set);i++){
        char path[192];struct stat st;
        snprintf(path,sizeof(path),"%s/%s",dir,files[i]);
        if(stat(path,&st)){
            if(set==MIXED_SET && i>=FIRST_OPTIONAL_PANEL && errno==ENOENT){m->file[i]=(FileState){0};continue;}
            return -1;
        }
        if(st.st_size<=0)return -1;
        m->file[i]=(FileState){st.st_dev,st.st_ino,st.st_size,st.st_ctim};
    }
    return 0;
}
static int same(const AnimaTextMedia *a,const AnimaTextMedia *b)
{
    if(a->set!=b->set || strcmp(a->directory,b->directory))return 0;
    for(unsigned i=0;i<file_count(a->set);i++){
        const FileState *x=a->file+i,*y=b->file+i;
        if(x->device!=y->device || x->inode!=y->inode || x->size!=y->size ||
           x->changed.tv_sec!=y->changed.tv_sec || x->changed.tv_nsec!=y->changed.tv_nsec)return 0;
    }
    return 1;
}
static int prepare(AnimaTextMedia **state,const char *dir,unsigned set)
{
    AnimaTextMedia now={0};
    if(collect(&now,dir,set))goto fail;
    if(*state && same(*state,&now) && events_clean(*state))return 1;
    anima_text_media_close(*state);*state=malloc(sizeof(now));
    if(!*state)return -1;
    **state=now;
    if(watch_files(*state) || !anima_text_media_intact(*state))goto fail;
    return 0;
fail:
    anima_text_media_close(*state);*state=NULL;return -1;
}
int anima_text_media_intact(AnimaTextMedia *m)
{
    AnimaTextMedia now={0};
    return m && !collect(&now,m->directory,m->set) && same(m,&now) && events_clean(m);
}
void anima_text_media_close(AnimaTextMedia *m)
{
#ifdef __linux__
    if(m && m->events>=0)close(m->events);
#endif
    free(m);
}
#endif

int anima_text_media_prepare(AnimaTextMedia **state,const char *directory)
{
    return prepare(state,directory,TEXT_SET);
}
int anima_mixed_media_prepare(AnimaTextMedia **state,const char *directory)
{
    return prepare(state,directory,MIXED_SET);
}
int anima_projection_media_prepare(AnimaTextMedia **state,const char *directory)
{
    return prepare(state,directory,PREPARED_TEXT_SET);
}
