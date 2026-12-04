#include "anime_graph.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

AnImage *an_tiny_activate(AnRun *r,AnImage *x,AnTinyActivation op,const AnImage *skip)
{
    if(!x || r->error)return NULL;
    unsigned total=x->bytes/2,chunk=total<16384?total:16384;
    uint16_t *temp=x->ram?NULL:malloc(chunk*2);
    uint16_t *residual=skip && !skip->ram?malloc(chunk*2):NULL;
    if((!x->ram && !temp) || (skip && !skip->ram && !residual))an_error(r,"TAESD activation buffers");
    for(unsigned at=0;at<total && !r->error;at+=chunk){
        unsigned n=total-at<chunk?total-at:chunk;
        uint16_t *v=x->ram?x->ram+at:temp;
        const uint16_t *s=skip && skip->ram?skip->ram+at:residual;
        if((!x->ram && an_read(r,x,at,n,temp)) || (residual && an_read(r,skip,at,n,residual)))break;
        for(unsigned i=0;i<n;i++){
            if(op==TINY_RELU && !s){if(v[i]&0x8000)v[i]=0;continue;}
            float a=anime_float(v[i]);
            if(s)a+=anime_float(s[i]);
            if(op==TINY_CLAMP)a=3.f*tanhf(a/3.f);
            else if(op==TINY_RGB)a=2.f*a-1.f;
            else if(a<0)a=0;
            v[i]=anime_half(a);
        }
        if(!x->ram && an_write(r,x,at,n,temp))break;
    }
    free(temp);free(residual);return x;
}

static AnImage *layer(AnRun *r,const char *name,AnImage *x,int up)
{
    AnImage *v=up?an_upconv(r,name,x):an_conv(r,name,x,1,1,0);
    an_free(r,x);return v;
}

static AnImage *block(AnRun *r,unsigned index,AnImage *x,const AnImage *previous)
{
    if(!x || r->error)return NULL;
    char name[32];
    AnImage *v=previous?an_concat(r,x,previous):an_keep(x);
    for(unsigned j=0;j<3 && !r->error;j++){
        snprintf(name,sizeof(name),"%u.%s.%u",index,previous && !j?"time":"conv",j*2);
        v=layer(r,name,v,0);
        v=an_tiny_activate(r,v,TINY_RELU,j==2?x:NULL);
    }
    an_free(r,x);return v;
}

AnImage *an_tiny_vae(AnRun *r,AnImage *latent)
{
    AnImage *x=an_tiny_activate(r,latent,TINY_CLAMP,NULL);
    x=an_tiny_activate(r,layer(r,"1",x,0),TINY_RELU,NULL);
    char name[32];
    for(unsigned stage=0;stage<3 && !r->error;stage++){
        if(r->progress){snprintf(name,sizeof(name),"TAESD up %u/3",stage+1);r->progress(r->user,name);}
        for(unsigned i=0;i<3;i++)x=block(r,3+stage*5+i,x,NULL);
        if(stage==1 && x && !r->error && !r->eager_decoder && r->budget>=2u*1024u*1024u){
            unsigned width=x->width*4u,height=x->height*4u;
            size_t row_bytes=(size_t)width*64*sizeof(uint16_t);
            /* The last residual block needs its skip, input and output at once. */
            if((uint64_t)row_bytes*height*3>r->budget){
                /* Leave room for the source, RGB destination and overlapping
                 * 3x3 windows before allocating three live rows per band row. */
                size_t fixed=x->bytes+(size_t)width*height*3*sizeof(uint16_t)+32*row_bytes;
                unsigned band=r->budget>fixed?(unsigned)((r->budget-fixed)/(3*row_bytes)):1;
                if(band>32)band=32;
                if(r->progress)r->progress(r->user,"TAESD output rows");
                AnImage *rgb=an_taesd_rows(r,x,band?band:1);
                an_free(r,x);
                return rgb;
            }
        }
        snprintf(name,sizeof(name),"%u",7+stage*5);
        x=layer(r,name,x,1);
    }
    x=block(r,18,x,NULL);
    return an_tiny_activate(r,layer(r,"19",x,0),TINY_RGB,NULL);
}

AnImage *an_taew_vae(AnRun *r,const float *latent,unsigned side,int full)
{
    const unsigned positions=side*side;
    AnImage *x=an_new(r,side,side,16),*previous=NULL;
    uint16_t values[64*16];
    for(unsigned at=0;at<positions && !r->error;at+=64){
        unsigned n=positions-at<64?positions-at:64;
        for(unsigned p=0;p<n;p++)for(unsigned c=0;c<16;c++)
            values[p*16+c]=anime_half(3.f*tanhf(latent[c*positions+at+p]/3.f));
        if(an_write(r,x,at*16,n*16,values))return NULL;
    }
    x=an_tiny_activate(r,layer(r,"1",x,0),TINY_RELU,NULL);
    for(unsigned stage=0;stage<3 && !r->error;stage++){
        char name[32];
        if(r->progress){
            snprintf(name,sizeof(name),"TAEW up %u/3",stage+1);
            r->progress(r->user,name);
        }
        for(unsigned i=0;i<3 && !r->error;i++){
            unsigned index=3+stage*6+i;
            x=block(r,index,x,previous);
            if(previous){
                if(i<2)previous=block(r,index,previous,NULL);
                else {an_free(r,previous);previous=NULL;}
            }
        }
        /* The last spatial block group uses the preceding causal frame only
           until its last residual block consumes that frame's input. */
        if(stage==1 && !r->error){
            unsigned width=x->width*4,band=32768/width;
            if(!r->eager_decoder && (uint64_t)width*width*64*2>r->budget){
                if(r->progress)r->progress(r->user,"TAEW output rows");
                AnImage *image=an_taew_rows(r,x,full,band);
                an_free(r,x);return image;
            }
            if(full)previous=an_upconv(r,"up2.first",x);
        }
        snprintf(name,sizeof(name),"up%u.last",stage+1);
        x=layer(r,name,x,1);
    }
    an_free(r,previous);
    x=an_tiny_activate(r,x,TINY_RELU,NULL);
    return an_tiny_activate(r,layer(r,"22",x,0),TINY_RGB,NULL);
}
