#include "probe.h"
#include "anime_math.h"
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int exact(int fd,void *ptr,size_t n)
{
    unsigned char *dst=ptr;
    while(n) {
        ssize_t bytes=read(fd,dst,n);
        if(bytes<=0)return -1;
        dst+=bytes;n-=(size_t)bytes;
    }
    return 0;
}

static int8_t activation(uint32_t i)
{
    i^=i>>16;i*=0x7feb352dU;i^=i>>15;i*=0x846ca68bU;i^=i>>16;
    return (int8_t)((int32_t)(i%255U)-127);
}

/* A 3x3 convolution with 96 input channels has a short last depth block.
 * The partial spatial tile checks the independent position padding as well. */
int anima_probe_vae_tile(void)
{
    enum { P=253, O=16, K=3*3*96 };
    int8_t *x=malloc(P*K),*w=malloc(O*K);
    int32_t *y=malloc(P*O*sizeof(*y));
    int rc=-1;
    if(!x || !w || !y)goto done;
    for(unsigned i=0;i<P*K;i++)x[i]=activation(i+93U);
    for(unsigned i=0;i<O*K;i++)w[i]=activation(i+2026U);
    if(anime_wide_gemm(x,w,y,P,O,K))goto done;
    rc=0;
    for(unsigned p=0;p<P;p++)for(unsigned o=0;o<O;o++) {
        int32_t sum=0;
        for(unsigned k=0;k<K;k++)sum+=(int)x[p*K+k]*w[o*K+k];
        if(sum!=y[p*O+o])rc++;
    }
done:
    free(x);free(w);free(y);return rc;
}

static uint32_t checksum(uint32_t value,const uint32_t *table,const void *data,unsigned bytes)
{
    const uint8_t *p=data;
    for(unsigned i=0;i<bytes;i++)value=table[(value^p[i])&255]^(value>>8);
    return value;
}

int anima_probe(const char *path,uint64_t (*now)(void),
                void (*progress)(unsigned,unsigned),AnimaProbeResult *r)
{
    enum {POSITIONS=1024,ROWS=8192,DEPTH=2048,BLOCK=64,PT=256};
    int fd=-1,ret=-1;
    uint32_t h[8],crc_table[256];
    int8_t *x=NULL,*weights=NULL;
    int32_t *dots=NULL;
    float scales[BLOCK];
    memset(r,0,sizeof(*r));
    fd=open(path,O_RDONLY);
    if(fd<0 || exact(fd,h,sizeof(h)) || memcmp(h,"ANP1",4) || h[1]!=1 ||
       h[2]!=POSITIONS || h[3]!=ROWS || h[4]!=DEPTH || h[5]!=BLOCK ||
       h[7]!=sizeof(h)+(ROWS/BLOCK)*(4+4*BLOCK+BLOCK*DEPTH) ||
       lseek(fd,0,SEEK_END)!=(off_t)h[7] || lseek(fd,sizeof(h),SEEK_SET)!=(off_t)sizeof(h))goto done;
    x=malloc(POSITIONS*DEPTH);weights=malloc(BLOCK*DEPTH);dots=malloc(PT*BLOCK*sizeof(*dots));
    if(!x || !weights || !dots)goto done;
    r->workspace=POSITIONS*DEPTH+BLOCK*DEPTH+PT*BLOCK*sizeof(*dots);
    for(unsigned i=0;i<POSITIONS*DEPTH;i++)x[i]=activation(i+h[6]);
    for(unsigned i=0;i<256;i++) {
        uint32_t v=i;
        for(unsigned bit=0;bit<8;bit++)v=(v>>1)^((v&1)?0xedb88320U:0);
        crc_table[i]=v;
    }
    for(unsigned first=0;first<ROWS;first+=BLOCK) {
        uint32_t expected;
        uint64_t start=now();
        if(exact(fd,&expected,4) || exact(fd,scales,sizeof(scales)) ||
           exact(fd,weights,BLOCK*DEPTH))goto done;
        r->read_us+=now()-start;
        uint32_t crc=~0U;
        for(unsigned p=0;p<POSITIONS;p+=PT) {
            start=now();
            if(anime_wide_gemm(x+(size_t)p*DEPTH,weights,dots,PT,BLOCK,DEPTH))goto done;
            r->compute_us+=now()-start;
            crc=checksum(crc,crc_table,dots,PT*BLOCK*sizeof(*dots));
        }
        r->groups++;
        r->macs+=(uint64_t)POSITIONS*BLOCK*DEPTH;
        if(~crc!=expected)r->wrong_groups++;
        if(progress && (r->groups==1 || r->groups%16==0))progress(r->groups,ROWS/BLOCK);
    }
    ret=r->wrong_groups?-2:0;
done:
    free(x);free(weights);free(dots);
    if(fd>=0)close(fd);
    return ret;
}
