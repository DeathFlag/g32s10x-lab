#include "anime_board.h"
#include "anime_ops.h"
#include "im_log.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int put(int fd,const void *buffer,unsigned bytes)
{
    const uint8_t *p=buffer;
    while(bytes){
        unsigned part=bytes<65536?bytes:65536;
        ssize_t n=write(fd,p,part);
        if(n<=0)return -1;
        bytes-=(unsigned)n;p+=n;
    }
    return 0;
}

typedef struct { int fd; unsigned used; uint8_t *data; } Writer;
static int flush(Writer *w)
{
    if(put(w->fd,w->data,w->used))return -1;
    w->used=0;return 0;
}
static int append(Writer *w,const void *data,unsigned size)
{
    const uint8_t *p=data;
    while(size){
        if(!w->used && size>=65536){
            if(put(w->fd,p,65536))return -1;
            p+=65536;size-=65536;continue;
        }
        unsigned n=size<65536-w->used?size:65536-w->used;
        memcpy(w->data+w->used,p,n);w->used+=n;p+=n;size-=n;
        if(w->used==65536 && flush(w))return -1;
    }
    return 0;
}

static int align_file(Writer *w,unsigned *at)
{
    static const uint8_t zero[64]={0};
    unsigned aligned=an_align64(*at);
    if(append(w,zero,aligned-*at))return -1;
    *at=aligned;return 0;
}

static int copy_bytes(AnimeModel *src,Writer *w,unsigned off,unsigned n,uint8_t *tmp)
{
    for(unsigned i=0;i<n;i+=65536){
        unsigned bytes=n-i<65536?n-i:65536;
        if(anime_read(src,off+i,tmp,bytes) || append(w,tmp,bytes))return -1;
    }
    return 0;
}

static int pack_one(const char *directory,const char *name)
{
    char src_name[96],tmp_name[96],final[96];
    snprintf(src_name,sizeof(src_name),"%s/%s.anq",directory,name);
    snprintf(tmp_name,sizeof(tmp_name),"%s/%s.pwork",directory,name);
    snprintf(final,sizeof(final),"%s/%s.tnq",directory,name);
    AnimeModel src={.fd=-1},old={.fd=-1};
    struct stat info;
    if(stat(src_name,&info) || anime_model_open(&src,src_name))return -1;
    if(!anime_model_open(&old,final)){
        int current=old.source_size==src.size && old.source_stamp==(uint32_t)info.st_mtime;
        int original_sote=!strcmp(directory,ANIME_DIR) && !old.source_size;
        anime_model_close(&old);
        if(current || original_sote){anime_model_close(&src);return 0;}
    }
    int fd=open(tmp_name,O_CREAT|O_TRUNC|O_RDWR,0600),rc=-1;
    uint8_t *tmp=malloc(65536);
    Writer writer={.fd=fd,.data=malloc(65536)};
    unsigned at=32+src.count*sizeof(AnimeWeight),packed=0;
    /* Write the front table before streaming. FatFs need not fill a seek-created hole. */
    uint32_t header[8]={0x31514e41,1,src.count,sizeof(AnimeWeight),0,32,src.size,(uint32_t)info.st_mtime};
    if(fd<0 || !tmp || !writer.data || append(&writer,header,sizeof(header)) ||
       append(&writer,src.entries,src.count*sizeof(AnimeWeight)))goto done;
    for(unsigned i=0;i<src.count;i++){
        AnimeWeight *w=src.entries+i;
        unsigned rows=w->dim[0],depth=w->bytes/rows,old_off=w->offset,size=w->bytes;
        if(w->scales){
            if(align_file(&writer,&at) || copy_bytes(&src,&writer,w->scales,rows*4,tmp))goto done;
            w->scales=at;at+=rows*4;
        }
        if(align_file(&writer,&at))goto done;
        w->offset=at;
        if(w->type==ANIME_Q8 && (w->ndim==2 || w->ndim==4) && !(rows%8) && !(depth%8) &&
           depth>=64 && !strstr(w->name,"time_emb")){
            unsigned group=rows<64?rows:64;
            unsigned strip=w->convolution==2?AN_PANEL_K:depth;
            if(depth%strip)goto done;
            int8_t *raw=malloc((size_t)group*strip);
            uint8_t *panel=malloc(an_panel_bytes(group,strip));
            int bad=!raw || !panel;
            for(unsigned col=0;col<depth && !bad;col+=strip){
                for(unsigned row=0;row<rows && !bad;row+=group){
                    unsigned nr=rows-row<group?rows-row:group,bytes=an_panel_bytes(nr,strip);
                    if(anime_read(&src,old_off+col*rows+row*strip,raw,nr*strip)){bad=1;break;}
                    an_pack_weights(panel,raw,nr,strip);
                    if(append(&writer,panel,bytes)){bad=1;break;}
                    at+=bytes;
                }
            }
            free(raw);free(panel);if(bad)goto done;
            w->type=ANIME_PANELS;w->bytes=at-w->offset;packed++;
        }else{
            if(copy_bytes(&src,&writer,old_off,size,tmp))goto done;
            at+=size;
        }
        if(i%100==0)IM_LOGI("ANIME pack %s %u/%u MiB=%u",name,i,(unsigned)src.count,at>>20);
    }
    header[4]=at;
    if(flush(&writer) || lseek(fd,0,SEEK_SET)!=0 || append(&writer,header,sizeof(header)) ||
       append(&writer,src.entries,src.count*sizeof(AnimeWeight)) || flush(&writer))goto done;
    {int err=close(fd);fd=-1;if(err)goto done;}
    if(anime_model_open(&old,tmp_name))goto done;
    anime_model_close(&old);
    if(rename(tmp_name,final))goto done;
    IM_LOGI("ANIME pack %s tensors=%u bytes=%u",name,packed,at);
    rc=0;
done:
    if(fd>=0)close(fd);
    if(rc)unlink(tmp_name);
    free(writer.data);free(tmp);anime_model_close(&src);return rc;
}

int anime_build_panels(void)
{
    return pack_one(ANIME_DIR,"vae") || pack_one(ANIME_DIR,"unet")?-1:0;
}

int anima_build_panels(void)
{
    const char *names[]={"dit0","dit1","dit2","dit3","vae"};
    for(unsigned i=0;i<sizeof(names)/sizeof(names[0]);i++)if(pack_one(ANIMA_DIR,names[i]))return -1;
    if(!access(ANIMA_DIR "/taew.anq",F_OK) && pack_one(ANIMA_DIR,"taew"))return -1;
    return 0;
}
