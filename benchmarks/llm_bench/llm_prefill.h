/* Layer-major, operator-major prompt processing shared by resident/paged engines.
 * Batch matmuls reuse unpacked weights across tokens; causal attention still
 * visits positions in order and preserves previously cached positions. */
#ifndef LLM_PREFILL_H
#define LLM_PREFILL_H
#include "flat_matmul.h"
#include "llm_profile.h"
#include "llm_alloc.h"
#include "llm_kv.h"
#ifdef LLM_TNPU_BACKEND
#include "llm_tnpu.h"
#endif
#include <math.h>
#include <stdio.h>
typedef struct {const uint8_t *data;uint32_t type,in,out;} lp_tensor;
typedef struct {
    uint32_t layers,d,ff,heads,kvheads,hd,ctx,vocab;
    float eps,rope;
    void *kv;float *last;
    int (*embed)(uint32_t,float *);
    int (*load)(uint32_t);
    int (*tensor)(const char *,lp_tensor *);
    int (*cancel)(void);
    uint32_t kv_fp16;float *kv_layer;
} lp_env;
static inline void lp_norm(const float *x,const float *w,float *y,uint32_t d,float eps)
{
    float ss=0;for(uint32_t i=0;i<d;++i)ss+=x[i]*x[i];
    float a=1/sqrtf(ss/d+eps);for(uint32_t i=0;i<d;++i)y[i]=x[i]*a*w[i];
}
static inline float *lp_kv(const lp_env *e,uint32_t l,uint32_t v,uint32_t p)
{return (e->kv_fp16?e->kv_layer:(float *)e->kv)+
    (((size_t)(e->kv_fp16?0:l)*2+v)*e->ctx+p)*e->kvheads*e->hd;}
static inline int lp_store(const lp_env *e,uint32_t l,uint32_t v,uint32_t p,const float *x)
{
    uint32_t n=e->kvheads*e->hd;size_t off=(((size_t)l*2+v)*e->ctx+p)*n;
    if(lk_store(e->kv,off,x,n,e->kv_fp16))return -1;
    if(e->kv_fp16)lk_expand(e->kv,off,lp_kv(e,l,v,p),n);
    return 0;
}
static inline int lp_get(const lp_env *e,uint32_t l,const char *suffix,lp_tensor *t)
{char name[48];snprintf(name,sizeof(name),"blk.%u.%s",(unsigned)l,suffix);return e->tensor(name,t);}
static inline int lp_mm(const lp_env *e,uint32_t l,const char *suffix,
                         const float *x,float *y,uint32_t n)
{
    lp_tensor t;if(lp_get(e,l,suffix,&t))return -1;
    uint64_t start=LP_TIME();
    int ret=0;
    /* Keep the active CPU/TNPU tile at 64 tokens while retaining this layer's
     * weights for the whole prompt. Token-outer order limits cache pressure. */
    for(uint32_t at=0;at<n;at+=64U) {
        uint32_t count=n-at;if(count>64U)count=64U;
        const float *tx=x+(size_t)at*t.in;float *ty=y+(size_t)at*t.out;
        ret=1;
#ifdef LLM_TNPU_BACKEND
        ret=chat_tnpu_matmul(t.type,t.data,tx,ty,t.in,t.out,count,e->cancel);
#endif
        if(ret==1)ret=fq_matmul(t.type,t.data,tx,ty,t.in,t.out,count,e->cancel);
        if(ret)break;
    }
    LP_MATRIX(start,t.in,t.out,n);return ret;
}
static inline uint32_t lp_run(const lp_env *e,const uint32_t *ids,uint32_t n,uint32_t pos0)
{
    uint32_t d=e->d,ff=e->ff,kd=e->kvheads*e->hd;
    if(!ids || !n || n>128 || !e->kv || !e->last || (e->kv_fp16 && !e->kv_layer) || pos0>e->ctx || n>e->ctx-pos0)return UINT32_MAX;
    for(uint32_t t=0;t<n;++t)if(ids[t]>=e->vocab)return UINT32_MAX;
    /* One allocation, freed on every exit. Resident callers cap at 64 tokens
     * (1.25 MiB); the paged engine permits 128 (2.81 MiB). Both fit its
     * reserved 20 MiB arena; allocation failure does not change the KV cache. */
    uint64_t nf=(uint64_t)n*(4ULL*d+2ULL*ff+2ULL*kd)+e->ctx+e->hd;
    if(nf>SIZE_MAX/sizeof(float))return UINT32_MAX;
    float *mem=llm_malloc((size_t)nf*sizeof(float));if(!mem)return UINT32_MAX;
    float *xs=mem,*hs=xs+n*d,*qs=hs+n*d,*as=qs+n*d;
    float *ks=as+n*d,*vs=ks+n*kd,*gs=vs+n*kd,*us=gs+n*ff;
    float *score=us+n*ff,*cs=score+e->ctx,*sn=cs+e->hd/2;
    uint32_t result=UINT32_MAX;
#define LP_CANCEL() do {if(e->cancel && e->cancel())goto done;} while(0)
    for(uint32_t t=0;t<n;++t) {LP_CANCEL();if(e->embed(ids[t],xs+t*d))goto done;}
    for(uint32_t l=0;l<e->layers;++l) {
        lp_tensor norm;
        LP_CANCEL();if(e->load && e->load(l))goto done;
        if(lp_get(e,l,"attn_norm.weight",&norm))goto done;
        for(uint32_t t=0;t<n;++t)lp_norm(xs+t*d,(const float *)(const void *)norm.data,hs+t*d,d,e->eps);
        if(lp_mm(e,l,"attn_q.weight",hs,qs,n) || lp_mm(e,l,"attn_k.weight",hs,ks,n) ||
           lp_mm(e,l,"attn_v.weight",hs,vs,n))goto done;
        if(e->kv_fp16)lk_expand_layer(e->kv,e->kv_layer,l,e->ctx,kd,pos0);
        for(uint32_t t=0;t<n;++t) {
            LP_CANCEL();uint32_t pos=pos0+t;
            for(uint32_t i=0;i<e->hd/2;++i) {
                float a=(float)pos/powf(e->rope,(float)(2*i)/(float)e->hd);
                cs[i]=cosf(a);sn[i]=sinf(a);
            }
            for(uint32_t k=0;k<2;++k) {
                float *v=k?ks+t*kd:qs+t*d;uint32_t heads=k?e->kvheads:e->heads;
                for(uint32_t h=0;h<heads;++h)for(uint32_t i=0;i<e->hd/2;++i) {
                    float *p=v+h*e->hd+2*i,a=p[0],b=p[1];
                    p[0]=a*cs[i]-b*sn[i];p[1]=a*sn[i]+b*cs[i];
                }
            }
            if(lp_store(e,l,0,pos,ks+t*kd) || lp_store(e,l,1,pos,vs+t*kd))goto done;
            for(uint32_t h=0;h<e->heads;++h) {
                uint32_t kh=h/(e->heads/e->kvheads);
                const float *q=qs+t*d+h*e->hd;float *a=as+t*d+h*e->hd;
                float max=-1e30f,sum=0;
                for(uint32_t p=0;p<=pos;++p) {
                    const float *k=lp_kv(e,l,0,p)+kh*e->hd;float dot=0;
                    for(uint32_t i=0;i<e->hd;++i)dot+=q[i]*k[i];
                    score[p]=dot/sqrtf((float)e->hd);if(score[p]>max)max=score[p];
                }
                for(uint32_t p=0;p<=pos;++p){score[p]=expf(score[p]-max);sum+=score[p];}
                for(uint32_t i=0;i<e->hd;++i)a[i]=0;
                for(uint32_t p=0;p<=pos;++p) {
                    const float *v=lp_kv(e,l,1,p)+kh*e->hd;float weight=score[p]/sum;
                    for(uint32_t i=0;i<e->hd;++i)a[i]+=weight*v[i];
                }
            }
        }
        if(lp_mm(e,l,"attn_output.weight",as,hs,n))goto done;
        for(uint32_t i=0;i<n*d;++i)xs[i]+=hs[i];
        if(lp_get(e,l,"ffn_norm.weight",&norm))goto done;
        for(uint32_t t=0;t<n;++t)lp_norm(xs+t*d,(const float *)(const void *)norm.data,hs+t*d,d,e->eps);
        if(lp_mm(e,l,"ffn_gate.weight",hs,gs,n) || lp_mm(e,l,"ffn_up.weight",hs,us,n))goto done;
        for(uint32_t i=0;i<n*ff;++i)gs[i]=(gs[i]>-30?gs[i]/(1+expf(-gs[i])):0)*us[i];
        if(lp_mm(e,l,"ffn_down.weight",gs,hs,n))goto done;
        for(uint32_t i=0;i<n*d;++i)xs[i]+=hs[i];
    }
    memcpy(e->last,xs+(n-1)*d,d*sizeof(float));result=0;
done:
    llm_free(mem);return result;
#undef LP_CANCEL
}
#endif
