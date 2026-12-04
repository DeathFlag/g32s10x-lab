#include "text.h"
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { WIDTH=ANIMA_TEXT_WIDTH };

static void child(char *name,size_t capacity,const char *parent,const char *leaf)
{
    snprintf(name,capacity,"%s.%s",parent,leaf);
}

static inline float expand_bf16(uint16_t value)
{
    uint32_t bits=(uint32_t)value<<16;
    float result;
    __builtin_memcpy(&result,&bits,sizeof(result));
    return result;
}

enum { TEXT_ROWS=8 };
static inline void stock_rows(const uint16_t *source,float *panel,const float *x,float *y,
                              unsigned n,unsigned positions,unsigned depth,unsigned rows,const float *offset)
{
    for(unsigned k=0;k<depth;k++) {
        float *dest=panel+(size_t)k*TEXT_ROWS;
        for(unsigned j=0;j<n;j++)dest[j]=expand_bf16(source[(size_t)j*depth+k]);
        for(unsigned j=n;j<TEXT_ROWS;j++)dest[j]=0.0f;
    }
    for(unsigned pos=0;pos<positions;pos++) {
        const float *input=x+(size_t)pos*depth;
        float sum[TEXT_ROWS]={0};
        for(unsigned k=0;k<depth;k++) {
            const float *w=panel+(size_t)k*TEXT_ROWS;
            for(unsigned j=0;j<TEXT_ROWS;j++)sum[j]+=input[k]*w[j];
        }
        for(unsigned j=0;j<n;j++)y[(size_t)pos*rows+j]=sum[j]+offset[j];
    }
}

#if defined(__riscv_xingenicaie) || defined(ANIMA_PAIR_EMULATE)
#define ANIMA_PAIR_KERNEL 1
#include "text_pair.h"
#endif

/* Text is encoded once per picture. Stream original BF16 weights eight rows
 * at a time, then accumulate all text positions in FP32 on the CPU. */
static int text_linear(AnimeModel *m,const char *name,const float *x,float *y,
                       unsigned positions,unsigned depth,unsigned rows)
{
    char key[136];
    child(key,sizeof(key),name,"weight");
    const AnimeWeight *weight=anime_weight(m,key);
    if(!weight || weight->type!=ANIME_BF16 || m->bf16_int8)
        return anime_linear(m,name,x,y,positions,depth,rows);
    if(weight->dim[0]!=rows || weight->dim[1]!=depth)return -1;
    child(key,sizeof(key),name,"bias");
    const AnimeWeight *bias=anime_weight(m,key);
    if(bias && (bias->type!=ANIME_F32 || bias->bytes!=rows*sizeof(float)))return -1;

    uint16_t *source=malloc((size_t)TEXT_ROWS*depth*sizeof(*source));
    float *panel=malloc((size_t)TEXT_ROWS*depth*sizeof(*panel));
    int rc=-1;
    if(!source || !panel)goto done;
#ifdef ANIMA_PAIR_KERNEL
    unsigned selected=text_plan(positions,depth,rows);
#endif
    for(unsigned row=0;row<rows;row+=TEXT_ROWS) {
        unsigned n=rows-row<TEXT_ROWS ? rows-row : TEXT_ROWS;
        float offset[TEXT_ROWS]={0};
        if(anime_read(m,weight->offset+row*depth*2,source,(size_t)n*depth*2) ||
           (bias && anime_read(m,bias->offset+row*4,offset,n*4)))goto done;
#ifdef ANIMA_PAIR_KERNEL
        if(n==TEXT_ROWS && selected!=ANIMA_TEXT_STOCK){
            if(selected==ANIMA_TEXT_AUTO){
                selected=measure_rows(source,panel,x,y+row,positions,depth,rows,offset);
            }else paired_rows(source,panel,x,y+row,positions,depth,rows,offset);
            if(!row && selected==ANIMA_TEXT_PAIRED)paired_matrices++;
            continue;
        }
#endif
        stock_rows(source,panel,x,y+row,n,positions,depth,rows,offset);
    }
    rc=0;
done:
    free(source);free(panel);return rc;
}

static int project(AnimeModel *m,const char *parent,const char *leaf,const float *x,
                   float *y,unsigned positions,unsigned depth,unsigned rows)
{
    char name[120];
    child(name,sizeof(name),parent,leaf);
    return text_linear(m,name,x,y,positions,depth,rows);
}

static int rms(AnimeModel *m,const char *name,const float *x,float *out,
               unsigned rows,unsigned width)
{
    float *scale=malloc(width*sizeof(*scale));
    if(!scale || anime_vector(m,name,scale,width)){free(scale);return -1;}
    for(unsigned r=0;r<rows;r++) {
        const float *a=x+(size_t)r*width;
        float *b=out+(size_t)r*width,sum=0;
        for(unsigned c=0;c<width;c++)sum+=a[c]*a[c];
        float norm=1.0f/sqrtf(sum/width+1e-6f);
        for(unsigned c=0;c<width;c++)b[c]=a[c]*norm*scale[c];
    }
    free(scale);
    return 0;
}

static int norm(AnimeModel *m,const char *parent,const char *leaf,const float *x,float *out,
                unsigned rows,unsigned width)
{
    char name[128];
    child(name,sizeof(name),parent,leaf);
    return rms(m,name,x,out,rows,width);
}

static int embed(AnimeModel *m,const char *name,const uint32_t *ids,unsigned count,float *out)
{
    const AnimeWeight *w=anime_weight(m,name);
    union { int8_t q8[WIDTH]; uint16_t bf16[WIDTH]; } row;
    if(!w || w->ndim!=2 || (w->type!=ANIME_Q8 && w->type!=ANIME_BF16) || w->dim[1]!=WIDTH)return -1;
    for(unsigned p=0;p<count;p++) {
        if(ids[p]>=w->dim[0])return -1;
        float *dst=out+(size_t)p*WIDTH;
        float scale;
        if(w->type==ANIME_BF16) {
            if(anime_read(m,w->offset+ids[p]*WIDTH*2,row.bf16,sizeof(row.bf16)))return -1;
            if(!m->bf16_int8){
                for(unsigned c=0;c<WIDTH;c++)dst[c]=expand_bf16(row.bf16[c]);
                continue;
            }
            if(anime_bf16_int8_row(m->bf16_int8,row.bf16,row.q8,WIDTH,&scale))return -1;
        }else if(anime_read(m,w->scales+ids[p]*4,&scale,4) ||
                 anime_read(m,w->offset+ids[p]*WIDTH,row.q8,WIDTH))return -1;
        for(unsigned c=0;c<WIDTH;c++)dst[c]=row.q8[c]*scale;
    }
    return 0;
}

static void rotary(float *x,unsigned positions,unsigned heads,unsigned width,float theta)
{
    unsigned half=width/2;
    for(unsigned c=0;c<half;c++) {
        float freq=powf(theta,-(float)c/half);
        for(unsigned p=1;p<positions;p++) {
            float cs=cosf(p*freq),sn=sinf(p*freq);
            for(unsigned h=0;h<heads;h++) {
                float *v=x+((size_t)p*heads+h)*width;
                float a=v[c],b=v[c+half];
                v[c]=a*cs-b*sn;
                v[c+half]=b*cs+a*sn;
            }
        }
    }
}

/* The query and output share storage. Each query is consumed before its
 * attention output overwrites it. A single score row fits on the stack. */
static void attend(float *q,const float *k,const float *v,unsigned nq,unsigned nk,
                   unsigned qheads,unsigned kvheads,unsigned width,int causal)
{
    float scale=1.0f/sqrtf((float)width);
    for(unsigned p=0;p<nq;p++)for(unsigned h=0;h<qheads;h++) {
        float scores[ANIMA_PROMPT_LIMIT],peak=-FLT_MAX,total=0;
        float *query=q+((size_t)p*qheads+h)*width;
        unsigned kh=h/(qheads/kvheads);
        unsigned end=causal?p+1:nk;
        for(unsigned j=0;j<end;j++) {
            const float *key=k+((size_t)j*kvheads+kh)*width;
            float dot=0;
            for(unsigned c=0;c<width;c++)dot+=query[c]*key[c];
            scores[j]=dot*scale;
            if(scores[j]>peak)peak=scores[j];
        }
        for(unsigned j=0;j<end;j++){scores[j]=expf(scores[j]-peak);total+=scores[j];}
        memset(query,0,width*sizeof(*query));
        for(unsigned j=0;j<end;j++) {
            const float *value=v+((size_t)j*kvheads+kh)*width;
            float w=scores[j]/total;
            for(unsigned c=0;c<width;c++)query[c]+=w*value[c];
        }
    }
}

static void add(float *dst,const float *src,size_t n)
{
    for(size_t i=0;i<n;i++)dst[i]+=src[i];
}

static int text_attention(AnimeModel *m,const char *parent,const float *x,float *out,
                          unsigned nq,const float *context,unsigned nk,int qwen)
{
    unsigned width=qwen?128:64,qheads=16,kvheads=qwen?8:16;
    unsigned qdim=qheads*width,kdim=kvheads*width;
    float *q=malloc((size_t)nq*qdim*4),*k=malloc((size_t)nk*kdim*4);
    float *v=malloc((size_t)nk*kdim*4);
    int rc=-1;
    if(!q || !k || !v ||
       project(m,parent,"q_proj",x,q,nq,WIDTH,qdim) ||
       project(m,parent,"k_proj",context,k,nk,WIDTH,kdim) ||
       project(m,parent,"v_proj",context,v,nk,WIDTH,kdim) ||
       norm(m,parent,"q_norm.weight",q,q,nq*qheads,width) ||
       norm(m,parent,"k_norm.weight",k,k,nk*kvheads,width))goto done;
    rotary(q,nq,qheads,width,qwen?1000000.0f:10000.0f);
    rotary(k,nk,kvheads,width,qwen?1000000.0f:10000.0f);
    attend(q,k,v,nq,nk,qheads,kvheads,width,qwen);
    rc=project(m,parent,"o_proj",q,out,nq,qdim,WIDTH);
done:
    free(q);free(k);free(v);
    return rc;
}

int anima_qwen(AnimeModel *m,const uint32_t *ids,unsigned count,float *x)
{
    if(!count || count>ANIMA_PROMPT_LIMIT || embed(m,"embed_tokens.weight",ids,count,x))return -1;
    size_t n=(size_t)count*WIDTH,ff=(size_t)count*3072;
    float *h=malloc(n*4),*branch=malloc(n*4),*gate=malloc(ff*4),*up=malloc(ff*4);
    int rc=-1;
    if(!h || !branch || !gate || !up)goto done;
    for(unsigned i=0;i<28;i++) {
        char block[48],attn[72];
        snprintf(block,sizeof(block),"layers.%u",i);
        child(attn,sizeof(attn),block,"self_attn");
        if(norm(m,block,"input_layernorm.weight",x,h,count,WIDTH) ||
           text_attention(m,attn,h,branch,count,h,count,1))goto done;
        add(x,branch,n);
        if(norm(m,block,"post_attention_layernorm.weight",x,h,count,WIDTH) ||
           project(m,block,"mlp.gate_proj",h,gate,count,WIDTH,3072) ||
           project(m,block,"mlp.up_proj",h,up,count,WIDTH,3072))goto done;
        for(size_t j=0;j<ff;j++)gate[j]=up[j]*(gate[j]/(1.0f+expf(-gate[j])));
        if(project(m,block,"mlp.down_proj",gate,branch,count,3072,WIDTH))goto done;
        add(x,branch,n);
    }
    rc=rms(m,"norm.weight",x,x,count,WIDTH);
done:
    free(h);free(branch);free(gate);free(up);
    return rc;
}

int anima_adapter(AnimeModel *m,const float *source,unsigned ns,const uint32_t *ids,
                  unsigned count,float *x)
{
    if(!ns || ns>ANIMA_PROMPT_LIMIT || !count || count>ANIMA_PROMPT_LIMIT ||
       embed(m,"embed.weight",ids,count,x))return -1;
    size_t n=(size_t)count*WIDTH,ff=(size_t)count*4096;
    float *h=malloc(n*4),*branch=malloc(n*4),*mlp=malloc(ff*4);
    int rc=-1;
    if(!h || !branch || !mlp)goto done;
    for(unsigned i=0;i<6;i++) {
        char block[48],attn[72];
        snprintf(block,sizeof(block),"blocks.%u",i);
        child(attn,sizeof(attn),block,"self_attn");
        if(norm(m,block,"norm_self_attn.weight",x,h,count,WIDTH) ||
           text_attention(m,attn,h,branch,count,h,count,0))goto done;
        add(x,branch,n);
        child(attn,sizeof(attn),block,"cross_attn");
        if(norm(m,block,"norm_cross_attn.weight",x,h,count,WIDTH) ||
           text_attention(m,attn,h,branch,count,source,ns,0))goto done;
        add(x,branch,n);
        if(norm(m,block,"norm_mlp.weight",x,h,count,WIDTH) ||
           project(m,block,"mlp.0",h,mlp,count,WIDTH,4096))goto done;
        for(size_t j=0;j<ff;j++)mlp[j]*=0.5f*(1.0f+erff(0.70710678118655f*mlp[j]));
        if(project(m,block,"mlp.2",mlp,branch,count,4096,WIDTH))goto done;
        add(x,branch,n);
    }
    if(text_linear(m,"out_proj",x,h,count,WIDTH,WIDTH))goto done;
    rc=rms(m,"norm.weight",h,x,count,WIDTH);
done:
    free(h);free(branch);free(mlp);
    return rc;
}
