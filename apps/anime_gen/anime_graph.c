#include "anime_graph.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static const char *field(char name[150],const char *prefix,const char *leaf)
{
    snprintf(name,150,"%s.%s",prefix,leaf);
    return name;
}

/* Helpers ending in _take consume their input reference. Skip tensors use a
 * separate retained reference, so a failed stage can always release the run. */
static AnImage *conv_take(AnRun *r,const char *name,AnImage *x,int stride,int pad,int geglu)
{
    AnImage *y=an_conv(r,name,x,stride,pad,geglu);
    an_free(r,x);return y;
}

static AnImage *up_take(AnRun *r,const char *name,AnImage *x)
{
    AnImage *y=an_upconv(r,name,x);
    an_free(r,x);
    return y;
}

static AnImage *sum_take(AnRun *r,AnImage *result,AnImage *residual)
{
    an_add(r,result,residual,NULL);
    an_free(r,residual);
    return result;
}

static AnImage *resnet(AnRun *r,const char *prefix,AnImage *x,const float *time,float eps,int following_norm)
{
    if(!x || r->error)return NULL;
    char name[150],conv[150];
    AnGroupMoments *moments=r->group_moments;
    if(moments)moments->collect=1;
    AnImage *y=an_norm_conv_take(r,field(name,prefix,"norm1"),field(conv,prefix,"conv1"),an_keep(x),NULL,eps);
    if(moments)moments->collect=0;
    if(!y)return NULL;
    AnImage *skip=x;
    if(x->channels!=y->channels)skip=conv_take(r,field(name,prefix,"conv_shortcut"),x,1,0,0);
    if(time) {
        float *bias=malloc(y->channels*sizeof(float));
        if(!bias || anime_linear(r->model,field(name,prefix,"time_emb_proj"),
                                 time,bias,1,1280,y->channels)) an_error(r,prefix);
        if(!r->error)an_add(r,y,NULL,bias);
        free(bias);
    }
    if(moments)moments->collect=following_norm;
    AnImage *z=an_norm_conv_take(r,field(name,prefix,"norm2"),field(conv,prefix,"conv2"),y,skip,eps);
    if(moments)moments->collect=0;
    an_free(r,skip);return z;
}

static AnImage *attn_project(AnRun *r,const char *prefix,AnImage *norm,const AnImage *context,
                             unsigned heads)
{
    char name[150];
    const AnImage *source=context?context:norm;
    AnImage *q=an_conv(r,field(name,prefix,"to_q"),norm,1,0,0);
    SoteTextProjections *cache=r->sote_text;
    const AnimeWeight *projection=NULL;
    SoteTextPair *saved=NULL;
    if(cache && context && cache->text==context){
        projection=anime_weight(r->model,field(name,prefix,"to_k.weight"));
        for(unsigned i=0;i<cache->count;i++)if(cache->pairs[i].projection==projection){
            saved=&cache->pairs[i];
            break;
        }
    }
    AnImage *k=saved?an_try_load_spilled(r,saved->key):NULL;
    AnImage *v=saved?an_try_load_spilled(r,saved->value):NULL;
    if(saved)cache->reused+=(k!=NULL)+(v!=NULL);
    if(!k)k=an_conv(r,field(name,prefix,"to_k"),source,1,0,0);
    if(!v)v=an_conv(r,field(name,prefix,"to_v"),source,1,0,0);
    an_free(r,norm);
    AnImage *mixed=an_attention(r,q,k,v,heads);
    if(projection && !saved && mixed && !r->error &&
       cache->count<sizeof(cache->pairs)/sizeof(cache->pairs[0]) &&
       !an_try_spill(r,k) && !an_try_spill(r,v)){
        cache->pairs[cache->count++]=(SoteTextPair){projection,an_keep(k),an_keep(v)};
    }
    an_free(r,q);an_free(r,k);an_free(r,v);
    return conv_take(r,field(name,prefix,"to_out.0"),mixed,1,0,0);
}

static AnImage *transformer(AnRun *r,const char *prefix,AnImage *image,const AnImage *condition)
{
    char name[150],block[110];
    snprintf(block,sizeof(block),"%s.transformer_blocks.0",prefix);
    AnImage *z=an_norm(r,field(name,prefix,"norm"),image,32,1e-6f,0);
    z=conv_take(r,field(name,prefix,"proj_in"),z,1,0,0);
    AnImage *a=an_norm(r,field(name,block,"norm1"),z,0,1e-5f,0);
    a=attn_project(r,field(name,block,"attn1"),a,NULL,8);
    z=sum_take(r,a,z);
    a=an_norm(r,field(name,block,"norm2"),z,0,1e-5f,0);
    a=attn_project(r,field(name,block,"attn2"),a,condition,8);
    z=sum_take(r,a,z);
    a=an_norm(r,field(name,block,"norm3"),z,0,1e-5f,0);
    a=conv_take(r,field(name,block,"ff.net.0.proj"),a,1,0,1);
    a=conv_take(r,field(name,block,"ff.net.2"),a,1,0,0);
    z=sum_take(r,a,z);
    z=conv_take(r,field(name,prefix,"proj_out"),z,1,0,0);
    return sum_take(r,z,image);
}

static int time_vector(AnRun *r,unsigned t,float *out)
{
    float initial[320],hidden[1280];
    for(int i=0;i<160;i++) {
        float a=t*expf(-9.21034037197618f*i/160.0f);
        initial[i]=cosf(a);initial[i+160]=sinf(a);
    }
    if(anime_linear(r->model,"time_embedding.linear_1",initial,hidden,1,320,1280))return -1;
    for(int i=0;i<1280;i++)hidden[i]/=1.0f+expf(-hidden[i]);
    if(anime_linear(r->model,"time_embedding.linear_2",hidden,out,1,1280,1280))return -1;
    /* Every resnet applies SiLU to the same time embedding before its projection. */
    for(int i=0;i<1280;i++)out[i]/=1.0f+expf(-out[i]);
    return 0;
}

static void save_skip(AnRun *r,AnImage **stack,int *count,AnImage *x)
{
    if(!x || r->error)return;
    if(*count>=12){an_error(r,"skip stack overflow");return;}
    stack[(*count)++]=an_keep(x);
    if(x->bytes>=512*1024)an_spill(r,x);
}

#ifdef ANIME_TNPU
static void report_outer(const char *stage,uint64_t start,const AnConvTime *conv,const AnAttentionTime a[2])
{
    printf("ANIME profile %s ms=%lu conv_read=%lu prepare=%lu pack=%lu device=%lu accumulate=%lu write=%lu jobs=%u\n",
           stage,(unsigned long)((an_conv_clock()-start)/1000),(unsigned long)(conv->read/1000),
           (unsigned long)(conv->prepare/1000),(unsigned long)(conv->pack/1000),(unsigned long)(conv->device/1000),
           (unsigned long)(conv->accumulate/1000),(unsigned long)(conv->write/1000),conv->jobs);
    for(unsigned i=0;i<2;i++){
        const AnAttentionTime *p=a+i;
        if(!p->calls)continue;
        printf("ANIME profile %s %s calls=%u ms=%lu qk=%lu qk_device=%lu pv=%lu pv_device=%lu softmax=%lu mix=%lu other=%lu\n",
               stage,i?"cross":"self",p->calls,(unsigned long)(p->total/1000),(unsigned long)(p->qk/1000),
               (unsigned long)(p->qk_device/1000),(unsigned long)(p->pv/1000),(unsigned long)(p->pv_device/1000),
               (unsigned long)(p->softmax/1000),(unsigned long)(p->mix/1000),
               (unsigned long)((p->total-p->qk-p->pv-p->softmax-p->mix)/1000));
    }
}
#define OUTER_BEGIN(enabled) \
    AnConvTime ct={0},*saved_ct=r->timing; AnAttentionTime at[2]={{0}},*saved_at=r->attention_times; \
    uint64_t started=0; if(enabled){r->timing=&ct;r->attention_times=at;started=an_conv_clock();}
#define OUTER_END(stage) do { if(started){r->timing=saved_ct;r->attention_times=saved_at;report_outer(stage,started,&ct,at);} } while(0)
#else
#define OUTER_BEGIN(enabled) ((void)0)
#define OUTER_END(stage) ((void)0)
#endif

static AnImage *sd_unet(AnRun *r,AnImage *latent,const AnImage *text,unsigned timestep,int sdxs)
{
    char name[100];
    AnImage *skip[12];
    int count=0;
    const int blocks=sdxs?3:4, layers=sdxs?1:2;
    float *time=malloc(1280*sizeof(float));
    if(!time || time_vector(r,timestep,time)){an_error(r,"time embedding");free(time);return NULL;}
    AnImage *x=conv_take(r,"conv_in",latent,1,1,0);
    save_skip(r,skip,&count,x);
    for(int block=0;block<blocks && !r->error;block++) {
        if(r->progress){snprintf(name,sizeof(name),"U-Net down %d/%d",block+1,blocks);r->progress(r->user,name);}
        OUTER_BEGIN(r->profile_outer && block==0);
        for(int layer=0;layer<layers && !r->error;layer++) {
            snprintf(name,sizeof(name),"down_blocks.%d.resnets.%d",block,layer);
            x=resnet(r,name,x,time,1e-5f,0);
            if(sdxs?block>0:block<3) {
                snprintf(name,sizeof(name),"down_blocks.%d.attentions.%d",block,layer);
                x=transformer(r,name,x,text);
            }
            save_skip(r,skip,&count,x);
        }
        if(block+1<blocks) {
            snprintf(name,sizeof(name),"down_blocks.%d.downsamplers.0.conv",block);
            x=conv_take(r,name,x,2,1,0);save_skip(r,skip,&count,x);
        }
        OUTER_END("down1");
    }
    if(!sdxs){
        x=resnet(r,"mid_block.resnets.0",x,time,1e-5f,0);
        x=transformer(r,"mid_block.attentions.0",x,text);
        x=resnet(r,"mid_block.resnets.1",x,time,1e-5f,0);
    }
    for(int block=0;block<blocks && !r->error;block++) {
        if(r->progress){snprintf(name,sizeof(name),"U-Net up %d/%d",block+1,blocks);r->progress(r->user,name);}
        OUTER_BEGIN(r->profile_outer && block+1==blocks);
        for(int layer=0;layer<=layers && !r->error;layer++) {
            if(!count){an_error(r,"skip stack underflow");break;}
            AnImage *saved=skip[--count], *joined=an_concat(r,x,saved);
            an_free(r,x);an_free(r,saved);
            snprintf(name,sizeof(name),"up_blocks.%d.resnets.%d",block,layer);
            x=resnet(r,name,joined,time,1e-5f,0);
            if(sdxs?block+1<blocks:block>0) {
                snprintf(name,sizeof(name),"up_blocks.%d.attentions.%d",block,layer);
                x=transformer(r,name,x,text);
            }
        }
        if(block+1<blocks) {
            snprintf(name,sizeof(name),"up_blocks.%d.upsamplers.0.conv",block);
            x=up_take(r,name,x);
        }
        OUTER_END("up4");
    }
    free(time);
    if(count && !r->error){an_error(r,"unused U-Net skip");return NULL;}
    return an_norm_conv_take(r,"conv_norm_out","conv_out",x,NULL,1e-5f);
}

AnImage *an_unet(AnRun *r,AnImage *latent,const AnImage *text,unsigned timestep)
{
    return sd_unet(r,latent,text,timestep,0);
}

AnImage *an_sdxs_unet(AnRun *r,AnImage *latent,const AnImage *text)
{
    return sd_unet(r,latent,text,999,1);
}

AnImage *an_vae(AnRun *r,AnImage *latent)
{
    char name[100];
    AnImage *x=conv_take(r,"post_quant_conv",latent,1,0,0);
    x=conv_take(r,"decoder.conv_in",x,1,1,0);
    x=resnet(r,"decoder.mid_block.resnets.0",x,NULL,1e-6f,0);
    AnImage *norm=an_norm(r,"decoder.mid_block.attentions.0.group_norm",x,32,1e-6f,0);
    AnImage *att=attn_project(r,"decoder.mid_block.attentions.0",norm,NULL,1);
    x=sum_take(r,att,x);
    x=resnet(r,"decoder.mid_block.resnets.1",x,NULL,1e-6f,0);
    AnGroupMoments moments={0};
    if(r->sote && !r->legacy_conv)r->group_moments=&moments;
    for(int block=0;block<4 && !r->error;block++) {
        if(r->progress){snprintf(name,sizeof(name),"VAE up %d/4",block+1);r->progress(r->user,name);}
        OUTER_BEGIN(r->profile_outer);
        for(int layer=0;layer<3 && !r->error;layer++){
            snprintf(name,sizeof(name),"decoder.up_blocks.%d.resnets.%d",block,layer);
            x=resnet(r,name,x,NULL,1e-6f,layer<2 || block==3);
        }
        if(block<3){
            snprintf(name,sizeof(name),"decoder.up_blocks.%d.upsamplers.0.conv",block);
            moments.collect=1;
            x=up_take(r,name,x);
            moments.collect=0;
        }
        OUTER_END(block==0?"vae1":block==1?"vae2":block==2?"vae3":"vae4");
    }
    x=an_norm_conv_take(r,"decoder.conv_norm_out","decoder.conv_out",x,NULL,1e-6f);
    if(moments.fresh_prefixes)printf("SOTE VAE prefixes=%u native_expand_used=%u\n",
                                    moments.fresh_prefixes,an_native_expand_usage());
    r->group_moments=NULL;
    if(moments.hits)printf("SOTE VAE group moments hits=%u saved_read_bytes=%llu\n",
                           moments.hits,(unsigned long long)moments.reused_bytes);
    return x;
}
