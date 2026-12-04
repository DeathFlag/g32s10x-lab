#ifdef ANIMA_PROMPT_PERSIST
#include "prompt_disk.h"
#include "anime_checkpoint.h"
#include "text.h"
#include <fcntl.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <tinycrypt/sha256.h>
#include <tinycrypt/constants.h>

enum { DISK_SLOTS=ANIMA_PROMPT_SLOTS+1, HASH_SIZE=32 };
static const char committed[8]={'A','P','C','T','X','0','2','C'};
static const char pending[8]  ={'A','P','C','T','X','0','2','W'};
typedef struct {
    char tag[8];
    uint64_t sequence;
    uint32_t rows,precision;
    uint8_t key[HASH_SIZE],common[HASH_SIZE],selected[HASH_SIZE],pixels[HASH_SIZE],header[HASH_SIZE];
} Record;
_Static_assert(sizeof(Record)==184 && offsetof(Record,header)==152,"persistent text record layout");

static void digest(const void *p,size_t n,uint8_t hash[HASH_SIZE])
{
    struct tc_sha256_state_struct s;tc_sha256_init(&s);tc_sha256_update(&s,p,n);tc_sha256_final(hash,&s);
}

static void prompt_key(const AnimeOptions *opt,uint8_t key[HASH_SIZE])
{
    struct tc_sha256_state_struct s;
    const char *build=anime_ck_build_id();
    uint32_t precision=opt->anima_text_precision;
    tc_sha256_init(&s);tc_sha256_update(&s,(const uint8_t *)build,strlen(build)+1);
    tc_sha256_update(&s,(const uint8_t *)&precision,sizeof(precision));
    tc_sha256_update(&s,(const uint8_t *)opt->prompt,strlen(opt->prompt)+1);tc_sha256_final(key,&s);
}

static void pathname(char path[192],const char *dir,unsigned slot)
{snprintf(path,192,"%s/APC%02u.BIN",dir,slot);}

static int transfer(int fd,void *buf,size_t bytes,int writing)
{
    uint8_t *p=buf;
    while(bytes){
        size_t n=bytes>65536?65536:bytes;
        ssize_t done=writing?write(fd,p,n):read(fd,p,n);
        if(done<=0 || (size_t)done>n)return -1;
        bytes-=(size_t)done;p+=done;
    }
    return 0;
}

static int valid(const Record *h)
{
    if(memcmp(h->tag,committed,sizeof(committed)) || !h->sequence || !h->rows || h->rows>ANIMA_PROMPT_LIMIT)return 0;
    uint8_t hash[HASH_SIZE];digest(h,offsetof(Record,header),hash);
    return !memcmp(h->header,hash,sizeof(hash));
}

typedef struct {unsigned target,hit;uint64_t latest;Record found;} Slots;

static Slots slots(const char *dir,const uint8_t key[HASH_SIZE])
{
    Slots s={.target=DISK_SLOTS,.hit=DISK_SLOTS};
    uint64_t oldest=UINT64_MAX;
    for(unsigned i=0;i<DISK_SLOTS;i++){
        char path[192];pathname(path,dir,i);
        int fd=open(path,O_RDONLY);
        if(fd<0){if(oldest){s.target=i;oldest=0;}continue;}
        Record h={0};
        ssize_t bytes=read(fd,&h,sizeof(h));close(fd);
        if(bytes==(ssize_t)sizeof(h) && valid(&h)){
            if(h.sequence>s.latest)s.latest=h.sequence;
            if(!memcmp(key,h.key,HASH_SIZE) && h.sequence>s.found.sequence){s.hit=i;s.found=h;}
            if(h.sequence<oldest){oldest=h.sequence;s.target=i;}
        }else if(bytes>=8 && (!memcmp(h.tag,pending,8) || !memcmp(h.tag,committed,8)) && oldest){
            s.target=i;oldest=0;
        }
    }
    return s;
}

AnImage *anima_disk_prompt_load(AnimaPromptCache *c,const AnimeOptions *opt,AnRun *r,uint32_t *context_hash)
{
    uint8_t key[HASH_SIZE];prompt_key(opt,key);
    Slots s=slots(c->directory,key);
    if(s.hit==DISK_SLOTS || s.found.precision!=(uint32_t)opt->anima_text_precision)return NULL;
    char path[192];pathname(path,c->directory,s.hit);
    int fd=open(path,O_RDONLY);if(fd<0)return NULL;
    Record h;struct stat st;AnImage *im=NULL;
    size_t bytes=(size_t)s.found.rows*ANIMA_TEXT_WIDTH*sizeof(uint16_t);
    if(fstat(fd,&st) || st.st_size<0 || (uint64_t)st.st_size<sizeof(h)+bytes || transfer(fd,&h,sizeof(h),0) ||
       memcmp(&h,&s.found,sizeof(h)))goto done;
    im=an_try_new_ram(r,1,h.rows,ANIMA_TEXT_WIDTH);
    if(!im)goto done;
    uint8_t payload[HASH_SIZE],common[HASH_SIZE],selected[HASH_SIZE];
    if(transfer(fd,im->ram,bytes,0))goto bad;
    digest(im->ram,bytes,payload);
    if(memcmp(payload,h.pixels,HASH_SIZE))goto bad;
    if(opt->progress)opt->progress(opt->user,"Anima verifying saved text");
    if(anima_identity_key(c,opt,common,selected) || memcmp(common,h.common,HASH_SIZE) ||
       memcmp(selected,h.selected,HASH_SIZE))goto bad;
    if(context_hash)*context_hash=anime_ck_checksum(2166136261U,im->ram,bytes);
    if(opt->progress)opt->progress(opt->user,"Anima reused text conditioning");
    printf("ANIMA persistent text hit slot=%u rows=%u bytes=%u\n",s.hit,h.rows,(unsigned)bytes);
    goto done;
bad:
    an_free(r,im);im=NULL;
done:
    close(fd);return im;
}

void anima_disk_prompt_store(AnimaPromptCache *c,const AnimeOptions *opt,const AnImage *im)
{
    if(im->height!=1 || !im->width || im->width>ANIMA_PROMPT_LIMIT || im->channels!=ANIMA_TEXT_WIDTH ||
       im->bytes!=(size_t)im->width*ANIMA_TEXT_WIDTH*sizeof(uint16_t))return;
    Record h={.rows=im->width,.precision=opt->anima_text_precision};
    prompt_key(opt,h.key);
    Slots s=slots(c->directory,h.key);
    if(s.target==DISK_SLOTS || s.latest==UINT64_MAX || anima_identity_key(c,opt,h.common,h.selected))return;
    digest(im->ram,im->bytes,h.pixels);
    /* A new record is committed before the retained sixteen can be evicted.
     * A torn header or payload fails its own digest. Unknown files are preserved. */
    char path[192];pathname(path,c->directory,s.target);
    int fd=open(path,O_RDWR|O_CREAT|O_EXCL,0600);
    if(fd<0){
        fd=open(path,O_RDWR);
        if(fd<0)return;
        char tag[8];
        if(transfer(fd,tag,sizeof(tag),0) || (memcmp(tag,pending,8) && memcmp(tag,committed,8)) ||
           lseek(fd,0,SEEK_SET)!=0){
            close(fd);return;
        }
    }
    h.sequence=s.latest+1;memcpy(h.tag,pending,8);
    int failed=transfer(fd,&h,sizeof(h),1) || transfer(fd,im->ram,im->bytes,1) ||
               !anima_text_media_intact(c->media) || lseek(fd,0,SEEK_SET)!=0;
    if(!failed){
        memcpy(h.tag,committed,8);digest(&h,offsetof(Record,header),h.header);
        failed=transfer(fd,&h,sizeof(h),1);
    }
    if(close(fd))failed=1;
    if(!failed)printf("ANIMA persistent text saved slot=%u rows=%u bytes=%u\n",s.target,h.rows,(unsigned)im->bytes);
}
#endif
