#include "dense.h"
#include "panel_worker.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(ANIME_TNPU) || defined(ANIME_PANEL_HOST_CHECK)
#include <malloc.h>
#define DIT_PANELS 1
#endif

static unsigned smaller(unsigned a,unsigned b){return a<b?a:b;}

/* Reuse the same query panel across all output groups and each weight panel
 * across all position tiles. Allocation is optional on the 32 MiB target. */
typedef struct {uint8_t *input,*weights;int borrowed;} Packed;
typedef struct {int8_t *q;float *scale;uint8_t *panel;} QuantRows;
typedef struct {AnPanelRead read;uint8_t *extra;unsigned capacity;AnimaPanelWorker *worker;} PanelReader;

static void pack_free(Packed *p)
{
    if(!p->borrowed)free(p->input);
    free(p->weights);*p=(Packed){0};
}

static void pack_alloc(Packed *p,unsigned n,unsigned depth,unsigned rows,uint8_t *shared)
{
#ifdef DIT_PANELS
    if(n<8 || depth%8 || rows%8)return;
    size_t np=(n+7)&~7U;
    size_t weight=(size_t)((rows+63)/64)*an_panel_bytes(64,depth);
    p->borrowed=shared!=NULL;
    p->input=shared?shared:memalign(64,np*an_align64(depth));
    p->weights=memalign(64,weight);
    if(!p->input || !p->weights)pack_free(p);
#else
    (void)p;(void)n;(void)depth;(void)rows;(void)shared;
#endif
}

static void pack_positions(uint8_t *dest,const int8_t *q,unsigned n,unsigned depth)
{
#ifdef DIT_PANELS
    if(!dest)return;
    an_pack_input_matrix(dest,q,n,depth);
    an_panel_clean(dest,(size_t)((n+7)&~7U)*an_align64(depth));
#else
    (void)dest;(void)q;(void)n;(void)depth;
#endif
}

static void pack_groups(uint8_t *dest,const int8_t *w,unsigned rows,unsigned depth)
{
#ifdef DIT_PANELS
    if(!dest)return;
    uint8_t *at=dest;
    for(unsigned row=0;row<rows;row+=64){
        unsigned nr=smaller(64,rows-row);
        an_pack_weights(at,w+(size_t)row*depth,nr,depth);
        at+=an_panel_bytes(nr,depth);
    }
    an_panel_clean(dest,(size_t)(at-dest));
#else
    (void)dest;(void)w;(void)rows;(void)depth;
#endif
}

static int dot_tile(AnRun *r,const int8_t *q,const int8_t *w,const uint8_t *input,const uint8_t *weight,
                    int32_t *dot,unsigned first,unsigned n,unsigned rows,unsigned depth,AnPanelRead *next)
{
#ifdef DIT_PANELS
    if(input && weight){
        input+=(size_t)first*an_align64(depth);
        if(!an_panel_dot_groups(input,weight,dot,n,rows,depth,rows,next)){r->packed_tiles++;return 0;}
    }
#else
    (void)input;(void)weight;(void)next;
#endif
    if(!q || !w)return -1;
    r->plain_tiles++;
    return anime_wide_gemm(q+(size_t)first*depth,w,dot,n,rows,depth);
}

static const AnimeWeight *matrix(AnimeModel *m,const char *name,unsigned depth,unsigned layout)
{
    char key[128];
    snprintf(key,sizeof(key),"%s.weight",name);
    const AnimeWeight *w=anime_weight(m,key);
    return w && w->ndim==2 && w->type==2 && w->dim[1]==depth &&
           w->convolution==layout ? w:NULL;
}

static const AnimeWeight *prepared_weight(const AnRun *r,const AnimeWeight *w)
{
    if(!r->dit_panels || r->reference_dit)return NULL;
    const AnimeWeight *p=anime_weight(r->dit_panels,w->name);
    return p && p->type==ANIME_PANELS && p->ndim==w->ndim && p->convolution==w->convolution &&
           !memcmp(p->dim,w->dim,sizeof(w->dim))?p:NULL;
}

AnPanelRead anima_output_request(AnRun *r,const char *name,unsigned depth)
{
#ifdef DIT_PANELS
    if(r->prefetch_output && r->panel_worker && r->group_weights && !r->serial_weights &&
       !r->legacy_conv && !r->reference_dit && depth==2048){
        const AnimeWeight *w=matrix(r->model,name,depth,0);
        const AnimeWeight *p=w?prepared_weight(r,w):NULL;
        if(p && p->dim[0]==depth && p->bytes==(depth/64)*an_panel_bytes(64,depth) &&
           p->offset<=r->dit_panels->size && p->bytes<=r->dit_panels->size-p->offset){
            r->output_planned++;
            return (AnPanelRead){.model=r->dit_panels,.offset=p->offset,.length=p->bytes};
        }
    }
#else
    (void)r;(void)name;(void)depth;
#endif
    return (AnPanelRead){0};
}

static int read_prepared(AnRun *r,const AnimeWeight *p,unsigned offset,void *buf,unsigned bytes)
{
#ifdef DIT_PANELS
    if(p && r->dit_panels && offset<=p->bytes && bytes<=p->bytes-offset &&
       !anime_read(r->dit_panels,p->offset+offset,buf,bytes)){
        an_panel_clean(buf,bytes);
        return 1;
    }
#else
    (void)r;(void)p;(void)offset;(void)buf;(void)bytes;
#endif
    return 0;
}

static void allocate_reader(PanelReader *reader,unsigned bytes)
{
#ifdef DIT_PANELS
    reader->extra=memalign(64,bytes);
    if(!reader->extra && bytes>131072){bytes=131072;reader->extra=memalign(64,bytes);}
    reader->capacity=reader->extra?bytes:0;
#else
    (void)reader;(void)bytes;
#endif
}

static void release_reader(PanelReader *reader)
{
    anima_panel_worker_wait(reader->worker);
    free(reader->extra);
    *reader=(PanelReader){0};
}

/* The extra buffer is owned by either the background reader or the ordinary
 * submit/wait prefetch. The accelerator always uses the other buffer. */
static AnPanelRead *queue_panel(PanelReader *reader,AnRun *r,uint8_t *primary,const uint8_t *current,
                                const AnimeWeight *p,unsigned offset,unsigned bytes)
{
    anima_panel_worker_wait(reader->worker);
    reader->read=(AnPanelRead){0};
    if(!reader->extra || !p || offset>p->bytes || bytes>p->bytes-offset)return NULL;
    reader->read=(AnPanelRead){.model=r->dit_panels,.buffer=current==reader->extra?primary:reader->extra,
        .offset=p->offset+offset,.length=smaller(bytes,reader->capacity)};
    reader->worker=r->panel_worker;
    if(reader->worker){
        anima_panel_worker_start(reader->worker,&reader->read);
        return NULL;
    }
    return &reader->read;
}

static uint8_t *take_panel(PanelReader *reader,AnRun *r,uint8_t *primary,const AnimeWeight *p,
                           unsigned offset,unsigned bytes)
{
#ifdef DIT_PANELS
    AnPanelRead *next=&reader->read;
    anima_panel_worker_wait(reader->worker);
    if(!primary || !p || offset>p->bytes || bytes>p->bytes-offset)return NULL;
    if(next->loaded && next->model==r->dit_panels && next->offset==p->offset+offset && next->loaded<=bytes){
        unsigned loaded=next->loaded;
        uint8_t *dest=reader->capacity>=bytes?next->buffer:primary;
        if(dest!=next->buffer)memcpy(dest,next->buffer,loaded);
        next->model=NULL;
        if(loaded<bytes && anime_read(r->dit_panels,p->offset+offset+loaded,dest+loaded,bytes-loaded))return NULL;
        an_panel_clean(dest,bytes);r->prefetched_bytes+=loaded;
        return dest;
    }
#else
    (void)reader;
#endif
    return primary && read_prepared(r,p,offset,primary,bytes)?primary:NULL;
}

enum { PROJECTION_GROUP_PANELS=4 };

static int start_projection_groups(PanelReader *reader,Packed *packed,unsigned panel_bytes)
{
#ifdef DIT_PANELS
    unsigned capacity=PROJECTION_GROUP_PANELS*panel_bytes;
    uint8_t *primary=memalign(64,capacity);
    uint8_t *extra=primary?memalign(64,capacity):NULL;
    if(!extra){free(primary);return 0;}
    free(packed->weights);
    packed->weights=primary;
    reader->extra=extra;
    reader->capacity=capacity;
    return 1;
#else
    (void)reader;(void)packed;(void)panel_bytes;
    return 0;
#endif
}

/* Both slabs and the original 64-row panels are aligned for the device. The
 * worker fills the other slab while the accelerator consumes this one. */
static uint8_t *take_projection_group(PanelReader *reader,AnRun *r,uint8_t *primary,
                                     const AnimeWeight *weight,unsigned offset,unsigned panel_index,
                                     unsigned panel_bytes,uint8_t **active)
{
    unsigned within=panel_index%PROJECTION_GROUP_PANELS;
    if(!within){
        unsigned length=smaller(reader->capacity,weight->bytes-offset);
        *active=take_panel(reader,r,primary,weight,offset,length);
        unsigned following=offset+length;
        if(*active){
            r->grouped_weight_slabs++;
            if(following<weight->bytes)
                queue_panel(reader,r,primary,*active,weight,following,smaller(reader->capacity,weight->bytes-following));
        }
    }
    return *active?*active+within*panel_bytes:NULL;
}

static void store_strip(int8_t *dest,const int8_t *strip,unsigned at,unsigned count,unsigned positions,unsigned depth)
{
#ifdef DIT_PANELS
    unsigned first=at/AN_PANEL_POSITIONS*AN_PANEL_POSITIONS;
    unsigned n=smaller(AN_PANEL_POSITIONS,positions-first);
    uint8_t *tile=(uint8_t *)dest+(size_t)first*an_align64(depth);
    an_pack_input_strip(tile,strip,at-first,count,n,depth);
    if(at-first+count==n)an_panel_clean(tile,(size_t)((n+7)&~7U)*an_align64(depth));
#else
    (void)dest;(void)strip;(void)at;(void)count;(void)positions;(void)depth;
#endif
}

static int quant_input(AnRun *r,const AnImage *x,unsigned first,unsigned count,
                       int8_t *q,float *scale,int8_t *strip)
{
    unsigned depth=x->channels;
    uint16_t *h=x->ram?NULL:an_work_alloc(r,16*depth*2);
    float *row=an_work_alloc(r,depth*4);
    int rc=-1;
    if((!x->ram && !h) || !row)goto done;
    for(unsigned at=0;at<count;at+=16) {
        unsigned n=smaller(count-at,16);
        const uint16_t *source=x->ram?x->ram+(size_t)(first+at)*depth:h;
        if(!x->ram && an_read(r,x,(first+at)*depth,n*depth,h))goto done;
        for(unsigned p=0;p<n;p++) {
            an_unpack_half(source+(size_t)p*depth,row,depth);
            int8_t *dest=strip?strip+(size_t)p*depth:q+(size_t)(at+p)*depth;
            anime_quantize(row,dest,depth,scale+at+p);
        }
        if(strip)store_strip(q,strip,at,n,count,depth);
    }
    rc=0;
done:
    free(h);free(row);return rc;
}

/* Under pressure, discard the speculative read before evicting live features. */
static void *dense_work(AnRun *r,size_t bytes,uint8_t **ahead)
{
    if(*ahead){
        void *p=malloc(bytes);
        if(p)return p;
        free(*ahead);*ahead=NULL;
    }
    return an_work_alloc(r,bytes);
}

static AnImage *dense_run(AnRun *r,const char *name,const AnImage *x,const QuantRows *shared,AnImage *owned,
                          uint8_t *ahead)
{
    if(!x || r->error){free(ahead);return NULL;}
    unsigned depth=x->channels,positions=x->height*x->width;
    const AnimeWeight *w=matrix(r->model,name,depth,0);
    if(!w){free(ahead);an_error(r,name);return NULL;}
    unsigned rows=w->dim[0];
    /* A square projection quantizes an entire position panel before writing
     * its first output group. Every fallback uses those same input codes. */
    AnImage *out=owned && owned->refs==1 && owned->ram && rows==depth && !r->reference_dit
        ?an_keep(owned):an_new(r,x->height,x->width,rows);
    if(!out){free(ahead);return NULL;}
    unsigned panel=smaller(positions,2*1024*1024/(depth+(out->ram?0:rows*2)));
    if(!panel)panel=1;
    uint8_t *input_panel=shared?shared->panel:NULL;
    if(input_panel && panel<positions){
        if(panel>=AN_PANEL_POSITIONS)panel-=panel%AN_PANEL_POSITIONS;
        else input_panel=NULL;
    }
    int8_t *local_q=shared?NULL:dense_work(r,(size_t)panel*depth,&ahead);
    int8_t *weight=dense_work(r,(size_t)64*depth,&ahead),*cached=NULL;
    float *local_scales=shared?NULL:dense_work(r,panel*4,&ahead),*ws=dense_work(r,rows*4,&ahead);
    uint16_t *buffer=out->ram?NULL:dense_work(r,(size_t)panel*rows*2,&ahead);
    int32_t *dot=dense_work(r,256*64*4,&ahead);
    Packed packed={0};
    PanelReader reader={0};
    const AnimeWeight *prepared=prepared_weight(r,w);
    uint8_t *cached_panels=NULL;
    if((!shared && (!local_q || !local_scales)) || !weight || !ws || !dot || (!out->ram && !buffer) ||
       anime_read(r->model,w->scales,ws,rows*4))goto bad;
    if(!r->legacy_conv && rows%8==0){
        pack_alloc(&packed,panel,depth,smaller(64,rows),input_panel);
        if(ahead && !packed.input){
            free(ahead);ahead=NULL;
            pack_alloc(&packed,panel,depth,smaller(64,rows),input_panel);
        }
    }
    int early=ahead!=NULL;
    cached_panels=ahead;ahead=NULL;
    /* Reuse small projections for later position panels when the live features leave room. */
    if(!cached_panels && positions>panel && w->bytes<=4U*1024*1024 && r->resident<=14U*1024*1024) {
#ifdef DIT_PANELS
        if(prepared && packed.input){
            cached_panels=memalign(64,prepared->bytes);
            if(cached_panels && !read_prepared(r,prepared,0,cached_panels,prepared->bytes)){
                free(cached_panels);cached_panels=NULL;
            }
        }
#endif
        if(!cached_panels && (!prepared || !packed.input)){
            cached=malloc(w->bytes);
            if(cached && anime_read(r->model,w->offset,cached,w->bytes))goto bad;
        }
    }
    uint8_t *group_weights=NULL;
    int grouped=0;
    if(r->group_weights && r->panel_worker && !r->serial_weights && prepared && packed.weights && !cached_panels &&
       rows>=256 && rows%64==0 && depth<=2048){
        grouped=start_projection_groups(&reader,&packed,an_panel_bytes(64,depth));
        if(!grouped)r->group_alloc_fallbacks++;
    }
    if(!grouped && !r->serial_weights && panel>=128 && rows>64 && prepared && packed.weights && !cached_panels)
        allocate_reader(&reader,an_panel_bytes(64,depth));
    for(unsigned first=0;first<positions;first+=panel) {
        unsigned n=smaller(positions-first,panel);
        int8_t *q=shared?shared->q+(size_t)first*depth:local_q;
        float *xs=shared?shared->scale+first:local_scales;
        if(!shared && quant_input(r,x,first,n,q,xs,NULL)) {
            if(r->error || (!cached && !packed.input))goto bad;
            free(cached);cached=NULL;
            free(cached_panels);cached_panels=NULL;
            release_reader(&reader);
            grouped=0;group_weights=NULL;
            pack_free(&packed);
            if(quant_input(r,x,first,n,q,xs,NULL))goto bad;
        }
        if(!first && early && cached_panels){
            r->output_used++;
            r->output_prefetched_bytes+=prepared->bytes;
            r->prefetched_bytes+=prepared->bytes;
        }
        uint16_t *y=out->ram?out->ram+(size_t)first*rows:buffer;
        uint8_t *xp=packed.input;
        if(packed.borrowed)xp+=(size_t)first*an_align64(depth);
        else pack_positions(xp,q,n,depth);
        for(unsigned row=0;row<rows;row+=64) {
            unsigned nr=smaller(64,rows-row);
            const int8_t *weights=cached?cached+(size_t)row*depth:NULL;
            unsigned off=(row/64)*an_panel_bytes(64,depth);
            uint8_t *wp;
            if(grouped)wp=take_projection_group(&reader,r,packed.weights,prepared,off,row/64,
                                                an_panel_bytes(64,depth),&group_weights);
            else if(cached_panels)wp=cached_panels+off;
            else wp=take_panel(&reader,r,packed.weights,prepared,off,an_panel_bytes(nr,depth));
            if(!wp){
                if(!weights){
                    if(anime_read(r->model,w->offset+row*depth,weight,nr*depth))goto bad;
                    weights=weight;
                }
                wp=packed.weights;
                pack_groups(wp,weights,nr,depth);
            }
            AnPanelRead *next=NULL;
            if(!grouped && reader.extra && row+64<rows){
                unsigned following=smaller(64,rows-row-64);
                next=queue_panel(&reader,r,packed.weights,wp,prepared,off+an_panel_bytes(nr,depth),
                                 an_panel_bytes(following,depth));
            }
            for(unsigned at=0;at<n;at+=256) {
                unsigned np=smaller(n-at,256);
#ifdef DIT_PANELS
                if(wp && !r->reference_dit &&
                   !an_panel_project_next(xp+(size_t)at*an_align64(depth),wp,dot,np,nr,depth,
                                          xs+at,ws+row,NULL,y+(size_t)at*rows+row,rows,NULL,next)){
                    r->packed_tiles++;
                    continue;
                }
#endif
                if(dot_tile(r,q,weights,xp,wp,dot,at,np,nr,depth,next)){
                    if(weights || anime_read(r->model,w->offset+row*depth,weight,nr*depth))goto bad;
                    weights=weight;
                    if(dot_tile(r,q,weights,NULL,NULL,dot,at,np,nr,depth,NULL))goto bad;
                }
                for(unsigned p=0;p<np;p++)for(unsigned j=0;j<nr;j++)
                    y[(size_t)(at+p)*rows+row+j]=an_half(dot[p*nr+j]*xs[at+p]*ws[row+j]);
            }
        }
        if(!out->ram && an_write(r,out,first*rows,n*rows,buffer))goto bad;
    }
    goto done;
bad:
    an_error(r,name);an_free(r,out);out=NULL;
done:
    release_reader(&reader);
    pack_free(&packed);
    free(ahead);free(cached_panels);free(cached);free(local_q);free(weight);free(local_scales);free(ws);free(buffer);free(dot);return out;
}

AnImage *anima_dense(AnRun *r,const char *name,const AnImage *x)
{
    return dense_run(r,name,x,NULL,NULL,NULL);
}

AnImage *anima_dense_reuse(AnRun *r,const char *name,AnImage *x)
{
    return dense_run(r,name,x,NULL,x,NULL);
}

AnImage *anima_output_projection(AnRun *r,const char *name,AnImage *x,AnPanelRead *ahead)
{
    uint8_t *panels=NULL;
    if(ahead->buffer){
        anima_panel_worker_wait(r->panel_worker);
#ifdef DIT_PANELS
        if(!ahead->failed && ahead->loaded==ahead->length && x && x->ram && x->refs==1 && !r->error){
            panels=ahead->buffer;
            an_panel_clean(panels,ahead->length);
        }else
#endif
            free(ahead->buffer);
        ahead->buffer=NULL;
    }
    return dense_run(r,name,x,NULL,x,panels);
}

void anima_self_qkv(AnRun *r,const char *prefix,AnImage *x,AnImage **q,AnImage **k,AnImage **v)
{
    AnImage shape={.height=x->height,.width=x->width,.channels=x->channels};
    const AnImage *source=x;
    unsigned n=x->height*x->width,d=x->channels;
    QuantRows data={0};
    const QuantRows *shared=NULL;
    if(!r->reference_dit && (size_t)n*d<=2U*1024*1024){
        data.q=malloc((size_t)n*d);data.scale=malloc(n*sizeof(float));
        if(data.q && data.scale && !quant_input(r,x,0,n,data.q,data.scale,NULL)){
            /* Once quantized, all three projections only need the geometry
             * and the same input codes. Reclaim the FP16 map before Q/K/V. */
            an_free(r,x);x=NULL;source=&shape;shared=&data;
#ifdef DIT_PANELS
            if(d%8==0){
                data.panel=memalign(64,(size_t)((n+7)&~7U)*an_align64(d));
                pack_positions(data.panel,data.q,n,d);
            }
#endif
        }else{
            free(data.q);free(data.scale);data=(QuantRows){0};
        }
    }
    char name[116];
    snprintf(name,sizeof(name),"%s.q_proj",prefix);*q=dense_run(r,name,source,shared,NULL,NULL);
    snprintf(name,sizeof(name),"%s.k_proj",prefix);*k=dense_run(r,name,source,shared,NULL,NULL);
    snprintf(name,sizeof(name),"%s.v_proj",prefix);*v=dense_run(r,name,source,shared,NULL,NULL);
    free(data.panel);free(data.q);free(data.scale);an_free(r,x);
}

static void *mlp_buffer(size_t bytes,int packed)
{
#ifdef DIT_PANELS
    if(packed)return memalign(64,bytes);
#else
    (void)packed;
#endif
    return malloc(bytes);
}

/* Expanding groups from the end preserves the unread source. The same
 * scratch holds one weight group or sixteen quantized activation rows. */
static void repack_mlp(int8_t *weight,int8_t *scratch,unsigned rows,unsigned depth)
{
#ifdef DIT_PANELS
    unsigned group_bytes=an_panel_bytes(64,depth);
    for(unsigned end=rows;end;end-=64){
        unsigned first=end-64;
        memcpy(scratch,weight+(size_t)first*depth,(size_t)64*depth);
        an_pack_weights((uint8_t *)weight+(first/64)*group_bytes,scratch,64,depth);
    }
    an_panel_clean(weight,(size_t)(rows/64)*group_bytes);
#else
    (void)weight;(void)scratch;(void)rows;(void)depth;
#endif
}

/* The 8192-wide GELU never needs a full feature map. Each 512-channel strip
 * contributes to the same FP32 accumulator before the next strip is read. */
#ifdef ANIME_TNPU
#define MLP_MARK(field) do { if(meter.last){ \
    uint64_t end=an_conv_clock();meter.field+=end-meter.last;meter.last=end; \
} } while(0)
#else
#define MLP_MARK(field) ((void)0)
#endif
static AnImage *mlp_run(AnRun *r,const char *prefix,const AnImage *x,AnImage *owned,int native)
{
    enum { H=2048,FF=8192,K=512,PT=256 };
    if(!x || r->error)return NULL;
    char key[120];
    snprintf(key,sizeof(key),"%s.layer1",prefix);
    const AnimeWeight *w1=matrix(r->model,key,H,0);
    snprintf(key,sizeof(key),"%s.layer2",prefix);
    const AnimeWeight *w2=matrix(r->model,key,FF,2);
    if(!w1 || !w2 || w1->dim[0]!=FF || w2->dim[0]!=H || x->channels!=H) {
        an_error(r,prefix);return NULL;
    }
    const AnimeWeight *p1=prepared_weight(r,w1),*p2=prepared_weight(r,w2);
    unsigned positions=x->width*x->height,panel=smaller(positions,positions<=1024?1024:768);
    AnImage *out=owned && owned->refs==1 && owned->ram && panel==positions && !r->reference_dit
        ?an_keep(owned):an_new(r,x->height,x->width,H);
    size_t weight_bytes=native?(size_t)(H/64)*an_panel_bytes(64,K):H*K;
    PanelReader reader={0};
    int8_t *weight=mlp_buffer(weight_bytes,native),*scratch=native?an_work_alloc(r,64*H):NULL;
    if(!weight && r->cached_image && !an_release_prefix(r))weight=mlp_buffer(weight_bytes,native);
    float *ws1=an_work_alloc(r,FF*4),*ws2=an_work_alloc(r,H*4),*activated=an_work_alloc(r,K*4);
    uint16_t *line=an_work_alloc(r,H*2);
    int8_t *q=NULL,*hidden=NULL;
    float *acc=NULL,*xs=NULL,*hs=NULL;
    int32_t *dot=NULL;
    unsigned tile;
    if(!out || !weight || (native && !scratch) || !ws1 || !ws2 || !activated || !line ||
       anime_read(r->model,w1->scales,ws1,FF*4) ||
       anime_read(r->model,w2->scales,ws2,H*4))goto bad;
    for(;;) {
        tile=smaller(panel,PT);
        acc=malloc((size_t)panel*H*4);dot=malloc((size_t)tile*K*4);
        unsigned capacity=native?(panel+7)&~7U:panel;
        q=mlp_buffer((size_t)capacity*H,native);hidden=mlp_buffer((size_t)capacity*K,native);
        xs=malloc(panel*4);hs=malloc(panel*4);
        if(acc && dot && q && hidden && xs && hs)break;
        if(panel<=64 && !r->cached_image)goto bad;
        free(acc);free(dot);free(q);free(hidden);free(xs);free(hs);
        acc=NULL;dot=NULL;q=NULL;hidden=NULL;xs=NULL;hs=NULL;
        if(r->cached_image && !an_release_prefix(r))continue;
        if(panel<=64)goto bad;
        panel=(panel+1)/2;
    }
    /* With a single position panel, every recoverable native failure happens
     * before the RAM output is written. A split run needs a separate output
     * so a scalar retry can still read the original first panel. */
    if(out==owned && panel<positions){
        an_free(r,out);out=an_new(r,x->height,x->width,H);
        if(!out)goto bad;
    }
    if(native && !r->serial_weights && panel>=128 && p1 && p2)
        allocate_reader(&reader,(unsigned)weight_bytes);
#ifdef DIT_PANELS
    /* Choose each position tile's accumulator layout once for this MLP. */
    unsigned stream_mask=native && !r->reference_dit?an_mlp_stream_mask():0;
#endif
    unsigned panel1=an_panel_bytes(AN_PANEL_ROWS,H);
    unsigned first_bytes=(K/AN_PANEL_ROWS)*panel1;
    unsigned stripe_bytes=(H/AN_PANEL_ROWS)*an_panel_bytes(AN_PANEL_ROWS,K);
#ifdef ANIME_TNPU
    struct {uint64_t last,input,weights,first_dot,activation,second_dot,accumulate,output;} meter={0};
    if(r->attention_times)meter.last=an_conv_clock();
#endif
    for(unsigned start=0;start<positions;start+=panel) {
        unsigned n=smaller(positions-start,panel);
        if(quant_input(r,x,start,n,q,xs,scratch))goto bad;
        memset(acc,0,(size_t)n*H*4);
        MLP_MARK(input);
        for(unsigned group=0;group<FF;group+=K) {
            uint8_t *active=native?take_panel(&reader,r,(uint8_t *)weight,p1,(group/K)*first_bytes,first_bytes):NULL;
            if(!active){
                if(anime_read(r->model,w1->offset+group*H,weight,K*H))goto bad;
                if(native)repack_mlp(weight,scratch,K,H);
                active=(uint8_t *)weight;
            }
            AnPanelRead *next=queue_panel(&reader,r,(uint8_t *)weight,active,p2,(group/K)*stripe_bytes,stripe_bytes);
            MLP_MARK(weights);
            for(unsigned at=0;at<n;at+=tile) {
                unsigned np=smaller(n-at,tile);
                if(dot_tile(r,native?NULL:q,(const int8_t *)active,native?(uint8_t *)q:NULL,
                            native?active:NULL,dot,at,np,K,H,next))goto bad;
                MLP_MARK(first_dot);
                for(unsigned p=0;p<np;p++) {
                    for(unsigned j=0;j<K;j++) {
                        float z=dot[p*K+j]*xs[at+p]*ws1[group+j];
                        activated[j]=0.5f*z*(1.0f+erff(z*0.70710678118655f));
                    }
                    unsigned lane=p%16;
                    int8_t *dest=native?scratch+lane*K:hidden+(size_t)(at+p)*K;
                    anime_quantize(activated,dest,K,hs+at+p);
                    if(native && (lane==15 || p+1==np))store_strip(hidden,scratch,at+p-lane,lane+1,n,K);
                }
                MLP_MARK(activation);
            }
            active=native?take_panel(&reader,r,(uint8_t *)weight,p2,(group/K)*stripe_bytes,stripe_bytes):NULL;
            if(!active){
                if(anime_read(r->model,w2->offset+group*H,weight,H*K))goto bad;
                if(native)repack_mlp(weight,scratch,H,K);
                active=(uint8_t *)weight;
            }
            next=group+K<FF?queue_panel(&reader,r,(uint8_t *)weight,active,p1,(group/K+1)*first_bytes,first_bytes):NULL;
            MLP_MARK(weights);
            for(unsigned row=0;row<H;row+=K){
                const int8_t *slice=(const int8_t *)active+(native?(size_t)(row/64)*an_panel_bytes(64,K):(size_t)row*K);
                for(unsigned at=0;at<n;at+=tile) {
                    unsigned np=smaller(n-at,tile);
#ifdef DIT_PANELS
                    if(stream_mask&an_mlp_shape(np)){
                        float *packed=acc+(size_t)at*H+(size_t)row*np;
                        if(an_panel_mlp_accumulate((const uint8_t *)hidden+(size_t)at*K,
                                                   (const uint8_t *)slice,packed,np,K,hs+at,ws2+row,next))goto bad;
                        r->packed_tiles++;MLP_MARK(second_dot);
                        continue;
                    }
#endif
                    if(dot_tile(r,native?NULL:hidden,slice,native?(uint8_t *)hidden:NULL,
                                native?(const uint8_t *)slice:NULL,dot,at,np,K,K,next))goto bad;
                    MLP_MARK(second_dot);
                    for(unsigned p=0;p<np;p++)
                        an_accumulate_scaled(acc+(size_t)(at+p)*H+row,dot+p*K,hs[at+p],ws2+row,K);
                    MLP_MARK(accumulate);
                }
            }
        }
        for(unsigned at=0;at<n;at+=tile){
            unsigned np=smaller(n-at,tile);
#ifdef DIT_PANELS
            if(stream_mask&an_mlp_shape(np)){
                for(unsigned p=0;p<np;p+=8){
                    unsigned count=smaller(8,np-p),offset=(start+at+p)*H;
                    uint16_t *dest=out->ram?out->ram+offset:(uint16_t *)(void *)scratch;
                    an_pack_panel_rows(acc+(size_t)at*H,np,H,p,count,dest,H);
                    if(!out->ram && an_write(r,out,offset,count*H,dest))goto bad;
                }
                continue;
            }
#endif
            for(unsigned p=at;p<at+np;p++){
                an_pack_half(acc+(size_t)p*H,line,H);
                if(an_write(r,out,(start+p)*H,H,line))goto bad;
            }
        }
        MLP_MARK(output);
    }
#ifdef ANIME_TNPU
    if(meter.last)printf("ANIMA mlp native=%d panel=%u input_ms=%lu weights_ms=%lu first_dot_ms=%lu gelu_quant_ms=%lu second_dot_ms=%lu accumulate_ms=%lu output_ms=%lu\n",
            native,panel,(unsigned long)(meter.input/1000),(unsigned long)(meter.weights/1000),
            (unsigned long)(meter.first_dot/1000),(unsigned long)(meter.activation/1000),
            (unsigned long)(meter.second_dot/1000),(unsigned long)(meter.accumulate/1000),
            (unsigned long)(meter.output/1000));
#endif
    goto done;
bad:
    if(!native)an_error(r,prefix);
    an_free(r,out);out=NULL;
done:
    release_reader(&reader);free(scratch);
    free(q);free(hidden);free(weight);free(acc);free(xs);free(hs);free(ws1);
    free(ws2);free(activated);free(line);free(dot);return out;
}
#undef MLP_MARK

static AnImage *mlp(AnRun *r,const char *prefix,const AnImage *x,AnImage *owned)
{
#ifdef DIT_PANELS
    if(x && !r->error && !r->legacy_conv && x->width*x->height>=8){
        AnImage *out=mlp_run(r,prefix,x,owned,1);
        /* A failed tile owns no published output. Re-read the weights and
         * replay the layer after freeing the native buffers. */
        if(out || r->error)return out;
    }
#endif
    return mlp_run(r,prefix,x,owned,0);
}

AnImage *anima_mlp(AnRun *r,const char *prefix,const AnImage *x)
{
    return mlp(r,prefix,x,NULL);
}

AnImage *anima_mlp_reuse(AnRun *r,const char *prefix,AnImage *x)
{
    return mlp(r,prefix,x,x);
}
