#include "anime_upscale.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "anime_upscale_weights.h"

enum { TARGET=512, LEVELS=4, TAPS=9, SOURCE_ROWS=6 };

static int transfer(int fd,uint8_t *data,size_t bytes,int writing)
{
    while(bytes){
        ssize_t n=writing?write(fd,data,bytes):read(fd,data,bytes);
        if(n<0 && errno==EINTR)continue;
        if(n<=0 || (size_t)n>bytes)return -1;
        data+=n;bytes-=(size_t)n;
    }
    return 0;
}

static void put32(uint8_t *p,uint32_t n)
{
    for(unsigned i=0;i<4;i++)p[i]=(uint8_t)(n>>(i*8));
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}

int anime_bmp_rows(const char *path,unsigned w,unsigned h,AnimeByteRow bgr,void *context)
{
    char partial[240];
    if(!path || !bgr || !w || !h || w>1024 || h>1024 ||
       snprintf(partial,sizeof(partial),"%s.part",path)>=(int)sizeof(partial))return -1;
    unsigned pitch=(w*3+3)&~3U;
    uint8_t header[54]={0},*line=calloc(pitch,1);
    if(!line)return -1;
    int fd=open(partial,O_CREAT|O_TRUNC|O_WRONLY,0600);
    if(fd<0){free(line);return -1;}
    header[0]='B';header[1]='M';put32(header+2,54+h*pitch);put32(header+10,54);
    put32(header+14,40);put32(header+18,w);put32(header+22,h);header[26]=1;header[28]=24;put32(header+34,h*pitch);
    int failed=transfer(fd,header,sizeof(header),1);
    for(unsigned y=h;y>0 && !failed;y--)
        failed=bgr(context,y-1,line) || transfer(fd,line,pitch,1);
    if(close(fd))failed=1;
    if(!failed && rename(partial,path))failed=1;
    if(failed)unlink(partial);
    free(line);
    return failed?-1:0;
}

typedef struct {
    unsigned side;
    AnimeByteRow input;
    void *context;
    float *feature[LEVELS+1];
    int tag[LEVELS+1][SOURCE_ROWS], horizontal_tag[TAPS];
    unsigned computed[LEVELS+1], high_rows;
    uint8_t *rgb,*double_bgr,*horizontal;
    const uint16_t *axis;
} Upscale;

static inline int edge(int x,unsigned side)
{
    return x<0?0:(unsigned)x<side?x:(int)side-1;
}

static inline uint8_t fixed_byte(int value)
{
    int rounded=value>>22;
    return rounded<0?0:rounded>255?255:(uint8_t)rounded;
}

/* Keep one side of the learned positive/negative split. Four output channels
 * share both the source value and its sign. */
static inline void convolve(const float *in[3],float *out,unsigned width,const float *weights,
                            unsigned channels,unsigned kernel_channels)
{
    const float *bias=weights+9*kernel_channels*4;
    for(unsigned x=0;x<width;x++){
        unsigned column[3]={x?x-1:0,x,x+1<width?x+1:x};
        float a=bias[0],b=bias[1],c=bias[2],d=bias[3];
        for(unsigned dy=0;dy<3;dy++)for(unsigned dx=0;dx<3;dx++){
            const float *v=in[dy]+column[dx]*channels;
            const float *tap=weights+(3*dy+dx)*kernel_channels*4;
            for(unsigned k=0;k<channels;k++){
                float z=v[k];
                const float *w=tap+k*4;
                if(kernel_channels==8 && z<0){z=-z;w+=16;}
                a+=z*w[0];b+=z*w[1];c+=z*w[2];d+=z*w[3];
            }
        }
        out[4*x]=a;out[4*x+1]=b;out[4*x+2]=c;out[4*x+3]=d;
    }
}

static float *feature_row(Upscale *s,unsigned level,int y)
{
    unsigned w=s->side;
    y=edge(y,w);
    unsigned slot=level==0?(unsigned)y%SOURCE_ROWS:level==LEVELS?0:(unsigned)y%3;
    float *dst=s->feature[level]+slot*w*(level?4:3);
    if(s->tag[level][slot]==y)return dst;
    if(level==0){
        if(s->input(s->context,(unsigned)y,s->rgb))return NULL;
        for(unsigned x=0;x<3*w;x++)dst[x]=s->rgb[x]/255.f;
    }else{
        const float *in[3];
        for(int i=2;i>=0;i--){
            in[i]=feature_row(s,level-1,y+i-1);
            if(!in[i])return NULL;
        }
        if(level==1)convolve(in,dst,w,sr_weights,3,3);
        else convolve(in,dst,w,sr_weights+112+(level-2)*292,4,8);
    }
    s->tag[level][slot]=y;s->computed[level]++;
    return dst;
}

static int twice_row(Upscale *s,unsigned high_y,uint8_t *bgr)
{
    unsigned y=high_y/2,py=high_y&1,w=s->side;
    const float *res=feature_row(s,LEVELS,(int)y);
    if(!res)return -1;
    const float *a=feature_row(s,0,(int)y),*b=feature_row(s,0,(int)y+(py?1:-1));
    if(!a || !b)return -1;
    for(unsigned x=0;x<w;x++)for(unsigned px=0;px<2;px++){
        unsigned adj=(unsigned)edge((int)x+(px?1:-1),w);
        for(unsigned c=0;c<3;c++){
            float v=(9*a[3*x+c]+3*a[3*adj+c]+3*b[3*x+c]+b[3*adj+c])*.0625f+res[4*x+2*py+px];
            bgr[3*(2*x+px)+2-c]=v<=0?0:v>=1?255:(uint8_t)(v*255.f+.5f);
        }
    }
    s->high_rows++;return 0;
}

static const uint8_t *horizontal_row(Upscale *s,unsigned high_y)
{
    unsigned slot=high_y%TAPS;
    uint8_t *dst=s->horizontal+slot*TARGET*3;
    if(s->horizontal_tag[slot]==(int)high_y)return dst;
    if(twice_row(s,high_y,s->double_bgr))return NULL;
    for(unsigned x=0;x<TARGET;x++){
        unsigned entry=s->axis[x],phase=entry&31;
        const uint8_t *p=s->double_bgr+3*(entry>>5);
        const int32_t *k=sr_filters[phase].weights;
        int a=1<<21,b=1<<21,c=1<<21;
        for(unsigned i=0;i<sr_filters[phase].count;i++,p+=3){
            a+=k[i]*p[0];b+=k[i]*p[1];c+=k[i]*p[2];
        }
        dst[3*x]=fixed_byte(a);dst[3*x+1]=fixed_byte(b);dst[3*x+2]=fixed_byte(c);
    }
    s->horizontal_tag[slot]=(int)high_y;
    return dst;
}

static int final_row(void *context,unsigned y,uint8_t *bgr)
{
    Upscale *s=context;
    if(!s->axis)return twice_row(s,y,bgr);
    unsigned entry=s->axis[y],phase=entry&31,count=sr_filters[phase].count;
    const uint8_t *rows[TAPS];
    for(unsigned j=count;j-- > 0;){
        rows[j]=horizontal_row(s,(entry>>5)+j);
        if(!rows[j])return -1;
    }
    for(unsigned x=0;x<3*TARGET;x++){
        int value=1<<21;
        for(unsigned j=0;j<count;j++)value+=sr_filters[phase].weights[j]*rows[j][x];
        bgr[x]=fixed_byte(value);
    }
    return 0;
}

int anime_upscale_512(const char *path,unsigned side,AnimeByteRow rgb,void *context)
{
    if(!rgb || (side!=256 && side!=320 && side!=384))return -1;
    Upscale s={.side=side,.input=rgb,.context=context,.axis=side==320?sr_axis_320:side==384?sr_axis_384:NULL};
    unsigned words=(SOURCE_ROWS*3+3*3*4+4)*side;
    size_t bytes=words*sizeof(float)+3*side+(s.axis?6*side+TAPS*TARGET*3:0);
    float *buffer=malloc(bytes);
    if(!buffer)return -1;
    s.feature[0]=buffer;s.feature[1]=buffer+SOURCE_ROWS*3*side;
    for(unsigned i=2;i<=LEVELS;i++)s.feature[i]=s.feature[i-1]+3*4*side;
    s.rgb=(uint8_t *)(buffer+words);
    if(s.axis){s.double_bgr=s.rgb+3*side;s.horizontal=s.double_bgr+6*side;}
    for(unsigned i=0;i<=LEVELS;i++)for(unsigned k=0;k<SOURCE_ROWS;k++)s.tag[i][k]=-1;
    for(unsigned k=0;k<TAPS;k++)s.horizontal_tag[k]=-1;
    int rc=anime_bmp_rows(path,TARGET,TARGET,final_row,&s);
    if(!rc)printf("ANIME upscale source=%u output=512 input_rows=%u conv_rows=%u,%u,%u,%u double_rows=%u buffer=%u\n",
                  side,s.computed[0],s.computed[1],s.computed[2],s.computed[3],s.computed[4],s.high_rows,(unsigned)bytes);
    free(buffer);return rc;
}

typedef struct { int fd,next; unsigned side,offset; } BitmapInput;

static int disk_rgb(void *context,unsigned y,uint8_t *data)
{
    BitmapInput *b=context;
    unsigned length=3*b->side;
    off_t offset=(off_t)b->offset+(b->side-1-y)*length;
    if(b->next!=(int)y && lseek(b->fd,offset,SEEK_SET)!=offset)return -1;
    if(transfer(b->fd,data,length,0))return -1;
    b->next=(int)y-1;
    for(unsigned x=0;x<length;x+=3){
        uint8_t t=data[x];data[x]=data[x+2];data[x+2]=t;
    }
    return 0;
}

int anime_upscale_existing(const char *source,const char *output)
{
    if(!source || !output || !strcmp(source,output))return -1;
    int fd=open(source,O_RDONLY),rc=-1;
    if(fd<0)return -1;
    uint8_t h[54];
    if(transfer(fd,h,sizeof(h),0) || memcmp(h,"BM",2) || get32(h+14)<40 ||
       h[26]!=1 || h[27] || h[28]!=24 || h[29] || get32(h+30))goto done;
    unsigned side=get32(h+18),offset=get32(h+10);
    if((side!=256 && side!=320 && side!=384) || get32(h+22)!=side || offset<54 ||
       offset>0x7fffffffU-3*side*side || lseek(fd,0,SEEK_END)<(off_t)(offset+3*side*side))goto done;
    BitmapInput image={fd,-1,side,offset};
    rc=anime_upscale_512(output,side,disk_rgb,&image);
done:
    close(fd);return rc;
}
