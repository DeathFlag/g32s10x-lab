#include "anime_panel.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {unsigned positions,first,n,depth;} InputCase;
typedef struct {uint64_t cost[3];unsigned checked,faster;} InputTrial;

static uint64_t median3(uint64_t a,uint64_t b,uint64_t c)
{
    if(a>b){uint64_t tmp=a;a=b;b=tmp;}
    if(b>c)b=c;
    return a>b?a:b;
}

static size_t panel_size(const InputCase *s)
{
    return (size_t)((s->positions+7U)&~7U)*an_align64(s->depth);
}

static InputTrial measure(const InputCase *s,const int8_t *x,uint8_t *out,uint8_t *reference)
{
    static const AnInputPolicy policy[]={AN_INPUT_STOCK,AN_INPUT_WORDS,AN_INPUT_TILED};
    InputTrial r={{0},3,0};
    uint64_t times[3][3];
    size_t bytes=panel_size(s),valid=(size_t)s->n*s->depth;
    unsigned loops=(unsigned)(49152U/valid);
    if(!loops)loops=1;
    an_input_allow(AN_INPUT_STOCK);
    memset(reference,0x5b,bytes+32);
    an_pack_input_strip(reference+16,x,s->first,s->n,s->positions,s->depth);
    for(unsigned rep=0;rep<3;rep++)for(unsigned turn=0;turn<3;turn++){
        unsigned arm=(rep+turn)%3;
        an_input_allow(policy[arm]);
        memset(out,0x5b,bytes+32);
        AnInputPackStats before=an_input_stats();
        uint64_t start=an_conv_clock();
        for(unsigned j=0;j<loops;j++)
            an_pack_input_strip(out+16,x,s->first,s->n,s->positions,s->depth);
        times[arm][rep]=an_conv_clock()-start;
        AnInputPackStats after=an_input_stats();
        int ok=after.strips-before.strips==loops && after.bytes-before.bytes==valid*loops &&
            after.word_strips-before.word_strips==(arm==1?loops:0) &&
            after.tiled_strips-before.tiled_strips==(arm==2?loops:0) &&
            after.optimized_bytes-before.optimized_bytes==(arm?valid*loops:0) &&
            !memcmp(out,reference,bytes+32);
        if(!ok){
            if(!arm)r.checked=0;
            else r.checked&=~(1U<<(arm-1));
        }
    }
    for(unsigned arm=0;arm<3;arm++)
        r.cost[arm]=median3(times[arm][0],times[arm][1],times[arm][2]);
    for(unsigned arm=1;arm<3;arm++){
        unsigned wins=0;
        for(unsigned rep=0;rep<3;rep++)wins+=times[arm][rep]<times[0][rep];
        if((r.checked&(1U<<(arm-1))) && wins>=2 && r.cost[arm] && r.cost[0] &&
           r.cost[arm]*100<r.cost[0]*99)r.faster|=1U<<(arm-1);
    }
    printf("ANIMA input trial g=%u n=%u k=%u first=%u p=%u loops=%u stock_us=%lu words_us=%lu tiled_us=%lu ok=%u faster=%u\n",
           an_input_group(s->n,s->depth),s->n,s->depth,s->first,s->positions,loops,
           (unsigned long)r.cost[0],(unsigned long)r.cost[1],(unsigned long)r.cost[2],r.checked,r.faster);
    return r;
}

void an_tune_input_pack(void)
{
    /* Two actual packing regimes per class. Exercise complete panels, partial
     * strips, odd position counts, and the tail added by the hardware layout. */
    static const InputCase cases[][2]={
        {{19,8,11,72},{64,0,16,128}},
        {{53,0,53,72},{256,0,256,128}},
        {{19,8,11,512},{64,0,16,2048}},
        {{71,5,64,512},{144,0,144,1024}}
    };
    size_t capacity=0;
    for(unsigned group=0;group<4;group++)for(unsigned j=0;j<2;j++){
        size_t bytes=panel_size(&cases[group][j]);
        if(bytes>capacity)capacity=bytes;
    }
    AnInputPolicy old=an_input_allow(AN_INPUT_STOCK);
    unsigned checked=0,auto_mask=0;
    /* One allocation also handles failure without leaving a partial plan. */
    size_t stride=(capacity+32+15U)&~(size_t)15U;
    uint8_t *storage=malloc(3*stride);
    if(storage){
        uint32_t state=0x51c80b17U;
        for(size_t i=0;i<capacity;i++){
            state=1664525U*state+1013904223U;
            storage[i]=(uint8_t)(state>>24);
        }
        an_input_install(255U,0);
        for(unsigned group=0;group<4;group++){
            unsigned good=3,faster=3,bit=1U<<group;
            uint64_t word_us=0,tile_us=0;
            for(unsigned j=0;j<2;j++){
                InputTrial row=measure(&cases[group][j],(const int8_t *)storage,storage+stride,storage+2*stride);
                good&=row.checked;faster&=row.faster;
                word_us+=row.cost[1];tile_us+=row.cost[2];
            }
            if(good&1)checked|=bit;
            if(good&2)checked|=bit<<4;
            if((faster&2) && (!(faster&1) || tile_us<word_us))auto_mask|=bit<<4;
            else if(faster&1)auto_mask|=bit;
        }
        free(storage);
    }
    an_input_install(checked,auto_mask);an_input_allow(old);
    printf("ANIMA input checked=%u enabled=%u\n",checked,auto_mask);
    fflush(stdout);
}
