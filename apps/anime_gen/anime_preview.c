#include "anime_preview.h"
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}

static int read_all(int fd,uint8_t *p,unsigned bytes)
{
    while(bytes) {
        ssize_t n=read(fd,p,bytes);
        if(n<=0)return -1;
        bytes-=(unsigned)n;p+=n;
    }
    return 0;
}

/* A destination pixel covers exactly source_side units in each direction.
 * Keeping the fractional edges preserves thin ink lines at noninteger scales. */
static void filter_row(const uint8_t *bgr,unsigned source_side,unsigned side,uint32_t *row)
{
    for(unsigned x=0;x<side;x++) {
        unsigned left=x*source_side,end=left+source_side;
        unsigned p=left/side;
        uint32_t *color=row+3*x;
        color[0]=color[1]=color[2]=0;
        while(left<end) {
            unsigned right=(p+1)*side;
            if(right>end)right=end;
            for(unsigned c=0;c<3;c++)color[c]+=(right-left)*bgr[3*p+c];
            left=right;p++;
        }
    }
}

uint16_t *anime_preview_bmp(const char *path,unsigned limit,unsigned *display_side)
{
    if(!limit || !display_side)return NULL;
    *display_side=0;
    int fd=open(path,O_RDONLY);
    if(fd<0)return NULL;
    uint8_t header[54],*bgr=NULL;
    uint32_t *row=NULL,*acc=NULL;
    uint16_t *out=NULL;
    if(read_all(fd,header,sizeof(header)) || memcmp(header,"BM",2) || le32(header+14)<40 ||
       header[26]!=1 || header[27] || header[28]!=24 || header[29] || le32(header+30))goto done;
    unsigned w=le32(header+18),h=le32(header+22),offset=le32(header+10);
    if(!w || w>1024 || h!=w || offset<sizeof(header) || offset>0x7fffffffU ||
       lseek(fd,(off_t)offset,SEEK_SET)!=(off_t)offset)goto done;
    unsigned side=limit<w?limit:w, pitch=(w*3+3)&~3U, area=w*w;
    bgr=malloc(pitch);row=malloc(3*side*sizeof(*row));acc=calloc(3*side,sizeof(*acc));
    out=malloc(side*side*sizeof(*out));
    if(!out || !bgr || !row || !acc)goto done;
    for(unsigned y=0;y<h;y++) {
        if(read_all(fd,bgr,pitch))goto done;
        filter_row(bgr,w,side,row);
        unsigned top=y*side,end=top+side;
        while(top<end) {
            unsigned dy=top/w,bottom=(dy+1)*w;
            unsigned edge=bottom<end?bottom:end;
            for(unsigned i=0;i<3*side;i++)acc[i]+=(edge-top)*row[i];
            if(edge==bottom) {
                uint16_t *dst=out+(side-1-dy)*side;
                for(unsigned x=0;x<side;x++) {
                    unsigned blue=(acc[3*x]+area/2)/area,green=(acc[3*x+1]+area/2)/area;
                    unsigned red=(acc[3*x+2]+area/2)/area;
                    dst[x]=(uint16_t)((((red*31+127)/255)<<11)|(((green*63+127)/255)<<5)|
                                      ((blue*31+127)/255));
                }
                memset(acc,0,3*side*sizeof(*acc));
            }
            top=edge;
        }
    }
    *display_side=side;
done:
    close(fd);free(acc);free(row);free(bgr);
    if(!*display_side){free(out);out=NULL;}
    return out;
}
