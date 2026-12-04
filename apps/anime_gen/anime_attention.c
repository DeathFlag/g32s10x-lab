#include "anime_ops.h"
#ifdef ANIMA_PANEL_WORKER
#include "panel_worker.h"
#endif
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(ANIME_TNPU) || defined(ANIME_PANEL_HOST_CHECK)
#include <malloc.h>
#define ATTN_PANELS 1
#endif

/* More queries share each streamed K/V block. Key order and softmax update
 * boundaries are unchanged, so this reduces SD traffic without approximating it. */
enum { KEY=64 };
#ifdef ANIME_TNPU
#define CLOCK_IF(p) ((p)?an_conv_clock():0)
#define METER(p) an_meter_device(p)
#else
#define CLOCK_IF(p) ((void)(p),(uint64_t)0)
#define METER(p) ((void)(p),(uint64_t *)0)
#endif

static void key_value(const uint16_t *kh,const uint16_t *vh,unsigned m,unsigned c,unsigned h,
                      unsigned d,int8_t *ki,float *ks,int8_t *vi,float *vs,float *work)
{
    for(unsigned j=0;j<m;j++){
        an_unpack_half(kh+j*c+h*d,work,d);
        anime_quantize(work,ki+j*d,d,ks+j);
    }
    for(unsigned z=0;z<d;z++){
        for(unsigned j=0;j<m;j++)work[j]=an_float(vh[j*c+h*d+z]);
        anime_quantize(work,vi+z*m,m,vs+z);
    }
}

#ifdef ATTN_PANELS
static void pack_pair(uint8_t *pair,const int8_t *ki,const int8_t *vi,unsigned m,unsigned d,
                      unsigned keybytes,unsigned pairbytes)
{
    an_pack_weights(pair,ki,m,d);
    uint8_t *vp=pair+keybytes;
    for(unsigned row=0;row<d;row+=AN_PANEL_ROWS){
        unsigned rows=d-row<AN_PANEL_ROWS?d-row:AN_PANEL_ROWS;
        an_pack_weights(vp,vi+row*m,rows,m);
        vp+=an_panel_bytes(rows,m);
    }
    an_panel_clean(pair,pairbytes);
}
#endif

/* Online softmax over every key, including keys in later tiles. Only QUERY*KEY
 * scores are live. Both integer products have independent per-vector scales. */
static AnImage *attention_run(AnRun *r,const AnImage *q,const AnImage *k,const AnImage *v,
                              unsigned heads,unsigned zero_keys,AnImage *owned,AnPanelRead *ahead)
{
    if(!q || !k || !v || r->error)return NULL;
    unsigned c=q->channels, nq=q->height*q->width,nk=k->height*k->width;
    if(!heads || c%heads || k->channels!=c || v->channels!=c ||
       v->height*v->width!=nk){an_error(r,"attention shape");return NULL;}
    unsigned d=c/heads;
    AnAttentionTime *profile=r->attention_times?r->attention_times+(nk==nq?0:1):NULL;
    uint64_t entered=CLOCK_IF(profile);
#ifdef ANIME_TNPU
    unsigned score_before=r->attention_traffic.score_tiles,value_before=r->attention_traffic.value_tiles;
#endif
    int wide=r->sote || (c==2048 && heads==16) || (c==384 && heads==1);
    unsigned queries=wide?256:128;
    int (*multiply)(const int8_t *,const int8_t *,int32_t *,unsigned,unsigned,unsigned)=
        wide?anime_wide_gemm:anime_qgemm;
    /* Each query batch is copied before scoring and is never read again.
     * The distinct K and V maps remain live for all later query batches. */
    AnImage *out=owned && owned->refs==1 && owned->ram && owned!=k && owned!=v && !r->reference_dit
        ?an_keep(owned):an_new(r,q->height,q->width,c);
    uint16_t *qh=an_work_alloc(r,queries*c*2),*kh=an_work_alloc(r,KEY*c*2),*vh=an_work_alloc(r,KEY*c*2);
    int8_t *qi=an_work_alloc(r,queries*c),*ki=an_work_alloc(r,KEY*d),*vi=an_work_alloc(r,KEY*d);
    int8_t *probs=an_work_alloc(r,queries*KEY);
    float *qs=an_work_alloc(r,queries*heads*4),*vs=an_work_alloc(r,d*4),*acc=an_work_alloc(r,queries*c*4);
    float *oldmax=an_work_alloc(r,queries*heads*4),*denom=an_work_alloc(r,queries*heads*4);
    unsigned dot_cols=d>KEY?d:KEY;
    int32_t *dot=an_work_alloc(r,queries*dot_cols*4);
    float *work=an_work_alloc(r,(d>KEY?d:KEY)*4);
    float ks[KEY], ps[256];
    int8_t *cached=NULL;
    int native=0;
    size_t raw_bytes=(size_t)nk*c*2;
#ifdef ATTN_PANELS
    uint8_t **sets=NULL,*qpanel=NULL,*ppanel=NULL,*one_pair=NULL;
    unsigned kept=0;
    unsigned keybytes=an_panel_bytes(KEY,d);
    unsigned valuebytes=(d/AN_PANEL_ROWS)*an_panel_bytes(AN_PANEL_ROWS,KEY)
                       +an_panel_bytes(d%AN_PANEL_ROWS,KEY);
    unsigned pairbytes=keybytes+valuebytes,qbytes=queries*an_align64(d);
#endif
    float *cached_scales=NULL;
    unsigned blocks=(nk+KEY-1)/KEY;
    const size_t cache_limit=5U*1024*1024;
    if(!out || !qh || !kh || !vh || !qi || !ki || !vi || !probs || !qs ||
       !vs || !acc || !oldmax || !denom || !dot || !work)goto fail;
    /* Each query batch uses identical K/V quantizations, including the
     * compact last block. Keep the pairs when the activation budget allows. */
    int anima=((c==2048 && heads==16) || (c==384 && heads==1)) && !r->reference_dit;
    int within_budget=raw_bytes<=cache_limit;
#ifdef ATTN_PANELS
    /* At larger image sizes, keep a bounded prefix and pack later key
     * groups as they are consumed. All heads still attend to every key. */
    if(anima && nk%KEY==0 && d%8==0)within_budget=1;
#endif
    if(((r->sote && nq>queries) || (anima && nq>=64)) && within_budget){
        cached_scales=malloc(((size_t)nk*heads+blocks*c)*sizeof(float));
        if(cached_scales){
#ifdef ATTN_PANELS
            if(nk%KEY==0 && d%8==0 && ((nk==nq && d<=KEY) || anima)){
                sets=calloc(blocks,sizeof(*sets));
                qpanel=memalign(64,(size_t)heads*qbytes+queries*KEY);
                one_pair=memalign(64,pairbytes);
                if(sets && qpanel && one_pair){
                    native=1;ppanel=qpanel+(size_t)heads*qbytes;
                    /* Separate allocations can use holes between live Q/K/V
                     * features. The last unretained group shares one head
                     * buffer, so even zero retained groups can use the TNPU. */
                    size_t group_bytes=(size_t)heads*pairbytes;
                    while(kept<blocks && (kept+1)*group_bytes<=cache_limit){
                        sets[kept]=memalign(64,group_bytes);
                        if(!sets[kept])break;
                        kept++;
                    }
                }else{
                    free(sets);free(qpanel);free(one_pair);
                    sets=NULL;qpanel=NULL;one_pair=NULL;
                }
            }
#endif
            if(!native && raw_bytes<=cache_limit)cached=malloc(raw_bytes);
            if(!native && !cached){free(cached_scales);cached_scales=NULL;}
        }
    }
#if defined(ATTN_PANELS) && defined(ANIMA_PANEL_WORKER)
    /* Leave all attention scratch and its K/V cache first choice of RAM. */
    if(ahead && ahead->model){
        ahead->buffer=memalign(64,ahead->length);
        if(ahead->buffer)anima_panel_worker_start(r->panel_worker,ahead);
    }
#else
    (void)ahead;
#endif
    if(cached_scales)for(unsigned at=0;at<nk;at+=KEY){
#ifdef ATTN_PANELS
        if(native && at/KEY>=kept)break;
#endif
        unsigned m=nk-at<KEY?nk-at:KEY;
        if(an_read(r,k,at*c,m*c,kh) || an_read(r,v,at*c,m*c,vh))goto fail;
        for(unsigned h=0;h<heads;h++){
            int8_t *key=cached?cached+at*c+h*m*d:ki;
            int8_t *val=cached?key+nk*c:vi;
            key_value(kh,vh,m,c,h,d,key,cached_scales+at*heads+h*m,val,
                      cached_scales+nk*heads+(at/KEY)*c+h*d,work);
#ifdef ATTN_PANELS
            if(native){
                uint8_t *pair=sets[at/KEY]+(size_t)h*pairbytes;
                pack_pair(pair,ki,vi,m,d,keybytes,pairbytes);
            }
#endif
        }
    }
#ifdef ANIME_TNPU
    if(profile && !r->sote)
        printf("ANIMA attention cache nq=%u nk=%u head=%u layout=%s retained=%u/%u\n",nq,nk,d,
               native?"panels":cached?"quantized":"stream",kept,blocks);
#endif
    float inv=1.0f/sqrtf((float)d);
    for(unsigned first=0;first<nq;first+=queries) {
        unsigned n=nq-first<queries?nq-first:queries;
        unsigned acc_stride=c;
#ifdef ATTN_PANELS
        unsigned padded=(n+7U)&~7U,shape=an_mlp_shape(n);
        unsigned selection=0;
        if(native && !r->staged_attention){
            if(!r->sote && c==2048 && heads==16)selection=an_attention_output_mask();
#if defined(ANIME_TNPU) || defined(ANIME_SOTE_RAW_HOST_CHECK)
            if(r->sote && d==40 && heads==8 && nk==nq)selection=an_sote_attention_output_mask();
#endif
        }
        int direct_scores=(selection&shape)!=0,direct_values=(selection&(shape<<4))!=0;
        if(direct_values)acc_stride=d;
#endif
        if(an_read(r,q,first*c,n*c,qh))goto fail;
        memset(acc,0,n*c*4);memset(denom,0,n*heads*4);
        for(unsigned h=0;h<heads;h++)for(unsigned t=0;t<n;t++){
            an_unpack_half(qh+t*c+h*d,work,d);
            anime_quantize(work,qi+(h*n+t)*d,d,qs+h*n+t);
            oldmax[h*n+t]=zero_keys?0.0f:-INFINITY;
            denom[h*n+t]=(float)zero_keys;
        }
#ifdef ATTN_PANELS
        if(native)for(unsigned h=0;h<heads;h++){
            uint8_t *dest=qpanel+h*qbytes;
            an_pack_input_strip(dest,qi+(size_t)h*n*d,0,n,n,d);
            an_panel_clean(dest,((n+7)&~7U)*an_align64(d));
        }
#endif
        for(unsigned start=0;start<nk;start+=KEY) {
            unsigned m=nk-start<KEY?nk-start:KEY;
            int ready=cached_scales!=NULL;
#ifdef ATTN_PANELS
            if(native && start/KEY>=kept)ready=0;
#endif
            if(!ready && (an_read(r,k,start*c,m*c,kh) || an_read(r,v,start*c,m*c,vh)))goto fail;
            for(unsigned h=0;h<heads;h++) {
                float *head_acc=acc+(acc_stride==c?h*d:(size_t)h*n*d);
                const int8_t *key=ki,*value=vi;
                const float *key_scale=ks,*value_scale=vs;
                if(ready){
                    if(cached){key=cached+start*c+h*m*d;value=key+nk*c;}
                    key_scale=cached_scales+start*heads+h*m;
                    value_scale=cached_scales+nk*heads+(start/KEY)*c+h*d;
                }else key_value(kh,vh,m,c,h,d,ki,ks,vi,vs,work);
                uint64_t tick=CLOCK_IF(profile);
                uint64_t *previous=profile?METER(&profile->qk_device):NULL;
                int rc;
#ifdef ATTN_PANELS
                uint8_t *pair=native?(ready?sets[start/KEY]+(size_t)h*pairbytes:one_pair):NULL;
                if(pair && !ready)pack_pair(pair,ki,vi,m,d,keybytes,pairbytes);
                AnAttentionTile tile[2];
                int raw_scores=pair && direct_scores && !an_panel_attention_output(qpanel+h*qbytes,pair,n,m,d,tile);
                if(pair && !raw_scores)direct_scores=0;
                if(raw_scores){rc=0;r->attention_traffic.score_tiles++;r->attention_traffic.score_values+=(uint64_t)n*m;}
                else if(pair)rc=an_panel_dot(qpanel+h*qbytes,pair,dot,n,m,d,m);
                else
#endif
                    rc=multiply(qi+h*n*d,key,dot,n,m,d);
                if(rc && native){
                    if(an_read(r,k,start*c,m*c,kh) || an_read(r,v,start*c,m*c,vh)){
                        if(profile)(void)METER(previous);
                        goto fail;
                    }
                    key_value(kh,vh,m,c,h,d,ki,ks,vi,vs,work);
                    rc=multiply(qi+h*n*d,ki,dot,n,m,d);
                }
                if(profile){(void)METER(previous);uint64_t now=CLOCK_IF(profile);profile->qk+=now-tick;tick=now;}
                if(rc)goto fail;
                for(unsigned t=0;t<n;t++) {
                    unsigned ix=h*n+t;
                    float local=-INFINITY;
#ifdef ATTN_PANELS
                    if(raw_scores)local=an_attention_tile_scores(tile,t,padded,qs[ix],key_scale,inv,work);
                    else
#endif
                    local=an_attention_scores(dot+t*m,qs[ix],key_scale,inv,work,m);
                    float high=an_max(oldmax[ix],local);
                    float rescale=oldmax[ix]==high?1.f:an_exp(oldmax[ix]-high);
                    oldmax[ix]=high;
                    float sum=denom[ix]*rescale;
                    float *a=head_acc+(size_t)t*acc_stride;
                    if(rescale!=1.f)for(unsigned z=0;z<d;z++)a[z]*=rescale;
                    /* exp is monotone, so the largest probability is known before
                     * this pass. Preserve the original key order and FP32 sum. */
                    float peak=local==high?1.f:an_exp(local-high);
                    ps[t]=peak>0.f?peak/127.f:1.f;
                    float gain=1.f/ps[t];
                    if(isfinite(gain) && !r->reference_dit){
                        sum=an_softmax_codes(work,probs+t*m,m,high,gain,sum);
                    }else if(isfinite(gain)){
                        for(unsigned j=0;j<m;j++){
                            float v=an_exp(work[j]-high);
                            sum+=v;
                            probs[t*m+j]=an_probability_q8(v,gain);
                        }
                    }else{
                        for(unsigned j=0;j<m;j++){work[j]=an_exp(work[j]-high);sum+=work[j];}
                        anime_quantize(work,probs+t*m,m,ps+t);
                    }
                    denom[ix]=sum;
                }
                if(profile){uint64_t now=CLOCK_IF(profile);profile->softmax+=now-tick;tick=now;previous=METER(&profile->pv_device);}
#ifdef ATTN_PANELS
                int raw_values=0;
                if(pair){
                    an_pack_input_strip(ppanel,probs,0,n,n,m);
                    an_panel_clean(ppanel,((n+7)&~7U)*m);
                    raw_values=direct_values && !an_panel_attention_output(ppanel,pair+keybytes,n,d,m,tile);
                    if(!raw_values)direct_values=0;
                    rc=raw_values?0:an_panel_dot_groups(ppanel,pair+keybytes,dot,n,d,m,d,NULL);
                    if(rc && !an_read(r,k,start*c,m*c,kh) && !an_read(r,v,start*c,m*c,vh)){
                        key_value(kh,vh,m,c,h,d,ki,ks,vi,vs,work);
                        rc=multiply(probs,vi,dot,n,d,m);
                    }
                }else
#endif
                    rc=multiply(probs,value,dot,n,d,m);
                if(profile){(void)METER(previous);uint64_t now=CLOCK_IF(profile);profile->pv+=now-tick;tick=now;}
                if(rc)goto fail;
#ifdef ATTN_PANELS
                if(raw_values){
                    an_attention_tiles_accumulate(tile,d,head_acc,acc_stride,n,padded,ps,value_scale);
                    r->attention_traffic.value_tiles++;r->attention_traffic.value_products+=(uint64_t)n*d;
                }else
#endif
                for(unsigned t=0;t<n;t++)
                    an_accumulate_scaled(head_acc+(size_t)t*acc_stride,dot+t*d,ps[t],value_scale,d);
                if(profile)profile->mix+=CLOCK_IF(profile)-tick;
            }
        }
        for(unsigned t=0;t<n;t++)for(unsigned h=0;h<heads;h++) {
            float inverse=1.0f/denom[h*n+t];
            unsigned at=t*c+h*d;
            unsigned src=acc_stride==c?at:(h*n+t)*d;
            an_pack_scaled_half(acc+src,qh+at,d,inverse);
        }
        if(an_write(r,out,first*c,n*c,qh))goto fail;
    }
    goto done;
fail:
    an_error(r,"blocked full attention");an_free(r,out);out=NULL;
done:
#ifdef ANIME_TNPU
    if(profile && r->sote && d==40 && nk==nq)
        printf("SOTE direct attention n=%u qk=%u pv=%u\n",nq,
               r->attention_traffic.score_tiles-score_before,r->attention_traffic.value_tiles-value_before);
#endif
    if(profile){profile->total+=CLOCK_IF(profile)-entered;profile->calls++;}
    free(qh);free(kh);free(vh);free(qi);free(ki);free(vi);free(probs);
    free(qs);free(vs);free(acc);free(oldmax);free(denom);free(dot);free(work);free(cached);free(cached_scales);
#ifdef ATTN_PANELS
    for(unsigned i=0;i<kept;i++)free(sets[i]);
    free(sets);free(qpanel);free(one_pair);
#endif
    return out;
}

AnImage *an_attention_zero(AnRun *r,const AnImage *q,const AnImage *k,const AnImage *v,
                           unsigned heads,unsigned zero_keys)
{
    return attention_run(r,q,k,v,heads,zero_keys,NULL,NULL);
}

AnImage *an_attention_reuse_q(AnRun *r,AnImage *q,const AnImage *k,const AnImage *v,
                              unsigned heads,unsigned zero_keys)
{
    return attention_run(r,q,k,v,heads,zero_keys,q,NULL);
}

AnImage *an_attention_reuse_q_prefetch(AnRun *r,AnImage *q,const AnImage *k,const AnImage *v,
                                       unsigned heads,unsigned zero_keys,AnPanelRead *ahead)
{
    return attention_run(r,q,k,v,heads,zero_keys,q,ahead);
}

AnImage *an_attention(AnRun *r,const AnImage *q,const AnImage *k,const AnImage *v,unsigned heads)
{
    return attention_run(r,q,k,v,heads,0,NULL,NULL);
}
