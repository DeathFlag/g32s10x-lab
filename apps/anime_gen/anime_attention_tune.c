#include "anime_panel.h"
#include "anime_math.h"
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint8_t *input,*weight;
    int32_t *dots;
    float *first,*second;
    float gain[AN_PANEL_POSITIONS],scale[2*AN_PANEL_ROWS];
} AttentionTrial;

/* Each arm retains all rows for the numerical check. Its live score scaling,
 * maximum and value accumulation use the same operation order as a draw. */
static int trial(AttentionTrial *s,unsigned n,unsigned head,int value,int direct,float *out,uint64_t *elapsed)
{
    unsigned rows=value?head:64,depth=value?64:head;
    size_t words=(size_t)n*rows;
    for(size_t i=0;i<words;i++)out[i]=(float)((int)(i%113)-54)*.03125f;
    uint64_t start=an_conv_clock();
    AnAttentionTile tiles[2];
    if(direct){
        if(an_panel_attention_output(s->input,s->weight,n,rows,depth,tiles))return -1;
    }else if(an_panel_dot_groups(s->input,s->weight,s->dots,n,rows,depth,rows,NULL))return -1;
    if(value){
        if(direct){
            an_attention_tiles_accumulate(tiles,rows,out,rows,n,n,s->gain,s->scale);
        }else for(unsigned t=0;t<n;t++)an_accumulate_scaled(out+t*rows,s->dots+t*rows,s->gain[t],s->scale,rows);
    }else{
        float inv=1.f/sqrtf((float)head);
        for(unsigned t=0;t<n;t++){
            float *scores=out+t*rows,peak=-INFINITY;
            if(direct)peak=an_attention_tile_scores(tiles,t,n,s->gain[t],s->scale,inv,scores);
            else peak=an_attention_scores(s->dots+t*rows,s->gain[t],s->scale,inv,scores,rows);
            out[words+t]=peak;
        }
    }
    *elapsed=an_conv_clock()-start;return 0;
}

static int check(AttentionTrial *s,unsigned n,unsigned head,int value,int8_t *raw,int8_t *weights,int *faster)
{
    unsigned rows=value?head:64,depth=value?64:head;
    for(unsigned i=0;i<n;i+=8)an_pack_input_strip(s->input,raw+(size_t)i*depth,i,8,n,depth);
    an_panel_clean(s->input,n*an_align64(depth));
    size_t packed=0;
    for(unsigned r=0;r<rows;r+=AN_PANEL_ROWS){
        unsigned count=rows-r<AN_PANEL_ROWS?rows-r:AN_PANEL_ROWS;
        an_pack_weights(s->weight+packed,weights+r*depth,count,depth);
        packed+=an_panel_bytes(count,depth);
    }
    an_panel_clean(s->weight,packed);
    uint64_t old_a,new_a,new_b,old_b;
    size_t bytes=((size_t)n*rows+(value?0:n))*sizeof(float);
    if(trial(s,n,head,value,0,s->first,&old_a) || trial(s,n,head,value,1,s->second,&new_a) || memcmp(s->first,s->second,bytes) ||
       trial(s,n,head,value,1,s->second,&new_b) || trial(s,n,head,value,0,s->first,&old_b) || memcmp(s->first,s->second,bytes))return -1;
    *faster=new_a+new_b<old_a+old_b;
    printf("%s attention trial n=%u value=%d staged_us=%lu direct_us=%lu faster=%d\n",
           head==40?"SOTE":"ANIMA",n,value,
           (unsigned long)((old_a+old_b)/2),(unsigned long)((new_a+new_b)/2),*faster);
    return 0;
}

void an_tune_attention_output(void)
{
    AttentionTrial s={0};unsigned checked=0,selected=0,sote_checked=0,sote_selected=0;
    const unsigned max=AN_PANEL_POSITIONS,rows=2*AN_PANEL_ROWS;
    int8_t *raw=malloc(max*rows),*weights=malloc(rows*AN_PANEL_ROWS);
    s.input=memalign(64,max*rows);s.weight=memalign(64,2*an_panel_bytes(AN_PANEL_ROWS,AN_PANEL_ROWS));
    s.dots=malloc(max*rows*sizeof(*s.dots));
    s.first=malloc(max*(rows+1)*sizeof(float));s.second=malloc(max*(rows+1)*sizeof(float));
    an_attention_output_select(0);
    if(raw && weights && s.input && s.weight && s.dots && s.first && s.second){
        for(unsigned j=0;j<max*rows;j++)raw[j]=(int)((j*31U+j/11U)%255)-127;
        for(unsigned j=0;j<rows*AN_PANEL_ROWS;j++)weights[j]=(int)((j*19U+j/7U)%255)-127;
        for(unsigned j=0;j<max;j++)s.gain[j]=(float)(1+j%37)*.00039f;
        for(unsigned j=0;j<rows;j++)s.scale[j]=(float)(1+j%29)*.00071f;
        static const unsigned sizes[]={64,128,144,256};
        for(unsigned i=0;i<sizeof(sizes)/sizeof(sizes[0]);i++)for(unsigned value=0;value<2;value++){
            int faster=0;unsigned bit=an_mlp_shape(sizes[i])<<(4U*value);
            if(!check(&s,sizes[i],128,(int)value,raw,weights,&faster)){checked|=bit;if(faster)selected|=bit;}
            if(!check(&s,sizes[i],40,(int)value,raw,weights,&faster)){sote_checked|=bit;if(faster)sote_selected|=bit;}
        }
    }
    free(raw);free(weights);free(s.input);free(s.weight);free(s.dots);free(s.first);free(s.second);
    an_attention_output_select(selected|(sote_selected<<8));
    printf("SOTE attention output checked=%u enabled=%u\n",sote_checked,sote_selected);
    printf("ANIMA attention output checked=%u enabled=%u\n",checked,selected);
}
