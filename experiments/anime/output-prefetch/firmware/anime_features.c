#include "anime_ops.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned smaller(unsigned a,unsigned b){return a<b?a:b;}
static unsigned io_tile(unsigned n,unsigned channels)
{
    unsigned tile=32768/channels;
    return smaller(n,tile>32?tile:32);
}

int an_group_stats(AnRun *r,const AnImage *x,unsigned groups,float eps,double *sum,double *square)
{
    unsigned c=x->channels,n=x->width*x->height,span=c/groups,tile=io_tile(n,c);
    uint16_t *buf=x->ram?NULL:malloc((size_t)tile*c*2);
    if(!x->ram && !buf)return -1;
    memset(sum,0,groups*sizeof(*sum));memset(square,0,groups*sizeof(*square));
    for(unsigned p=0;p<n;p+=tile){
        unsigned len=smaller(tile,n-p);
        const uint16_t *data=x->ram?x->ram+(size_t)p*c:buf;
        if(!x->ram && an_read(r,x,p*c,len*c,buf)){free(buf);return -1;}
        for(unsigned t=0;t<len;t++)for(unsigned g=0;g<groups;g++){
            const uint16_t *v=data+t*c+g*span;
            float s=0,sq=0;
            for(unsigned j=0;j<span;j++){float a=an_float(v[j]);s+=a;sq+=a*a;}
            sum[g]+=s;square[g]+=sq;
        }
    }
    free(buf);
    double denom=(double)n*span;
    for(unsigned g=0;g<groups;g++){
        sum[g]/=denom;
        double variance=square[g]/denom-sum[g]*sum[g];
        square[g]=1.f/sqrtf((float)fmax(0.0,variance)+eps);
    }
    return 0;
}

AnImage *an_norm(AnRun *r,const char *prefix,const AnImage *x,unsigned groups,float eps,int silu)
{
    if(!x || r->error)return NULL;
    unsigned c=x->channels,n=x->height*x->width;
    if(groups && (groups>c || c%groups)){an_error(r,"group norm shape");return NULL;}
    unsigned span=groups ? c/groups : c, tile=io_tile(n,c);
    char name[152];
    float *scale=malloc(c*sizeof(float)),*bias=malloc(c*sizeof(float));
    uint16_t *buf=malloc((size_t)tile*c*2);
    double *sum=calloc(groups+1,sizeof(double)),*square=calloc(groups+1,sizeof(double));
    AnImage *out=NULL;
    if(!scale || !bias || !buf || !sum || !square)goto fail;
    snprintf(name,sizeof(name),"%s.weight",prefix);
    if(anime_vector(r->model,name,scale,c))goto fail;
    snprintf(name,sizeof(name),"%s.bias",prefix);
    if(anime_vector(r->model,name,bias,c))goto fail;
    out=an_new(r,x->height,x->width,c);
    if(!out)goto fail;
    if(groups && an_group_stats(r,x,groups,eps,sum,square))goto fail;
    for(unsigned p=0;p<n;p+=tile) {
        unsigned len=smaller(tile,n-p);
        if(an_read(r,x,p*c,len*c,buf))goto fail;
        for(unsigned t=0;t<len;t++) {
            uint16_t *v=buf+t*c;
            if(!groups) {
                float s=0,var=0;
                for(unsigned j=0;j<c;j++)s+=an_float(v[j]);
                float mean=s/c;
                for(unsigned j=0;j<c;j++){float d=an_float(v[j])-mean;var+=d*d;}
                sum[0]=mean;square[0]=1.0f/sqrtf(var/c+eps);
            }
            for(unsigned g=0;g<(groups?groups:1);g++) {
                float mean=(float)sum[g],inv=(float)square[g];
                for(unsigned j=g*span;j<(g+1)*span;j++) {
                    float a=(an_float(v[j])-mean)*inv*scale[j]+bias[j];
                    if(silu)a/=1.0f+an_exp(-a);
                    v[j]=an_half(a);
                }
            }
        }
        if(an_write(r,out,p*c,len*c,buf))goto fail;
    }
    goto done;
fail:
    an_error(r,prefix);an_free(r,out);out=NULL;
done:
    free(scale);free(bias);free(buf);free(sum);free(square);
    return out;
}

int an_add(AnRun *r,AnImage *to,const AnImage *from,const float *bias)
{
    if(!to || r->error)return -1;
    if((!bias && !from) || (from && (from->height!=to->height || from->width!=to->width ||
                                    from->channels!=to->channels))){an_error(r,"add shape");return -1;}
    unsigned c=to->channels, n=to->height*to->width, tile=io_tile(n,c);
    uint16_t *a=malloc(tile*c*2),*b=from ? malloc(tile*c*2):NULL;
    if(!a || (from && !b))an_error(r,"add workspace");
    for(unsigned p=0;p<n && !r->error;p+=tile) {
        unsigned len=smaller(tile,n-p);
        if(an_read(r,to,p*c,len*c,a) || (from && an_read(r,from,p*c,len*c,b)))break;
        for(unsigned t=0;t<len;t++)for(unsigned j=0;j<c;j++) {
            unsigned i=t*c+j;
            float v=an_float(a[i]);
            if(from)v+=an_float(b[i]);
            if(bias)v+=bias[j];
            a[i]=an_half(v);
        }
        an_write(r,to,p*c,len*c,a);
    }
    free(a);free(b);
    return r->error?-1:0;
}

AnImage *an_concat(AnRun *r,const AnImage *a,const AnImage *b)
{
    if(!a || !b || r->error)return NULL;
    if(a->height!=b->height || a->width!=b->width){an_error(r,"concat shape");return NULL;}
    unsigned ac=a->channels,bc=b->channels, c=ac+bc;
    AnImage *out=an_new(r,a->height,a->width,c);
    uint16_t *tmp=malloc((size_t)32*c*4);
    if(!tmp)an_error(r,"concat workspace");
    unsigned n=a->height*a->width;
    for(unsigned p=0;p<n && !r->error;p+=32) {
        unsigned t=smaller(32,n-p);
        uint16_t *ax=tmp,*bx=tmp+t*ac,*dst=tmp+t*c;
        if(an_read(r,a,p*ac,t*ac,ax) || an_read(r,b,p*bc,t*bc,bx))break;
        for(unsigned j=0;j<t;j++) {
            memcpy(dst+j*c,ax+j*ac,ac*2);
            memcpy(dst+j*c+ac,bx+j*bc,bc*2);
        }
        an_write(r,out,p*c,t*c,dst);
    }
    free(tmp);
    return out;
}

AnImage *an_up(AnRun *r,const AnImage *x)
{
    if(!x || r->error)return NULL;
    unsigned c=x->channels,w=x->width;
    AnImage *out=an_new(r,x->height*2,w*2,c);
    uint16_t *src=malloc(2*w*c),*dst=malloc(4*w*c);
    if(!src || !dst)an_error(r,"upsample workspace");
    for(unsigned y=0;y<x->height && !r->error;y++) {
        if(an_read(r,x,y*w*c,w*c,src))break;
        for(unsigned i=0;i<w;i++)for(unsigned j=0;j<2;j++)
            memcpy(dst+(i*2+j)*c,src+i*c,c*2);
        if(an_write(r,out,4*y*w*c,2*w*c,dst) || an_write(r,out,(4*y+2)*w*c,2*w*c,dst))break;
    }
    free(src);free(dst);
    return out;
}
