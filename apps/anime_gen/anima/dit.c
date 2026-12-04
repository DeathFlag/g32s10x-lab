#include "dit.h"
#include "generate.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

enum { HIDDEN=2048,HEAD=128,HEADS=16,LATENT=16 };
typedef struct {
    float vector[HIDDEN],shared[3*HIDDEN],mod[3*HIDDEN];
    AnimeModel *table;
    const AnimeWeight *cached;
    AnimaTextCache *text_cache;
    AnImage *pending;
    float pending_gate[HIDDEN];
    unsigned cursor;
} Time;

/* The Cosmos residual can exceed the binary16 range. Keep this one long-lived
 * feature in FP32. The scratch store addresses features in 16-bit words. */
static int read_state(AnRun *r,const AnImage *state,unsigned first,unsigned count,float *values)
{
    return an_read(r,state,2*first,2*count,(uint16_t *)(void *)values);
}

static int write_state(AnRun *r,AnImage *state,unsigned first,unsigned count,const float *values)
{
    return an_write(r,state,2*first,2*count,(const uint16_t *)(const void *)values);
}

static AnImage *start_state(AnRun *r,const AnImage *embedding)
{
    if(!embedding || embedding->channels!=HIDDEN)return NULL;
    AnImage *state=an_new(r,embedding->height,embedding->width,2*HIDDEN);
    uint16_t *row=malloc(HIDDEN*sizeof(*row));
    float *wide=malloc(HIDDEN*sizeof(*wide));
    if(!state || !row || !wide)goto fail;
    for(unsigned at=0;at<embedding->bytes/2;at+=HIDDEN) {
        if(an_read(r,embedding,at,HIDDEN,row))goto fail;
        an_unpack_half(row,wide,HIDDEN);
        if(write_state(r,state,at,HIDDEN,wide))goto fail;
    }
    free(row);free(wide);return state;
fail:
    free(row);free(wide);an_free(r,state);an_error(r,"DiT FP32 residual");return NULL;
}

static void cache_state(AnRun *r,AnImage *state)
{
    if(!state || state->bytes!=(8U<<20) || r->resident>=r->budget)return;
    /* Leave room for all three live FP16 Q/K/V maps at 512 pixels. The MLP
     * can reclaim the prefix if its full input panel needs the space. */
    size_t reserved=3U*(state->bytes/2),available=r->budget-r->resident;
    if(available<=reserved)return;
    size_t bytes=available-reserved;
    size_t limit=1536U*1024;
    if(r->budget>=16U*1024*1024){
        size_t allowance=r->budget<ANIMA_512_DIT_BYTES?r->budget:ANIMA_512_DIT_BYTES;
        limit=allowance-13U*1024*1024;
    }
    if(bytes>limit)bytes=limit;
    an_cache_prefix(r,state,(unsigned)bytes&~65535U);
}

static int time_embedding(AnimeModel *m,float sigma,Time *time)
{
    float *raw=malloc(HIDDEN*4),*h=malloc(HIDDEN*4),*scale=malloc(HIDDEN*4);
    int rc=-1;
    if(!raw || !h || !scale)goto done;
    for(unsigned i=0;i<HIDDEN/2;i++) {
        float a=sigma*powf(10000.0f,-(float)i/(HIDDEN/2));
        raw[i]=cosf(a);raw[i+HIDDEN/2]=sinf(a);
    }
    if(anime_linear(m,"t_embedder.1.linear_1",raw,h,1,HIDDEN,HIDDEN) ||
       anime_vector(m,"t_embedding_norm.weight",scale,HIDDEN))goto done;
    for(unsigned i=0;i<HIDDEN;i++)h[i]/=1.0f+expf(-h[i]);
    if(anime_linear(m,"t_embedder.1.linear_2",h,time->shared,1,HIDDEN,3*HIDDEN))goto done;
    /* Each sin/cos pair has squared norm one. */
    float inv=1.0f/sqrtf(0.5f+1e-6f);
    for(unsigned i=0;i<HIDDEN;i++) {
        float v=raw[i]*inv*scale[i];
        time->vector[i]=v/(1.0f+expf(-v));
    }
    rc=0;
done:
    free(raw);free(h);free(scale);return rc;
}

static AnImage *adaptive(AnRun *r,const char *prefix,AnImage *x,Time *time,unsigned chunks)
{
    char key[120];
    float h[256];
    if(time->cached) {
        unsigned bytes=chunks*HIDDEN*4;
        if(time->cursor>time->cached->bytes || bytes>time->cached->bytes-time->cursor ||
           anime_read(time->table,time->cached->offset+time->cursor,time->mod,bytes))goto fail;
        time->cursor+=bytes;
    } else {
        snprintf(key,sizeof(key),"%s.1",prefix);
        if(anime_linear(r->model,key,time->vector,h,1,HIDDEN,256))goto fail;
        snprintf(key,sizeof(key),"%s.2",prefix);
        if(anime_linear(r->model,key,h,time->mod,1,256,chunks*HIDDEN))goto fail;
        for(unsigned i=0;i<chunks*HIDDEN;i++)time->mod[i]+=time->shared[i];
    }
    /* The previous update has exactly the geometry of this normalized map.
     * Consume each row, commit the FP32 residual, and reuse the row for the
     * next operator. The persistent state is read once at this boundary. */
    AnImage *pending=time->pending;
    time->pending=NULL;
    if(!r->reference_dit)for(unsigned c=0;c<HIDDEN;c++)time->mod[HIDDEN+c]+=1.f;
    AnImage *out=pending?pending:an_new(r,x->height,x->width,HIDDEN);
    uint16_t *buf=an_work_alloc(r,8*HIDDEN*sizeof(*buf));
    unsigned positions=x->width*x->height;
    int eligible=!r->buffered_state && !r->reference_dit && x->live && x->refs==1 &&
                 x->channels==2*HIDDEN;
    float *base=eligible && x->ram && !x->spilled && (uintptr_t)x->ram%_Alignof(float)==0
                ?(float *)(void *)x->ram:NULL;
    float *scratch=base?NULL:an_work_alloc(r,8*HIDDEN*sizeof(*scratch));
    if(!out || !buf || (!base && !scratch)){free(buf);free(scratch);an_free(r,out);goto fail;}
    /* an_work_alloc can evict the prefix. Borrow it only after the last
     * allocation. All operations in the row loop leave its address stable. */
    unsigned direct_rows=base?positions:0;
    int cached_state=eligible && !x->ram && x->spilled && r->cached_image==x &&
               r->prefix && (uintptr_t)r->prefix%_Alignof(float)==0;
    if(cached_state){
        base=(float *)(void *)r->prefix;
        direct_rows=r->prefix_words/(2U*HIDDEN);
        if(direct_rows>positions)direct_rows=positions;
    }
    for(unsigned first=0;first<positions;) {
        unsigned n=positions-first<8?positions-first:8;
        int direct=first<direct_rows;
        if(direct && n>direct_rows-first)n=direct_rows-first;
        float *state=direct?base+(size_t)first*HIDDEN:scratch;
        if(r->error || (!direct && read_state(r,x,first*HIDDEN,n*HIDDEN,state)))break;
        unsigned bytes=n*HIDDEN*sizeof(*state);
        if(direct){
            r->state_traffic.rows+=n;
            r->state_traffic.read_bytes+=bytes;
            if(cached_state)r->state_traffic.prefix_read_bytes+=bytes;
        }
        uint16_t *rows=!r->reference_dit && out->ram?out->ram+(size_t)first*HIDDEN:buf;
        if(pending){
            if(rows==buf && an_read(r,pending,first*HIDDEN,n*HIDDEN,buf))break;
            for(unsigned p=0;p<n;p++)
                an_add_gated_half(state+p*HIDDEN,rows+p*HIDDEN,time->pending_gate,HIDDEN);
            if(direct){
                r->state_traffic.write_bytes+=bytes;
                if(cached_state){r->prefix_dirty=1;r->state_traffic.prefix_write_bytes+=bytes;}
            }else if(write_state(r,x,first*HIDDEN,n*HIDDEN,state))break;
        }
        for(unsigned p=0;p<n;p++) {
            const float *v=state+p*HIDDEN;
            uint16_t *normalized=rows+p*HIDDEN;
            float sum=0,var=0;
            for(unsigned c=0;c<HIDDEN;c++)sum+=v[c];
            float mean=sum/HIDDEN;
            for(unsigned c=0;c<HIDDEN;c++){float d=v[c]-mean;var+=d*d;}
            float inv=1.0f/sqrtf(var/HIDDEN+1e-6f);
            if(!r->reference_dit)an_modulate_half(v,normalized,HIDDEN,mean,inv,time->mod+HIDDEN,time->mod);
            else for(unsigned c=0;c<HIDDEN;c++)
                normalized[c]=an_half((v[c]-mean)*inv*(1+time->mod[HIDDEN+c])+time->mod[c]);
        }
        if(rows==buf && an_write(r,out,first*HIDDEN,n*HIDDEN,buf))break;
        first+=n;
    }
    free(scratch);free(buf);return out;
fail:
    an_error(r,prefix);return NULL;
}

/* The head uses split halves; the first 22 pairs encode time (zero for a
 * still), the next 21 encode the row and the last 21 encode the column. */
static int heads_norm(AnRun *r,const char *prefix,AnImage *x,int rotate)
{
    float scale[HEAD],freq[21];
    if(!x || x->channels!=HIDDEN || anime_vector(r->model,prefix,scale,HEAD))return -1;
    unsigned positions=x->height*x->width,side=x->width>x->height?x->width:x->height;
    float *angles=NULL;
    if(rotate) {
        angles=an_work_alloc(r,(size_t)side*21*2*4);
        if(!angles)return -1;
        float theta=10000.0f*powf(4.0f,42.0f/40.0f);
        for(unsigned j=0;j<21;j++)freq[j]=powf(theta,-(float)j/21);
        for(unsigned i=0;i<side;i++)for(unsigned j=0;j<21;j++) {
            angles[(i*21+j)*2]=cosf(i*freq[j]);angles[(i*21+j)*2+1]=sinf(i*freq[j]);
        }
    }
    int direct=x->ram && !r->reference_dit;
    uint16_t *buf=direct?NULL:an_work_alloc(r,8*HIDDEN*2);
    if(!direct && !buf){free(angles);return -1;}
    int rc=-1;
    for(unsigned first=0;first<positions;first+=8) {
        unsigned n=positions-first<8?positions-first:8;
        uint16_t *rows=direct?x->ram+(size_t)first*HIDDEN:buf;
        if(!direct && an_read(r,x,first*HIDDEN,n*HIDDEN,rows))goto done;
        for(unsigned p=0;p<n;p++)for(unsigned head=0;head<HEADS;head++) {
            uint16_t *in=rows+p*HIDDEN+head*HEAD;
            float v[HEAD],sum=0;
            an_unpack_half(in,v,HEAD);
            for(unsigned j=0;j<HEAD;j++)sum+=v[j]*v[j];
            float inv=1.0f/sqrtf(sum/HEAD+1e-6f);
            for(unsigned j=0;j<HEAD;j++)v[j]*=inv*scale[j];
            if(rotate)for(unsigned k=22;k<64;k++) {
                unsigned axis=k<43?(first+p)/x->width:(first+p)%x->width;
                unsigned j=k<43?k-22:k-43;
                float *trig=angles+(axis*21+j)*2,a=v[k],b=v[k+64];
                v[k]=a*trig[0]-b*trig[1];v[k+64]=a*trig[1]+b*trig[0];
            }
            an_pack_half(v,in,HEAD);
        }
        if(!direct && an_write(r,x,first*HIDDEN,n*HIDDEN,rows))goto done;
    }
    rc=0;
done:
    free(angles);free(buf);return rc;
}

static int residual(AnRun *r,AnImage *x,const AnImage *update,const float *gate)
{
    if(!x || !update || x->channels!=2*HIDDEN || update->channels!=HIDDEN ||
       x->width!=update->width || x->height!=update->height)return -1;
    unsigned stride=8*HIDDEN;
    float *a=an_work_alloc(r,stride*sizeof(*a));
    uint16_t *b=an_work_alloc(r,stride*sizeof(*b));
    int rc=-1;
    if(!a || !b)goto done;
    for(unsigned at=0;at<update->bytes/2;at+=stride) {
        unsigned n=update->bytes/2-at<stride?update->bytes/2-at:stride;
        if(read_state(r,x,at,n,a) || an_read(r,update,at,n,b))goto done;
        for(unsigned i=0;i<n;i++)a[i]+=an_float(b[i])*gate[i%HIDDEN];
        if(write_state(r,x,at,n,a))goto done;
    }
    rc=0;
done:
    free(a);free(b);return rc;
}

static AnImage *attention(AnRun *r,const char *prefix,AnImage *x,const AnImage *context,
                          AnimaTextCache *cache,unsigned layer)
{
    char name[116];
    int self=context==NULL;
    int hit=cache && cache->layer[layer][0];
    AnImage *q,*k,*v;
    if(self){
        anima_self_qkv(r,prefix,x,&q,&k,&v);
    }else{
        snprintf(name,sizeof(name),"%s.q_proj",prefix);q=anima_dense_reuse(r,name,x);
        if(hit){
            k=an_keep(cache->layer[layer][0]);v=an_keep(cache->layer[layer][1]);
            cache->hits++;
        }else{
            snprintf(name,sizeof(name),"%s.k_proj",prefix);k=anima_dense(r,name,context);
            snprintf(name,sizeof(name),"%s.v_proj",prefix);v=anima_dense(r,name,context);
        }
        an_free(r,x);
    }
    unsigned pad=self?0:512-context->width;
    snprintf(name,sizeof(name),"%s.q_norm.weight",prefix);
    if(heads_norm(r,name,q,self)){an_error(r,name);return NULL;}
    snprintf(name,sizeof(name),"%s.k_norm.weight",prefix);
    if(!hit && heads_norm(r,name,k,self)){an_error(r,name);return NULL;}
    snprintf(name,sizeof(name),"%s.output_proj",prefix);
    AnPanelRead ahead=anima_output_request(r,name,HIDDEN);
    AnImage *a=an_attention_reuse_q_prefetch(r,q,k,v,HEADS,pad,&ahead);
    if(a && cache && !hit && !cache->full){
        if(!an_try_spill(r,k) && !an_try_spill(r,v)){
            cache->layer[layer][0]=an_keep(k);cache->layer[layer][1]=an_keep(v);
            cache->stored++;
        }else cache->full=1;
    }
    an_free(r,q);an_free(r,k);an_free(r,v);
    AnImage *out=anima_output_projection(r,name,a,&ahead);
    an_free(r,a);return out;
}

static int block(AnRun *r,unsigned index,AnImage *x,const AnImage *context,Time *time)
{
    static const char *const parts[]={"self_attn","cross_attn","mlp"};
    char name[96];
    for(unsigned part=0;part<3;part++) {
#ifdef ANIME_TNPU
        uint64_t start=index==0?an_conv_clock():0,device=0,inner=0;
#endif
        snprintf(name,sizeof(name),"blocks.%u.adaln_modulation_%s",index,parts[part]);
        AnImage *n=adaptive(r,name,x,time,3);
        if(!n || r->error)return -1;
        snprintf(name,sizeof(name),"blocks.%u.%s",index,parts[part]);
        AnImage *update;
#ifdef ANIME_TNPU
        uint64_t *prior=NULL;
        if(start){inner=an_conv_clock();prior=an_meter_device(&device);}
#endif
        if(part==2){update=anima_mlp_reuse(r,name,n);an_free(r,n);}
        else update=attention(r,name,n,part==1?context:NULL,part==1?time->text_cache:NULL,index);
#ifdef ANIME_TNPU
        uint64_t stop=0;
        if(start){
            (void)an_meter_device(prior);
            stop=an_conv_clock();
            if(r->attention_times && part<2){
                const AnAttentionTime *a=r->attention_times+part;
                device+=a->qk_device+a->pv_device;
            }
        }
#endif
        if(!update || r->error){an_error(r,name);return -1;}
        if(r->reference_dit){
            if(residual(r,x,update,time->mod+2*HIDDEN)){an_error(r,name);return -1;}
            an_free(r,update);
        }else{
            time->pending=update;
            memcpy(time->pending_gate,time->mod+2*HIDDEN,sizeof(time->pending_gate));
        }
#ifdef ANIME_TNPU
        if(start)printf("ANIMA profile block=0 tokens=%u part=%s ms=%lu op=%lu device=%lu\n",
                        x->height*x->width,parts[part],(unsigned long)((an_conv_clock()-start)/1000),
                        (unsigned long)((stop-inner)/1000),(unsigned long)(device/1000));
#endif
    }
    return 0;
}

static AnImage *patches(AnRun *r,const float *z,unsigned side)
{
    unsigned w=side/2;
    AnImage *x=an_new(r,w,w,68);
    if(!x)return NULL;
    uint16_t row[68]={0};
    for(unsigned y=0;y<w;y++)for(unsigned col=0;col<w;col++) {
        for(unsigned c=0;c<LATENT;c++)for(unsigned dy=0;dy<2;dy++)for(unsigned dx=0;dx<2;dx++)
            row[c*4+dy*2+dx]=an_half(z[(c*side+2*y+dy)*side+2*col+dx]);
        if(an_write(r,x,(y*w+col)*68,68,row))return NULL;
    }
    return x;
}

#ifdef ANIME_TNPU
enum { BENCH_ALL=1, BENCH_INPUT, BENCH_STATE, BENCH_ATTENTION };

static int copy_state(AnRun *r,AnImage *to,const AnImage *from,uint16_t *buf)
{
    unsigned words=from->bytes/2;
    if(to->bytes!=from->bytes)return -1;
    for(unsigned at=0;at<words;at+=16384){
        unsigned n=words-at<16384?words-at:16384;
        if(an_read(r,from,at,n,buf) || an_write(r,to,at,n,buf))return -1;
    }
    return 0;
}

static int compare_block(AnRun *r,AnImage *x,const AnImage *context,Time *time,int bench)
{
    AnImage *copy=an_new_disk(r,x->height,x->width,x->channels);
    AnImage *gold=an_new_disk(r,x->height,x->width,x->channels);
    unsigned words=x->bytes/2,cursor=time->cursor;
    uint16_t *buf=malloc(32768),*other=malloc(32768);
    int rc=-1;
    AnimaTextCache cache={0};
    int old_depth=an_depth_allow(1),old_mlp=an_mlp_stream_allow(1);
    int old_half=an_half_allow(AN_HALF_AUTO);
    AnInputPolicy old_input=an_input_allow(AN_INPUT_AUTO);
    int old_buffered_state=r->buffered_state;
    int old_staged_attention=r->staged_attention;
    int draw_placement=bench==BENCH_STATE || bench==BENCH_ATTENTION;
    unsigned wrong=0;
    if(!copy || !gold || !buf || !other)goto done;
    /* Preserve the input on disk so state trials can use the real draw's x
     * at its normal placement, including the native 512 disk-backed case. */
    if(draw_placement && copy_state(r,copy,x,buf))goto done;
    const char *const names[]={"baseline","candidate","warm","serial","depth_off_a","depth_on_a","depth_on_b","depth_off_b",
        "mlp_off_a","mlp_on_a","mlp_on_b","mlp_off_b","half_off_a","half_on_a","half_on_b","half_off_b",
        "input_off_a","input_auto_a","input_auto_b","input_off_b",
        "state_buffer_a","state_direct_a","state_direct_b","state_buffer_b",
        "attn_staged_a","attn_direct_a","attn_direct_b","attn_staged_b"};
    const char *const phases[]={"Anima block baseline","Anima block candidate","Anima block warm","Anima block serial",
        "Anima block depth off A","Anima block depth on A","Anima block depth on B","Anima block depth off B",
        "Anima block MLP off A","Anima block MLP on A","Anima block MLP on B","Anima block MLP off B",
        "Anima block half off A","Anima block half on A","Anima block half on B","Anima block half off B",
        "Anima block input off A","Anima block input auto A","Anima block input auto B","Anima block input off B",
        "Anima block state buffered A","Anima block state direct A","Anima block state direct B","Anima block state buffered B",
        "Anima block attention staged A","Anima block attention direct A","Anima block attention direct B","Anima block attention staged B"};
    unsigned depth_mask=an_depth_shapes(),mlp_mask=an_mlp_stream_checked(),half_mask=an_half_checked();
    for(unsigned mode=0;mode<sizeof(names)/sizeof(names[0]);mode++){
        /* Run baseline and one warm-up before each focused ABBA test. */
        if(mode>=2 && ((bench==BENCH_ALL && mode>=16) ||
           (bench==BENCH_INPUT && (mode<16 || mode>=20)) ||
           (bench==BENCH_STATE && (mode<20 || mode>=24)) || (bench==BENCH_ATTENTION && mode<24)))continue;
        if((mode>=4 && mode<8 && !depth_mask) || (mode>=8 && mode<12 && !mlp_mask) || (mode>=12 && mode<16 && !half_mask))continue;
        an_mlp_stream_allow(mode==9 || mode==10?2:(mode && mode!=8 && mode!=11));
        an_depth_allow(mode && mode!=4 && mode!=7);
        an_half_allow(mode==13 || mode==14?AN_HALF_CHECKED:mode==0 || mode==12 || mode==15?AN_HALF_STOCK:AN_HALF_AUTO);
        an_input_allow(mode==0 || mode==16 || mode==19?AN_INPUT_STOCK:AN_INPUT_AUTO);
        AnInputPackStats input_before=an_input_stats();
        unsigned start_half=an_half_calls();
        unsigned start_depth=an_depth_jobs(),start_mlp=an_mlp_stream_tiles();
        AnImage *state=mode?(draw_placement?x:copy):gold;
        const AnImage *initial=draw_placement?copy:x;
        if(draw_placement && an_release_prefix(r))goto done;
        if(bench==BENCH_STATE)r->buffered_state=mode!=21 && mode!=22;
        if(bench==BENCH_ATTENTION)r->staged_attention=!mode || mode==24 || mode==27;
        if(copy_state(r,state,initial,buf))goto done;
        AnimaStateTraffic state_before=r->state_traffic;
        AnimaAttentionTraffic attention_before=r->attention_traffic;
        AnAttentionTime detail[2]={{0}};
        if(mode)cache_state(r,state);
        if(r->progress)r->progress(r->user,phases[mode]);
        r->reference_dit=!mode;
        r->serial_weights=mode==3;
        r->attention_times=detail;
        time->text_cache=mode?&cache:NULL;
        time->cursor=cursor;
        uint64_t start=an_conv_clock(),reads=r->model->bytes_read;
        uint64_t panel_reads=r->dit_panels?r->dit_panels->bytes_read:0;
        uint64_t scratch_read=r->spill_reads,scratch_write=r->spill_writes;
        unsigned packed=r->packed_tiles,plain=r->plain_tiles;
        uint64_t prefetched=r->prefetched_bytes;
        if(block(r,0,state,context,time))goto done;
        if(time->pending){
            if(residual(r,state,time->pending,time->pending_gate))goto done;
            an_free(r,time->pending);time->pending=NULL;
        }
        printf("ANIMA block mode=%s tokens=%u text=%u ms=%lu weights=%lu read=%lu write=%lu packed=%u plain=%u panel_bytes=%lu text_hits=%u prefetched=%lu\n",
               names[mode],x->width*x->height,context->width,
               (unsigned long)((an_conv_clock()-start)/1000),(unsigned long)(r->model->bytes_read-reads),
               (unsigned long)(r->spill_reads-scratch_read),(unsigned long)(r->spill_writes-scratch_write),
               r->packed_tiles-packed,r->plain_tiles-plain,
               (unsigned long)(r->dit_panels?r->dit_panels->bytes_read-panel_reads:0),cache.hits,
               (unsigned long)(r->prefetched_bytes-prefetched));
        if(mode>=24){
            const AnimaAttentionTraffic *a=&r->attention_traffic;
            printf("ANIMA attention block mode=%s mask=%u staged=%u qk=%u pv=%u score_values=%llu value_products=%llu\n",
                   names[mode],an_attention_output_mask(),(unsigned)r->staged_attention,
                   a->score_tiles-attention_before.score_tiles,a->value_tiles-attention_before.value_tiles,
                   (unsigned long long)(a->score_values-attention_before.score_values),
                   (unsigned long long)(a->value_products-attention_before.value_products));
        }else if(mode>=20){
            const AnimaStateTraffic *a=&r->state_traffic;
            printf("ANIMA state block mode=%s resident=%u rows=%u read=%llu write=%llu prefix_read=%llu prefix_write=%llu\n",
                   names[mode],state->ram!=NULL,a->rows-state_before.rows,
                   (unsigned long long)(a->read_bytes-state_before.read_bytes),
                   (unsigned long long)(a->write_bytes-state_before.write_bytes),
                   (unsigned long long)(a->prefix_read_bytes-state_before.prefix_read_bytes),
                   (unsigned long long)(a->prefix_write_bytes-state_before.prefix_write_bytes));
        }else if(mode>=16){
            AnInputPackStats after=an_input_stats();
            printf("ANIMA input block mode=%s mask=%u strips=%u word=%u tiled=%u bytes=%llu optimized=%llu\n",names[mode],an_input_mask(),
                   after.strips-input_before.strips,after.word_strips-input_before.word_strips,after.tiled_strips-input_before.tiled_strips,
                   (unsigned long long)(after.bytes-input_before.bytes),(unsigned long long)(after.optimized_bytes-input_before.optimized_bytes));
        }
        if(mode>=12 && mode<16)printf("ANIMA ordered block mode=%s calls=%u mask=%u\n",names[mode],an_half_calls()-start_half,an_half_mask());
        if(mode>=8 && mode<12)printf("ANIMA mlp block mode=%s tiles=%u mask=%u\n",names[mode],an_mlp_stream_tiles()-start_mlp,mlp_mask);
        if(mode>=4 && mode<8)printf("ANIMA depth block mode=%s jobs=%u mask=%u\n",names[mode],an_depth_jobs()-start_depth,an_depth_shapes());
        for(unsigned part=0;part<2;part++){
            const AnAttentionTime *a=detail+part;
            printf("ANIMA attention mode=%s part=%s total_us=%llu qk_us=%llu pv_us=%llu softmax_us=%llu mix_us=%llu qk_device_us=%llu pv_device_us=%llu\n",
                   names[mode],part?"cross":"self",
                   (unsigned long long)a->total,(unsigned long long)a->qk,(unsigned long long)a->pv,
                   (unsigned long long)a->softmax,(unsigned long long)a->mix,
                   (unsigned long long)a->qk_device,(unsigned long long)a->pv_device);
        }
        r->attention_times=NULL;
        if(mode){
            unsigned diff=0;
            for(unsigned at=0;at<words;at+=16384){
                unsigned n=words-at<16384?words-at:16384;
                if(an_read(r,gold,at,n,buf) || an_read(r,state,at,n,other))goto done;
                for(unsigned j=0;j<n;j+=2)if(buf[j]!=other[j] || buf[j+1]!=other[j+1])diff++;
            }
            printf("ANIMA check mode=%s fp32=%u mismatches=%u\n",names[mode],words/2,diff);
            wrong+=diff;
        }
    }
    printf("ANIMA block fp32=%u mismatches=%u\n",words/2,wrong);
    rc=wrong?-1:0;
done:
    an_depth_allow(old_depth);an_mlp_stream_allow(old_mlp);an_half_allow(old_half);an_input_allow(old_input);
    r->buffered_state=old_buffered_state;
    r->staged_attention=old_staged_attention;
    r->reference_dit=0;r->serial_weights=0;r->attention_times=NULL;
    time->text_cache=NULL;
    for(unsigned j=0;j<2;j++)an_free(r,cache.layer[0][j]);
    free(buf);free(other);an_free(r,copy);an_free(r,gold);return rc;
}
#endif

static int dit_run(AnRun *r,const char *dir,const float *latent,unsigned side,float sigma,
                   const AnImage *condition,float *velocity,uint64_t *weight_bytes,int compare,AnimaTextCache *cache)
{
    char file[220],phase[48];
    AnimeModel pre={.fd=-1},shard={.fd=-1},panels={.fd=-1};
    Time *time=malloc(sizeof(*time));
    int rc=-1;
    if(!time || !condition || side%2 || condition->width>512)goto done;
    time->text_cache=cache;time->pending=NULL;
    snprintf(file,sizeof(file),"%s/pre.anq",dir);
    if(anime_model_open(&pre,file)){an_error(r,"open DiT prelude");goto done;}
    r->model=&pre;
    unsigned tick=(unsigned)(1000.0f*sigma/(3.0f-2.0f*sigma)+0.5f);
    snprintf(phase,sizeof(phase),"schedule.%04u",tick);
    time->table=r->anima_times?r->anima_times:&pre;
    time->cached=anime_weight(time->table,phase);time->cursor=0;
    if(r->anima_times && !time->cached){an_error(r,"Anima progressive timestep");goto done;}
    if(time->cached) {
        if(time->cached->type!=1 || time->cached->bytes!=(28*3*3*HIDDEN+2*HIDDEN)*4) {
            an_error(r,"Anima modulation table shape");goto done;
        }
    } else if(time_embedding(&pre,sigma,time)){an_error(r,"DiT timestep");goto done;}
    AnImage *patch=patches(r,latent,side),*embedded=anima_dense(r,"x_embedder.proj.1",patch);
    an_free(r,patch);
    AnImage *x=start_state(r,embedded);
    an_free(r,embedded);
    if(!x)goto done;
    /* An 8 MiB state would evict several projections that are read many times.
     * At 512 px storing this one stream on SD avoids rereading 1.76 GB of weights per step. */
    if(x->ram && x->bytes>=8U*1024*1024 && an_spill(r,x))goto done;
    if(!compare)cache_state(r,x);
    for(unsigned g=0;g<4;g++) {
        snprintf(file,sizeof(file),"%s/dit%u.anq",dir,g);
        if(anime_model_open(&shard,file)){an_error(r,"open DiT block weights");goto done;}
        r->model=&shard;
#if defined(ANIME_TNPU) || defined(ANIME_PANEL_HOST_CHECK)
        struct stat original;
        if(!stat(file,&original)){
            snprintf(file,sizeof(file),"%s/dit%u.tnq",dir,g);
            if(!anime_model_open(&panels,file) && panels.count==shard.count &&
               panels.source_size==shard.size && panels.source_stamp==(uint32_t)original.st_mtime)
                r->dit_panels=&panels;
        }
#endif
#ifdef ANIME_TNPU
        if(compare){rc=compare_block(r,x,condition,time,compare);an_free(r,x);goto done;}
#else
        (void)compare;
#endif
        for(unsigned i=g*7;i<(g+1)*7;i++) {
            if(r->progress){snprintf(phase,sizeof(phase),"Anima DiT %u/28",i+1);r->progress(r->user,phase);}
            if(block(r,i,x,condition,time))goto done;
        }
        *weight_bytes+=shard.bytes_read+panels.bytes_read;
        r->dit_panels=NULL;anime_model_close(&panels);anime_model_close(&shard);
    }
    r->model=&pre;
    AnImage *n=adaptive(r,"final_layer.adaln_modulation",x,time,2);
    if(time->cached && time->cursor!=time->cached->bytes){an_error(r,"Anima modulation table length");goto done;}
    an_free(r,x);
    AnImage *out=anima_dense(r,"final_layer.linear",n);
    an_free(r,n);
    if(!out || out->channels!=64)goto done;
    uint16_t row[64];
    for(unsigned y=0;y<side/2;y++)for(unsigned col=0;col<side/2;col++) {
        if(an_read(r,out,(y*(side/2)+col)*64,64,row))goto done;
        for(unsigned dy=0;dy<2;dy++)for(unsigned dx=0;dx<2;dx++)for(unsigned c=0;c<LATENT;c++)
            velocity[(c*side+2*y+dy)*side+2*col+dx]=an_float(row[(dy*2+dx)*LATENT+c]);
    }
    an_free(r,out);rc=0;
done:
    *weight_bytes+=pre.bytes_read+shard.bytes_read+panels.bytes_read;
    r->dit_panels=NULL;anime_model_close(&panels);
    anime_model_close(&pre);anime_model_close(&shard);r->model=NULL;free(time);
    return rc;
}

int anima_dit_step(AnRun *r,const char *dir,const float *latent,unsigned side,float sigma,
                   const AnImage *condition,float *velocity,uint64_t *weight_bytes)
{
    return dit_run(r,dir,latent,side,sigma,condition,velocity,weight_bytes,0,r->text_cache);
}
#ifdef ANIME_TNPU
int anima_compare_attention(AnRun *r,const char *dir,const float *latent,unsigned side,const AnImage *condition)
{
    uint64_t bytes=0;
    return dit_run(r,dir,latent,side,1.f,condition,NULL,&bytes,BENCH_ATTENTION,NULL);
}
int anima_compare_state(AnRun *r,const char *dir,const float *latent,unsigned side,const AnImage *condition)
{
    uint64_t bytes=0;
    return dit_run(r,dir,latent,side,1.f,condition,NULL,&bytes,BENCH_STATE,NULL);
}
int anima_compare_input(AnRun *r,const char *dir,const float *latent,unsigned side,const AnImage *condition)
{
    uint64_t bytes=0;
    return dit_run(r,dir,latent,side,1.f,condition,NULL,&bytes,BENCH_INPUT,NULL);
}
int anima_compare_dit(AnRun *r,const char *dir,const float *latent,unsigned side,const AnImage *condition)
{
    uint64_t bytes=0;
    return dit_run(r,dir,latent,side,1.f,condition,NULL,&bytes,BENCH_ALL,NULL);
}
#endif
