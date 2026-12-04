#include "anime_math.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { TOK=77, HIDDEN=768, HEADS=12, HD=64, FF=3072 };

static int embed(AnimeModel *model,const char *name,unsigned id,float *out,int add)
{
    const AnimeWeight *w=anime_weight(model,name);
    int8_t bytes[HIDDEN];
    float scale;
    if(!w || w->type!=2 || w->dim[1]!=HIDDEN || id>=w->dim[0] ||
       anime_read(model,w->scales+4*id,&scale,4) ||
       anime_read(model,w->offset+HIDDEN*id,bytes,sizeof(bytes)))return -1;
    for(int k=0;k<HIDDEN;k++)out[k]=(add ? out[k] : 0)+bytes[k]*scale;
    return 0;
}

static void causal_attention(const float *q,const float *k,const float *v,float *out)
{
    for(int t=0;t<TOK;t++)for(int head=0;head<HEADS;head++) {
        const float *query=q+t*HIDDEN+head*HD;
        float scores[TOK],high=-INFINITY,sum=0;
        for(int j=0;j<=t;j++) {
            const float *key=k+j*HIDDEN+head*HD;
            float dot=0;
            for(int d=0;d<HD;d++)dot+=query[d]*key[d];
            scores[j]=dot*.125f;
            high=fmaxf(high,scores[j]);
        }
        float *y=out+t*HIDDEN+head*HD;
        memset(y,0,HD*sizeof(*y));
        for(int j=0;j<=t;j++) {
            float a=expf(scores[j]-high);
            sum+=a;
            const float *value=v+j*HIDDEN+head*HD;
            for(int d=0;d<HD;d++)y[d]+=a*value[d];
        }
        for(int d=0;d<HD;d++)y[d]/=sum;
    }
}

int anime_clip(AnimeModel *model,const uint16_t ids[TOK],float *condition)
{
    enum { count=TOK*HIDDEN };
    float *storage=malloc((size_t)(count*5+TOK*FF)*sizeof(float));
    int ret=-1;
    if(!storage)return -1;
    float *norm=storage,*q=norm+count,*k=q+count,*v=k+count,*z=v+count,*ff=z+count;
    for(int t=0;t<TOK;t++) {
        float *x=condition+t*HIDDEN;
        if(embed(model,"text_model.embeddings.token_embedding.weight",ids[t],x,0) ||
           embed(model,"text_model.embeddings.position_embedding.weight",t,x,1))goto done;
    }
    for(int layer=0;layer<12;layer++) {
        char prefix[112],name[144];
        snprintf(prefix,sizeof(prefix),"text_model.encoder.layers.%d",layer);
#define FIELD(f) (snprintf(name,sizeof(name),"%s.%s",prefix,f),name)
        if(anime_layernorm(model,FIELD("layer_norm1"),condition,norm,TOK,HIDDEN,1e-5f) ||
           anime_linear(model,FIELD("self_attn.q_proj"),norm,q,TOK,HIDDEN,HIDDEN) ||
           anime_linear(model,FIELD("self_attn.k_proj"),norm,k,TOK,HIDDEN,HIDDEN) ||
           anime_linear(model,FIELD("self_attn.v_proj"),norm,v,TOK,HIDDEN,HIDDEN))goto done;
        causal_attention(q,k,v,z);
        if(anime_linear(model,FIELD("self_attn.out_proj"),z,norm,TOK,HIDDEN,HIDDEN))goto done;
        for(int i=0;i<count;i++)condition[i]+=norm[i];
        if(anime_layernorm(model,FIELD("layer_norm2"),condition,norm,TOK,HIDDEN,1e-5f) ||
           anime_linear(model,FIELD("mlp.fc1"),norm,ff,TOK,HIDDEN,FF))goto done;
        for(int i=0;i<TOK*FF;i++)ff[i]/=1.0f+expf(-1.702f*ff[i]);
        if(anime_linear(model,FIELD("mlp.fc2"),ff,norm,TOK,FF,HIDDEN))goto done;
        for(int i=0;i<count;i++)condition[i]+=norm[i];
#undef FIELD
    }
    ret=anime_layernorm(model,"text_model.final_layer_norm",condition,condition,TOK,HIDDEN,1e-5f);
done:
    free(storage);
    return ret;
}
