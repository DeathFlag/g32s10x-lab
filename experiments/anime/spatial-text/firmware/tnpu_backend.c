#include "tnpu_base.h"
#include "im_cache.h"
#include "im_time.h"
#include "anime_panel.h"
#include "anime_math.h"
#include "anime_batch.h"
#include "im_log.h"
#include <malloc.h>
#include "im_include_bin.h"
#include "licn_ifull_abi.h"
#include "linear_offsets.h"
#include <stdint.h>
#include <string.h>
#if defined(__riscv_xingenicaie)
#include "anime_half_aie.h"
#endif

IM_INCBIN(anime_op,ANIME_TNPU_DATA_DIR "/linear.so");
IM_INCBIN(anime_params,ANIME_TNPU_DATA_DIR "/uranus_kernel_final.dat");
#ifdef ANIME_BATCH_DIR
IM_INCBIN(anime_batch,ANIME_BATCH_DIR "/batch.so");
IM_INCBIN(anime_resident,ANIME_BATCH_DIR "/resident.so");
#endif
#define ALIGNED __attribute__((aligned(64)))
enum { PT=64, WIDE_PT=256, CO=64, CI=512 };
typedef struct {
    LicnKparam param ALIGNED;
    LicnWorkspace workspace ALIGNED;
    LicnTensor tensors[5] ALIGNED;
    LicnRoll roll ALIGNED;
    uint8_t settings[0x154] ALIGNED;
    int32_t done[16] ALIGNED;
    int32_t bias[CO*2] ALIGNED;
    unsigned id;
} MatrixJob;
static MatrixJob slots[AN_DEPTH_SLICES] ALIGNED;
static uint8_t packed_input[WIDE_PT*CI] ALIGNED,packed_weight[CO*CI] ALIGNED;
typedef struct { int32_t before[64],data[WIDE_PT*CO],after[64]; } MatrixResult;
static MatrixResult result_tile ALIGNED,other_tile ALIGNED;
static MatrixResult *extra_tiles;
#define raw result_tile.data
/* Flattening a pointwise layer as H x W is exact. Only layouts checked
 * against full-range signed integer products on this device may be selected. */
static uint16_t spatial_width[4][8];
static int spatial_200_enabled=1;
static unsigned spatial_200_jobs;
unsigned an_spatial_200_jobs(void){return spatial_200_jobs;}
int an_spatial_200_allow(int enabled)
{
    int old=spatial_200_enabled;spatial_200_enabled=enabled;return old;
}
static unsigned entry,disabled,jobs;
static int queued_slices;
static unsigned batch_entry;
static unsigned resident_entry,resident_mask,resident_jobs;
static int resident_enabled=1;
unsigned an_resident_jobs(void){return resident_jobs;}
unsigned an_resident_shapes(void){return resident_mask;}
int an_resident_allow(int enabled)
{
    int old=resident_enabled;resident_enabled=enabled;return old;
}
static unsigned short_jobs;
static int short_enabled;
unsigned an_short_jobs(void){return short_jobs;}
unsigned an_short_control(int enable){short_enabled=enable;return enable?resident_mask&~3u:0;}
static unsigned resident_bit(unsigned p)
{
    switch(p){
    case 200:return 1; case 256:return 2;
    case 72:return 4; case 88:return 8; case 96:return 16; case 112:return 32;
    default:return 0;
    }
}
static int resident_ok(unsigned p,unsigned rows,unsigned depth,const void *input,const void *weight)
{
    return resident_enabled && (resident_bit(p)&resident_mask&(short_enabled?~0u:3u)) && rows==CO && depth==CI &&
           !(((uintptr_t)input|(uintptr_t)weight)&15U) && (p!=200 || spatial_200_enabled);
}
static int batch_slices,batch_rows;
static unsigned depth_shapes,host_sum_shapes,depth_jobs,host_sum_jobs;
static unsigned attention_output_mask;
static unsigned projection_selected,projection_enabled=1;
static uint64_t ordered_projection_vectors;
unsigned an_projection_mask(void){return projection_selected;}
uint64_t an_projection_vectors(void){return ordered_projection_vectors;}
int an_projection_allow(int enabled)
{
    int old=projection_enabled;projection_enabled=enabled;return old;
}
static int depth_allowed=1,mlp_allowed=1;
static unsigned mlp_shapes,mlp_checked,mlp_tiles;
static AnDepthBatch depth_batch ALIGNED;
static AnBatchCall batch_calls[AN_BATCH_SLOTS] ALIGNED;
static int32_t batch_done[16] ALIGNED;
static AnConvTime *legacy_time;
void an_legacy_profile(AnConvTime *time){legacy_time=time;}

static void sync_buffer(void *ptr,unsigned bytes)
{
    sys_cache_data_clean_invalidate_by_addr(ptr,bytes);
}

#ifdef ANIME_BATCH_DIR
static unsigned load_device_elf(const char *name,const uint8_t *elf,unsigned bytes)
{
    uint32_t offset,phoff,span=0;
    uint16_t count,size;
    if(bytes<52 || memcmp(elf,"\177ELF\1\1",6))return 0;
    memcpy(&offset,elf+24,4);memcpy(&phoff,elf+28,4);
    memcpy(&size,elf+42,2);memcpy(&count,elf+44,2);
    if(size!=32 || phoff>bytes || count>(bytes-phoff)/size)return 0;
    for(unsigned i=0;i<count;i++){
        uint32_t p[8];memcpy(p,elf+phoff+i*size,sizeof(p));
        if(p[0]==1){
            if(p[2]>UINT32_MAX-p[5])return 0;
            if(p[2]+p[5]>span)span=p[2]+p[5];
        }
    }
    if(!offset || offset>=span)return 0;
    unsigned base=tnpu_load(name,elf);
    if(base){sync_buffer((void *)(uintptr_t)base,span);return base+offset;}
    return 0;
}
#endif

static unsigned load_batch(void)
{
#ifdef ANIME_BATCH_DIR
    return load_device_elf("anime_batch.so",anime_batchData,anime_batchSize);
#else
    return 0;
#endif
}

static void bind(LicnTensor *t,void *ptr,unsigned bytes)
{
    memset(&t->mbo,0,sizeof(t->mbo));
    t->mbo.vaddr=t->mbo.paddr=(uintptr_t)ptr;t->mbo.align=64;t->mbo.size=bytes;
}

static MatrixResult *result_slot(unsigned slot)
{
    if(slot<2)return slot?&other_tile:&result_tile;
    return &extra_tiles[slot-2];
}

static int32_t *slot_output(unsigned slot){return result_slot(slot)->data;}

static int prepare_host_tiles(void)
{
    if(extra_tiles)return 0;
    size_t bytes=2*sizeof(*extra_tiles);
    extra_tiles=memalign(64,bytes);
    if(!extra_tiles)return -1;
    sync_buffer(extra_tiles,bytes);
    return 0;
}

static void init_slot(MatrixJob *job,int32_t *output)
{
    const unsigned offsets[]={0xb0,0x130,0x1b0,0x230,0x404};
    for(unsigned i=0;i<5;i++)memcpy(job->tensors+i,anime_paramsData+offsets[i],sizeof(LicnTensor));
    memcpy(job->settings,anime_paramsData+0x2b0,sizeof(job->settings));
    memset(job->settings+0x88,0,24);
    int32_t one=1,zero=-128;
    memcpy(job->settings+4,&zero,4);
    memcpy(job->settings+0xa0,&one,4);memcpy(job->settings+0xa4,&one,4);
    job->param.inputs_num=job->param.outputs_num=1;job->param.resources_num=2;
    job->param.outputs[0]=128;job->param.resources[0]=256;job->param.resources[1]=384;
    job->param.cache_tensor=512;job->param.op_type=7;job->param.op_param=(uintptr_t)job->settings;
    job->param.rolling_info=(uintptr_t)&job->roll;
    job->workspace.static_root_vaddr=job->workspace.static_root_paddr=(uintptr_t)job->tensors;
    job->workspace.oram_root_vaddr=job->workspace.oram_root_paddr=0x15500000;
    bind(job->tensors,packed_input,sizeof(packed_input));bind(job->tensors+1,output,sizeof(raw));
    bind(job->tensors+2,packed_weight,sizeof(packed_weight));bind(job->tensors+3,job->bias,sizeof(job->bias));
    memset(&job->tensors[4].mbo,0,sizeof(job->tensors[4].mbo));
    for(unsigned o=0;o<CO;o++)job->bias[(o/8)*16+8+o%8]=64;
}

static int backend_init(void)
{
    if(disabled)return -1;
    if(entry)return 0;
    if(anime_paramsSize<0x653 || tnpu_init())goto fail;
    for(unsigned i=0;i<AN_DEPTH_SLICES;i++)init_slot(slots+i,slot_output(i?1:0));
    unsigned base=tnpu_load("anime_linear.so",anime_opData);
    if(!base)goto fail;
    entry=base+LLM_TNPU_CONV4_OFFSET;sync_buffer((void *)(uintptr_t)base,LLM_TNPU_LOAD_BYTES);
    for(unsigned i=0;i<AN_BATCH_SLOTS;i++)sync_buffer(slot_output(i),sizeof(raw));
    sync_buffer(slots,sizeof(slots));return 0;
fail:
    disabled=1;return -1;
}

static uint64_t *device_meter;
uint64_t *an_meter_device(uint64_t *counter)
{
    uint64_t *previous=device_meter;
    device_meter=counter;
    return previous;
}

/* Both descriptors and both output buffers stay valid until retirement.
 * The kernel owns its slot while the CPU can consume the other slot. */
static int stop_queue(void)
{
    tnpu_deinit();
    free(extra_tiles);extra_tiles=NULL;
    resident_entry=resident_mask=0;
    entry=0;batch_entry=0;batch_slices=batch_rows=0;depth_shapes=host_sum_shapes=0;attention_output_mask=0;disabled=1;return -1;
}

static void configure_job(unsigned slot,unsigned p,unsigned width,unsigned o,unsigned k,const uint8_t *input,
                          const uint8_t *weight,int clean_input,int clean_weight)
{
    MatrixJob *job=slots+slot;
    job->tensors[0].mbo.vaddr=job->tensors[0].mbo.paddr=(uintptr_t)input;
    job->tensors[2].mbo.vaddr=job->tensors[2].mbo.paddr=(uintptr_t)weight;
    for(unsigned i=0;i<2;i++) {
        LicnTensor *t=job->tensors+i;
        unsigned ch=i?o:k;
        t->dims[1]=ch/8;t->dims[2]=p/width;t->dims[3]=width;
        t->real_dims[1]=p/width;t->real_dims[2]=width;t->real_dims[3]=ch;
        t->data_type=i?2:9;t->mbo.size=p*ch*(i?4:1);
    }
    LicnTensor *w=job->tensors+2,*b=job->tensors+3;
    w->dims[0]=o/8;w->dims[1]=k/8;w->dims[2]=w->dims[3]=1;w->dims[4]=2;
    w->real_dims[0]=o;w->real_dims[1]=k;w->real_dims[2]=w->real_dims[3]=1;
    w->data_type=9;w->mbo.size=k*o;
    b->dims[0]=b->real_dims[0]=o/8;b->mbo.size=o*8;
    job->done[0]=-1;sync_buffer(job->done,sizeof(job->done));sync_buffer(job->tensors,sizeof(job->tensors));
    if(clean_input)sync_buffer((void *)input,p*k);
    if(clean_weight)sync_buffer((void *)weight,k*o);
}

static int start_job(unsigned slot,unsigned p,unsigned width,unsigned o,unsigned k,const uint8_t *input,
                     const uint8_t *weight,int clean_input,int clean_weight,AnConvTime *time)
{
    MatrixJob *job=slots+slot;
    uint64_t timed=time?an_conv_clock():0;
    configure_job(slot,p,width,o,k,input,weight,clean_input,clean_weight);
    uint64_t begin=device_meter?an_conv_clock():0;
    int reuse=resident_ok(p,o,k,input,weight);
    if(tnpu_submit(TNPU_JOB_BACKGROUND|TNPU_JOB_KEEP_CACHE,reuse?resident_entry:entry,(uintptr_t)&job->param,
                   (uintptr_t)&job->workspace,reuse,(uintptr_t)job->done,&job->id))return stop_queue();
    if(reuse){if(resident_bit(p)>2)short_jobs++;else resident_jobs++;}
    if(device_meter)*device_meter+=an_conv_clock()-begin;
    if(time)time->device+=an_conv_clock()-timed;
    return 0;
}

static int finish_job(unsigned slot,unsigned bytes,AnConvTime *time)
{
    MatrixJob *job=slots+slot;
    uint64_t begin=(device_meter || time)?an_conv_clock():0;
    if(tnpu_wait(job->id,3500))return stop_queue();
    sys_cache_data_invalidate_by_addr(job->done,sizeof(job->done));
    sys_cache_data_invalidate_by_addr(slot_output(slot),bytes);
    if(job->done[0]!=1)return stop_queue();
    if(begin){
        uint64_t elapsed=an_conv_clock()-begin;
        if(device_meter)*device_meter+=elapsed;
        if(time){time->device+=elapsed;time->jobs++;}
    }
    jobs++;return 0;
}

static int submit_buffers(unsigned p,unsigned width,unsigned o,unsigned k,const uint8_t *input,
                          const uint8_t *weight,int clean_input,int clean_weight)
{
    if(start_job(0,p,width,o,k,input,weight,clean_input,clean_weight,NULL))return -1;
    return finish_job(0,p*o*4,NULL);
}

static int submit(unsigned p,unsigned o,unsigned k,int new_input)
{
    return submit_buffers(p,p,o,k,packed_input,packed_weight,new_input,1);
}

uint64_t an_conv_clock(void){return sys_time_get_us();}
void an_panel_clean(const void *p,size_t bytes){sys_cache_data_clean_by_addr(p,bytes);}

static unsigned slice_width(unsigned pp,unsigned rows,unsigned k)
{
    unsigned width=0;
    if(rows!=CO || !k || k>CI || k%64)return pp;
    if(pp==200 && spatial_200_enabled){
        width=spatial_width[3][k/64-1];
        if(width && width!=pp)spatial_200_jobs++;
    }else if(pp==64 || pp==128 || pp==256)
        width=spatial_width[pp==64?0:pp==128?1:2][k/64-1];
    return width?width:pp;
}

typedef struct {const uint8_t *input,*weight;unsigned rows,k;} Slice;

/* The four-slice dispatcher reuses slot one's output for slices two through
 * four. Each call keeps its own parameter block and completion word. */
static int run_batch(unsigned pp,const Slice *slices,unsigned count,int separate,AnPanelRead *next,AnConvTime *time)
{
    int reduce=count==AN_DEPTH_SLICES;
    if(separate && !extra_tiles)return -1;
    AnBatchCall *calls=reduce?depth_batch.calls:batch_calls;
    void *args=reduce?(void *)&depth_batch:(void *)batch_calls;
    size_t arg_bytes=reduce?sizeof(depth_batch):sizeof(batch_calls);
    int reuse=1;
    uint64_t timed=time?an_conv_clock():0;
    if(reduce){
        depth_batch.sum=(uintptr_t)raw;depth_batch.scratch=(uintptr_t)other_tile.data;
        depth_batch.words=pp*slices[0].rows;
    }
    for(unsigned i=0;i<count;i++){
        const Slice *s=slices+i;
        if(!resident_ok(pp,s->rows,s->k,s->input,s->weight))reuse=0;
        if(i>=2){
            LicnMbo *mbo=&slots[i].tensors[1].mbo;
            mbo->vaddr=mbo->paddr=(uintptr_t)slot_output(separate?i:1);
        }
        configure_job(i,pp,slice_width(pp,s->rows,s->k),s->rows,s->k,s->input,s->weight,0,0);
        calls[i]=(AnBatchCall){(uintptr_t)&slots[i].param,(uintptr_t)&slots[i].workspace,(uintptr_t)slots[i].done};
    }
    batch_done[0]=-1;sync_buffer(batch_done,sizeof(batch_done));sync_buffer(args,arg_bytes);
    unsigned id;
    uint64_t tick=device_meter?an_conv_clock():0;
    unsigned mode=separate?AN_DEPTH_SEPARATE_FOUR:reduce?AN_DEPTH_SUM_FOUR:count;
    if(reuse)mode|=AN_BATCH_RESIDENT_INPUT;
    if(tnpu_submit(TNPU_JOB_BACKGROUND|TNPU_JOB_KEEP_CACHE,batch_entry,reuse?resident_entry:entry,(uintptr_t)args,
                   mode,(uintptr_t)batch_done,&id))return stop_queue();
    if(device_meter)*device_meter+=an_conv_clock()-tick;
    if(time)time->device+=an_conv_clock()-timed;
    if(next)for(unsigned i=0;i<count;i++)an_panel_read_during(next,pp,slices[i].rows,slices[i].k);
    tick=(device_meter || time)?an_conv_clock():0;
    if(tnpu_wait(id,3500))return stop_queue();
    sys_cache_data_invalidate_by_addr(batch_done,sizeof(batch_done));
    if(batch_done[0]!=(int32_t)count)return stop_queue();
    for(unsigned i=0;i<count;i++){
        sys_cache_data_invalidate_by_addr(slots[i].done,sizeof(slots[i].done));
        if(slots[i].done[0]!=1)return stop_queue();
        if(separate || !reduce || !i)sys_cache_data_invalidate_by_addr(slot_output(i),pp*slices[i].rows*4);
    }
    if(tick){
        uint64_t elapsed=an_conv_clock()-tick;
        if(device_meter)*device_meter+=elapsed;
        if(time){time->device+=elapsed;time->jobs++;}
    }
    if(reduce)depth_jobs++;
    if(separate)host_sum_jobs++;
    if(reuse){if(resident_bit(pp)>2)short_jobs+=count;else resident_jobs+=count;}
    jobs++;return 0;
}

static int run_pair(unsigned pp,const Slice pair[AN_BATCH_SLOTS],AnPanelRead *next,AnConvTime *time)
{
    return run_batch(pp,pair,AN_BATCH_SLOTS,0,next,time);
}

static unsigned depth_shape(unsigned pp)
{
    switch(pp){case 64:return 1;case 144:return 2;case 256:return 4;case 200:return 8;default:return 0;}
}

typedef struct {const int32_t *last,*earlier;int separate;} PanelSums;

/* Retire slices in K order. Launch the next independent hardware job before
 * copying or adding the previous integer result. The final raw tile stays in
 * its own slot until the caller scatters it to the user layout. */
static PanelSums panel_slices(const uint8_t *input,const uint8_t *weights,int32_t *partial,
                                   unsigned pp,unsigned rows,unsigned depth,AnConvTime *time,AnPanelRead *next)
{
    const uint8_t *panel=weights+an_align64(rows*4);
    unsigned count=(depth+CI-1)/CI,bytes=pp*rows*sizeof(*partial);
    if(depth_allowed && rows==CO && depth==AN_DEPTH_SLICES*CI && (depth_shapes&depth_shape(pp))){
        Slice slices[AN_DEPTH_SLICES];
        for(unsigned i=0;i<AN_DEPTH_SLICES;i++)
            slices[i]=(Slice){input+(size_t)i*pp*CI,panel+(size_t)i*rows*CI,rows,CI};
        int separate=(host_sum_shapes&depth_shape(pp))!=0;
        if(!run_batch(pp,slices,AN_DEPTH_SLICES,separate,next,time))return (PanelSums){raw,NULL,separate};
        /* The failed dispatcher was stopped and all jobs quiesced. Recompute
         * this tile from its inputs with the previously verified standard path. */
        disabled=0;
        if(backend_init())return (PanelSums){0};
    }
    unsigned issued=0,retired=0,window=queued_slices?2:1;
    for(unsigned i=0;i<count;i++){
        if(batch_slices && i==issued && count-i>=AN_BATCH_SLOTS){
            Slice pair[AN_BATCH_SLOTS];
            for(unsigned j=0;j<AN_BATCH_SLOTS;j++){
                unsigned col=issued*CI,k=an_align64(depth-col<CI?depth-col:CI);
                pair[j]=(Slice){input+(size_t)col*pp,panel,rows,k};
                panel+=(size_t)rows*k;
                issued++;
            }
            if(run_pair(pp,pair,next,time))return (PanelSums){0};
            retired=issued;
        }
        while(i>=retired && issued<count && issued-i<window){
            unsigned col=issued*CI,k=an_align64(depth-col<CI?depth-col:CI);
            unsigned slot=queued_slices?(issued&1U):0;
            if(start_job(slot,pp,slice_width(pp,rows,k),rows,k,input+(size_t)col*pp,panel,0,0,time))return (PanelSums){0};
            panel+=(size_t)k*rows;
            issued++;
        }
        unsigned slot=(i<retired || queued_slices)?(i&1U):0;
        if(i>=retired){
            if(next){
                unsigned left=depth-i*CI;
                an_panel_read_during(next,pp,rows,an_align64(left<CI?left:CI));
            }
            if(finish_job(slot,bytes,time))return (PanelSums){0};
        }
        const int32_t *result=slot_output(slot);
        if(i+1==count)return (PanelSums){result,count>1?partial:NULL,0};
        uint64_t start=time?an_conv_clock():0;
        if(!i)memcpy(partial,result,bytes);
        else for(unsigned j=0;j<pp*rows;j++)partial[j]+=result[j];
        if(time)time->accumulate+=an_conv_clock()-start;
    }
    return (PanelSums){0};
}

/* Each tensor is aligned to 64 bytes and each panel group starts on eight
 * int32 words. All four INT8 partials together still fit signed int32. */
#ifdef __riscv_xingenicaie
static inline aie_vint32_t sum_four_words(unsigned at)
{
    aie_vint32_t a,b,c,d;
    __builtin_memcpy(&a,result_tile.data+at,sizeof(a));
    __builtin_memcpy(&b,other_tile.data+at,sizeof(b));
    __builtin_memcpy(&c,extra_tiles[0].data+at,sizeof(c));
    __builtin_memcpy(&d,extra_tiles[1].data+at,sizeof(d));
    return _aie_addw(_aie_addw(a,b),_aie_addw(c,d));
}

/* Normal output groups are 16-byte aligned. Apply the signed-input correction
 * in registers and store the final four values directly into the caller's tile. */
static void store_aligned_sums(const int32_t *correction,int32_t *out,unsigned n,
                               unsigned pp,unsigned rows,unsigned stride)
{
    for(unsigned h=0;h<rows;h+=8){
        aie_vint32_t c0,c1;
        __builtin_memcpy(&c0,correction+h,sizeof(c0));
        __builtin_memcpy(&c1,correction+h+4,sizeof(c1));
        for(unsigned t=0;t<n;t++){
            unsigned at=h*pp+t*8;
            int32_t *dest=__builtin_assume_aligned(out+(size_t)t*stride+h,16);
            aie_vint32_t a=_aie_subw(sum_four_words(at),c0),b=_aie_subw(sum_four_words(at+4),c1);
            __builtin_memcpy(dest,&a,sizeof(a));__builtin_memcpy(dest+4,&b,sizeof(b));
        }
    }
}
#endif
static inline void sum_four_groups(unsigned at,int32_t sum[8])
{
#ifdef __riscv_xingenicaie
    for(unsigned j=0;j<8;j+=4){
        aie_vint32_t value=sum_four_words(at+j);
        __builtin_memcpy(sum+j,&value,sizeof(value));
    }
#else
    for(unsigned j=0;j<8;j++)sum[j]=(result_tile.data[at+j]+other_tile.data[at+j])+
                                     (extra_tiles[0].data[at+j]+extra_tiles[1].data[at+j]);
#endif
}

static inline __attribute__((always_inline)) void store_depth_dots(const int32_t *result,const int32_t *partial,
                       const uint8_t *weights,int32_t *out,unsigned n,unsigned pp,unsigned rows,unsigned stride,int separate)
{
    const int32_t *correction=(const int32_t *)(const void *)weights;
#ifdef __riscv_xingenicaie
    if(separate && !((uintptr_t)out&15U) && !(stride&3U)){
        store_aligned_sums(correction,out,n,pp,rows,stride);
        return;
    }
#endif
    for(unsigned h=0;h<rows;h+=8)for(unsigned t=0;t<n;t++){
        unsigned at=h*pp+t*8;
        int32_t sum[8] __attribute__((aligned(16)));
        const int32_t *values=result+at;
        if(separate){sum_four_groups(at,sum);values=sum;}
        for(unsigned j=0;j<8;j++)
            out[(size_t)t*stride+h+j]=values[j]+(partial?partial[at+j]:0)-correction[h+j];
    }
}

static void store_dots(const int32_t *result,const int32_t *partial,const uint8_t *weights,
                       int32_t *out,unsigned n,unsigned pp,unsigned rows,unsigned stride)
{
    store_depth_dots(result,partial,weights,out,n,pp,rows,stride,0);
}

/* Attention and Anima need the signed integer result before their own scales.
 * Accumulate in the accelerator's order, then transpose only the final slice. */
int an_panel_dot_next(const uint8_t *input,const uint8_t *weights,int32_t *out,unsigned n,
                      unsigned rows,unsigned depth,unsigned stride,AnPanelRead *next)
{
    static int32_t partial[WIDE_PT*CO];
    if(!n || n>WIDE_PT || !rows || rows>CO || rows%8 || !depth || depth%8 || stride<rows || backend_init())return -1;
    unsigned pp=(n+7)&~7U;
    PanelSums sums=panel_slices(input,weights,partial,pp,rows,depth,NULL,next);
    if(!sums.last)return -1;
    if(sums.separate)store_depth_dots(sums.last,NULL,weights,out,n,pp,rows,stride,1);
    else store_dots(sums.last,sums.earlier,weights,out,n,pp,rows,stride);
    return 0;
}

static int run_row_pair(unsigned pp,const uint8_t *input,const uint8_t *weights,
                        unsigned tail,unsigned depth,AnPanelRead *next)
{
    const uint8_t *second=weights+an_panel_bytes(CO,depth);
    Slice pair[AN_BATCH_SLOTS]={{input,weights+an_align64(CO*4),CO,an_align64(depth)},
                                {input,second+an_align64(tail*4),tail,an_align64(depth)}};
    return run_pair(pp,pair,next,NULL);
}

unsigned an_attention_output_mask(void){return attention_output_mask;}
void an_attention_output_select(unsigned mask){attention_output_mask=mask&255U;}

int an_panel_attention_output(const uint8_t *input,const uint8_t *weights,unsigned n,
                              unsigned rows,unsigned depth,AnAttentionTile tiles[2])
{
    if(!input || !weights || !tiles || !n || n>WIDE_PT || backend_init())return -1;
    unsigned padded=(n+7U)&~7U;
    if(rows==CO && depth==2*CO){
        PanelSums sums=panel_slices(input,weights,NULL,padded,CO,depth,NULL,NULL);
        if(!sums.last)goto failed;
        tiles[0]=(AnAttentionTile){sums.last,(const int32_t *)(const void *)weights};
        return 0;
    }
    if(rows!=2*CO || depth!=CO || !batch_rows)return -1;
    /* Both jobs must succeed before the caller updates any accumulated value. */
    if(run_row_pair(padded,input,weights,CO,depth,NULL))goto failed;
    const uint8_t *second=weights+an_panel_bytes(CO,depth);
    tiles[0]=(AnAttentionTile){slot_output(0),(const int32_t *)(const void *)weights};
    tiles[1]=(AnAttentionTile){slot_output(1),(const int32_t *)(const void *)second};
    return 0;
failed:
    /* A stopped queue has quiesced both result buffers. The old panel caller
     * can restart on the plain kernel and overwrite its whole temporary tile. */
    if(disabled){disabled=0;(void)backend_init();}
    return -1;
}

int an_panel_dot_groups(const uint8_t *input,const uint8_t *weights,int32_t *out,unsigned n,
                        unsigned rows,unsigned depth,unsigned stride,AnPanelRead *next)
{
    if(!n || n>WIDE_PT || !rows || rows%8 || !depth || depth%8 || stride<rows || backend_init())return -1;
    unsigned pp=(n+7)&~7U;
    for(unsigned first=0;first<rows;){
        unsigned remaining=rows-first,nr=remaining<CO?remaining:CO;
        if(batch_rows && depth<=CI && remaining>CO){
            unsigned tail=remaining-CO<CO?remaining-CO:CO;
            const uint8_t *second=weights+an_panel_bytes(CO,depth);
            if(run_row_pair(pp,input,weights,tail,depth,next))return -1;
            store_dots(slot_output(0),NULL,weights,out+first,n,pp,CO,stride);
            store_dots(slot_output(1),NULL,second,out+first+CO,n,pp,tail,stride);
            first+=CO+tail;
            weights=second+an_panel_bytes(tail,depth);
        }else{
            if(an_panel_dot_next(input,weights,out+first,n,nr,depth,stride,next))return -1;
            first+=nr;
            weights+=an_panel_bytes(nr,depth);
        }
    }
    return 0;
}

int an_panel_mlp_accumulate(const uint8_t *input,const uint8_t *weights,float *acc,
                            unsigned n,unsigned rows,const float *gain,const float *scales,
                            AnPanelRead *next)
{
    if(!input || !weights || !acc || !gain || !scales || !n || n>WIDE_PT ||
       !rows || rows%8 || backend_init())return -1;
    const unsigned pp=(n+7)&~7U;
    for(unsigned row=0;row<rows;){
        unsigned left=rows-row,nr=left<CO?left:CO;
        unsigned tail=batch_rows && left>CO?(left-CO<CO?left-CO:CO):0;
        const int32_t *first;
        if(tail){
            if(run_row_pair(pp,input,weights,tail,CI,next))return -1;
            first=slot_output(0);
        }else{
            PanelSums sums=panel_slices(input,weights,NULL,pp,nr,CI,NULL,next);
            if(!sums.last)return -1;
            first=sums.last;
        }
        an_accumulate_panel(acc+(size_t)row*n,first,(const int32_t *)(const void *)weights,
                            gain,scales+row,n,pp,nr);
        weights+=an_panel_bytes(nr,CI);row+=nr;
        if(tail){
            an_accumulate_panel(acc+(size_t)row*n,slot_output(1),(const int32_t *)(const void *)weights,
                                gain,scales+row,n,pp,tail);
            weights+=an_panel_bytes(tail,CI);row+=tail;
        }
    }
    mlp_tiles++;return 0;
}

unsigned an_mlp_stream_mask(void){return mlp_allowed==2?mlp_checked:mlp_allowed?mlp_shapes:0;}
unsigned an_mlp_stream_checked(void){return mlp_checked;}
unsigned an_mlp_stream_tiles(void){return mlp_tiles;}
int an_mlp_stream_allow(int enabled)
{
    int previous=mlp_allowed;
    mlp_allowed=enabled;
    return previous;
}

int an_panel_dot(const uint8_t *input,const uint8_t *weights,int32_t *out,unsigned n,
                 unsigned rows,unsigned depth,unsigned stride)
{
    return an_panel_dot_next(input,weights,out,n,rows,depth,stride,NULL);
}

#if defined(__riscv_xingenicaie)
static inline aie_vfloat32_t project_four(const int32_t *result,const int32_t *partial,
                                           const int32_t *correction,aie_vfloat32_t gain,
                                           const float *scales,const float *bias)
{
    aie_vint32_t value,c;
    aie_vfloat32_t weights;
    __builtin_memcpy(&value,result,sizeof(value));__builtin_memcpy(&c,correction,sizeof(c));
    if(partial){
        aie_vint32_t prev;__builtin_memcpy(&prev,partial,sizeof(prev));value+=prev;
    }
    __builtin_memcpy(&weights,scales,sizeof(weights));
    aie_vfloat32_t y=_aie_fmulw(_aie_fmulw(_aie_ffsiw(value-c),gain),weights);
    if(bias){aie_vfloat32_t b;__builtin_memcpy(&b,bias,sizeof(b));y=_aie_faddw(y,b);}
    return y;
}

/* Four words keep the hardware's natural lane order. The eight-lane shuffle
 * has a separate qualification and is not required by this path. */
static inline void ordered_project_eight(const int32_t *values,const int32_t *partial,const int32_t *correction,
                                         float x,const float *scale,const float *bias,uint16_t *out)
{
    aie_vfloat32_t gain={x,x,x,x};
    for(unsigned j=0;j<8;j+=4){
        aie_vfloat32_t v=project_four(values+j,partial?partial+j:NULL,correction+j,gain,scale+j,bias?bias+j:NULL);
        an_ordered_narrow_four(v,out+j);
    }
}
static unsigned projection_bit(unsigned n,unsigned rows,int bias,int partial)
{
    if(rows!=64 || (n!=196 && n!=256))return 0;
    return 1U<<((n==256)*4U+partial*2U+bias);
}
#endif

int an_panel_project_next(const uint8_t *input,const uint8_t *weights,int32_t *partial,unsigned n,
                          unsigned rows,unsigned depth,const float *xs,const float *ws,const float *bias,
                          uint16_t *output,unsigned stride,AnConvTime *time,AnPanelRead *next)
{
    if(!n || n>WIDE_PT || !rows || rows>CO || rows%8 || !depth || depth%8 || backend_init())return -1;
    unsigned pp=(n+7)&~7U;
    const int32_t *correction=(const int32_t *)(const void *)weights;
    PanelSums sums=panel_slices(input,weights,partial,pp,rows,depth,time,next);
    const int32_t *result=sums.last,*earlier=sums.earlier;
    if(!result)return -1;
    uint64_t start=time?an_conv_clock():0;
#if defined(__riscv_xingenicaie)
    unsigned bit=projection_bit(n,rows,bias!=NULL,!sums.separate && earlier!=NULL);
    int ordered=projection_enabled && (projection_selected&bit);
    if(ordered)ordered_projection_vectors+=(uint64_t)n*rows/4;
#endif
    if(sums.separate){
        for(unsigned h=0;h<rows;h+=8)for(unsigned t=0;t<n;t++){
            int32_t sum[8] __attribute__((aligned(16)));
            sum_four_groups(h*pp+t*8,sum);
            uint16_t *dest=output+(size_t)t*stride+h;
#if defined(__riscv_xingenicaie)
            if(ordered){
                ordered_project_eight(sum,NULL,correction+h,xs[t],ws+h,bias?bias+h:NULL,dest);
                continue;
            }
            if(an_aie_halves){
                aie_vfloat32_t gain={xs[t],xs[t],xs[t],xs[t]};
                aie_vfloat32_t a=project_four(sum,NULL,correction+h,gain,ws+h,bias?bias+h:NULL);
                aie_vfloat32_t b=project_four(sum+4,NULL,correction+h+4,gain,ws+h+4,bias?bias+h+4:NULL);
                an_narrow_eight(a,b,dest);
                continue;
            }
#endif
            for(unsigned j=0;j<8;j++){
                float scaled=(sum[j]-correction[h+j])*xs[t]*ws[h+j];
                dest[j]=an_half(bias?scaled+bias[h+j]:scaled);
            }
        }
        if(time)time->accumulate+=an_conv_clock()-start;
        return 0;
    }
#if defined(__riscv_xingenicaie)
    if(ordered || an_aie_halves){
        for(unsigned first=0;first<n;first+=8){
            unsigned end=first+8<n?first+8:n;
            for(unsigned h=0;h<rows;h+=8)for(unsigned t=first;t<end;t++){
                unsigned at=h*pp+t*8;
                const int32_t *prev=earlier?earlier+at:NULL;
                if(ordered){
                    ordered_project_eight(result+at,prev,correction+h,xs[t],ws+h,bias?bias+h:NULL,
                                          output+(size_t)t*stride+h);
                    continue;
                }
                aie_vfloat32_t gain={xs[t],xs[t],xs[t],xs[t]};
                aie_vfloat32_t a=project_four(result+at,prev,correction+h,gain,ws+h,bias?bias+h:NULL);
                aie_vfloat32_t b=project_four(result+at+4,prev?prev+4:NULL,correction+h+4,
                                              gain,ws+h+4,bias?bias+h+4:NULL);
                an_narrow_eight(a,b,output+(size_t)t*stride+h);
            }
        }
        if(time)time->accumulate+=an_conv_clock()-start;
        return 0;
    }
#endif
    for(unsigned t=0;t<n;t++)for(unsigned h=0;h<rows;h+=8){
        unsigned at=h*pp+t*8;
        uint16_t *dest=output+(size_t)t*stride+h;
        for(unsigned j=0;j<8;j++){
            int32_t value=result[at+j]+(earlier?earlier[at+j]:0)-correction[h+j];
            float scaled=value*xs[t]*ws[h+j];
            dest[j]=an_half(bias?scaled+bias[h+j]:scaled);
        }
    }
    if(time)time->accumulate+=an_conv_clock()-start;
    return 0;
}

int an_panel_project(const uint8_t *input,const uint8_t *weights,int32_t *partial,unsigned n,
                     unsigned rows,unsigned depth,const float *xs,const float *ws,const float *bias,
                     uint16_t *output,unsigned stride,AnConvTime *time)
{
    return an_panel_project_next(input,weights,partial,n,rows,depth,xs,ws,bias,output,stride,time,NULL);
}

unsigned anime_tnpu_jobs(void){return jobs;}
unsigned an_depth_jobs(void){return depth_jobs;}
unsigned an_depth_host_jobs(void){return host_sum_jobs;}
unsigned an_depth_host_shapes(void){return host_sum_shapes;}
unsigned an_depth_shapes(void){return depth_shapes;}
int an_depth_allow(int enabled)
{
    int previous=depth_allowed;
    depth_allowed=enabled;
    return previous;
}
void anime_tnpu_disable(void){disabled=1;}
void anime_tnpu_stop_failed(void){(void)stop_queue();}

static uint32_t pattern(uint32_t *s)
{
    uint32_t x=*s;x^=x<<13;x^=x>>17;x^=x<<5;*s=x;return x;
}

static uint64_t median3(const uint64_t t[3])
{
    uint64_t a=t[0],b=t[1],c=t[2];
    return a>b?(b>c?b:a>c?c:a):(a>c?a:b>c?c:b);
}

#if defined(__riscv_xingenicaie)
static void scalar_project_eight(const int32_t *v,const int32_t *partial,const int32_t *c,float x,
                                 const float *w,const float *bias,uint16_t *out)
{
    for(unsigned j=0;j<8;j++){
        int32_t sum=v[j]+(partial?partial[j]:0)-c[j];
        float scaled=sum*x*w[j];out[j]=an_half(bias?scaled+bias[j]:scaled);
    }
}

static void tune_projection_output(void)
{
    enum { N=256, ROWS=64 };
    int32_t *v=memalign(64,N*ROWS*4),*p=memalign(64,N*ROWS*4),c[ROWS];
    float w[ROWS],b[ROWS],xs[N];
    uint16_t *ref=memalign(64,N*ROWS*2),*test=memalign(64,N*ROWS*2);
    unsigned checked=0;projection_selected=0;
    if(an_aie_halves || !v || !p || !ref || !test)goto done;
    uint32_t seed=0x3bb4903dU;
    for(unsigned i=0;i<N*ROWS;i++){
        v[i]=(int32_t)(pattern(&seed)%40000001U)-20000000;
        p[i]=(int32_t)(pattern(&seed)%10000001U)-5000000;
    }
    for(unsigned h=0;h<ROWS;h++){
        c[h]=(int32_t)(pattern(&seed)%900001U)-450000;
        w[h]=((int32_t)(pattern(&seed)%2001U)-1000)*0x1p-15f;
        b[h]=((int32_t)(pattern(&seed)%1501U)-750)*0x1p-8f;
    }
    for(unsigned t=0;t<N;t++)xs[t]=(1+pattern(&seed)%127)*0x1p-13f;
    /* Exact midpoint ties, subnormals, zero signs, overflow and conversion
     * across the FP32 integer precision boundary occupy different lanes. */
    const float edges[]={0.f,-0.f,0x1p-24f,-0x1p-25f,1.00048828125f,-1.00146484375f,65520.f,-65520.f};
    for(unsigned j=0;j<8;j++){v[j]=1;p[j]=0;c[j]=0;w[j]=edges[j];b[j]=0.f;}xs[0]=1.f;
    for(unsigned shape=0;shape<2;shape++)for(unsigned mode=0;mode<4;mode++){
        unsigned n=shape?256:196,pp=(n+7U)&~7U;
        unsigned bit=projection_bit(n,ROWS,mode&1,mode>>1),wins=0;
        uint64_t times[2][3];int valid=1;
        for(unsigned rep=0;rep<3;rep++){
            for(unsigned order=0;order<2;order++){
                unsigned fast=(order+rep)&1;uint16_t *out=fast?test:ref;
                uint64_t start=an_conv_clock();
                for(unsigned first=0;first<n;first+=8){
                    unsigned end=first+8<n?first+8:n;
                    for(unsigned h=0;h<ROWS;h+=8)for(unsigned t=first;t<end;t++){
                        unsigned at=h*pp+t*8;
                        const int32_t *part=mode&2?p+at:NULL;const float *bias=mode&1?b+h:NULL;
                        if(fast)ordered_project_eight(v+at,part,c+h,xs[t],w+h,bias,out+t*ROWS+h);
                        else scalar_project_eight(v+at,part,c+h,xs[t],w+h,bias,out+t*ROWS+h);
                    }
                }
                times[fast][rep]=an_conv_clock()-start;
            }
            if(memcmp(ref,test,n*ROWS*sizeof(*test))){
                for(unsigned i=0;i<n*ROWS;i++)if(ref[i]!=test[i]){
                    IM_LOGI("ANIMA projection mismatch n=%u mode=%u word=%u expected=%04x actual=%04x",
                            n,mode,i,(unsigned)ref[i],(unsigned)test[i]);break;
                }
                valid=0;break;
            }
            wins+=times[1][rep]<times[0][rep];
        }
        if(valid){
            uint64_t stock=median3(times[0]),fast=median3(times[1]);
            checked|=bit;
            if(wins>=2 && fast*100<stock*98)projection_selected|=bit;
            IM_LOGI("ANIMA projection n=%u mode=%u stock_us=%lu ordered_us=%lu selected=%u",n,mode,
                    (unsigned long)stock,(unsigned long)fast,(unsigned)!!(projection_selected&bit));
        }
    }
done:
    free(test);free(ref);free(p);free(v);
    IM_LOGI("ANIMA projection checked=%u selected=%u",checked,projection_selected);
}
#endif

/* Time only the changed CPU work, at the real MLP row strides. Use sixteen
 * contiguous input stripes per output, including the final half conversion.
 * Matrix submission, SD reads and the first MLP projection are common to both. */
static int check_mlp_output(unsigned n,int *faster)
{
    enum {ROWS=512, STRIDE=2048, STRIPES=16};
    unsigned pp=(n+7U)&~7U;
    size_t outputs=(size_t)n*ROWS,span=(size_t)n*STRIDE;
    int32_t *values=malloc((size_t)pp*ROWS*sizeof(*values)),*dot=malloc(outputs*sizeof(*dot));
    int32_t *corr=malloc(ROWS*sizeof(*corr));
    float *gain=malloc(n*sizeof(*gain)),*weights=malloc(2*ROWS*sizeof(*weights));
    float *row=malloc(span*sizeof(*row)),*packed=malloc(outputs*sizeof(*packed));
    uint16_t *gold=malloc(span*sizeof(*gold)),*candidate=malloc(span*sizeof(*candidate));
    int valid=0;
    uint64_t time[2][3]={{0}};
    *faster=0;
    if(!values || !dot || !corr || !gain || !weights || !row || !packed || !gold || !candidate)goto done;
    uint32_t seed=0x631ead41U+n;
    for(unsigned rep=0;rep<3;rep++){
        for(size_t i=0;i<(size_t)pp*ROWS;i++)values[i]=(int32_t)(pattern(&seed)%14000001U)-7000000;
        for(unsigned h=0;h<ROWS;h++){
            corr[h]=(int32_t)(pattern(&seed)%600001U)-300000;
            weights[h]=((int32_t)(pattern(&seed)%4001)-2000)*0x1p-16f;
            weights[ROWS+h]=((int32_t)(pattern(&seed)%4001)-2000)*0x1p-16f;
        }
        for(unsigned p=0;p<n;p++){
            gain[p]=(1+(pattern(&seed)%73U))*0x1p-13f;
            for(unsigned h=0;h<ROWS;h++){
                float a=((int32_t)(pattern(&seed)%1001)-500)*0x1p-9f;
                row[(size_t)p*STRIDE+h]=packed[(size_t)(h&~7U)*n+p*8+h%8]=a;
            }
        }
        for(unsigned turn=0;turn<2;turn++){
            unsigned mode=(turn+rep)&1U;
            uint64_t start=an_conv_clock();
            for(unsigned k=0;k<STRIPES;k++){
                const float *ws=weights+(k&1U)*ROWS;
                if(mode){
                    for(unsigned h=0;h<ROWS;h+=CO)
                        an_accumulate_panel(packed+(size_t)h*n,values+(size_t)h*pp,
                                            corr+h,gain,ws+h,n,pp,CO);
                }else{
                    for(unsigned h=0;h<ROWS;h+=CO)
                        store_dots(values+(size_t)h*pp,NULL,(const uint8_t *)(corr+h),
                                   dot+h,n,pp,CO,ROWS);
                    for(unsigned p=0;p<n;p++)
                        an_accumulate_scaled(row+(size_t)p*STRIDE,dot+(size_t)p*ROWS,gain[p],ws,ROWS);
                }
            }
            if(mode){
                for(unsigned p=0;p<n;p+=8)
                    an_pack_panel_rows(packed,n,ROWS,p,n-p<8?n-p:8,candidate+(size_t)p*STRIDE,STRIDE);
            }else{
                for(unsigned p=0;p<n;p++)an_pack_half(row+(size_t)p*STRIDE,gold+(size_t)p*STRIDE,ROWS);
            }
            time[mode][rep]=an_conv_clock()-start;
        }
        for(unsigned p=0;p<n;p++){
            if(memcmp(gold+(size_t)p*STRIDE,candidate+(size_t)p*STRIDE,ROWS*sizeof(*gold)))goto done;
            for(unsigned h=0;h<ROWS;h+=8)
                if(memcmp(row+(size_t)p*STRIDE+h,packed+(size_t)h*n+p*8,8*sizeof(*row)))goto done;
        }
    }
    valid=1;
    unsigned wins=0;
    for(unsigned rep=0;rep<3;rep++)wins+=time[1][rep]<time[0][rep];
    uint64_t baseline=median3(time[0]),streamed=median3(time[1]);
    *faster=wins>=2 && streamed*100<baseline*99;
    IM_LOGI("ANIMA mlp output n=%u old_us=%lu streamed_us=%lu words=%u wins=%u enabled=%d",
            n,(unsigned long)baseline,(unsigned long)streamed,n*ROWS,wins,*faster);
done:
    free(values);free(dot);free(corr);free(gain);free(weights);free(row);free(packed);
    free(gold);free(candidate);return valid;
}

static void tune_mlp_output(void)
{
    static const unsigned positions[]={64,128,144,256};
    mlp_checked=0;mlp_shapes=0;
    for(unsigned i=0;i<sizeof(positions)/sizeof(positions[0]);i++){
        int faster=0;unsigned bit=an_mlp_shape(positions[i]);
        if(check_mlp_output(positions[i],&faster)){
            mlp_checked|=bit;
            if(faster)mlp_shapes|=bit;
        }
    }
    IM_LOGI("ANIMA mlp output checked=%u enabled=%u",mlp_checked,mlp_shapes);
}

static void tune_queue(void)
{
    static const unsigned shapes[][3]={{256,64,2048},{37,24,1032},{64,64,576}};
    enum { DEPTH=2048 };
    int8_t *x=malloc(WIDE_PT*DEPTH),*w=malloc(CO*DEPTH);
    uint8_t *input=memalign(64,WIDE_PT*DEPTH),*weight=memalign(64,an_panel_bytes(CO,DEPTH));
    int32_t *gold=malloc(sizeof(raw)),*test=malloc(sizeof(raw));
    uint32_t seed=0x3c075e9aU;
    int faster=0,passed=0;
    if(!x || !w || !input || !weight || !gold || !test)goto done;
    for(unsigned i=0;i<sizeof(shapes)/sizeof(shapes[0]);i++){
        unsigned n=shapes[i][0],rows=shapes[i][1],depth=shapes[i][2],pp=(n+7)&~7U;
        for(unsigned j=0;j<n*depth;j++)x[j]=(int)(pattern(&seed)%255)-127;
        for(unsigned j=0;j<rows*depth;j++)w[j]=(int)(pattern(&seed)%255)-127;
        an_pack_input_strip(input,x,0,n,n,depth);an_pack_weights(weight,w,rows,depth);
        an_panel_clean(input,(size_t)pp*an_align64(depth));an_panel_clean(weight,an_panel_bytes(rows,depth));
        memset(&result_tile,0xa5,sizeof(result_tile));sync_buffer(&result_tile,sizeof(result_tile));
        memset(&other_tile,0xa5,sizeof(other_tile));sync_buffer(&other_tile,sizeof(other_tile));
        uint64_t times[2][3];
        for(unsigned rep=0;rep<4;rep++)for(unsigned seq=0;seq<2;seq++){
            unsigned mode=(seq+rep)%2;
            queued_slices=(int)mode;
            uint64_t start=an_conv_clock();
            if(an_panel_dot(input,weight,mode?test:gold,n,rows,depth,rows)){
                if(mode && disabled){disabled=0;(void)backend_init();}
                goto done;
            }
            if(rep)times[mode][rep-1]=an_conv_clock()-start;
            if(seq && memcmp(gold,test,(size_t)n*rows*4))goto done;
        }
        for(unsigned slot=0;slot<2;slot++){
            MatrixResult *result=slot?&other_tile:&result_tile;
            sys_cache_data_invalidate_by_addr(result,sizeof(*result));
            for(unsigned j=0;j<64;j++)
                if((uint32_t)result->before[j]!=0xa5a5a5a5U || (uint32_t)result->after[j]!=0xa5a5a5a5U)goto done;
            if(pp*rows<WIDE_PT*CO && (uint32_t)result->data[pp*rows]!=0xa5a5a5a5U)goto done;
        }
        uint64_t serial=median3(times[0]),dual=median3(times[1]);
        IM_LOGI("ANIME queue n=%u rows=%u depth=%u serial_us=%lu dual_us=%lu values=%u",
                n,rows,depth,(unsigned long)serial,(unsigned long)dual,n*rows);
        if(!i)faster=dual*100<serial*99;
    }
    passed=1;
done:
    queued_slices=passed && faster;
    IM_LOGI("ANIME queue checked=%d enabled=%d",passed,queued_slices);
    free(test);free(gold);free(weight);free(input);free(w);free(x);
}

static void reset_batch_results(unsigned slots_used)
{
    for(unsigned i=0;i<slots_used;i++){
        MatrixResult *r=result_slot(i);
        memset(r,0xa5,sizeof(*r));sync_buffer(r,sizeof(*r));
    }
}

static int batch_guards(unsigned slot,unsigned used)
{
    MatrixResult *r=result_slot(slot);
    sys_cache_data_invalidate_by_addr(r,sizeof(*r));
    for(unsigned i=0;i<64;i++)
        if((uint32_t)r->before[i]!=0xa5a5a5a5U || (uint32_t)r->after[i]!=0xa5a5a5a5U)return -1;
    for(unsigned i=used;i<WIDE_PT*CO && i<used+64;i++)
        if((uint32_t)r->data[i]!=0xa5a5a5a5U)return -1;
    return 0;
}

/* Compare identical packed matrices and strides. Include an odd number of K
 * slices and unequal output groups so both ways of retiring a tail are tested. */
enum { TEST_DEPTH_PAIRS,TEST_ROW_PAIRS,TEST_DEPTH_SUM,TEST_HOST_SUM };
typedef struct {uint64_t baseline,candidate;} BatchTiming;

/* Check the second consumer before selecting a host reduction on real silicon.
 * Reuse the two timed destinations. Include both the packed row and its strided tail. */
static int check_host_projections(uint8_t *input,uint8_t *weight,unsigned n,unsigned rows,unsigned depth,
                                  int32_t *gold,int32_t *test,unsigned bytes)
{
    unsigned pp=(n+7)&~7U,bit=depth_shape(pp);
    int32_t *partial=malloc((size_t)pp*rows*sizeof(*partial));
    float *scales=malloc((n+2*rows)*sizeof(*scales));
    int rc=-1;
    if(!partial || !scales)goto done;
    float *ws=scales+n,*bias=ws+rows;
    for(unsigned p=0;p<n;p++)scales[p]=(p%15+1)*0.00053f;
    for(unsigned h=0;h<rows;h++){ws[h]=(h%9+1)*0.00042f;bias[h]=((int)(h%5)-2)*0.125f;}
    for(unsigned layout=0;layout<2;layout++)for(unsigned add_bias=0;add_bias<2;add_bias++){
        unsigned stride=layout?rows+3:rows;
        for(unsigned on=0;on<2;on++){
            uint16_t *dest=(uint16_t *)(void *)(on?test:gold);
            memset(dest,0xa5,bytes);
            depth_shapes=host_sum_shapes=on?bit:0;
            unsigned before=host_sum_jobs;
            if(an_panel_project_next(input,weight,partial,n,rows,depth,scales,ws,add_bias?bias:NULL,
                                     dest,stride,NULL,NULL) || host_sum_jobs-before!=on)goto done;
            for(unsigned p=0;p<n;p++)for(unsigned h=rows;h<stride;h++)
                if(dest[p*stride+h]!=0xa5a5U)goto done;
            for(unsigned i=0;i<16;i++)if(dest[n*stride+i]!=0xa5a5U)goto done;
        }
        if(memcmp(gold,test,bytes))goto done;
    }
    rc=0;
done:
    free(partial);free(scales);return rc;
}

static int measure_batch_shape(unsigned n,unsigned rows,unsigned depth,unsigned kind,int *faster,BatchTiming *timing)
{
    int reducing=kind==TEST_DEPTH_SUM || kind==TEST_HOST_SUM,row_pair=kind==TEST_ROW_PAIRS;
    unsigned pp=(n+7)&~7U,stride=reducing?rows:rows+3,bytes=n*(rows+3)*sizeof(int32_t)+64;
    unsigned saved_shapes=depth_shapes,saved_host=host_sum_shapes;
    int saved_slices=batch_slices,saved_rows=batch_rows;
    if(reducing && (rows!=CO || depth!=AN_DEPTH_SLICES*CI || !depth_shape(pp)))return -1;
    if(kind==TEST_HOST_SUM && prepare_host_tiles())return -1;
    unsigned first=rows<CO?rows:CO,second=rows-first;
    unsigned packed_bytes=an_panel_bytes(first,depth)+(second?an_panel_bytes(second,depth):0);
    int8_t *x=malloc(n*depth),*w=malloc(rows*depth);
    uint8_t *input=memalign(64,(size_t)pp*an_align64(depth)),*weight=memalign(64,packed_bytes);
    int32_t *gold=memalign(64,bytes),*test=memalign(64,bytes);
    uint64_t times[2][3];
    uint32_t seed=0x42b72e51U;
    int rc=-1;
    if(!x || !w || !input || !weight || !gold || !test)goto done;
    for(unsigned rep=0;rep<4;rep++){
        /* Change both buffers across reduction trials to catch stale data
         * left by a previous kernel. Packing stays outside the timed region. */
        if(!rep || reducing){
            for(unsigned i=0;i<n*depth;i++)x[i]=(int)(pattern(&seed)&255)-128;
            for(unsigned i=0;i<rows*depth;i++)w[i]=(int)(pattern(&seed)&255)-128;
            an_pack_input_strip(input,x,0,n,n,depth);
            an_pack_weights(weight,w,first,depth);
            if(second)an_pack_weights(weight+an_panel_bytes(first,depth),w+first*depth,second,depth);
            an_panel_clean(input,(size_t)pp*an_align64(depth));an_panel_clean(weight,packed_bytes);
        }
        unsigned before=0,after=0;
        for(unsigned turn=0;turn<2;turn++){
            int mode=(int)((rep+turn)&1);
            int32_t *dst=mode?test:gold;
            if(reducing){
                depth_shapes=mode?depth_shape(pp):0;
                host_sum_shapes=kind==TEST_HOST_SUM?depth_shapes:0;
            }
            else {batch_rows=mode && row_pair;batch_slices=mode && !row_pair;}
            reset_batch_results(kind==TEST_HOST_SUM?AN_DEPTH_SLICES:AN_BATCH_SLOTS);memset(dst,0xa5,bytes);
            unsigned submitted=jobs,merged=depth_jobs;
            uint64_t start=an_conv_clock();
            if(an_panel_dot_groups(input,weight,dst,n,rows,depth,stride,NULL))goto done;
            uint64_t duration=an_conv_clock()-start;
            if(rep)times[mode][rep-1]=duration;
            if(mode){
                after=jobs-submitted;
                if(reducing && (after!=1 || depth_jobs-merged!=1))goto done;
                if(batch_guards(0,pp*first) || batch_guards(1,pp*(second?second:first)))goto done;
                if(kind==TEST_HOST_SUM && (batch_guards(2,pp*first) || batch_guards(3,pp*first)))goto done;
            }else before=jobs-submitted;
        }
        if(!after || after>=before || memcmp(gold,test,bytes))goto done;
        for(unsigned j=0;j<16;j++)if((uint32_t)gold[n*stride+j]!=0xa5a5a5a5U)goto done;
    }
    if(kind==TEST_HOST_SUM && check_host_projections(input,weight,n,rows,depth,gold,test,bytes))goto done;
    uint64_t single=median3(times[0]),paired=median3(times[1]);
    unsigned wins=0;
    for(unsigned i=0;i<3;i++)wins+=times[1][i]<times[0][i];
    int select=paired*100<single*99 && (!reducing || wins>=2);
    if(faster)*faster=select;
    if(timing)*timing=(BatchTiming){single,paired};
    if(reducing)
        IM_LOGI("ANIME %s n=%u baseline_us=%lu reduced_us=%lu values=%u wins=%u enabled=%d",
                kind==TEST_HOST_SUM?"depth-host":"depth",n,(unsigned long)single,(unsigned long)paired,n*rows,wins,select);
    else
        IM_LOGI("ANIME batch n=%u rows=%u depth=%u single_us=%lu pair_us=%lu values=%u",
                n,rows,depth,(unsigned long)single,(unsigned long)paired,n*rows);
    rc=0;
done:
    if(reducing && batch_entry){
        depth_shapes=saved_shapes;host_sum_shapes=saved_host;batch_slices=saved_slices;batch_rows=saved_rows;
    }else batch_rows=batch_slices=0;
    free(test);free(gold);free(weight);free(input);free(w);free(x);
    return rc;
}

static int check_batch_shape(unsigned n,unsigned rows,unsigned depth,unsigned kind,int *faster)
{
    return measure_batch_shape(n,rows,depth,kind,faster,NULL);
}

static void tune_batch(void)
{
    batch_entry=load_batch();
    if(!batch_entry){IM_LOGI("ANIME batch unavailable");return;}
    int k_fast=0,row_fast=0;
    int k_ok=!check_batch_shape(256,64,2048,0,&k_fast) && !check_batch_shape(37,24,1032,0,NULL);
    int row_ok=!disabled && !check_batch_shape(256,128,512,1,&row_fast) && !check_batch_shape(37,88,72,1,NULL);
    if(disabled){
        disabled=0;(void)backend_init();
        k_ok=row_ok=0;
    }
    batch_slices=k_ok && k_fast;batch_rows=row_ok && row_fast;
    IM_LOGI("ANIME batch k_checked=%d k_enabled=%d rows_checked=%d rows_enabled=%d",
            k_ok,batch_slices,row_ok,batch_rows);
    static const unsigned sizes[]={64,144,256,196};
    unsigned checked=0,selected=0,host_checked=0,host_selected=0;
    for(unsigned i=0;i<sizeof(sizes)/sizeof(sizes[0]) && batch_entry;i++){
        unsigned bit=depth_shape((sizes[i]+7U)&~7U);
        int device_wins=0,host_wins=0;
        BatchTiming device={0},host={0};
        if(!measure_batch_shape(sizes[i],CO,AN_DEPTH_SLICES*CI,TEST_DEPTH_SUM,&device_wins,&device)){
            checked|=bit;if(device_wins)selected|=bit;
        }
        if(batch_entry && !measure_batch_shape(sizes[i],CO,AN_DEPTH_SLICES*CI,TEST_HOST_SUM,&host_wins,&host)){
            host_checked|=bit;
            if(host_wins && (!device_wins || host.candidate*device.baseline<device.candidate*host.baseline)){
                host_selected|=bit;selected|=bit;
            }
        }
    }
    depth_shapes=batch_entry?selected:0;
    host_sum_shapes=batch_entry?host_selected:0;
    if(!host_sum_shapes){free(extra_tiles);extra_tiles=NULL;}
    IM_LOGI("ANIME depth checked=%u enabled=%u",checked|host_checked,depth_shapes);
    IM_LOGI("ANIME depth host_checked=%u host_selected=%u scratch_bytes=%u",host_checked,host_sum_shapes,
            host_sum_shapes?(unsigned)(2*sizeof(*extra_tiles)):0);
}

#ifdef ANIME_BATCH_DIR
static void tune_resident(unsigned p,unsigned width,const uint8_t *weights,const int32_t *expected)
{
    unsigned bit=resident_bit(p);
    if(!bit)return;
    if(!resident_entry)resident_entry=load_device_elf("anime_resident.so",anime_residentData,anime_residentSize);
    if(!resident_entry)return;
    uint64_t elapsed[2][3];
    unsigned previous=resident_mask&~bit;
    int correct=1;
    for(unsigned rep=0;rep<3 && correct;rep++)for(unsigned order=0;order<2;order++){
        int reuse=(rep+order)&1;
        resident_mask=previous|(reuse?bit:0);
        reset_batch_results(1);
        uint64_t begin=an_conv_clock();
        if(submit_buffers(p,width,CO,CI,packed_input,weights,0,0)){
            /* stop_queue invalidated both ELF handles. Restore the stock backend. */
            disabled=0;(void)backend_init();return;
        }
        elapsed[reuse][rep]=an_conv_clock()-begin;
        if(batch_guards(0,p*CO) || memcmp(raw,expected,p*CO*sizeof(*raw))){correct=0;break;}
    }
    resident_mask=previous;
    uint64_t stock=correct?median3(elapsed[0]):0,fast=correct?median3(elapsed[1]):0;
    if(correct && fast*105<stock*100)resident_mask|=bit;
    IM_LOGI("ANIME resident p=%u checked=%d selected=%u stock_us=%lu reuse_us=%lu",
            p,correct,(resident_mask&bit)!=0,(unsigned long)stock,(unsigned long)fast);
}
#endif

void anime_tune_pointwise(void)
{
    if(backend_init())return;
    int8_t *x=malloc(WIDE_PT*CI),*w=malloc(CO*CI);
    int32_t *expect=malloc(WIDE_PT*CO*4);
    uint8_t *panel=memalign(64,an_panel_bytes(CO,CI));
    if(!x || !w || !expect || !panel)goto done;
    uint32_t seed=0xb78d131U;
    for(unsigned j=0;j<WIDE_PT*CI;j++)x[j]=(int)(pattern(&seed)%255)-127;
    for(unsigned j=0;j<CO*CI;j++)w[j]=(int)(pattern(&seed)%255)-127;
    static const unsigned positions[]={64,128,256,200};
    for(unsigned group=0;group<sizeof(positions)/sizeof(*positions);group++){
        unsigned p=positions[group];
        for(unsigned k=64;k<=CI;k+=64){
            for(unsigned t=0;t<p;t+=8)an_pack_input_strip(packed_input,x+(size_t)t*k,t,8,p,k);
            an_pack_weights(panel,w,CO,k);
            const uint8_t *weights=panel+an_align64(CO*4);
            an_panel_clean(packed_input,p*k);an_panel_clean(weights,CO*k);
            for(unsigned t=0;t<p;t++)for(unsigned h=0;h<CO;h++){
                const int8_t *a=x+t*k,*b=w+h*k;
                int32_t sum=0;
                for(unsigned j=0;j<k;j++)sum+=(int)(a[j]+128)*(int)b[j];
                expect[((h/8)*p+t)*8+h%8]=sum;
            }
            const unsigned usual_widths[]={p,32,16,8};
            /* The 224px denoising pass uses 196 positions padded to 200. */
            const unsigned padded_widths[]={200,50,40,20,8};
            const unsigned *widths=p==200?padded_widths:usual_widths;
            unsigned choices=p==200?sizeof(padded_widths)/sizeof(*padded_widths):sizeof(usual_widths)/sizeof(*usual_widths);
            unsigned best=p;uint64_t best_us=UINT64_MAX,base_us=0;
            for(unsigned choice=0;choice<choices;choice++){
                unsigned width=widths[choice];
                memset(&result_tile,0xa5,sizeof(result_tile));sync_buffer(&result_tile,sizeof(result_tile));
                uint64_t duration[3];int bad=0;
                for(unsigned rep=0;rep<3;rep++){
                    uint64_t start=an_conv_clock();
                    if(submit_buffers(p,width,CO,k,packed_input,weights,0,0)){
                        /* An unsupported shape may reject the task. Restore the
                         * known pointwise kernel before ordinary inference. */
                        disabled=0;
                        (void)backend_init();goto done;
                    }
                    duration[rep]=an_conv_clock()-start;
                    if(memcmp(expect,raw,p*CO*4)){bad=1;break;}
                }
                sys_cache_data_invalidate_by_addr(&result_tile,sizeof(result_tile));
                for(unsigned i=0;i<64;i++)
                    if((uint32_t)result_tile.before[i]!=0xa5a5a5a5U ||
                       (uint32_t)result_tile.after[i]!=0xa5a5a5a5U)bad=1;
                if(p<WIDE_PT)for(unsigned i=0;i<64;i++)if((uint32_t)raw[p*CO+i]!=0xa5a5a5a5U)bad=1;
                if(bad){
                    if(!choice){IM_LOGI("ANIME pointwise baseline failed p=%u k=%u",p,k);goto done;}
                    continue;
                }
                uint64_t med=median3(duration);
                if(!choice)base_us=med;
                if(!choice || med*105<best_us*100){best_us=med;best=width;}
            }
            spatial_width[group][k/64-1]=(uint16_t)best;
            IM_LOGI("ANIME pointwise p=%u k=%u width=%u base_us=%lu selected_us=%lu",p,k,best,
                    (unsigned long)base_us,(unsigned long)best_us);
#ifdef ANIME_BATCH_DIR
            if(k==CI)tune_resident(p,best,weights,expect);
#endif
        }
    }
done:
    free(panel);free(expect);free(w);free(x);
    if(!disabled)tune_queue();
    if(!disabled)tune_batch();
    if(!disabled)tune_mlp_output();
#if defined(__riscv_xingenicaie)
    if(!disabled)tune_projection_output();
#endif
}

int anime_tnpu_dot(const int8_t *x,const int8_t *w,int32_t *out,
                   unsigned p,unsigned o,unsigned k)
{
    if(!p || p>PT || !o || o>CO || !k || (uint64_t)p*o*k<65536 || backend_init())return -1;
    unsigned pp=(p+7)&~7u,oo=(o+7)&~7u;
    memset(out,0,p*o*4);
    for(unsigned col=0;col<k;col+=CI) {
        unsigned depth=k-col<CI?k-col:CI,kk=(depth+63)&~63u;
        uint64_t tick=legacy_time?an_conv_clock():0;
        int32_t correction[CO]={0};
        for(unsigned channel=0;channel<kk;channel+=8)for(unsigned t=0;t<pp;t++) {
            uint8_t *target=packed_input+(channel/8*pp+t)*8;
            for(unsigned j=0;j<8;j++)target[j]=(uint8_t)(128+(t<p && channel+j<depth ?
                                                      x[t*k+col+channel+j]:0));
        }
        for(unsigned row=0;row<oo;row++)for(unsigned j=0;j<kk;j+=2) {
            int a=(row<o && j<depth)?w[row*k+col+j]:0;
            int b=(row<o && j+1<depth)?w[row*k+col+j+1]:0;
            correction[row]+=128*(a+b);
            unsigned u=(unsigned)(a+128),v=(unsigned)(b+128);
            unsigned pos=((row/8)*(kk/8)+j/8)*64+(row%8)*4+(j%8)/2;
            packed_weight[pos]=(uint8_t)((u&15)|(v<<4));
            packed_weight[pos+32]=(uint8_t)((u>>4)|(v&240));
        }
        if(legacy_time){uint64_t now=an_conv_clock();legacy_time->pack+=now-tick;tick=now;}
        if(submit(pp,oo,kk,1))return -1;
        if(legacy_time){uint64_t now=an_conv_clock();legacy_time->device+=now-tick;tick=now;legacy_time->jobs++;}
        for(unsigned t=0;t<p;t++)for(unsigned row=0;row<o;row++)
            out[t*o+row]+=raw[(row/8*pp+t)*8+row%8]-correction[row];
        if(legacy_time)legacy_time->accumulate+=an_conv_clock()-tick;
    }
    return 0;
}

/* DiT and VAE layers use the hardware's 256-position batch. Input packing
 * and input cache maintenance are shared by every 64-output tile at this K. */
int anime_wide_tnpu(const int8_t *x,const int8_t *w,int32_t *out,
                    unsigned positions,unsigned rows,unsigned depth)
{
    if(!positions || !rows || !depth || depth%8 || rows%8 ||
       (uint64_t)positions*rows*depth<65536 || backend_init())return -1;
    memset(out,0,(size_t)positions*rows*4);
    for(unsigned p=0;p<positions;p+=WIDE_PT) {
        unsigned n=positions-p<WIDE_PT?positions-p:WIDE_PT,pp=(n+7)&~7U;
        for(unsigned col=0;col<depth;col+=CI) {
            unsigned valid=depth-col<CI?depth-col:CI,k=(valid+63)&~63U;
            for(unsigned ch=0;ch<valid;ch+=8) {
                uint8_t *dst=packed_input+ch*pp;
                for(unsigned t=0;t<n;t++) {
                    uint32_t a,b;
                    const int8_t *from=x+(size_t)(p+t)*depth+col+ch;
                    memcpy(&a,from,4);memcpy(&b,from+4,4);
                    a^=0x80808080U;b^=0x80808080U;
                    memcpy(dst+t*8,&a,4);memcpy(dst+t*8+4,&b,4);
                }
                if(pp>n)memset(dst+n*8,128,(pp-n)*8);
            }
            if(valid<k)memset(packed_input+(size_t)valid*pp,128,(size_t)(k-valid)*pp);
            for(unsigned row=0;row<rows;row+=CO) {
                unsigned nr=rows-row<CO?rows-row:CO;
                int32_t correction[CO];
                for(unsigned h=0;h<nr;h++) {
                    const int8_t *from=w+(size_t)(row+h)*depth+col;
                    int sum=0;
                    for(unsigned ch=0;ch<valid;ch+=8) {
                        uint8_t *dst=packed_weight+((h/8)*(k/8)+ch/8)*64+(h%8)*4;
                        for(unsigned j=0;j<8;j+=2) {
                            int a=from[ch+j],b=from[ch+j+1];
                            unsigned u=(unsigned)(a+128),v=(unsigned)(b+128);
                            dst[j/2]=(uint8_t)((u&15)|(v<<4));
                            dst[32+j/2]=(uint8_t)((u>>4)|(v&240));
                            sum+=a+b;
                        }
                    }
                    /* Signed zero maps to biased 0x80. Low and high nibbles
                     * live in separate planes of each eight-channel group. */
                    for(unsigned ch=valid;ch<k;ch+=8) {
                        uint8_t *dst=packed_weight+((h/8)*(k/8)+ch/8)*64+(h%8)*4;
                        memset(dst,0,4);memset(dst+32,0x88,4);
                    }
                    correction[h]=128*sum;
                }
                if(submit(pp,nr,k,row==0))return -1;
                for(unsigned t=0;t<n;t++) {
                    int32_t *y=out+(size_t)(p+t)*rows+row;
                    for(unsigned h=0;h<nr;h++)
                        y[h]+=raw[((h/8)*pp+t)*8+h%8]-correction[h];
                }
            }
        }
    }
    return 0;
}
/* Private studio probe. Normal draws can select a short shape only after all
 * four fixtures have matched signed integer dots and the timed runs won. */
static int short_text_weights(unsigned fixture,int8_t *weights)
{
    const char *path=fixture?"/mscblk1p0/anima/adapter.anq":"/mscblk1p0/anima/qwen.anq";
    const char *key=fixture?"blocks.0.cross_attn.k_proj.weight":"layers.0.self_attn.q_proj.weight";
    AnimeModel model={.fd=-1};
    if(anime_model_open(&model,path))return -1;
    const AnimeWeight *w=anime_weight(&model,key);
    AnimeBf16Int8 *table=calloc(1,sizeof(*table));
    int rc=-1;
    if(w && table && w->type==ANIME_BF16 && w->ndim==2 && w->dim[0]>=CO && w->dim[1]==1024){
        uint16_t row[1024];
        int8_t codes[1024];
        rc=0;
        for(unsigned h=0;h<CO;h++){
            float scale;
            if(anime_read(&model,w->offset+h*sizeof(row),row,sizeof(row)) ||
               anime_bf16_int8_row(table,row,codes,1024,&scale)){rc=-1;break;}
            memcpy(weights+h*CI,codes+fixture*CI,CI);
        }
    }
    free(table);anime_model_close(&model);return rc;
}

static int short_job(unsigned mode,unsigned p,const uint8_t *input,const uint8_t *weight)
{
    if(!mode)return submit_buffers(p,p,CO,CI,input,weight,0,0);
    configure_job(0,p,p,CO,CI,input,weight,0,0);
    MatrixJob *job=slots;
    if(tnpu_submit(TNPU_JOB_BACKGROUND|TNPU_JOB_KEEP_CACHE,resident_entry,(uintptr_t)&job->param,
                   (uintptr_t)&job->workspace,mode-1,(uintptr_t)job->done,&job->id))return stop_queue();
    return finish_job(0,p*CO*sizeof(*raw),NULL);
}

int an_short_bench(void)
{
    const unsigned positions[]={72,88,96,112};
    unsigned eligible=0;
    for(unsigned i=0;i<4;i++)eligible|=resident_bit(positions[i]);
    resident_mask&=~eligible;
    if(backend_init() || !resident_entry)return -1;
    int8_t *x=malloc(112*CI),*w=malloc(CO*CI);
    uint8_t *panel=memalign(64,an_panel_bytes(CO,CI));
    int32_t *expected=malloc(112*CO*sizeof(*expected));
    uint32_t seed=0xf73b51a9U;
    int rc=-1;
    if(!x || !w || !panel || !expected)goto done;
    for(unsigned f=0;f<4;f++){
        if(f<2){
            if(short_text_weights(f,w))goto done;
        }else{
            for(unsigned i=0;i<CO*CI;i++)w[i]=f==2?((i/CI)%3==0?-128:(i/CI)%3==1?127:(i&1)?127:-128)
                                                   :(int)(pattern(&seed)>>24)-128;
        }
        an_pack_weights(panel,w,CO,CI);an_panel_clean(panel,an_panel_bytes(CO,CI));
        for(unsigned shape=0;shape<4;shape++){
            unsigned p=positions[shape];
            for(unsigned t=0;t<p;t++)for(unsigned k=0;k<CI;k++)
                x[t*CI+k]=t%43==0?127:t%43==1?-128:t%43==2?((k&1)?127:-128):(int)(pattern(&seed)>>24)-128;
            an_pack_input_strip(packed_input,x,0,p,p,CI);an_panel_clean(packed_input,p*CI);
            for(unsigned t=0;t<p;t++)for(unsigned h=0;h<CO;h++){
                int32_t dot=0;
                for(unsigned k=0;k<CI;k++)dot+=(x[t*CI+k]+128)*(int)w[h*CI+k];
                expected[((h/8)*p+t)*8+h%8]=dot;
            }
            uint64_t times[3][3];
            for(unsigned rep=0;rep<4;rep++)for(unsigned order=0;order<3;order++){
                unsigned mode=(order+rep)%3;
                reset_batch_results(1);
                uint64_t start=an_conv_clock();
                if(short_job(mode,p,packed_input,panel+an_align64(CO*4)))goto done;
                uint64_t elapsed=an_conv_clock()-start;
                if(batch_guards(0,p*CO) || memcmp(expected,raw,p*CO*sizeof(*expected))){
                    IM_LOGI("ANIMA short invalid fixture=%u p=%u mode=%u",f,p,mode);
                    rc=1;goto done;
                }
                if(rep)times[mode][rep-1]=elapsed;
            }
            unsigned stock=(unsigned)median3(times[0]),replay=(unsigned)median3(times[1]),fast=(unsigned)median3(times[2]);
            if(105*fast>=100*stock)eligible&=~resident_bit(p);
            IM_LOGI("ANIMA short pass fixture=%u p=%u stock_us=%u replay_us=%u reuse_us=%u values=%u runs=12",
                    f,p,stock,replay,fast,p*CO);
        }
    }
    resident_mask|=eligible;
    short_enabled=1;
    rc=0;
done:
    free(expected);free(panel);free(w);free(x);return rc;
}
