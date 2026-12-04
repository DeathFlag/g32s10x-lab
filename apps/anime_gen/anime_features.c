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

#if (defined(ANIME_TNPU) && defined(__riscv_flen) && __riscv_flen==32) || defined(ANIME_GROUPS_HOST_TEST)
#define AN_GROUP_INTEGER_ADD 1
/* Within a normal double's current exponent range, an aligned binary32 is
 * an integer number of double ulps. Only take this path when the exact sum
 * stays in that range. All rounding, cancellations across a power of two
 * and special values go through the toolchain's ordinary binary64 add. */
static inline double add_aligned_float(double total,float term)
{
    uint64_t wide;
    uint32_t narrow;
    __builtin_memcpy(&wide,&total,sizeof(wide));
    __builtin_memcpy(&narrow,&term,sizeof(narrow));
    unsigned e32=(narrow>>23)&255U;
    int gap=(int)((wide>>52)&2047U)-(int)e32-(1023-127);
    if(e32-1U<254U && (unsigned)gap<=29U){
        uint64_t mantissa=(narrow&0x7fffffU)|0x800000U;
        uint64_t units=mantissa<<(29U-(unsigned)gap);
        uint32_t different=((uint32_t)(wide>>32)^narrow)&0x80000000U;
        uint64_t next=different?wide-units:wide+units;
        if((next>>52)==(wide>>52)){
            __builtin_memcpy(&total,&next,sizeof(total));
            return total;
        }
    }
    return total+(double)term;
}
#endif

static inline void group_sums(const uint16_t *data,unsigned pixels,unsigned channels,unsigned groups,
                              double *sum,double *square,int aligned)
{
    (void)aligned;
    unsigned span=channels/groups;
    for(unsigned t=0;t<pixels;t++)for(unsigned g=0;g<groups;g++){
        const uint16_t *v=data+t*channels+g*span;
        float s=0,sq=0;
        for(unsigned j=0;j<span;j++){float a=an_float(v[j]);s+=a;sq+=a*a;}
#ifdef AN_GROUP_INTEGER_ADD
        if(aligned){
            sum[g]=add_aligned_float(sum[g],s);square[g]=add_aligned_float(square[g],sq);
            continue;
        }
#endif
        sum[g]+=s;square[g]+=sq;
    }
}

#if defined(AN_GROUP_INTEGER_ADD) && !defined(ANIME_GROUPS_HOST_TEST)
static unsigned time_group_sums(const uint16_t *data,unsigned pixels,unsigned channels)
{
    uint64_t elapsed[2]={0};
    double sum[2][32],square[2][32];
    int matched=1;
    for(unsigned pass=0;pass<2;pass++){
        for(unsigned trial=0;trial<2;trial++){
            unsigned arm=trial^pass;
            for(unsigned g=0;g<32;g++){
                sum[arm][g]=pass?(g&1U?8193.5:-127.25):0.;
                square[arm][g]=pass?65537.25:0.;
            }
            uint64_t start=an_conv_clock();
            if(arm)group_sums(data,pixels,channels,32,sum[arm],square[arm],1);
            else group_sums(data,pixels,channels,32,sum[arm],square[arm],0);
            elapsed[arm]+=an_conv_clock()-start;
        }
        if(memcmp(sum[0],sum[1],sizeof(sum[0])) || memcmp(square[0],square[1],sizeof(square[0])))matched=0;
    }
    unsigned selected=matched && elapsed[1]*100U<elapsed[0]*97U;
    printf("SOTE group sums span=%u matched=%d scalar_us=%lu aligned_us=%lu selected=%u\n",
           channels/32,matched,(unsigned long)elapsed[0],(unsigned long)elapsed[1],selected);
    return selected?2U:1U;
}
#endif

void an_sum_groups(AnRun *r,const uint16_t *data,unsigned pixels,unsigned channels,unsigned groups,
                   double *sum,double *square)
{
    (void)r;
#ifdef AN_GROUP_INTEGER_ADD
    unsigned span=channels/groups;
    if(r->sote && groups==32 && span<sizeof(r->group_addition)){
#ifdef ANIME_GROUPS_HOST_TEST
        r->group_addition[span]=2;
#else
        if(!r->group_addition[span] && pixels>=32)
            r->group_addition[span]=(uint8_t)time_group_sums(data,smaller(pixels,64),channels);
#endif
        if(r->group_addition[span]==2){
            group_sums(data,pixels,channels,groups,sum,square,1);
            return;
        }
    }
#endif
    group_sums(data,pixels,channels,groups,sum,square,0);
}

static int read_group_sums(AnRun *r,const AnImage *x,unsigned groups,double *sum,double *square)
{
    unsigned c=x->channels,n=x->width*x->height,tile=io_tile(n,c);
    uint16_t *buf=x->ram?NULL:malloc((size_t)tile*c*2);
    if(!x->ram && !buf)return -1;
    memset(sum,0,groups*sizeof(*sum));memset(square,0,groups*sizeof(*square));
    for(unsigned p=0;p<n;p+=tile){
        unsigned len=smaller(tile,n-p);
        const uint16_t *data=x->ram?x->ram+(size_t)p*c:buf;
        if(!x->ram && an_read(r,x,p*c,len*c,buf)){free(buf);return -1;}
        an_sum_groups(r,data,len,c,groups,sum,square);
    }
    free(buf);
    return 0;
}

int an_group_stats(AnRun *r,const AnImage *x,unsigned groups,float eps,double *sum,double *square)
{
    AnGroupMoments *m=r->group_moments;
    if(m && m->source==x && groups==32){
        memcpy(sum,m->sum,sizeof(m->sum));memcpy(square,m->square,sizeof(m->square));
        m->hits++;m->reused_bytes+=x->bytes-(r->cached_image==x?2*r->prefix_valid:0);
    }else if(read_group_sums(r,x,groups,sum,square))return -1;
    double denom=(double)(x->width*x->height)*(x->channels/groups);
    for(unsigned g=0;g<groups;g++){
        sum[g]/=denom;
        double variance=square[g]/denom-sum[g]*sum[g];
        square[g]=1.f/sqrtf((float)fmax(0.0,variance)+eps);
    }
    return 0;
}

/* Statistics are accumulated with their original double precision. Every
 * pixel in this group consumes the same rounded pair of float parameters. */
int an_group_parameters(AnRun *r,const AnImage *x,unsigned groups,float eps,float *mean,float *inverse)
{
    double local[64];
    size_t bytes=(size_t)groups*2*sizeof(double);
    if(!groups || bytes/(2*sizeof(double))!=groups)return -1;
    double *raw=groups<=32?local:malloc(bytes);
    if(!raw)return -1;
    int rc=an_group_stats(r,x,groups,eps,raw,raw+groups);
    if(!rc)for(unsigned g=0;g<groups;g++){
        mean[g]=(float)raw[g];
        inverse[g]=(float)raw[groups+g];
    }
    if(raw!=local)free(raw);
    return rc;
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
    unsigned count=groups?groups:1;
    float *means=calloc(count,sizeof(*means)),*inverse=calloc(count,sizeof(*inverse));
    AnImage *out=NULL;
    if(!scale || !bias || !buf || !means || !inverse)goto fail;
    snprintf(name,sizeof(name),"%s.weight",prefix);
    if(anime_vector(r->model,name,scale,c))goto fail;
    snprintf(name,sizeof(name),"%s.bias",prefix);
    if(anime_vector(r->model,name,bias,c))goto fail;
    out=an_new(r,x->height,x->width,c);
    if(!out)goto fail;
    if(groups && an_group_parameters(r,x,groups,eps,means,inverse))goto fail;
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
                means[0]=mean;inverse[0]=1.0f/sqrtf(var/c+eps);
            }
            for(unsigned g=0;g<count;g++) {
                float mean=means[g],inv=inverse[g];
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
    free(scale);free(bias);free(buf);free(means);free(inverse);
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
