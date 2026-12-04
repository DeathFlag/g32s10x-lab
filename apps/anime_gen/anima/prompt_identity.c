/* Bind a saved text context to the bytes that can affect it, across remounts.
 * Each projection has its own digest so the encoder can learn it during the
 * normal out-of-file-order cold reads. On a later boot each span is streamed
 * in disk order. Embedding rows outside the prompt are the sole exclusion. */
#ifdef ANIMA_PROMPT_PERSIST
#include "prompt_disk.h"
#include "tokens.h"
#include "panel_worker.h"
#include <fcntl.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <tinycrypt/sha256.h>
#include <tinycrypt/constants.h>
#ifdef ANIME_TNPU
#include "im_hash.h"
#include "im_irq.h"
#include "os/os.h"
#endif

enum { CHUNK=128*1024, CAPTURE_BYTES=512*1024, DIGEST=32 };
typedef struct tc_sha256_state_struct Sha;

typedef struct {
#ifdef ANIME_TNPU
    im_hash_t dev;
    uint8_t *stage;
    int initialized;
#else
    Sha sha;
#endif
} Engine;

static int engine_open(Engine *e)
{
#ifdef ANIME_TNPU
    e->stage=memalign(64,CHUNK);
    if(!e->stage)return -1;
    im_hash_config_t cfg;
    im_hash_config_struct_init(&cfg);
    cfg.hal_config.instance=HASH;cfg.hal_config.alg=HAL_HASH_ALG_SHA256;
    cfg.hal_config.mode=HAL_HASH_MODE_DMA;cfg.dma_buffer=e->stage;cfg.dma_buffer_size=CHUNK;
    cfg.irq_id=(uint32_t)IRQ_HASH;
    if(im_hash_init(&e->dev,&cfg)!=IM_OK){free(e->stage);e->stage=NULL;return -1;}
    e->initialized=1;
#else
    (void)e;
#endif
    return 0;
}

static void engine_close(Engine *e)
{
#ifdef ANIME_TNPU
    if(e->initialized)(void)im_hash_deinit(&e->dev);
    free(e->stage);
#endif
    memset(e,0,sizeof(*e));
}
static int begin_hash(Engine *e)
{
#ifdef ANIME_TNPU
    return im_hash_begin(&e->dev)==IM_OK?0:-1;
#else
    return tc_sha256_init(&e->sha)==TC_CRYPTO_SUCCESS?0:-1;
#endif
}
static int feed_hash(Engine *e,const void *p,size_t n)
{
#ifdef ANIME_TNPU
    return im_hash_update(&e->dev,p,n)==IM_OK?0:-1;
#else
    return tc_sha256_update(&e->sha,p,n)==TC_CRYPTO_SUCCESS?0:-1;
#endif
}
static int end_hash(Engine *e,uint8_t digest[DIGEST])
{
#ifdef ANIME_TNPU
    return im_hash_final(&e->dev,digest,DIGEST)==IM_OK?0:-1;
#else
    return tc_sha256_final(digest,&e->sha)==TC_CRYPTO_SUCCESS?0:-1;
#endif
}

typedef struct { uint32_t at,bytes;unsigned embed,known;uint8_t digest[DIGEST]; } Span;
typedef struct {
    struct AnimaPromptIdentity *owner;
    Span *span;
    unsigned count,skip_embedding;
    uint32_t size;
} Source;
typedef struct {
    Engine engine;
    Span *active;
    uint32_t next;
    int failed;
#ifdef ANIME_TNPU
    thread_ptr_t thread;
    semaphore_t posted,done;
    uint8_t *copy;
    unsigned bytes;
    int first,last,pending,quit,rc;
    uint8_t digest[DIGEST];
#endif
} Capture;
typedef struct AnimaPromptIdentity {
    Source source[2];
    Capture *capture;
    uint8_t common[DIGEST];
    unsigned ready;
    uint64_t learned;
} Identity;

static int compare_span(const void *a,const void *b)
{
    const Span *x=a,*y=b;return (x->at>y->at)-(x->at<y->at);
}
static int overlaps(uint32_t a,uint32_t n,uint32_t b,uint32_t m)
{
    return n && m && a<(uint64_t)b+m && b<(uint64_t)a+n;
}
static const char *const files[]={"qwen.anq","adapter.anq"};
static const char *const embeddings[]={"embed_tokens.weight","embed.weight"};

static int plan(Source *s,const AnimeModel *m,unsigned file)
{
    if(s->span)return s->size==m->size?0:-1;
    Span *v=calloc(m->count+1,sizeof(*v));
    if(!v)return -1;
    const AnimeWeight *embed=anime_weight(m,embeddings[file]);
    int skip=embed && embed->type==ANIME_BF16 && embed->ndim==2 && embed->dim[1]==1024 &&
             embed->bytes==(uint64_t)embed->dim[0]*2048;
    for(unsigned i=0;skip && i<m->count;i++){
        const AnimeWeight *w=m->entries+i;
        if((w!=embed && overlaps(w->offset,w->bytes,embed->offset,embed->bytes)) ||
           (w->scales && overlaps(w->scales,w->dim[0]*4,embed->offset,embed->bytes)))skip=0;
    }
    unsigned n=0;
    if(skip)v[n++]=(Span){.at=embed->offset,.bytes=embed->bytes,.embed=1};
    for(unsigned i=0;i<m->count;i++){
        const AnimeWeight *w=m->entries+i;
        if(w!=embed && w->type==ANIME_BF16 && w->ndim==2 && w->bytes>=65536)
            v[n++]=(Span){.at=w->offset,.bytes=w->bytes};
    }
    qsort(v,n,sizeof(*v),compare_span);
    /* Overlapping views of one file are supported by hashing it whole. */
    for(unsigned i=1;i<n;i++)if(v[i-1].at+v[i-1].bytes>v[i].at){n=0;skip=0;break;}
    s->span=v;s->count=n;s->size=m->size;s->skip_embedding=skip;
    return 0;
}

static Identity *identity(AnimaPromptCache *c)
{
    if(!c->identity){
        c->identity=calloc(1,sizeof(Identity));
        if(c->identity)for(unsigned i=0;i<2;i++)c->identity->source[i].owner=c->identity;
    }
    return c->identity;
}

#ifdef ANIME_TNPU
static void capture_task(void *arg)
{
    Capture *h=arg;
    for(;;){
        os_semaphore_wait(&h->posted);
        if(h->quit)return;
        h->rc=(h->first && begin_hash(&h->engine)) || feed_hash(&h->engine,h->copy,h->bytes) ||
              (h->last && end_hash(&h->engine,h->digest));
        os_semaphore_post(&h->done);
    }
}
static void retire(Capture *h)
{
    if(!h->pending)return;
    os_semaphore_wait(&h->done);h->pending=0;
    if(h->rc)h->failed=1;
    else if(h->last){
        memcpy(h->active->digest,h->digest,DIGEST);h->active->known=1;h->active=NULL;
    }
}
#else
static void retire(Capture *h){(void)h;}
#endif

static Capture *capture_open(void)
{
    Capture *h=calloc(1,sizeof(*h));
    if(!h)return NULL;
    if(engine_open(&h->engine))goto fail;
#ifdef ANIME_TNPU
    h->copy=memalign(64,CAPTURE_BYTES);
    if(!h->copy || os_semaphore_init(&h->posted,0))goto fail;
    if(os_semaphore_init(&h->done,0)){os_semaphore_uninit(&h->posted);goto fail;}
    h->thread=os_thread_create("anima_text_sha",8192,capture_task,h);
    if(!h->thread){os_semaphore_uninit(&h->done);os_semaphore_uninit(&h->posted);goto fail;}
    os_thread_set_priority(h->thread,OS_priority_high);
#endif
    return h;
fail:
#ifdef ANIME_TNPU
    free(h->copy);
#endif
    engine_close(&h->engine);free(h);return NULL;
}

static void observe(void *arg,uint32_t offset,const void *data,size_t bytes)
{
    Source *s=arg;
    Capture *h=s->owner->capture;
    if(!h || !bytes || h->failed)return;
    retire(h);
    if(h->failed)return;
    Span *r=h->active;
    if(!r || offset!=h->next){
        /* A bias/vector read may occur between slices of the same weight. */
        unsigned lo=0,hi=s->count;
        while(lo<hi){unsigned mid=lo+(hi-lo)/2;if(s->span[mid].at<offset)lo=mid+1;else hi=mid;}
        if(lo==s->count || s->span[lo].at!=offset || s->span[lo].embed || s->span[lo].known)return;
        if(r){uint8_t unused[DIGEST];if(end_hash(&h->engine,unused)){h->failed=1;return;}}
        r=s->span+lo;h->active=r;h->next=offset;
    }
    if(bytes>r->at+r->bytes-offset)return;
    const uint8_t *p=data;
    while(bytes){
        unsigned n=bytes>CAPTURE_BYTES?CAPTURE_BYTES:(unsigned)bytes;
        int first=h->next==r->at,last=h->next+n==r->at+r->bytes;
#ifdef ANIME_TNPU
        retire(h);
        if(h->failed)return;
        memcpy(h->copy,p,n);h->bytes=n;h->first=first;h->last=last;h->pending=1;
        os_semaphore_post(&h->posted);
#else
        if((first && begin_hash(&h->engine)) || feed_hash(&h->engine,p,n) ||
           (last && end_hash(&h->engine,r->digest))){h->failed=1;return;}
        if(last){r->known=1;h->active=NULL;}
#endif
        h->next+=n;s->owner->learned+=n;p+=n;bytes-=n;
    }
}

void anima_identity_end_capture(AnimaPromptCache *c)
{
    Capture *h=c && c->identity?c->identity->capture:NULL;
    if(!h)return;
    retire(h);
#ifdef ANIME_TNPU
    h->quit=1;os_semaphore_post(&h->posted);os_thread_join(h->thread,NULL);
    os_semaphore_uninit(&h->done);os_semaphore_uninit(&h->posted);free(h->copy);
#endif
    engine_close(&h->engine);free(h);c->identity->capture=NULL;
}

void anima_identity_close(AnimaPromptCache *c)
{
    if(!c || !c->identity)return;
    anima_identity_end_capture(c);
    for(unsigned i=0;i<2;i++)free(c->identity->source[i].span);
    free(c->identity);c->identity=NULL;
}

void anima_identity_watch(AnimaPromptCache *c,AnimeModel *m,unsigned file)
{
    if(!c || !c->media || file>=2)return;
    Identity *id=identity(c);
    if(!id || id->ready)return;
    /* Finish the preceding component before comparing offsets in another file. */
    if(id->capture){
        retire(id->capture);
        if(id->capture->active)anima_identity_end_capture(c);
    }
    if(plan(id->source+file,m,file))return;
    if(!id->capture)id->capture=capture_open();
    if(id->capture){m->observer=id->source+file;m->observe=observe;}
}

typedef struct {
    Engine engine;
    uint8_t *buffers[2];
    AnimaPanelWorker *worker;
    AnimaPanelIoStats stats;
    uint64_t read_bytes;
} Reader;

static int read_digest(Reader *r,AnimeModel *m,uint32_t start,uint32_t length,uint8_t out[DIGEST])
{
    if(!length || begin_hash(&r->engine))return -1;
    unsigned at=start,end=start+length;
    AnPanelRead req[2];unsigned active=0,take=end-at<CHUNK?end-at:CHUNK;
    req[0]=(AnPanelRead){.model=m,.offset=at,.length=take,.buffer=r->buffers[0]};
    if(r->worker)anima_panel_worker_start(r->worker,req);
    at+=take;
    for(;;){
        AnPanelRead *current=req+active;
        if(r->worker){
            anima_panel_worker_wait(r->worker);
            if(current->failed || current->loaded!=current->length)return -1;
        }else if(anime_read(m,current->offset,current->buffer,current->length))return -1;
        unsigned next=active^1u;
        take=end-at<CHUNK?end-at:CHUNK;
        if(take){
            req[next]=(AnPanelRead){.model=m,.offset=at,.length=take,.buffer=r->buffers[next]};
            if(r->worker)anima_panel_worker_start(r->worker,req+next);
            at+=take;
        }
        if(feed_hash(&r->engine,current->buffer,current->length)){
            if(r->worker)anima_panel_worker_wait(r->worker);
            return -1;
        }
        if(!take)break;
        active=next;
    }
    r->read_bytes+=length;
    return end_hash(&r->engine,out);
}

static int include_span(Sha *root,Reader *r,AnimeModel *file,uint32_t at,uint32_t len,const uint8_t *previous)
{
    if(!len)return 0;
    uint8_t digest[DIGEST];
    if(!previous){if(read_digest(r,file,at,len,digest))return -1;previous=digest;}
    tc_sha256_update(root,(uint8_t *)&at,sizeof(at));tc_sha256_update(root,(uint8_t *)&len,sizeof(len));
    tc_sha256_update(root,previous,DIGEST);return 0;
}

static int common_file(Identity *id,Reader *reader,const char *dir,unsigned index,Sha *root)
{
    char path[220];
    snprintf(path,sizeof(path),"%s/%s",dir,index?files[index-1]:"tokens.bin");
    AnimeModel m={.fd=-1};Source *s=NULL;int rc=-1;
    if(index){
        if(anime_model_open(&m,path))return -1;
        s=id->source+index-1;if(plan(s,&m,index-1))goto done;
    }else{
        m.fd=open(path,O_RDONLY);if(m.fd<0)return -1;
        off_t size=lseek(m.fd,0,SEEK_END);
        if(size<=0 || (uint64_t)size>=INT32_MAX)goto done;
        m.size=(unsigned)size;
    }
    uint32_t shape[3]={index,m.size,s?s->skip_embedding:0};
    tc_sha256_update(root,(uint8_t *)shape,sizeof(shape));
    unsigned at=0;
    if(s)for(unsigned i=0;i<s->count;i++){
        Span *p=s->span+i;
        if(include_span(root,reader,&m,at,p->at-at,NULL))goto done;
        if(!p->embed && include_span(root,reader,&m,p->at,p->bytes,p->known?p->digest:NULL))goto done;
        at=p->at+p->bytes;
    }
    rc=include_span(root,reader,&m,at,m.size-at,NULL);
done:
    anime_model_close(&m);return rc;
}

static int common_identity(AnimaPromptCache *c)
{
    Identity *id=c->identity;
    if(id->ready)return 0;
    Reader r={0};Sha root;int rc=-1;
    r.buffers[0]=memalign(64,CHUNK);r.buffers[1]=memalign(64,CHUNK);
    if(!r.buffers[0] || !r.buffers[1] || engine_open(&r.engine))goto done;
    r.worker=anima_panel_worker_open(&r.stats);
    tc_sha256_init(&root);
    for(unsigned i=0;i<3;i++)if(common_file(id,&r,c->directory,i,&root))goto done;
    if(!anima_text_media_intact(c->media) || tc_sha256_final(id->common,&root)!=TC_CRYPTO_SUCCESS)goto done;
    id->ready=1;rc=0;
    printf("ANIMA persisted model identity learned=%llu read=%llu\n",
           (unsigned long long)id->learned,(unsigned long long)r.read_bytes);
done:
    anima_panel_worker_close(&r.worker);engine_close(&r.engine);free(r.buffers[0]);free(r.buffers[1]);
    return rc;
}

static int compare_id(const void *a,const void *b)
{
    uint32_t x=*(const uint32_t *)a,y=*(const uint32_t *)b;return (x>y)-(x<y);
}

int anima_identity_key(AnimaPromptCache *c,const AnimeOptions *opt,uint8_t common[DIGEST],uint8_t rows[DIGEST])
{
    if(!identity(c) || !anima_text_media_intact(c->media) || common_identity(c))return -1;
    char path[220];AnimaTokens tokens;Sha hash;tc_sha256_init(&hash);
    snprintf(path,sizeof(path),"%s/tokens.bin",c->directory);
    if(anima_tokenize(path,opt->prompt,&tokens))return -1;
    for(unsigned i=0;i<2;i++){
        if(!c->identity->source[i].skip_embedding)continue;
        uint32_t *ids=i?tokens.t5:tokens.qwen;
        unsigned n=i?tokens.nt:tokens.nq;
        qsort(ids,n,sizeof(*ids),compare_id);
        snprintf(path,sizeof(path),"%s/%s",c->directory,files[i]);
        AnimeModel m={.fd=-1};
        if(anime_model_open(&m,path))return -1;
        const AnimeWeight *embed=anime_weight(&m,embeddings[i]);
        int bad=!embed || embed->type!=ANIME_BF16 || embed->dim[1]!=1024;
        uint8_t row[2048];
        for(unsigned j=0;!bad && j<n;j++){
            if(j && ids[j]==ids[j-1])continue;
            uint32_t tag[2]={i,ids[j]};
            bad=ids[j]>=embed->dim[0] || anime_read(&m,embed->offset+ids[j]*sizeof(row),row,sizeof(row));
            if(!bad){tc_sha256_update(&hash,(uint8_t *)tag,sizeof(tag));tc_sha256_update(&hash,row,sizeof(row));}
        }
        anime_model_close(&m);if(bad)return -1;
    }
    if(!anima_text_media_intact(c->media) || tc_sha256_final(rows,&hash)!=TC_CRYPTO_SUCCESS)return -1;
    memcpy(common,c->identity->common,DIGEST);return 0;
}
#endif
