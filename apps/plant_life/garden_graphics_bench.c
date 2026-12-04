#include "garden_graphics_bench.h"
#include "garden_board.h"
#include "graphics565.h"
#include "im_time.h"
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>

enum { WIDTH=104, HEIGHT=72, STRIDE=112, PIXELS=STRIDE*HEIGHT, LIMIT=32 };
static uint16_t sprite[PIXELS],dest[PIXELS],expected[PIXELS];
static uint8_t coverage[PIXELS];
static graphics565_scratch_t scratch;
static graphics565_context_t ctx;
static uint32_t active_fence;
static const graphics565_surface_t source={sprite,PIXELS,WIDTH,HEIGHT,STRIDE};
static const graphics565_surface_t output={dest,PIXELS,WIDTH,HEIGHT,STRIDE};
static const graphics565_alpha_t mask={coverage,PIXELS,WIDTH,HEIGHT,STRIDE};
static const graphics565_command_t batch[]={
    {.op=GRAPHICS565_CLEAR,.dst=&output,.rect={0,0,WIDTH,HEIGHT},.color=0x4087},
    {.op=GRAPHICS565_BLIT,.dst=&output,.rect={4,5,70,26},.src=&source,.src_x=8,.src_y=3},
    {.op=GRAPHICS565_BLEND,.dst=&output,.rect={9,9,90,52},.src=&source,.src_x=3,.src_y=2,
     .opacity=27,.mask=&mask,.mask_x=4,.mask_y=11},
    {.op=GRAPHICS565_BLEND,.dst=&output,.rect={0,48,51,18},.src=&source,.src_x=30,.src_y=15,.opacity=12},
};

static void make_source(void)
{
    for(unsigned i=0;i<PIXELS;i++){
        sprite[i]=(uint16_t)((i*18181U)^(i>>4));
        coverage[i]=(uint8_t)((i^(i>>5))*87U);
    }
}

static uint16_t mix_reference(uint16_t under,uint16_t over,unsigned alpha)
{
    const unsigned r=(((under>>11)*(32U-alpha))+((over>>11)*alpha))/32U;
    const unsigned g=((((under>>5)&63U)*(32U-alpha))+(((over>>5)&63U)*alpha))/32U;
    const unsigned b=(((under&31U)*(32U-alpha))+((over&31U)*alpha))/32U;
    return (uint16_t)((r<<11)|(g<<5)|b);
}

static void make_expected(void)
{
    for(unsigned i=0;i<PIXELS;i++)expected[i]=0x5aa5;
    for(unsigned c=0;c<sizeof(batch)/sizeof(batch[0]);c++){
        const graphics565_command_t *cmd=&batch[c];
        for(unsigned y=0;y<cmd->rect.height;y++){
            for(unsigned x=0;x<cmd->rect.width;x++){
                uint16_t *pixel=&expected[(cmd->rect.y+y)*STRIDE+cmd->rect.x+x];
                if(cmd->op==GRAPHICS565_CLEAR)*pixel=cmd->color;
                else{
                    const uint16_t sample=sprite[(cmd->src_y+y)*STRIDE+cmd->src_x+x];
                    unsigned alpha=cmd->opacity;
                    if(cmd->mask)alpha=(alpha*coverage[(cmd->mask_y+y)*STRIDE+cmd->mask_x+x]+127U)/255U;
                    *pixel=cmd->op==GRAPHICS565_BLIT?sample:mix_reference(*pixel,sample,alpha);
                }
            }
        }
    }
}

static uint32_t test_batch(unsigned samples,graphics565_engine_t engine,unsigned *mismatches,
                            unsigned *tiles,int *rc)
{
    uint32_t observed[LIMIT];
    for(unsigned run=0;run<=samples;run++){
        for(unsigned i=0;i<PIXELS;i++)dest[i]=0x5aa5;
        const uint32_t start=garden_board_us();
        *rc=graphics565_submit(&ctx,batch,sizeof(batch)/sizeof(batch[0]),engine,
                               engine==GRAPHICS565_V0?&scratch:NULL,&active_fence);
        if(*rc)return 0;
        do{
            *rc=graphics565_poll(&ctx,active_fence);
            if(*rc!=GRAPHICS565_PENDING)break;
            if(garden_board_us()-start>180000U){
                if(graphics565_discard(&ctx,active_fence)==GRAPHICS565_OK)active_fence=0;
                *rc=GRAPHICS565_BUSY;
                return 0;
            }
        }while(1);
        const uint32_t elapsed=garden_board_us()-start;
        active_fence=0;
        if(*rc)return 0;
        for(unsigned i=0;i<PIXELS;i++)*mismatches+=dest[i]!=expected[i];
        *tiles=ctx.stats.v0_tiles;
        if(run){
            unsigned j=run-1;
            for(;j && observed[j-1]>elapsed;j--)observed[j]=observed[j-1];
            observed[j]=elapsed;
        }
    }
    return observed[samples/2U];
}

int garden_graphics_bench(unsigned samples,void (*log)(const char *))
{
    if(!samples || samples>LIMIT)return GRAPHICS565_INVALID;
    if(active_fence && graphics565_discard(&ctx,active_fence)!=GRAPHICS565_OK)return GRAPHICS565_BUSY;
    active_fence=0;
    make_source();
    make_expected();
    int rc=0;
    unsigned mismatches=0,tiles=0;
    uint32_t cpu=test_batch(samples,GRAPHICS565_CPU,&mismatches,&tiles,&rc),v0=0;
    if(!rc)v0=test_batch(samples,GRAPHICS565_V0,&mismatches,&tiles,&rc);
    if(!rc && (mismatches || !tiles))rc=GRAPHICS565_FAILED;
    char line[220];
    snprintf(line,sizeof(line),"IMGACCEL bench mode=gfx commands=%u samples=%u cpu_p50_us=%" PRIu32
        " v0_p50_us=%" PRIu32 " v0_tiles=%u mismatches=%u rc=%d",
        (unsigned)(sizeof(batch)/sizeof(batch[0])),samples,cpu,v0,tiles,mismatches,rc);
    log(line);
    return rc;
}
