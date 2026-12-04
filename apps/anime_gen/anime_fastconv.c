#include "anime_ops.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(ANIME_TNPU) || defined(ANIME_PANEL_HOST_CHECK)
#include <malloc.h>
#endif

static unsigned smaller(unsigned a,unsigned b){return a<b?a:b;}

/* The scalar/older kernel can also read a packed model, including a short final group. */
int an_read_plain(AnimeModel *m,const AnimeWeight *w,unsigned first,unsigned rows,unsigned depth,int8_t *dst)
{
    if(w->type!=ANIME_PANELS)return anime_read(m,w->offset+first*depth,dst,(size_t)rows*depth);
    if(first%AN_PANEL_ROWS || first+rows>w->dim[0])return -1;
    uint8_t *buf=malloc(an_panel_bytes(smaller(rows,AN_PANEL_ROWS),depth));
    if(!buf)return -1;
    int rc=0;
    for(unsigned row=0;row<rows && !rc;row+=AN_PANEL_ROWS){
        unsigned nr=smaller(AN_PANEL_ROWS,rows-row);
        if(nr!=smaller(AN_PANEL_ROWS,w->dim[0]-first-row)){rc=-1;break;}
        unsigned off=w->offset+(first+row)/AN_PANEL_ROWS*an_panel_bytes(AN_PANEL_ROWS,depth);
        if(anime_read(m,off,buf,an_panel_bytes(nr,depth))){rc=-1;break;}
        const uint8_t *p=buf+an_align64(nr*4);
        for(unsigned col=0;col<depth;col+=AN_PANEL_K){
            unsigned valid=smaller(AN_PANEL_K,depth-col),k=an_align64(valid);
            for(unsigned h=0;h<nr;h++)for(unsigned ch=0;ch<valid;ch+=8){
                const uint8_t *a=p+((h/8)*(k/8)+ch/8)*64+(h%8)*4;
                int8_t *v=dst+(size_t)(row+h)*depth+col+ch;
                for(unsigned j=0;j<4;j++){
                    v[2*j]=(int)((a[j]&15)|((a[32+j]&15)<<4))-128;
                    v[2*j+1]=(int)((a[j]>>4)|(a[32+j]&240))-128;
                }
            }
            p+=(size_t)nr*k;
        }
    }
    free(buf);return rc;
}

#if defined(ANIME_TNPU) || defined(ANIME_PANEL_HOST_CHECK)
/* Every pixel in a dynamic patch shares one scale. Neighbouring overlapping
 * patches often have the same peak. Cache the last quantization of each input
 * pixel by its exact FP16 peak, without changing the rounding rule. */
typedef struct {
    const AnImage *x;
    unsigned k,stride,pad,repeat,ow,first_y;
    int tag[3];
    uint16_t *line,*peak,*used;
    float *values;
    int8_t *quant;
    const AnConvNorm *norm;
} Rows;

static int load_row(AnRun *r,Rows *s,unsigned y)
{
    unsigned slot=y%s->k,w=s->x->width,c=s->x->channels,count=w*c;
    if(s->tag[slot]==(int)y)return 0;
    const uint16_t *in;
    if(s->x->ram)in=s->x->ram+(size_t)y*count;
    else{
        if(an_read(r,s->x,y*count,count,s->line))return -1;
        in=s->line;
    }
    float rms_scale=s->norm && s->norm->pixel_gamma?sqrtf((float)c):0.f;
    for(unsigned x=0;x<w;x++){
        uint16_t max=0;
        unsigned pixel=slot*w+x;
        float *values=s->values+(size_t)pixel*c;
        an_unpack_half(in+(size_t)x*c,values,c);
        if(s->norm && s->norm->pixel_gamma){
            float sum=0;
            for(unsigned j=0;j<c;j++)sum+=values[j]*values[j];
            float inv=rms_scale/fmaxf(sqrtf(sum),1e-12f);
            for(unsigned j=0;j<c;j++)values[j]=values[j]*inv*s->norm->pixel_gamma[j];
            max=(uint16_t)an_round_activated_row(values,c,s->norm->activate);
        }else if(s->norm){
            const AnConvNorm *norm=s->norm;
            unsigned span=c/norm->groups;
            for(unsigned g=0;g<norm->groups;g++){
                float mean=norm->mean[g],inv=norm->inv[g];
                for(unsigned j=g*span;j<(g+1)*span;j++)
                    values[j]=(values[j]-mean)*inv*norm->scale[j]+norm->bias[j];
            }
            max=(uint16_t)an_round_activated_row(values,c,1);
        }else for(unsigned j=0;j<c;j++){
            uint16_t mag=in[x*c+j]&0x7fff;
            if(mag>max)max=mag;
        }
        if(max>=0x7c00){an_error(r,"non-finite convolution input");return -1;}
        s->peak[pixel]=max;s->used[pixel]=0xffff;
    }
    s->tag[slot]=(int)y;return 0;
}

static int prepare(AnRun *r,Rows *s,unsigned first,unsigned n,int8_t *q,float *scales)
{
    unsigned c=s->x->channels,w=s->x->width,h=s->x->height,k=s->k,depth=c*k*k;
    for(unsigned i=0;i<n;i++){
        unsigned pos=first+i;
        int y0=(int)((s->first_y+pos/s->ow)*s->stride)-(int)s->pad;
        int x0=(int)(pos%s->ow*s->stride)-(int)s->pad;
        int index[9];
        uint16_t peak=0;
        for(unsigned dy=0;dy<k;dy++){
            int y=y0+(int)dy;
            int valid=y>=0 && (unsigned)y<h*s->repeat;
            if(valid){if(s->repeat==2)y/=2;if(load_row(r,s,(unsigned)y))return -1;}
            for(unsigned dx=0;dx<k;dx++){
                int x=x0+(int)dx,at=-1;
                if(valid && x>=0 && (unsigned)x<w*s->repeat){
                    if(s->repeat==2)x/=2;
                    at=(int)((unsigned)y%k*w)+(int)x;
                    if(s->peak[at]>peak)peak=s->peak[at];
                }
                index[dy*k+dx]=at;
            }
        }
        scales[i]=peak?an_float(peak)/127.f:1.f;
        float inv=1.f/scales[i];
        for(unsigned j=0;j<k*k;j++){
            int at=index[j];
            int8_t *part=q+(size_t)i*depth+j*c;
            if(at<0){memset(part,0,c);continue;}
            int8_t *cached=s->quant+(size_t)at*c;
            if(s->used[at]!=peak){
                const float *v=s->values+(size_t)at*c;
                an_quant_scaled(v,cached,c,inv);
                s->used[at]=peak;
            }
            memcpy(part,cached,c);
        }
    }
    return 0;
}

typedef struct {
    AnRun *r;
    const AnimeWeight *w;
    unsigned rows,depth,group_bytes;
    uint8_t *weights,*input;
    int8_t *q,*raw;
    int32_t *dots;
    float *scale,*bias,*xscale;
    uint16_t *result,*tail_result;
    int all_weights;
} Conv;

static uint64_t stamp(const AnRun *r){return r->timing?an_conv_clock():0;}
#define CHARGE(r,field,t) do { if((r)->timing)(r)->timing->field+=an_conv_clock()-(t); } while(0)

static int read_group(Conv *v,unsigned row,uint8_t *dst)
{
    unsigned nr=smaller(AN_PANEL_ROWS,v->rows-row),padded=(nr+7)&~7U;
    unsigned size=an_panel_bytes(padded,v->depth);
    uint64_t t=stamp(v->r);
    if(v->w->type==ANIME_PANELS){
        if(anime_read(v->r->model,v->w->offset+row/AN_PANEL_ROWS*v->group_bytes,dst,size))return -1;
        CHARGE(v->r,read,t);t=stamp(v->r);
    }else{
        if(anime_read(v->r->model,v->w->offset+row*v->depth,v->raw,(size_t)nr*v->depth))return -1;
        CHARGE(v->r,read,t);t=stamp(v->r);
        if(padded>nr)memset(v->raw+(size_t)nr*v->depth,0,(size_t)(padded-nr)*v->depth);
        an_pack_weights(dst,v->raw,padded,v->depth);
    }
    an_panel_clean(dst,size);
    CHARGE(v->r,pack,t);return 0;
}

static int make_input(Conv *v,Rows *s,unsigned first,unsigned n,uint8_t *dst,float *scales)
{
    uint64_t t;
    for(unsigned i=0;i<n;i+=8){
        unsigned count=smaller(8,n-i);
        t=stamp(v->r);
        if(prepare(v->r,s,first+i,count,v->q,scales+i))return -1;
        CHARGE(v->r,prepare,t);t=stamp(v->r);
        an_pack_input_strip(dst,v->q,i,count,n,v->depth);
        CHARGE(v->r,pack,t);
    }
    t=stamp(v->r);
    an_panel_clean(dst,(size_t)((n+7)&~7U)*an_align64(v->depth));
    CHARGE(v->r,pack,t);return 0;
}

static int dot_group(Conv *v,const uint8_t *in,const uint8_t *panel,const float *xs,
                     unsigned n,unsigned row,uint16_t *out)
{
    unsigned nr=smaller(AN_PANEL_ROWS,v->rows-row);
    unsigned padded=(nr+7)&~7U;
    if(padded==nr)return an_panel_project(in,panel,v->dots,n,nr,v->depth,xs,v->scale+row,
                                          v->bias+row,out,v->rows,v->r->timing);
    if(an_panel_project(in,panel,v->dots,n,padded,v->depth,xs,v->scale+row,v->bias+row,
                        v->tail_result,padded,v->r->timing))return -1;
    for(unsigned p=0;p<n;p++)memcpy(out+(size_t)p*v->rows,v->tail_result+p*padded,nr*2);
    return 0;
}

/* Return 1 to use the bounded-memory reference path. All writes are indexed,
 * so a hardware rejection also permits a complete retry from the first pixel. */
int an_fast_conv(AnRun *r,const AnImage *x,AnImage *out,const AnimeWeight *w,const AnimeWeight *b,
                 unsigned k,unsigned stride,unsigned pad,unsigned repeat,unsigned first_y,int geglu,const AnConvNorm *norm)
{
    unsigned rows=w->dim[0],depth=x->channels*k*k,positions=out->width*out->height;
    if(depth%8 || depth<64 || positions<8)return 1;
    unsigned tile=smaller(positions,AN_PANEL_POSITIONS);
    while(tile>64 && (size_t)tile*(depth+rows*2)>3U*1024*1024)tile=(tile+1)/2;
    tile=smaller(positions,(tile+7)&~7U);
    unsigned packed_rows=(rows+7)&~7U;
    unsigned pixels=k*x->width,group=smaller(AN_PANEL_ROWS,packed_rows);
    unsigned group_bytes=an_panel_bytes(group,depth),tail=packed_rows%AN_PANEL_ROWS;
    size_t bytes=(packed_rows/AN_PANEL_ROWS)*an_panel_bytes(AN_PANEL_ROWS,depth)+(tail?an_panel_bytes(tail,depth):0);
    size_t tile_bytes=(size_t)((tile+7)&~7U)*an_align64(depth);
    Rows s={.x=x,.k=k,.stride=stride,.pad=pad,.repeat=repeat,.ow=out->width,.first_y=first_y,.tag={-1,-1,-1},.norm=norm};
    Conv v={.r=r,.w=w,.rows=rows,.depth=depth,.group_bytes=group_bytes};
    AnGroupMoments *moments=r->group_moments;
    if(!moments || !moments->collect || !out->spilled || out->ram || geglu ||
       rows!=out->channels || rows%32)moments=NULL;
    int rc=1;
    float *all_scales=NULL;
    uint8_t *all_inputs=NULL;
    const AnImage *residual=norm?norm->residual:NULL;
    uint16_t *residual_buf=residual && !residual->ram?malloc((size_t)tile*rows*2):NULL;
    if(residual && !residual->ram && !residual_buf)goto done;
    s.peak=malloc(pixels*2);s.used=malloc(pixels*2);
    s.values=malloc((size_t)pixels*x->channels*4);s.quant=malloc((size_t)pixels*x->channels);
    if(!x->ram)s.line=malloc((size_t)x->width*x->channels*2);
    v.q=malloc((size_t)smaller(8,tile)*depth);v.input=memalign(64,tile_bytes);
    v.dots=malloc((size_t)((tile+7)&~7U)*group*4);
    v.scale=calloc(packed_rows,4);v.bias=calloc(packed_rows,4);
    if(packed_rows!=rows)v.tail_result=malloc((size_t)tile*(tail?tail:group)*2);
    v.xscale=malloc(tile*4);
    if(!out->ram || geglu)v.result=malloc((size_t)tile*rows*2);
    if(w->type!=ANIME_PANELS)v.raw=malloc((size_t)group*depth);
    if(!s.peak || !s.used || !s.values || !s.quant || (!x->ram && !s.line) ||
       !v.q || !v.input || !v.dots || !v.scale || !v.bias || !v.xscale || ((!out->ram || geglu) && !v.result) ||
       (w->type!=ANIME_PANELS && !v.raw) || (packed_rows!=rows && !v.tail_result))goto done;
    if(bytes<=4U*1024*1024){v.weights=memalign(64,bytes);v.all_weights=v.weights!=NULL;}
    if(norm && !v.all_weights)goto done;
    if(!v.weights)v.weights=memalign(64,group_bytes);
    if(!v.weights)goto done;
    /* The two projection halves were already rounded to FP16. Store the
     * float erf factor only, retaining the original multiplication order. */
    if(geglu && !r->gate_factor){
        r->gate_factor=malloc(65536*sizeof(float));
        if(r->gate_factor)for(unsigned j=0;j<65536;j++){
            float gate=an_float((uint16_t)j);
            r->gate_factor[j]=1.f+erff(.70710678118655f*gate);
        }
    }
    if(anime_read(r->model,w->scales,v.scale,rows*4) ||
       (b && (b->type!=ANIME_F32 || b->bytes!=rows*4 || anime_read(r->model,b->offset,v.bias,b->bytes)))){rc=-1;goto done;}
    if(v.all_weights){
        for(unsigned row=0;row<rows;row+=group)
            if(read_group(&v,row,v.weights+(size_t)(row/group)*group_bytes)){rc=-1;goto done;}
    }
    if(r->group_moments && out->spilled)an_cache_fresh_prefix(r,out,12U*1024*1024);
    if(moments){
        moments->source=NULL;
        memset(moments->sum,0,sizeof(moments->sum));memset(moments->square,0,sizeof(moments->square));
    }
    if(!v.all_weights && out->ram && !geglu){
        unsigned tiles=(positions+tile-1)/tile;
        if(tiles>1 && (tiles-1)*tile_bytes<=5U*1024*1024){
            all_inputs=memalign(64,(tiles-1)*tile_bytes);all_scales=malloc(positions*4);
        }
        for(unsigned row=0;row<rows;row+=group){
            if(read_group(&v,row,v.weights)){rc=-1;goto done;}
            for(unsigned first=0;first<positions;first+=tile){
                unsigned n=smaller(tile,positions-first);
                int extended=all_inputs && all_scales;
                int reuse=tiles==1 || extended;
                uint8_t *input=extended && first?all_inputs+(first/tile-1)*tile_bytes:v.input;
                float *xs=extended?all_scales+first:v.xscale;
                if((!row || !reuse) && make_input(&v,&s,first,n,input,xs)){rc=-1;goto done;}
                if(dot_group(&v,input,v.weights,xs,n,row,out->ram+(size_t)first*rows+row))goto done;
            }
        }
    }else{
        for(unsigned first=0;first<positions;first+=tile){
            unsigned n=smaller(tile,positions-first);
            if(make_input(&v,&s,first,n,v.input,v.xscale)){rc=-1;goto done;}
            uint16_t *result=out->ram && !geglu?out->ram+(size_t)first*rows:v.result;
            for(unsigned row=0;row<rows;row+=group){
                uint8_t *panel=v.weights+(v.all_weights?(size_t)(row/group)*group_bytes:0);
                if(!v.all_weights && read_group(&v,row,panel)){rc=-1;goto done;}
                if(dot_group(&v,v.input,panel,v.xscale,n,row,result+row))goto done;
            }
            uint64_t t=stamp(r);
            if(residual){
                const uint16_t *other=residual->ram?residual->ram+(size_t)first*rows:residual_buf;
                if(!residual->ram && an_read(r,residual,first*rows,n*rows,residual_buf)){rc=-1;goto done;}
                for(unsigned j=0;j<n*rows;j++)result[j]=an_half(an_float(result[j])+an_float(other[j]));
            }
            if(geglu)for(unsigned i=0;i<n;i++)for(unsigned j=0;j<rows/2;j++){
                float a=an_float(result[(size_t)i*rows+j]);
                uint16_t bits=result[(size_t)i*rows+rows/2+j];
                float g=an_float(bits);
                float factor=r->gate_factor?r->gate_factor[bits]:1.f+erff(.70710678118655f*g);
                result[(size_t)i*(rows/2)+j]=an_half(.5f*a*g*factor);
            }
            if(result==v.result){
                if(an_write(r,out,first*out->channels,n*out->channels,result)){rc=-1;goto done;}
                if(moments)an_sum_groups(r,result,n,rows,32,moments->sum,moments->square);
            }
            CHARGE(r,write,t);
        }
    }
    if(moments)moments->source=out;
    rc=0;
done:
    free(s.line);free(s.peak);free(s.used);free(s.values);free(s.quant);
    free(all_inputs);free(all_scales);free(residual_buf);free(v.weights);free(v.input);free(v.q);free(v.raw);
    free(v.dots);free(v.scale);free(v.bias);free(v.xscale);free(v.result);free(v.tail_result);
    return rc;
}
#endif

/* Calculate global GroupNorm moments once and apply them to the rows as the
 * convolution needs them. Round both SiLU and convolution output to FP16 at
 * the original operation boundaries, including before a residual addition. */
AnImage *an_norm_conv_take(AnRun *r,const char *norm_name,const char *conv_name,AnImage *x,
                           const AnImage *residual,float eps)
{
    if(!x || r->error){an_free(r,x);return NULL;}
#if defined(ANIME_TNPU) || defined(ANIME_PANEL_HOST_CHECK)
    if(r->sote && !r->legacy_conv && x->bytes>=4U*1024*1024 && !(x->channels%32)){
        char name[170];
        snprintf(name,sizeof(name),"%s.weight",conv_name);
        const AnimeWeight *w=anime_weight(r->model,name);
        if(w && (w->type==ANIME_Q8 || w->type==ANIME_PANELS) && w->ndim==4 && w->dim[1]==x->channels &&
           w->dim[2]==3 && w->dim[3]==3 && w->bytes<=4U*1024*1024){
            snprintf(name,sizeof(name),"%s.bias",conv_name);
            const AnimeWeight *b=anime_weight(r->model,name);
            unsigned c=x->channels,rows=w->dim[0];
            if(residual && (residual->height!=x->height || residual->width!=x->width ||
                            residual->channels!=rows)){an_error(r,"fused residual shape");an_free(r,x);return NULL;}
            float *params=malloc(c*8);
            if(params){
                float mean[32],inv[32];
                AnConvNorm norm={.scale=params,.bias=params+c,.groups=32,.mean=mean,.inv=inv,.residual=residual};
                snprintf(name,sizeof(name),"%s.weight",norm_name);
                int bad=anime_vector(r->model,name,params,c);
                snprintf(name,sizeof(name),"%s.bias",norm_name);
                if(bad || anime_vector(r->model,name,params+c,c) || an_group_parameters(r,x,32,eps,mean,inv))
                    an_error(r,norm_name);
                AnImage *out=an_new(r,x->height,x->width,rows);
                int code=out?an_fast_conv(r,x,out,w,b,3,1,1,1,0,0,&norm):-1;
                free(params);
                if(!code){an_free(r,x);return out;}
                an_free(r,out);
                if(code<0){an_error(r,conv_name);an_free(r,x);return NULL;}
            }
        }
    }
#endif
    AnImage *norm=an_norm(r,norm_name,x,32,eps,1);
    an_free(r,x);
    AnImage *out=an_conv(r,conv_name,norm,1,1,0);an_free(r,norm);
    if(out && residual)an_add(r,out,residual,NULL);
    return out;
}
