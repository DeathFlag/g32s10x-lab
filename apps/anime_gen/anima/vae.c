#include "vae.h"
#include "anime_graph.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static AnImage *normalized_conv(AnRun *r,const char *norm,const char *conv,const AnImage *x,
                                int padding,int activate)
{
    if(!x || r->error)return NULL;
    float *gamma=malloc(x->channels*sizeof(*gamma));
    if(!gamma || anime_vector(r->model,norm,gamma,x->channels)) {
        free(gamma);an_error(r,norm);return NULL;
    }
    AnImage *out=an_vae_conv(r,conv,x,padding,gamma,activate,1);
    free(gamma);return out;
}

static AnImage *consume_conv(AnRun *r,const char *name,AnImage *x,unsigned padding)
{
    AnImage *y=an_vae_conv(r,name,x,(int)padding,NULL,0,1);
    an_free(r,x);return y;
}

static AnImage *resblock(AnRun *r,const char *prefix,AnImage *x)
{
    if(!x || r->error)return NULL;
    char name[112],norm[112];
    snprintf(norm,sizeof(norm),"%s.residual.0.gamma",prefix);
    snprintf(name,sizeof(name),"%s.residual.2",prefix);
    AnImage *a=normalized_conv(r,norm,name,x,1,1);
    snprintf(norm,sizeof(norm),"%s.residual.3.gamma",prefix);
    snprintf(name,sizeof(name),"%s.residual.6",prefix);
    AnImage *b=normalized_conv(r,norm,name,a,1,1);an_free(r,a);
    if(!b)return NULL;
    if(x->channels!=b->channels) {
        snprintf(name,sizeof(name),"%s.shortcut",prefix);
        x=consume_conv(r,name,x,0);
    }
    if(an_add(r,b,x,NULL)){an_error(r,prefix);return NULL;}
    an_free(r,x);return b;
}

static AnImage *spatial_attention(AnRun *r,AnImage *x)
{
    if(!x || r->error)return NULL;
    AnImage *joined=normalized_conv(r,"decoder.middle.1.norm.gamma","decoder.middle.1.to_qkv",x,0,0);
    if(!joined || joined->channels!=3*x->channels){an_error(r,"VAE QKV");return NULL;}
    AnImage *parts[3];
    for(unsigned j=0;j<3;j++)parts[j]=an_new(r,x->height,x->width,x->channels);
    unsigned c=x->channels,pixels=x->width*x->height;
    uint16_t *chunk=malloc((32*3+32)*c*2);
    if(!chunk){an_error(r,"VAE QKV workspace");return NULL;}
    uint16_t *dst=chunk+32*3*c;
    for(unsigned at=0;at<pixels && !r->error;at+=32) {
        unsigned count=pixels-at<32?pixels-at:32;
        if(an_read(r,joined,at*3*c,count*3*c,chunk))break;
        for(unsigned i=0;i<3;i++) {
            for(unsigned p=0;p<count;p++)memcpy(dst+p*c,chunk+(p*3+i)*c,c*2);
            if(an_write(r,parts[i],at*c,count*c,dst))break;
        }
    }
    free(chunk);an_free(r,joined);
    AnImage *attn=an_attention(r,parts[0],parts[1],parts[2],1);
    for(unsigned i=0;i<3;i++)an_free(r,parts[i]);
    AnImage *projected=consume_conv(r,"decoder.middle.1.proj",attn,0);
    if(an_add(r,projected,x,NULL)){an_error(r,"VAE attention residual");return NULL;}
    an_free(r,x);return projected;
}

AnImage *anima_decode(AnRun *r,const float *latent,unsigned side)
{
    static const float mean[]={-.7571f,-.7089f,-.9113f,.1075f,-.1745f,.9653f,-.1517f,1.5508f,
        .4134f,-.0715f,.5517f,-.3632f,-.1922f,-.9497f,.2503f,-.2921f};
    static const float stdev[]={2.8184f,1.4541f,2.3275f,2.6558f,1.2196f,1.7708f,2.6052f,2.0743f,
        3.2687f,2.1526f,2.8652f,1.5579f,1.6382f,1.1253f,2.8251f,1.9160f};
    AnImage *x=an_new(r,side,side,16);
    uint16_t row[16];
    for(unsigned p=0;p<side*side;p++) {
        for(unsigned c=0;c<16;c++)row[c]=anime_half(latent[c*side*side+p]*stdev[c]+mean[c]);
        if(an_write(r,x,p*16,16,row))return NULL;
    }
    x=consume_conv(r,"conv2",x,0);
    x=consume_conv(r,"decoder.conv1",x,1);
    x=resblock(r,"decoder.middle.0",x);
    x=spatial_attention(r,x);
    x=resblock(r,"decoder.middle.2",x);
    char key[80];
    for(unsigned i=0;i<15 && x && !r->error;i++) {
        if(i==3 && !r->eager_decoder && (uint64_t)side*8*side*8*96*2>r->budget){
            if(r->progress)r->progress(r->user,"Anima VAE output rows");
            AnImage *image=an_wan_rows(r,x,8192/(side*8));
            an_free(r,x);return image;
        }
        if(i==3 || i==7 || i==11) {
            if(r->progress){snprintf(key,sizeof(key),"Anima VAE %ux%u",x->width*2,x->height*2);r->progress(r->user,key);}
            snprintf(key,sizeof(key),"decoder.upsamples.%u.resample.1",i);
            AnImage *up=an_vae_conv(r,key,x,1,NULL,0,2);
            an_free(r,x);x=up;
        } else {
            snprintf(key,sizeof(key),"decoder.upsamples.%u",i);
            x=resblock(r,key,x);
        }
    }
    AnImage *result=normalized_conv(r,"decoder.head.0.gamma","decoder.head.2",x,1,1);
    an_free(r,x);return result;
}
