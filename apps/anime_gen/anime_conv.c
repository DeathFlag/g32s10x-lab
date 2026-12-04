#include "anime_ops.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SPATIAL_TILE=64, VAE_TILE=256, SOTE_FAST=257, OUTPUT_TILE=64, WEIGHT_CACHE=3*1024*1024 };

typedef struct {
    AnRun *r;
    const AnImage *im;
    int width, ksize, stride, pad, tag[3];
    unsigned first_y;
    uint16_t *line;
    float *patch;
    const float *gamma;
    unsigned repeat;
    int activate;
} Patches;

static unsigned min_u(unsigned a,unsigned b){return a<b?a:b;}

static const uint16_t *pixel(Patches *p,int y,int x)
{
    const AnImage *im=p->im;
    if(y<0 || x<0 || (unsigned)y>=im->height*p->repeat || (unsigned)x>=im->width*p->repeat)return NULL;
    if(p->repeat==2){y/=2;x/=2;}
    if(im->ram && !p->gamma)return im->ram+((size_t)y*im->width+x)*im->channels;
    unsigned stride=im->width*im->channels,slot=(unsigned)y%p->ksize;
    uint16_t *row=p->line+slot*stride;
    if(p->tag[slot]!=y) {
        if(an_read(p->r,im,y*stride,stride,row))return NULL;
        if(p->gamma) {
            float scale=sqrtf((float)im->channels);
            for(unsigned i=0;i<im->width;i++) {
                uint16_t *v=row+i*im->channels;
                float sum=0;
                for(unsigned j=0;j<im->channels;j++){float a=anime_float(v[j]);sum+=a*a;}
                float inv=scale/fmaxf(sqrtf(sum),1e-12f);
                for(unsigned j=0;j<im->channels;j++) {
                    float a=anime_float(v[j])*inv*p->gamma[j];
                    v[j]=anime_half(p->activate?a/(1.0f+expf(-a)):a);
                }
            }
        }
        p->tag[slot]=y;
    }
    return row+x*im->channels;
}

static void make_patches(Patches *p,unsigned first,unsigned n,int8_t *q,float *scales)
{
#ifdef ANIME_TNPU
    uint64_t begin=p->r->timing?an_conv_clock():0;
#endif
    unsigned c=p->im->channels,depth=p->ksize*p->ksize*c;
    for(unsigned t=0;t<n;t++) {
        unsigned pos=first+t;
        int oy=(int)(p->first_y+pos/(unsigned)p->width), ox=pos%(unsigned)p->width;
        for(int y=0;y<p->ksize;++y)for(int x=0;x<p->ksize;++x) {
            const uint16_t *in=pixel(p,oy*p->stride+y-p->pad,ox*p->stride+x-p->pad);
            float *patch=p->patch+(y*p->ksize+x)*c;
            if(in)for(unsigned j=0;j<c;j++)patch[j]=anime_float(in[j]);
            else memset(patch,0,c*sizeof(float));
        }
        anime_quantize(p->patch,q+(size_t)t*depth,depth,scales+t);
    }
#ifdef ANIME_TNPU
    if(p->r->timing)p->r->timing->prepare+=an_conv_clock()-begin;
#endif
}

static int read_weights(AnRun *r,const AnimeWeight *w,unsigned first,unsigned rows,unsigned depth,int8_t *buf)
{
#ifdef ANIME_TNPU
    uint64_t start=r->timing?an_conv_clock():0;
#endif
    int code=an_read_plain(r->model,w,first,rows,depth,buf);
#ifdef ANIME_TNPU
    if(r->timing)r->timing->read+=an_conv_clock()-start;
#endif
    return code;
}

static void convert_row(const int32_t *dots,const float *xs,const float *scale,const float *bias,
                        unsigned n,unsigned rows,unsigned channel,unsigned stride,uint16_t *out)
{
    for(unsigned t=0;t<n;t++)for(unsigned j=0;j<rows;j++) {
        float v=dots[t*rows+j]*xs[t]*scale[channel+j]+bias[channel+j];
        out[(size_t)t*stride+j]=anime_half(v);
    }
}

static AnImage *convolve(AnRun *r,const char *prefix,const AnImage *x,int stride,int pad,int geglu,
                         const float *gamma,int activate,unsigned repeat,unsigned tile_limit,unsigned first_y,AnImage *target)
{
    if(!x || r->error)return NULL;
    char name[150];
    snprintf(name,sizeof(name),"%s.weight",prefix);
    const AnimeWeight *w=anime_weight(r->model,name);
    if(!w || (w->type!=ANIME_Q8 && w->type!=ANIME_PANELS) || (w->ndim!=2 && w->ndim!=4) || w->dim[1]!=x->channels ||
       (stride!=1 && stride!=2) || pad<0 || pad>1){an_error(r,prefix);return NULL;}
    unsigned k=w->ndim==4?w->dim[2]:1, rows=w->dim[0],depth=x->channels*k*k;
    unsigned height=x->height*repeat,width=x->width*repeat;
    if((repeat!=1 && repeat!=2) || (k!=1 && k!=3) || (w->ndim==4 && w->dim[3]!=k) ||
       (geglu && rows%2) || height+2*pad<k || width+2*pad<k){an_error(r,prefix);return NULL;}
    unsigned oh=(height+2*pad-k)/stride+1,ow=(width+2*pad-k)/stride+1;
    unsigned oc=geglu?rows/2:rows;
    if(target && (target->width!=ow || target->channels!=oc || first_y>oh || target->height>oh-first_y)){
        an_error(r,"convolution row range");return NULL;
    }
    AnImage *out=target?target:an_new(r,oh,ow,oc);
    if(!out)return NULL;
    unsigned positions=out->height*ow;
    snprintf(name,sizeof(name),"%s.bias",prefix);
    const AnimeWeight *b=anime_weight(r->model,name);
    if(tile_limit==SOTE_FAST){
#if defined(ANIME_TNPU) || defined(ANIME_PANEL_HOST_CHECK)
        AnConvNorm rms={.pixel_gamma=gamma,.activate=activate};
        int fast=an_fast_conv(r,x,out,w,b,k,stride,pad,repeat,first_y,geglu,gamma?&rms:NULL);
        if(!fast)return out;
        if(fast<0){an_error(r,prefix);if(!target)an_free(r,out);return NULL;}
#endif
        tile_limit=VAE_TILE;
    }
    unsigned tile=min_u(positions,tile_limit),block=min_u(rows,OUTPUT_TILE);
    int (*multiply)(const int8_t *,const int8_t *,int32_t *,unsigned,unsigned,unsigned)=
        tile_limit==VAE_TILE ? anime_wide_gemm : anime_qgemm;
    Patches p={.r=r,.im=x,.width=(int)ow,.ksize=(int)k,.stride=stride,.pad=pad,
               .tag={-1,-1,-1},.gamma=gamma,.repeat=repeat,.activate=activate,.first_y=first_y};
    if(!x->ram || gamma)p.line=malloc((size_t)k*x->width*x->channels*2);
    p.patch=malloc(depth*sizeof(float));
    int8_t *inputs=malloc((size_t)tile*depth),*cache=NULL,*part=NULL;
    int32_t *dots=malloc((size_t)tile*block*4);
    uint16_t *results=malloc((size_t)tile*rows*2);
    float xs[VAE_TILE],*ws=malloc(rows*4),*bias=calloc(rows,4);
    if(!p.patch || ((!x->ram || gamma) && !p.line) || !inputs || !dots || !results || !ws || !bias)goto fail;
    if(anime_read(r->model,w->scales,ws,rows*4) ||
       (b && (b->type!=1 || b->bytes!=rows*4 || anime_read(r->model,b->offset,bias,b->bytes))))goto fail;
    if((size_t)rows*depth<=WEIGHT_CACHE)cache=malloc((size_t)rows*depth);
    if(cache) {
        if(read_weights(r,w,0,rows,depth,cache))goto fail;
    } else {
        part=malloc((size_t)block*depth);
        if(!part)goto fail;
    }
    if(!cache && out->ram && !geglu) {
        /* A large layer is visited once. The output is already resident so each
         * weight block can retire all of its output channels before the next read. */
        for(unsigned row=0;row<rows;row+=block) {
            unsigned nr=min_u(block,rows-row);
            if(read_weights(r,w,row,nr,depth,part))goto fail;
            for(unsigned first=0;first<positions;first+=tile) {
                unsigned n=min_u(tile,positions-first);
                make_patches(&p,first,n,inputs,xs);
                if(r->error || multiply(inputs,part,dots,n,nr,depth))goto fail;
                convert_row(dots,xs,ws,bias,n,nr,row,rows,out->ram+(size_t)first*rows+row);
            }
        }
    } else {
        /* Disk-backed outputs are committed as whole, contiguous pixel rows. */
        for(unsigned first=0;first<positions;first+=tile) {
            unsigned n=min_u(tile,positions-first);
            make_patches(&p,first,n,inputs,xs);
            if(r->error)goto fail;
            for(unsigned row=0;row<rows;row+=block) {
                unsigned nr=min_u(block,rows-row);
                const int8_t *weight=part;
                if(cache)weight=cache+(size_t)row*depth;
                else if(read_weights(r,w,row,nr,depth,part))goto fail;
                if(multiply(inputs,weight,dots,n,nr,depth))goto fail;
                convert_row(dots,xs,ws,bias,n,nr,row,rows,results+row);
            }
            if(geglu)for(unsigned t=0;t<n;t++)for(unsigned j=0;j<oc;j++) {
                float a=anime_float(results[(size_t)t*rows+j]);
                float gate=anime_float(results[(size_t)t*rows+j+oc]);
                results[(size_t)t*oc+j]=anime_half(.5f*a*gate*(1.0f+erff(.70710678118655f*gate)));
            }
#ifdef ANIME_TNPU
            uint64_t tick=r->timing?an_conv_clock():0;
#endif
            if(an_write(r,out,first*oc,n*oc,results))goto fail;
#ifdef ANIME_TNPU
            if(r->timing)r->timing->write+=an_conv_clock()-tick;
#endif
        }
    }
    goto done;
fail:
    an_error(r,prefix);if(!target)an_free(r,out);out=NULL;
done:
    free(p.line);free(p.patch);free(inputs);free(dots);free(results);
    free(ws);free(bias);free(cache);free(part);
    return out;
}

AnImage *an_conv(AnRun *r,const char *prefix,const AnImage *x,int stride,int pad,int geglu)
{
    return convolve(r,prefix,x,stride,pad,geglu,NULL,0,1,r->legacy_conv?SPATIAL_TILE:SOTE_FAST,0,NULL);
}

AnImage *an_upconv(AnRun *r,const char *prefix,const AnImage *x)
{
    return convolve(r,prefix,x,1,1,0,NULL,0,2,r->legacy_conv?SPATIAL_TILE:SOTE_FAST,0,NULL);
}

int an_vae_conv_rows(AnRun *r,const char *prefix,const AnImage *x,unsigned pad,const float *gamma,
                     unsigned repeat,unsigned first_y,AnImage *out)
{
    return convolve(r,prefix,x,1,(int)pad,0,gamma,gamma!=NULL,repeat,
                    r->legacy_conv?VAE_TILE:SOTE_FAST,first_y,out)?0:-1;
}

/* Wan normalizes each pixel over its channels. Caching three prepared rows
 * preserves its FP16 rounding and removes a full-size temporary SD image.
 * Nearest-neighbor upsampling likewise only changes the source coordinate. */
AnImage *an_vae_conv(AnRun *r,const char *prefix,const AnImage *x,int pad,
                     const float *gamma,int activate,unsigned repeat)
{
    return convolve(r,prefix,x,1,pad,0,gamma,activate,repeat,r->legacy_conv?VAE_TILE:SOTE_FAST,0,NULL);
}
