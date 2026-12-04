#include "graphics_lab_2d.h"
#include "graphics565.h"
#include "im_shell.h"
#include "im_time.h"

#include <inttypes.h>
#include <stdint.h>
#include <stdlib.h>

enum { W=168,H=120,PITCH=176,PIXELS=PITCH*H,SW=40,SH=40,SP=48,M=SP*SH,LIMIT=96 };
static uint16_t canvas[PIXELS],gold[PIXELS],sprite[M];
static uint8_t coverage[M];
static graphics565_scratch_t scratch;
static graphics565_context_t context;
static uint32_t active_fence;
static const graphics565_surface_t target={canvas,PIXELS,W,H,PITCH};
static const graphics565_surface_t texture={sprite,M,SW,SH,SP};
static const graphics565_alpha_t mask={coverage,M,SW,SH,SP};

static const graphics565_command_t commands[]={
    {.op=GRAPHICS565_CLEAR,.dst=&target,.rect={0,0,W,H},.color=0x0865},
    {.op=GRAPHICS565_BLIT,.dst=&target,.rect={4,4,32,21},.src=&texture,.src_x=1,.src_y=2},
    {.op=GRAPHICS565_SPRITE,.dst=&target,.src=&texture,.opacity=32,.mask=&mask,
     .sprite={.x=-11,.y=4,.width=56,.height=50,.src_width=40,.src_height=40,.rotation=GRAPHICS565_ROTATE_0}},
    {.op=GRAPHICS565_SPRITE,.dst=&target,.src=&texture,.opacity=26,.mask=&mask,
     .sprite={.x=43,.y=18,.width=56,.height=71,.src_width=40,.src_height=40,.rotation=GRAPHICS565_ROTATE_90}},
    {.op=GRAPHICS565_SPRITE,.dst=&target,.src=&texture,.opacity=32,.mask=&mask,
     .sprite={.x=105,.y=68,.width=72,.height=64,.src_width=40,.src_height=40,.rotation=GRAPHICS565_ROTATE_180}},
    {.op=GRAPHICS565_SPRITE,.dst=&target,.src=&texture,.opacity=29,.mask=&mask,
     .sprite={.x=3,.y=79,.width=25,.height=61,.src_width=40,.src_height=40,.rotation=GRAPHICS565_ROTATE_270}},
    {.op=GRAPHICS565_BLEND,.dst=&target,.rect={18,62,40,40},.src=&texture,.opacity=27,.mask=&mask},
    {.op=GRAPHICS565_BLEND,.dst=&target,.rect={125,5,40,40},.src=&texture,.opacity=20},
};

static void assets(void)
{
    for(unsigned y=0;y<SH;y++){
        for(unsigned x=0;x<SW;x++){
            const int dx=(int)x-20,dy=(int)y-20;
            const unsigned d2=(unsigned)(dx*dx+dy*dy);
            const unsigned tint=(x*11U+y*19U)^((x+y)*31U);
            const unsigned at=y*SP+x;
            sprite[at]=(uint16_t)((tint&0xf800U)|((tint<<2)&0x07e0U)|(tint&31U));
            coverage[at]=(uint8_t)(d2>=410U?0U:d2<315U?255U:((410U-d2)*255U)/95U);
        }
    }
}

static void sorted_insert(uint32_t *items,unsigned used,uint32_t val)
{
    unsigned pos=used;
    while(pos && items[pos-1]>val){ items[pos]=items[pos-1]; --pos; }
    items[pos]=val;
}

struct measurement {
    uint32_t p50,p95,hash;
    unsigned v0_tiles,pixels_differ;
};

static int bench(unsigned samples,graphics565_engine_t engine,struct measurement *out)
{
    uint32_t times[LIMIT];
    const uint16_t guard=0x5aa5U;
    out->hash=UINT32_C(2166136261);
    for(unsigned run=0;run<=samples;run++){
        for(unsigned i=0;i<PIXELS;i++)canvas[i]=guard;
        const uint32_t now=(uint32_t)sys_time_get_us();
        uint32_t fence;
        int rc=graphics565_submit(&context,commands,sizeof(commands)/sizeof(commands[0]),engine,
            engine==GRAPHICS565_V0?&scratch:NULL,&fence);
        if(rc)return rc;
        active_fence=fence;
        do{
            rc=graphics565_poll(&context,fence);
            if(rc!=GRAPHICS565_PENDING)break;
            if((uint32_t)sys_time_get_us()-now>200000U){
                if(graphics565_discard(&context,fence)==GRAPHICS565_OK)active_fence=0;
                return GRAPHICS565_BUSY;
            }
        }while(1);
        const uint32_t elapsed=(uint32_t)sys_time_get_us()-now;
        active_fence=0;
        if(rc)return rc;
        out->v0_tiles=context.stats.v0_tiles;
        for(unsigned i=0;i<PIXELS;i++){
            if(engine==GRAPHICS565_CPU)gold[i]=canvas[i];
            else if(canvas[i]!=gold[i])out->pixels_differ++;
            if(i%PITCH>=W && canvas[i]!=guard)out->pixels_differ++;
            if(run)out->hash=(out->hash^canvas[i])*UINT32_C(16777619);
        }
        if(run)sorted_insert(times,run-1U,elapsed);
    }
    out->p50=times[samples/2U];
    out->p95=times[(samples*95U+99U)/100U-1U];
    return out->pixels_differ?GRAPHICS565_FAILED:0;
}

int graphics_lab_2d_command(int argc,char **argv)
{
    char *end=NULL;
    const unsigned long request=argc>1?strtoul(argv[1],&end,10):24U;
    if(argc>2 || (end && (end==argv[1] || *end)) || !request || request>LIMIT)return -1;

    int rc=0;
    if(active_fence && graphics565_discard(&context,active_fence)!=GRAPHICS565_OK)
        rc=GRAPHICS565_BUSY;
    if(!rc)active_fence=0;
    struct measurement cpu={0},v0={0};
    if(!rc){
        assets();
        rc=bench((unsigned)request,GRAPHICS565_CPU,&cpu);
    }
    if(!rc)rc=bench((unsigned)request,GRAPHICS565_V0,&v0);
    if(!rc && (!v0.v0_tiles || cpu.hash!=v0.hash))rc=GRAPHICS565_FAILED;
    im_shell_printf("GLAB bench2d samples=%u commands=%u cpu_p50_us=%" PRIu32
        " cpu_p95_us=%" PRIu32 " v0_p50_us=%" PRIu32 " v0_p95_us=%" PRIu32
        " v0_tiles=%u hash=%08" PRIx32 " v0_hash=%08" PRIx32 " mismatches=%u rc=%d\n",
        (unsigned)request,(unsigned)(sizeof(commands)/sizeof(commands[0])),
        cpu.p50,cpu.p95,v0.p50,v0.p95,v0.v0_tiles,cpu.hash,v0.hash,
        cpu.pixels_differ+v0.pixels_differ,rc);
    return rc;
}
