#include "anime_math.h"
#include "anime_panel.h"
#include <fcntl.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { TEXT_ROWS=64, MAX_DEPTH=4096, SAMPLES=4 };

typedef struct {
    uint16_t *raw;
    int8_t *codes;
    uint8_t *live,*prepared;
    AnimeBf16Int8 *table;
} TextBuffers;

typedef struct { uint64_t read,convert,pack,prepared; } TextTimes;

static int text_projection(const AnimeWeight *w,unsigned depth)
{
    return w->type==ANIME_BF16 && w->ndim==2 && w->dim[1]==depth && !(w->dim[0]%TEXT_ROWS) &&
           strcmp(w->name,"embed_tokens.weight") && strcmp(w->name,"embed.weight");
}

static unsigned row_offsets(const AnimeModel *m,unsigned depth,uint32_t offsets[SAMPLES])
{
    unsigned total=0;
    for(unsigned i=0;i<m->count;i++)if(text_projection(m->entries+i,depth))total+=m->entries[i].dim[0]/TEXT_ROWS;
    unsigned base=0,j=0;
    for(unsigned i=0;i<m->count && j<SAMPLES;i++){
        const AnimeWeight *w=m->entries+i;
        if(!text_projection(w,depth))continue;
        unsigned groups=w->dim[0]/TEXT_ROWS;
        while(j<SAMPLES){
            unsigned slot=(2*j+1)*total/(2*SAMPLES);
            if(slot>=base+groups)break;
            offsets[j++]=w->offset+(slot-base)*TEXT_ROWS*depth*2;
        }
        base+=groups;
    }
    return j==SAMPLES?total:0;
}

static int prepare(AnimeModel *m,uint32_t offset,unsigned depth,TextBuffers *b,uint64_t (*now)(void),TextTimes *t)
{
    uint64_t start=now();
    if(anime_read(m,offset,b->raw,2*TEXT_ROWS*depth))return -1;
    uint64_t read=now();
    float *scales=(float *)(void *)b->live;
    for(unsigned row=0;row<TEXT_ROWS;row++)
        if(anime_bf16_int8_row(b->table,b->raw+row*depth,b->codes+row*depth,depth,scales+row))return -1;
    uint64_t converted=now();
    an_pack_weights(b->live+TEXT_ROWS*sizeof(float),b->codes,TEXT_ROWS,depth);
    uint64_t packed=now();
    t->read+=read-start;t->convert+=converted-read;t->pack+=packed-converted;
    return 0;
}

static int write_sample(int fd,const uint8_t *p,unsigned bytes)
{
    while(bytes){
        ssize_t n=write(fd,p,bytes);
        if(n<=0 || (size_t)n>bytes)return -1;
        p+=n;bytes-=(unsigned)n;
    }
    return 0;
}

static int measure_shape(AnimeModel *m,const char *name,unsigned depth,const char *scratch,TextBuffers *b,uint64_t (*now)(void))
{
    uint32_t offsets[SAMPLES];
    unsigned total=row_offsets(m,depth,offsets);
    if(!total)return 0;
    unsigned bytes=TEXT_ROWS*sizeof(float)+an_panel_bytes(TEXT_ROWS,depth);
    char file[192];int fd=-1,rc=-1;
    for(unsigned id=0;id<4 && fd<0;id++){
        if(snprintf(file,sizeof(file),"%s/TXIO%02u.TMP",scratch,id)>=(int)sizeof(file))return -1;
        fd=open(file,O_WRONLY|O_CREAT|O_EXCL,0600);
    }
    if(fd<0)return -1;
    AnimeModel prepared={.fd=-1};
    TextTimes setup={0};
    for(unsigned j=0;j<SAMPLES;j++){
        if(prepare(m,offsets[j],depth,b,now,&setup) || write_sample(fd,b->live,bytes))goto done;
    }
    int close_rc=close(fd);fd=-1;
    if(close_rc)goto done;
    prepared.fd=open(file,O_RDONLY);
    if(prepared.fd<0)goto done;
    prepared.size=SAMPLES*bytes;
#ifdef ANIME_TNPU
    prepared.fat_index=anime_fat_index(prepared.fd,0);
#endif
    for(unsigned reverse=0;reverse<2;reverse++){
        TextTimes t={0};
        for(unsigned j=0;j<SAMPLES;j++){
            for(unsigned trial=0;trial<2;trial++){
                if(trial==reverse){
                    if(prepare(m,offsets[j],depth,b,now,&t))goto done;
                }else{
                    uint64_t start=now();
                    if(anime_read(&prepared,j*bytes,b->prepared,bytes))goto done;
                    t.prepared+=now()-start;
                }
            }
            if(memcmp(b->live,b->prepared,bytes))goto done;
        }
        printf("ANIMA textio %s depth=%u groups=%u reverse=%u samples=%u read_us=%llu convert_us=%llu pack_us=%llu prepared_us=%llu match=1\n",
               name,depth,total,reverse,SAMPLES,(unsigned long long)t.read,(unsigned long long)t.convert,
               (unsigned long long)t.pack,(unsigned long long)t.prepared);
    }
    rc=1;
done:
    if(fd>=0)close(fd);
    anime_model_close(&prepared);
    if(unlink(file))rc=-1;
    return rc;
}

int anime_text_storage_probe(const char *directory,const char *scratch,uint64_t (*now)(void))
{
    const char *names[]={"qwen","adapter"};
    const unsigned depths[]={1024,2048,3072,4096};
    unsigned bytes=TEXT_ROWS*sizeof(float)+an_panel_bytes(TEXT_ROWS,MAX_DEPTH);
    TextBuffers b={.raw=memalign(64,2*TEXT_ROWS*MAX_DEPTH),.codes=malloc(TEXT_ROWS*MAX_DEPTH),
                   .live=memalign(64,bytes),.prepared=memalign(64,bytes),.table=calloc(1,sizeof(AnimeBf16Int8))};
    AnimeModel model={.fd=-1};int rc=-1;
    if(!b.raw || !b.codes || !b.live || !b.prepared || !b.table)goto done;
    for(unsigned i=0;i<sizeof(names)/sizeof(names[0]);i++){
        char path[192];
        if(snprintf(path,sizeof(path),"%s/%s.anq",directory,names[i])>=(int)sizeof(path) || anime_model_open(&model,path))goto done;
        unsigned measured=0;
        for(unsigned d=0;d<sizeof(depths)/sizeof(depths[0]);d++){
            int shape=measure_shape(&model,names[i],depths[d],scratch,&b,now);
            if(shape<0)goto done;
            measured+=(unsigned)shape;
        }
        if(!measured)goto done;
        anime_model_close(&model);
    }
    rc=0;
done:
    anime_model_close(&model);free(b.table);free(b.prepared);free(b.live);free(b.codes);free(b.raw);
    return rc;
}

#ifdef ANIME_TNPU
#include "anime_board.h"
#include "anime_fat_extent.h"
#include "im_shell.h"
#include <systick.h>

static uint64_t text_clock(void){return systick_get_time_us();}

static int text_io(int argc,char **argv,void *unused)
{
    (void)argv;(void)unused;
    if(argc!=1 || !anime_claim()){im_shell_printf("ANIMA textio done rc=-1\n");return -1;}
    unsigned limit=anime_fat_extent_set_limit(512U*1024);
    int rc=anime_text_storage_probe(ANIMA_DIR,ANIMA_DIR,text_clock);
    anime_fat_extent_set_limit(limit);anime_release();
    im_shell_printf("ANIMA textio done rc=%d\n",rc);return rc;
}

void anime_register_text_storage(void)
{
    static const im_shell_command_t cmd={.name="animatxtio",.usage="animatxtio",
        .help="compare current and prepared text weights on this card",.handler=text_io};
    im_shell_register_command(&cmd);
}
#endif
