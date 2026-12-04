/* Read-only measurement for validating a text context saved before a restart. */
#include "im_hash.h"
#include "im_irq.h"
#include "anime_model.h"
#include "anima/tokens.h"
#include "anima/panel_worker.h"
#include <fcntl.h>
#include <malloc.h>
#include <sys/stat.h>
#include <unistd.h>

enum { IDENTITY_BUFFER=131072 };
static im_hash_t identity_dev;
typedef struct { unsigned bytes;uint64_t read_us,hash_us; } IdentityRange;
typedef struct {
    AnimaPanelWorker *worker;
    AnimaPanelIoStats stats;
    uint8_t *buffer[2];
} IdentityReader;

static int identity_parallel(IdentityReader *reader,int fd,unsigned size,unsigned start,unsigned end,IdentityRange *t)
{
    if(start>end || end>size)return -1;
    if(start==end)return 0;
    AnimeModel file={.fd=fd,.size=size};
    AnPanelRead request[2];
    uint64_t before=reader->stats.read_us;
    unsigned active=0,at=start,first=end-at<IDENTITY_BUFFER?end-at:IDENTITY_BUFFER;
    request[active]=(AnPanelRead){.model=&file,.offset=at,.length=first,.buffer=reader->buffer[active]};
    anima_panel_worker_start(reader->worker,request+active);at+=first;
    for(;;){
        anima_panel_worker_wait(reader->worker);
        AnPanelRead *current=request+active;
        if(current->failed || current->loaded!=current->length)return -1;
        unsigned next=active^1u,take=end-at<IDENTITY_BUFFER?end-at:IDENTITY_BUFFER;
        if(take){
            request[next]=(AnPanelRead){.model=&file,.offset=at,.length=take,.buffer=reader->buffer[next]};
            anima_panel_worker_start(reader->worker,request+next);at+=take;
        }
        uint64_t a=sys_time_get_us();
        int rc=im_hash_update(&identity_dev,current->buffer,current->length);
        t->hash_us+=sys_time_get_us()-a;t->bytes+=current->length;
        if(rc!=IM_OK){anima_panel_worker_wait(reader->worker);return -1;}
        if(!take)break;
        active=next;
    }
    t->read_us+=reader->stats.read_us-before;
    return 0;
}

static int identity_range(int fd,uint32_t start,uint32_t end,uint8_t *data,IdentityRange *t)
{
    if(start>end || lseek(fd,(off_t)start,SEEK_SET)!=(off_t)start)return -1;
    for(unsigned at=start;at<end;){
        unsigned take=end-at;
        if(take>IDENTITY_BUFFER)take=IDENTITY_BUFFER;
        uint64_t a=sys_time_get_us();
        ssize_t got=read(fd,data,take);
        uint64_t b=sys_time_get_us();
        if(got<=0 || (size_t)got>take || im_hash_update(&identity_dev,data,(size_t)got)!=IM_OK)return -1;
        t->hash_us+=sys_time_get_us()-b;t->read_us+=b-a;t->bytes+=(unsigned)got;at+=(unsigned)got;
    }
    return 0;
}

static int hash_text_source(unsigned file,unsigned variant,IdentityReader *reader)
{
    static const char *const names[]={"tokens.bin","qwen.anq","adapter.anq"};
    static const char *const embed[]={NULL,"embed_tokens.weight","embed.weight"};
    char path[140],hex[65];uint8_t digest[32];int rc=-1;
    snprintf(path,sizeof(path),"/mscblk1p0/anima/%s",names[file]);
    int fd=open(path,O_RDONLY);
    if(fd<0)return -1;
    struct stat s;
    if(fstat(fd,&s) || s.st_size<=0 || (uint64_t)s.st_size>UINT32_MAX)goto done;
    uint32_t size=(uint32_t)s.st_size,begin=0,end=0;
    if(embed[file]){
        AnimeModel source={.fd=-1};
        if(anime_model_open(&source,path))goto done;
        const AnimeWeight *e=anime_weight(&source,embed[file]);
        int ok=e && e->type==ANIME_BF16 && e->ndim==2 && e->dim[1]==1024 &&
               e->bytes==(uint64_t)e->dim[0]*2048 && (uint64_t)e->offset+e->bytes<=size;
        if(ok){begin=e->offset;end=e->offset+e->bytes;}
        anime_model_close(&source);if(!ok)goto done;
    }
    IdentityRange common={0},embedding={0};
    if(im_hash_begin(&identity_dev)!=IM_OK)goto done;
    if(variant==2){
        if(identity_parallel(reader,fd,size,0,begin,&common) ||
           identity_parallel(reader,fd,size,end,size,&common))goto done;
    }else{
        uint8_t *data=reader->buffer[0];
        if(identity_range(fd,0,begin,data,&common) ||
           (!variant && identity_range(fd,begin,end,data,&embedding)) ||
           identity_range(fd,end,size,data,&common))goto done;
    }
    if(im_hash_final(&identity_dev,digest,sizeof(digest))!=IM_OK)goto done;
    const char *alphabet="0123456789abcdef";
    for(unsigned i=0;i<sizeof(digest);i++){
        hex[2*i]=alphabet[digest[i]>>4];hex[2*i+1]=alphabet[digest[i]&15];
    }
    hex[64]=0;
    IM_LOGI("ANIMA identity file=%u variant=%u bytes=%u common=%u embed=%u sha=%s",
            file,variant,size,common.bytes,embedding.bytes,hex);
    IM_LOGI("ANIMA identity time file=%u variant=%u read=%u hash=%u embed_read=%u embed_hash=%u",
            file,variant,(unsigned)common.read_us,(unsigned)common.hash_us,
            (unsigned)embedding.read_us,(unsigned)embedding.hash_us);
    rc=0;
done:
    close(fd);return rc;
}

static int compare_id(const void *a,const void *b)
{
    uint32_t x=*(const uint32_t *)a,y=*(const uint32_t *)b;
    return (int)(x>y)-(int)(x<y);
}

static int hash_prompt_rows(unsigned scene,const char *prompt,uint8_t *data)
{
    AnimaTokens tokens;
    uint64_t start=sys_time_get_us();
    if(anima_tokenize("/mscblk1p0/anima/tokens.bin",prompt,&tokens))return -1;
    unsigned token_us=(unsigned)(sys_time_get_us()-start),work_us=0;
    for(unsigned file=1;file<=2;file++){
        uint32_t *ids=file==1?tokens.qwen:tokens.t5;
        unsigned count=file==1?tokens.nq:tokens.nt;
        start=sys_time_get_us();
        qsort(ids,count,sizeof(*ids),compare_id);
        unsigned unique=0;
        for(unsigned i=0;i<count;i++)if(!unique || ids[i]!=ids[unique-1])ids[unique++]=ids[i];
        const char *path=file==1?"/mscblk1p0/anima/qwen.anq":"/mscblk1p0/anima/adapter.anq";
        AnimeModel source={.fd=-1};
        if(anime_model_open(&source,path))return -1;
        const AnimeWeight *e=anime_weight(&source,file==1?"embed_tokens.weight":"embed.weight");
        int rc=-1;uint8_t digest[32];
        if(e && e->type==ANIME_BF16 && e->ndim==2 && e->dim[1]==1024 && im_hash_begin(&identity_dev)==IM_OK){
            unsigned i=0;
            for(;i<unique;i++){
                if(ids[i]>=e->dim[0] || anime_read(&source,e->offset+ids[i]*2048,data,2048) ||
                   im_hash_update(&identity_dev,(const uint8_t *)(ids+i),4)!=IM_OK ||
                   im_hash_update(&identity_dev,data,2048)!=IM_OK)break;
            }
            if(i==unique && im_hash_final(&identity_dev,digest,sizeof(digest))==IM_OK)rc=0;
        }
        anime_model_close(&source);if(rc)return -1;
        work_us+=(unsigned)(sys_time_get_us()-start);
        char hex[65];const char *alphabet="0123456789abcdef";
        for(unsigned i=0;i<32;i++){hex[i*2]=alphabet[digest[i]>>4];hex[i*2+1]=alphabet[digest[i]&15];}
        hex[64]=0;
        IM_LOGI("ANIMA identity rows scene=%u file=%u count=%u sha=%s",scene,file,unique,hex);
        for(unsigned j=0;j<unique;j+=12){
            char line[96];unsigned used=0;
            for(unsigned i=j;i<unique&&i<j+12;i++)
                used+=(unsigned)snprintf(line+used,sizeof(line)-used,"%s%u",i==j?"":",",ids[i]);
            IM_LOGI("ANIMA identity ids scene=%u file=%u list=%s",scene,file,line);
        }
    }
    IM_LOGI("ANIMA identity lookup scene=%u token_us=%u rows_us=%u",scene,token_us,work_us);
    return 0;
}

static int run_identity_probe(const char *portrait,const char *academy)
{
    IdentityReader reader={0};
    reader.buffer[0]=memalign(64,IDENTITY_BUFFER);reader.buffer[1]=memalign(64,IDENTITY_BUFFER);
    uint8_t *stage=memalign(64,IDENTITY_BUFFER);
    int rc=-1,initialized=0;
    if(!reader.buffer[0] || !reader.buffer[1] || !stage)goto done;
    reader.worker=anima_panel_worker_open(&reader.stats);
    if(!reader.worker)goto done;
    im_hash_config_t config;
    im_hash_config_struct_init(&config);
    config.hal_config.instance=HASH;config.hal_config.alg=HAL_HASH_ALG_SHA256;
    config.hal_config.mode=HAL_HASH_MODE_DMA;config.dma_buffer=stage;
    config.dma_buffer_size=IDENTITY_BUFFER;config.irq_id=(uint32_t)IRQ_HASH;
    if(im_hash_init(&identity_dev,&config)!=IM_OK)goto done;
    initialized=1;
    for(unsigned v=1;v<=2;v++){
        uint64_t start=sys_time_get_us();
        for(unsigned f=0;f<3;f++)if(hash_text_source(f,v,&reader))goto done;
        IM_LOGI("ANIMA identity elapsed variant=%u us=%u",v,(unsigned)(sys_time_get_us()-start));
    }
    IM_LOGI("ANIMA identity worker bytes=%u requests=%u errors=%u",(unsigned)reader.stats.bytes,
            (unsigned)reader.stats.requests,(unsigned)reader.stats.errors);
    if(hash_prompt_rows(0,portrait,reader.buffer[0]) || hash_prompt_rows(1,academy,reader.buffer[0]))goto done;
    rc=0;
done:
    if(initialized && im_hash_deinit(&identity_dev)!=IM_OK)rc=-1;
    anima_panel_worker_close(&reader.worker);
    free(reader.buffer[0]);free(reader.buffer[1]);free(stage);return rc;
}
