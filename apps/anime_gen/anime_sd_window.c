#include "anime_model.h"
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int timed_read(AnimeModel *m,uint32_t offset,uint8_t *out,unsigned bytes,
                      uint64_t (*now)(void),uint64_t *total)
{
    uint64_t start=now();
    int rc=anime_read(m,offset,out,bytes);
    *total+=now()-start;
    return rc;
}

int anime_sd_window_benchmark(const char *path,uint64_t (*now)(void))
{
    enum { SECTOR=512, PAIRS=8, MAX_PANEL=264192 };
    const unsigned lengths[]={33024,132096,MAX_PANEL};
    AnimeModel m={.fd=-1};
    if(anime_model_open(&m,path))return -1;
    const AnimeWeight *w=anime_weight(&m,"blocks.0.self_attn.q_proj.weight");
    uint8_t *direct=memalign(64,MAX_PANEL+64);
    uint8_t *window=memalign(64,MAX_PANEL+2*SECTOR+64);
    int rc=-1;
    if(!w || w->type!=ANIME_PANELS || w->bytes<MAX_PANEL+2*SECTOR || !direct || !window)goto end;
    for(unsigned i=0;i<sizeof(lengths)/sizeof(lengths[0]);i++){
        unsigned bytes=lengths[i],head=w->offset%SECTOR;
        unsigned window_bytes=(head+bytes+SECTOR-1)/SECTOR*SECTOR;
        unsigned sectors=(w->bytes-bytes-SECTOR)/SECTOR;
        for(unsigned window_first=0;window_first<2;window_first++){
            uint64_t direct_us=0,window_us=0;
            for(unsigned j=0;j<PAIRS;j++){
                uint32_t offset=w->offset+((j*977U+31U)%sectors)*SECTOR;
                direct[bytes]=0x6b;window[window_bytes]=0xa6;
                if(window_first && timed_read(&m,offset-head,window,window_bytes,now,&window_us))goto end;
                if(timed_read(&m,offset,direct,bytes,now,&direct_us))goto end;
                if(!window_first && timed_read(&m,offset-head,window,window_bytes,now,&window_us))goto end;
                if(direct[bytes]!=0x6b || window[window_bytes]!=0xa6 || memcmp(direct,window+head,bytes))goto end;
            }
            printf("ANIMA sdwindow bytes=%u head=%u first=%u pairs=%u direct_us=%llu window_us=%llu match=1\n",
                   bytes,head,window_first,PAIRS,(unsigned long long)direct_us,(unsigned long long)window_us);
        }
    }
    rc=0;
end:
    free(window);free(direct);anime_model_close(&m);return rc;
}

#ifdef ANIME_TNPU
#include "anime_board.h"
#include "anime_fat_extent.h"
#include "im_shell.h"
#include <systick.h>

static uint64_t sd_now(void){return systick_get_time_us();}

static int extent_pairs(AnimeModel *model,const AnimeWeight *weight,unsigned bytes,unsigned reverse,
                        uint8_t *ordinary,uint8_t *mapped)
{
    enum { PAIRS=4, SECTOR=512 };
    uint64_t elapsed[2]={0,0};
    AnimeFatReadStats totals[2]={{0}};
    uint8_t *buffers[]={ordinary,mapped};
    unsigned available=(weight->bytes-bytes)/SECTOR+1;
    for(unsigned j=0;j<PAIRS;j++){
        uint32_t offset=weight->offset+((j*977U+31U)%available)*SECTOR;
        for(unsigned t=0;t<2;t++){
            unsigned mode=t^reverse;
            buffers[mode][bytes]=0x5b;
            anime_fat_extent_set_limit(mode?512U*1024:0);
            anime_fat_meter_start();
            int rc=timed_read(model,offset,buffers[mode],bytes,sd_now,elapsed+mode);
            AnimeFatReadStats part=anime_fat_meter_stop();
            if(rc || buffers[mode][bytes]!=0x5b)return -1;
            totals[mode].direct+=part.direct;totals[mode].widened+=part.widened;totals[mode].sectors+=part.sectors;
        }
        if(memcmp(ordinary,mapped,bytes))return -1;
    }
    printf("ANIMA sdextent bytes=%u reverse=%u pairs=%u ordinary_us=%llu mapped_us=%llu direct=%u,%u widened=%u sectors=%u,%u match=1\n",
           bytes,reverse,PAIRS,(unsigned long long)elapsed[0],(unsigned long long)elapsed[1],
           totals[0].direct,totals[1].direct,totals[1].widened,totals[0].sectors,totals[1].sectors);
    return (totals[0].direct && totals[1].direct && !totals[0].widened)?0:-1;
}

static int compare_extents(int argc,char **argv,void *unused)
{
    (void)argv;(void)unused;
    if(argc!=1 || !anime_claim()){im_shell_printf("ANIMA sdextent done rc=-1\n");return -1;}
    const unsigned lengths[]={131328,525312,1050624};
    AnimeModel model={.fd=-1};
    uint8_t *ordinary=NULL,*mapped=NULL;
    unsigned saved=anime_fat_extent_set_limit(0);
    int rc=-1;
    if(anime_model_open(&model,ANIMA_DIR "/dit0.tnq"))goto done;
    const AnimeWeight *weight=anime_weight(&model,"blocks.0.self_attn.q_proj.weight");
    unsigned type,sector,cluster,fragments;
    if(!weight || weight->type!=ANIME_PANELS || weight->bytes<lengths[2] ||
       anime_fat_layout(model.fd,&type,&sector,&cluster,&fragments))goto done;
    printf("ANIMA sdextent fs=%u sector=%u cluster_sectors=%u extents=%u\n",type,sector,cluster,fragments);
    ordinary=memalign(64,lengths[2]+64);mapped=memalign(64,lengths[2]+64);
    if(!ordinary || !mapped)goto done;
    for(unsigned i=0;i<sizeof(lengths)/sizeof(lengths[0]);i++)
        for(unsigned reverse=0;reverse<2;reverse++)
            if(extent_pairs(&model,weight,lengths[i],reverse,ordinary,mapped))goto done;
    rc=0;
done:
    anime_fat_extent_set_limit(saved);
    free(mapped);free(ordinary);anime_model_close(&model);
    anime_release();
    im_shell_printf("ANIMA sdextent done rc=%d\n",rc);
    return rc;
}

static int compare_windows(int argc,char **argv,void *unused)
{
    (void)argv;(void)unused;
    if(argc!=1 || !anime_claim()){im_shell_printf("ANIMA sdwindow done rc=-1\n");return -1;}
    int rc=anime_sd_window_benchmark(ANIMA_DIR "/dit0.tnq",sd_now);
    anime_release();
    im_shell_printf("ANIMA sdwindow done rc=%d\n",rc);
    return rc;
}

void anime_register_sd_window(void)
{
    static const im_shell_command_t command={.name="animasdwindow",.usage="animasdwindow",
        .help="compare checked SD panel reads in both orders",.handler=compare_windows};
    static const im_shell_command_t extents={.name="animasdextent",.usage="animasdextent",
        .help="time checked indexed reads across contiguous FAT clusters",.handler=compare_extents};
    im_shell_register_command(&command);
    im_shell_register_command(&extents);
}
#endif
