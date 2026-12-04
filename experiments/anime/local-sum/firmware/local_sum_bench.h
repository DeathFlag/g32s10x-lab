/* Isolated studio diagnostic. The four K=512 slices use the same weights as the UI. */
#include "local_sum_call.h"
IM_INCBIN(local_sum_op,LOCAL_SUM_IMAGE);

typedef struct {
    uint64_t elapsed;
    uint32_t read0,write0,read1,write1;
} LocalSample;

static Call local_args ALIGNED;
static int32_t local_done[16] ALIGNED;

static int local_device(unsigned pc,unsigned mode,unsigned pp,const uint8_t *input,const uint8_t *weights,
                        MatrixResult *sum,MatrixResult *witness,unsigned inspect,unsigned slice)
{
    unsigned bytes=pp*CO*sizeof(int32_t),id;
    local_args=(Call){(uintptr_t)input,(uintptr_t)(weights+CO*4),(uintptr_t)slots[0].bias,
                      (uintptr_t)sum->data,(uintptr_t)witness->data,pp,mode-1,inspect,slice};
    local_done[0]=-1;
    sync_buffer(&local_args,sizeof(local_args));sync_buffer(local_done,sizeof(local_done));
    if(tnpu_submit(TNPU_JOB_BACKGROUND|TNPU_JOB_KEEP_CACHE,pc,(uintptr_t)&local_args,0,0,
                   (uintptr_t)local_done,&id) || tnpu_wait(id,3500))return stop_queue();
    sys_cache_data_invalidate_by_addr(local_done,sizeof(local_done));
    if(local_done[0]!=1)return -1;
    sys_cache_data_invalidate_by_addr(sum->data,bytes);
    if(inspect)sys_cache_data_invalidate_by_addr(witness->data,bytes);
    return 0;
}

static int local_invoke(unsigned pc,unsigned mode,unsigned n,const uint8_t *input,
                         const uint8_t *weights,int32_t *out,MatrixResult *sum,MatrixResult *witness)
{
    if(!mode)return an_panel_dot(input,weights,out,n,CO,2048,CO);
    unsigned pp=(n+7u)&~7u;
    if(local_device(pc,mode,pp,input,weights,sum,witness,0,0))return -1;
    store_depth_dots(sum->data,NULL,weights,out,n,pp,CO,CO,0);
    return 0;
}

static int local_inspect(unsigned pc,unsigned n,const uint8_t *input,const uint8_t *weight,const int8_t *x,
                         const int8_t *w,MatrixResult *sum,MatrixResult *witness)
{
    unsigned p=(n+7u)&~7u;
    for(unsigned slice=0;slice<4;slice++){
        memset(sum,0xa5,sizeof(*sum));sync_buffer(sum,sizeof(*sum));
        memset(witness,0xa5,sizeof(*witness));sync_buffer(witness,sizeof(*witness));
        if(local_device(pc,1,p,input,weight,sum,witness,1,slice))return -1;
        unsigned wrong[2]={0},first[2]={0};int32_t got[2]={0},expect[2]={0};
        for(unsigned h=0;h<CO;h++){
            int32_t rows[17]={0};
            for(unsigned t=0;t<17;t++)for(unsigned k=slice*512;k<(slice+1)*512;k++)
                rows[t]+=(128+(int)x[t*2048+k])*w[h*2048+k];
            for(unsigned t=0;t<n;t++){
                unsigned j=(h&~7u)*p+t*8+(h&7u);
                int32_t value[2]={witness->data[j],sum->data[j]};
                for(unsigned src=0;src<2;src++)if(value[src]!=rows[t%17]){
                    if(!wrong[src]){first[src]=j;got[src]=value[src];expect[src]=rows[t%17];}
                    wrong[src]++;
                }
            }
        }
        for(unsigned src=0;src<2;src++)
            IM_LOGI("ANIMA inspect p=%u slice=%u source=%u wrong=%u first=%u got=%d want=%d",p,slice,src,
                    wrong[src],first[src],got[src],expect[src]);
    }
    return 0;
}

static volatile uint32_t *local_bus(unsigned offset)
{
    return (volatile uint32_t *)(uintptr_t)(0x13390000u+offset);
}

static int local_timed(unsigned pc,unsigned mode,unsigned n,const uint8_t *input,
                       const uint8_t *weights,int32_t *out,MatrixResult *sum,MatrixResult *witness,
                       LocalSample *sample)
{
    /* Manual hit counters are 64-bit AXI beats. Leave other channels untouched. */
    volatile uint32_t *control=local_bus(0x100);
    unsigned old=*control,mask=3u,manual=old|(mask<<8);
    if((old&(mask|0xff0000u)) || (*local_bus(0x104)&mask))return -1;
    *control=manual;*control=manual|(mask<<16);*control=manual;
    *control=manual|mask;
    uint64_t start=an_conv_clock();
    int rc=local_invoke(pc,mode,n,input,weights,out,sum,witness);
    sample->elapsed=an_conv_clock()-start;
    *control=manual;
    sample->read0=*local_bus(0x180)*8;sample->write0=*local_bus(0x160)*8;
    sample->read1=*local_bus(0x184)*8;sample->write1=*local_bus(0x164)*8;
    *control=old;
    return *control==old?rc:-1;
}

static int local_weights(int8_t *weights)
{
    AnimeModel model={.fd=-1};
    if(anime_model_open(&model,"/mscblk1p0/anima/dit0.anq"))return -1;
    const AnimeWeight *e=anime_weight(&model,"blocks.0.self_attn.output_proj.weight");
    int rc=-1;
    if(e && e->type==ANIME_Q8 && e->ndim==2 && e->dim[0]==2048 && e->dim[1]==2048 && e->convolution!=2)
        rc=anime_read(&model,e->offset,weights,CO*2048);
    anime_model_close(&model);
    return rc;
}

static int local_guard(MatrixResult *buf,unsigned used)
{
    sys_cache_data_invalidate_by_addr(buf,sizeof(*buf));
    for(unsigned i=0;i<64;i++)
        if((uint32_t)buf->before[i]!=0xa5a5a5a5u || (uint32_t)buf->after[i]!=0xa5a5a5a5u)return -1;
    for(unsigned i=used;i<WIDE_PT*CO;i++)if((uint32_t)buf->data[i]!=0xa5a5a5a5u)return -1;
    return 0;
}

int an_test_local_sum(void)
{
    if(backend_init())return -1;
    unsigned pc=load_device_elf("anime_local_sum.so",local_sum_opData,local_sum_opSize);
    if(!pc)return -2;
    int8_t *x=malloc(WIDE_PT*2048),*w=malloc(CO*2048);
    uint8_t *input=memalign(64,WIDE_PT*2048),*weight=memalign(64,an_panel_bytes(CO,2048));
    int32_t *gold=memalign(64,WIDE_PT*CO*4),*out=memalign(64,WIDE_PT*CO*4);
    MatrixResult *sum=memalign(64,sizeof(*sum)),*witness=memalign(64,sizeof(*witness));
    int rc=-3;
    if(!x || !w || !input || !weight || !gold || !out || !sum || !witness || local_weights(w))goto done;
    uint32_t seed=0x712f8d03u;
    int failed=0;
    IM_LOGI("ANIMA local sum start resident=%u depth=%u host=%u",resident_mask,depth_shapes,host_sum_shapes);
    for(unsigned f=0;f<2;f++){
        if(f)for(unsigned h=0;h<CO;h++)for(unsigned k=0;k<2048;k++)
            w[h*2048+k]=h%4==0?-128:h%4==1?127:h%4==2?((k&1)?-128:127):(int)(pattern(&seed)>>24)-128;
        an_pack_weights(weight,w,CO,2048);an_panel_clean(weight,an_panel_bytes(CO,2048));
        for(unsigned shape=0;shape<2;shape++){
            unsigned n=shape?256:196,pp=(n+7u)&~7u;
            /* Repeated input rows limit independent scalar reference cost on the board. */
            for(unsigned t=0;t<17;t++)for(unsigned k=0;k<2048;k++)
                x[t*2048+k]=t==0?-128:t==1?127:t==2?0:t==3?((k&1)?127:-128):(int)(pattern(&seed)>>24)-128;
            for(unsigned t=17;t<n;t++)memcpy(x+t*2048,x+t%17*2048,2048);
            for(unsigned t=0;t<17;t++)for(unsigned h=0;h<CO;h++){
                int32_t dot=0;
                for(unsigned k=0;k<2048;k++)dot+=x[t*2048+k]*w[h*2048+k];
                gold[t*CO+h]=dot;
            }
            for(unsigned t=17;t<n;t++)memcpy(gold+t*CO,gold+t%17*CO,CO*4);
            memset(input,128,pp*2048);
            an_pack_input_strip(input,x,0,n,n,2048);an_panel_clean(input,pp*2048);
            if(!f && local_inspect(pc,n,input,weight,x,w,sum,witness)){rc=-6;goto done;}
            int invalid[3]={0};
            for(unsigned rep=0;rep<4;rep++)for(unsigned seq=0;seq<3;seq++){
                unsigned mode=(seq+rep)%3;
                if(invalid[mode])continue;
                memset(out,0xe7,n*CO*4);
                memset(sum,0xa5,sizeof(*sum));sync_buffer(sum,sizeof(*sum));
                memset(witness,0xa5,sizeof(*witness));sync_buffer(witness,sizeof(*witness));
                LocalSample s={0};
                rc=local_timed(pc,mode,n,input,weight,out,sum,witness,&s);
                if(rc){IM_LOGI("ANIMA local launch failure f=%u n=%u mode=%u rc=%d",f,n,mode,rc);goto done;}
                for(unsigned j=0;j<n*CO;j++)if(out[j]!=gold[j]){
                    IM_LOGI("ANIMA local mismatch f=%u n=%u mode=%u at=%u got=%d want=%d",f,n,mode,j,out[j],gold[j]);
                    invalid[mode]=1;failed=1;break;
                }
                if(invalid[mode])continue;
                if(local_guard(sum,mode?pp*CO:0) || local_guard(witness,mode==1?pp*CO:mode==2?4:0)){
                    IM_LOGI("ANIMA local guard f=%u n=%u mode=%u",f,n,mode);rc=-5;goto done;
                }
                IM_LOGI("ANIMA local sample f=%u n=%u mode=%u rep=%u us=%u r0=%u w0=%u r1=%u w1=%u",
                        f,n,mode,rep,(unsigned)s.elapsed,s.read0,s.write0,s.read1,s.write1);
            }
        }
    }
    rc=failed?-4:0;
done:
    free(x);free(w);free(input);free(weight);free(gold);free(out);free(sum);free(witness);
    return rc;
}
