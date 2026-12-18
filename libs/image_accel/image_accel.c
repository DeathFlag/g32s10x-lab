#include "image_accel.h"
#include "im_time.h"
#if defined(IMAGE_ACCEL_ENABLE_V0)
#include "image_accel_v0.h"
#endif
#if defined(IMAGE_ACCEL_ENABLE_TNPU)
#include "image_accel_tnpu.h"
#endif

#include <stdbool.h>

#ifndef IMAGE_ACCEL_AIE_BLEND
#define IMAGE_ACCEL_AIE_BLEND 1
#endif
#if IMAGE_ACCEL_AIE_BLEND && defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
#include <riscv_aie.h>
#endif

enum { JOB_SLOTS=3 };

typedef struct {
    image_accel_job_t job;
    uint32_t ticket, device_ticket, started, submit_us;
} accel_slot_t;

static accel_slot_t slots[JOB_SLOTS];
static uint32_t next_ticket;
static unsigned opened;
#if defined(IMAGE_ACCEL_ENABLE_TNPU)
static bool tnpu_used;
#endif

static uint32_t now_us(void)
{
    return (uint32_t)sys_time_get_us();
}

int image_accel_open(void)
{
    unsigned idle=0U;
    return __atomic_compare_exchange_n(&opened,&idle,1U,false,__ATOMIC_ACQ_REL,__ATOMIC_RELAXED)?
        0:IMAGE_ACCEL_BUSY;
}

int image_accel_close(void)
{
    if(!__atomic_load_n(&opened,__ATOMIC_ACQUIRE))return IMAGE_ACCEL_INVALID;
    for(unsigned i=0;i<JOB_SLOTS;i++)
        if(slots[i].ticket)return IMAGE_ACCEL_BUSY;
#if defined(IMAGE_ACCEL_ENABLE_TNPU)
    if(tnpu_used){
        image_accel_tnpu_release();
        tnpu_used=false;
    }
#endif
    __atomic_store_n(&opened,0U,__ATOMIC_RELEASE);
    return 0;
}

int image_accel_ready(enum image_accel_engine engine)
{
    if(!__atomic_load_n(&opened,__ATOMIC_ACQUIRE))return IMAGE_ACCEL_INVALID;
    switch(engine){
    case IMAGE_ACCEL_CPU:
        return 0;
    case IMAGE_ACCEL_V0:
#if defined(IMAGE_ACCEL_ENABLE_V0)
    {
        const int rc=image_accel_v0_init();
        return rc<0?IMAGE_ACCEL_FAILED:rc;
    }
#else
        return IMAGE_ACCEL_UNAVAILABLE;
#endif
    case IMAGE_ACCEL_TNPU:
#if defined(IMAGE_ACCEL_ENABLE_TNPU)
        return 0;
#else
        return IMAGE_ACCEL_UNAVAILABLE;
#endif
    }
    return IMAGE_ACCEL_INVALID;
}

int image_accel_tnpu_check(void)
{
#if defined(IMAGE_ACCEL_ENABLE_TNPU)
    const int acquired=image_accel_open();
    if(acquired)return acquired;
    const int previous=image_accel_tnpu_discard(0);
    const int rc=previous?IMAGE_ACCEL_BUSY:image_accel_tnpu_selftest();
    image_accel_tnpu_release();
    const int closed=image_accel_close();
    return rc?(previous?IMAGE_ACCEL_BUSY:IMAGE_ACCEL_FAILED):closed;
#else
    return IMAGE_ACCEL_UNAVAILABLE;
#endif
}

static int pointer_span(const void *pointer,size_t bytes,uintptr_t *start,uintptr_t *end)
{
    if(!pointer)return 0;
    const uintptr_t address=(uintptr_t)pointer;
    if(bytes>UINTPTR_MAX-address)return 0;
    *start=address;
    *end=address+bytes;
    return 1;
}

static int span_overlap(uintptr_t a0,uintptr_t a1,uintptr_t b0,uintptr_t b1)
{
    return a0<b1 && b0<a1;
}

static int row_span(const void *base,size_t stride,size_t row_bytes,uintptr_t *start,uintptr_t *end)
{
    const size_t last=IMAGE_ACCEL_FILTER_EDGE-1U;
    if(!base || stride<row_bytes || stride>(UINTPTR_MAX-row_bytes)/last)return 0;
    const uintptr_t address=(uintptr_t)base;
    const uintptr_t total=(uintptr_t)last*(uintptr_t)stride+row_bytes;
    if(total>UINTPTR_MAX-address)return 0;
    *start=address;
    *end=address+total;
    return 1;
}

static int rows_overlap(const void *a,size_t a_stride,size_t a_bytes,
                        const void *b,size_t b_stride,size_t b_bytes)
{
    for(unsigned y=0;y<IMAGE_ACCEL_FILTER_EDGE;y++){
        const uintptr_t a0=(uintptr_t)a+(uintptr_t)y*(uintptr_t)a_stride;
        const uintptr_t a1=a0+a_bytes;
        for(unsigned x=0;x<IMAGE_ACCEL_FILTER_EDGE;x++){
            const uintptr_t b0=(uintptr_t)b+(uintptr_t)x*(uintptr_t)b_stride;
            if(span_overlap(a0,a1,b0,b0+b_bytes))return 1;
        }
    }
    return 0;
}

static int bounded_rows_overlap(uintptr_t a0,uintptr_t a1,
                                const void *a,size_t a_stride,size_t a_bytes,
                                uintptr_t b0,uintptr_t b1,
                                const void *b,size_t b_stride,size_t b_bytes)
{
    if(!span_overlap(a0,a1,b0,b1))return 0;
    return rows_overlap(a,a_stride,a_bytes,b,b_stride,b_bytes);
}

static int span_rows_overlap(uintptr_t start,uintptr_t end,
                             const void *base,size_t stride,size_t row_bytes)
{
    for(unsigned y=0;y<IMAGE_ACCEL_FILTER_EDGE;y++){
        const uintptr_t row=(uintptr_t)base+(uintptr_t)y*(uintptr_t)stride;
        if(span_overlap(start,end,row,row+row_bytes))return 1;
    }
    return 0;
}

static int valid_job(const image_accel_job_t *job)
{
    if(!job)return 0;
    switch(job->operation){
    case IMAGE_ACCEL_BLEND565:{
        const image_accel_blend_t *data=&job->work.blend;
        if(job->engine!=IMAGE_ACCEL_CPU && job->engine!=IMAGE_ACCEL_V0)return 0;
        if(!data->base || !data->tint || !data->alpha || !data->out ||
           data->count==0 || data->count>IMAGE_ACCEL_BLEND_MAX)return 0;
        if(((uintptr_t)data->base | (uintptr_t)data->tint | (uintptr_t)data->out)&(sizeof(uint16_t)-1U))return 0;
        uintptr_t base0,base1,tint0,tint1,alpha0,alpha1,out0,out1;
        const size_t bytes=(size_t)data->count*sizeof(uint16_t);
        if(!pointer_span(data->base,bytes,&base0,&base1) ||
           !pointer_span(data->tint,bytes,&tint0,&tint1) ||
           !pointer_span(data->out,bytes,&out0,&out1) ||
           !pointer_span(data->alpha,data->count,&alpha0,&alpha1))return 0;
        if(span_overlap(out0,out1,alpha0,alpha1))return 0;
        if(out0!=base0 && span_overlap(out0,out1,base0,base1))return 0;
        if(out0!=tint0 && span_overlap(out0,out1,tint0,tint1))return 0;
        for(unsigned i=0;i<data->count;i++)
            if(data->alpha[i]>32U)return 0;
        return 1;
    }
    case IMAGE_ACCEL_FILTER3:{
        const image_accel_filter_t *data=&job->work.filter;
        if(job->engine!=IMAGE_ACCEL_CPU && job->engine!=IMAGE_ACCEL_TNPU)return 0;
        if(!data->input || !data->out ||
           data->input_stride<IMAGE_ACCEL_FILTER_EDGE || data->input_stride>SIZE_MAX/IMAGE_ACCEL_FILTER_EDGE ||
           data->output_stride<IMAGE_ACCEL_FILTER_EDGE || data->output_stride>SIZE_MAX/IMAGE_ACCEL_FILTER_EDGE)return 0;
        uintptr_t input0,input1,out0,out1;
        if(!row_span(data->input,data->input_stride,IMAGE_ACCEL_FILTER_EDGE,&input0,&input1) ||
           !row_span(data->out,data->output_stride,IMAGE_ACCEL_FILTER_EDGE,&out0,&out1))return 0;
        return !bounded_rows_overlap(input0,input1,data->input,data->input_stride,IMAGE_ACCEL_FILTER_EDGE,
                                     out0,out1,data->out,data->output_stride,IMAGE_ACCEL_FILTER_EDGE);
    }
    case IMAGE_ACCEL_FILTER_BANK3:{
        const image_accel_filter_bank_t *data=&job->work.bank;
        if(job->engine!=IMAGE_ACCEL_CPU && job->engine!=IMAGE_ACCEL_TNPU)return 0;
        if(!data->kernels || !data->input || !data->out ||
           !data->count || data->count>IMAGE_ACCEL_FILTER_BANK_MAX ||
           data->input_stride<IMAGE_ACCEL_FILTER_EDGE || data->input_stride>SIZE_MAX/IMAGE_ACCEL_FILTER_EDGE ||
           data->output_stride<IMAGE_ACCEL_FILTER_EDGE*data->count ||
           data->output_stride>SIZE_MAX/IMAGE_ACCEL_FILTER_EDGE)return 0;
        const size_t row_bytes=IMAGE_ACCEL_FILTER_EDGE*data->count;
        uintptr_t input0,input1,out0,out1,kernel0,kernel1;
        if(!row_span(data->input,data->input_stride,IMAGE_ACCEL_FILTER_EDGE,&input0,&input1) ||
           !row_span(data->out,data->output_stride,row_bytes,&out0,&out1) ||
           !pointer_span(data->kernels,(size_t)data->count*9U,&kernel0,&kernel1))return 0;
        if(bounded_rows_overlap(input0,input1,data->input,data->input_stride,IMAGE_ACCEL_FILTER_EDGE,
                                out0,out1,data->out,data->output_stride,row_bytes))return 0;
        if(!span_overlap(kernel0,kernel1,out0,out1))return 1;
        return !span_rows_overlap(kernel0,kernel1,data->out,data->output_stride,row_bytes);
    }
    }
    return 0;
}

static uint32_t allocate_ticket(void)
{
    for(;;){
        uint32_t candidate=next_ticket+1U;
        if(candidate==0U)candidate=1U;
        next_ticket=candidate;
        int active=0;
        for(unsigned i=0;i<JOB_SLOTS;i++)
            if(slots[i].ticket==candidate){active=1;break;}
        if(!active)return candidate;
    }
}

#if IMAGE_ACCEL_AIE_BLEND && defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
typedef aie_vuint16_t lanes_t __attribute__((aligned(16), may_alias));

static void blend_cpu_aie(const image_accel_blend_t *job)
{
#if defined(IMAGE_ACCEL_ENABLE_TNPU)
    for(unsigned i=0;i<JOB_SLOTS;i++){
        if(slots[i].ticket && slots[i].job.engine==IMAGE_ACCEL_TNPU){
            image_accel_blend_cpu(job);
            return;
        }
    }
#endif
    const uint16_t *base=job->base;
    const uint16_t *tint=job->tint;
    const uint8_t *alpha=job->alpha;
    uint16_t *out=job->out;
    const unsigned count=job->count;
    unsigned i=0U;
    if(count>=16U && ((((uintptr_t)base | (uintptr_t)tint | (uintptr_t)out) & 15U) == 0U)){
        const lanes_t k={32,32,32,32,32,32,32,32};
        for(;i+8U<=count;i+=8U){
            const lanes_t b=*(const lanes_t *)(base+i);
            const lanes_t t=*(const lanes_t *)(tint+i);
            const lanes_t a={alpha[i],alpha[i+1U],alpha[i+2U],alpha[i+3U],
                             alpha[i+4U],alpha[i+5U],alpha[i+6U],alpha[i+7U]};
            const lanes_t inv=k-a;
            const lanes_t r=((((b>>11)*inv+(t>>11)*a)>>5)<<11);
            const lanes_t g=(((((b>>5)&63)*inv+((t>>5)&63)*a)>>5)<<5);
            const lanes_t bl=(((b&31)*inv+(t&31)*a)>>5);
            *(lanes_t *)(out+i)=r|g|bl;
        }
    }
    if(i<count){
        const image_accel_blend_t rest={base+i,tint+i,alpha+i,out+i,count-i};
        image_accel_blend_cpu(&rest);
    }
}
#endif

static int dispatch(accel_slot_t *slot)
{
    switch(slot->job.engine){
    case IMAGE_ACCEL_CPU:
#if IMAGE_ACCEL_AIE_BLEND && defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
        if(slot->job.operation==IMAGE_ACCEL_BLEND565)blend_cpu_aie(&slot->job.work.blend);
#else
        if(slot->job.operation==IMAGE_ACCEL_BLEND565)image_accel_blend_cpu(&slot->job.work.blend);
#endif
        else if(slot->job.operation==IMAGE_ACCEL_FILTER3)image_accel_filter_cpu(&slot->job.work.filter);
        else image_accel_filter_bank_cpu(&slot->job.work.bank);
        return 0;
    case IMAGE_ACCEL_V0:
#if defined(IMAGE_ACCEL_ENABLE_V0)
    {
        const image_accel_blend_t *job=&slot->job.work.blend;
        return image_accel_v0_submit(job->base,job->tint,job->alpha,job->out,job->count,
                                     &slot->device_ticket)==0?0:IMAGE_ACCEL_FAILED;
    }
#else
        return IMAGE_ACCEL_UNAVAILABLE;
#endif
    case IMAGE_ACCEL_TNPU:
#if defined(IMAGE_ACCEL_ENABLE_TNPU)
    {
        if(!tnpu_used && image_accel_tnpu_discard(0))return IMAGE_ACCEL_BUSY;
        tnpu_used=true;
        if(slot->job.operation==IMAGE_ACCEL_FILTER_BANK3){
            const image_accel_filter_bank_t *bank=&slot->job.work.bank;
            return image_accel_tnpu_bank_submit(bank->input,bank->input_stride,bank->kernels,bank->count)==0?
                0:IMAGE_ACCEL_FAILED;
        }
        const image_accel_filter_t *job=&slot->job.work.filter;
        return image_accel_tnpu_submit(job->input,job->input_stride,job->kernel)==0?0:IMAGE_ACCEL_FAILED;
    }
#else
        return IMAGE_ACCEL_UNAVAILABLE;
#endif
    }
    return IMAGE_ACCEL_INVALID;
}

int image_accel_submit(const image_accel_job_t *job,uint32_t *ticket)
{
    if(!__atomic_load_n(&opened,__ATOMIC_ACQUIRE) || !job || !ticket || !valid_job(job))
        return IMAGE_ACCEL_INVALID;
    accel_slot_t *available=NULL;
    for(unsigned i=0;i<JOB_SLOTS;i++){
        if(!slots[i].ticket){
            if(!available)available=&slots[i];
        }else if(job->engine!=IMAGE_ACCEL_CPU && slots[i].job.engine==job->engine){
            return IMAGE_ACCEL_BUSY;
        }
    }
    if(!available)return IMAGE_ACCEL_BUSY;
    available->job=*job;
    available->device_ticket=0;
    available->started=now_us();
    const int rc=dispatch(available);
    if(rc){
        available->device_ticket=0;
        return rc;
    }
    available->submit_us=now_us()-available->started;
    available->ticket=allocate_ticket();
    *ticket=available->ticket;
    return 0;
}

static int check_completion(accel_slot_t *slot)
{
    switch(slot->job.engine){
    case IMAGE_ACCEL_CPU:
        return 0;
    case IMAGE_ACCEL_V0:
#if defined(IMAGE_ACCEL_ENABLE_V0)
        return image_accel_v0_poll(slot->device_ticket);
#else
        return IMAGE_ACCEL_UNAVAILABLE;
#endif
    case IMAGE_ACCEL_TNPU:
#if defined(IMAGE_ACCEL_ENABLE_TNPU)
        if(slot->job.operation==IMAGE_ACCEL_FILTER_BANK3)
            return image_accel_tnpu_bank_wait(slot->job.work.bank.out,slot->job.work.bank.output_stride,0);
        return image_accel_tnpu_wait(slot->job.work.filter.out,slot->job.work.filter.output_stride,0);
#else
        return IMAGE_ACCEL_UNAVAILABLE;
#endif
    }
    return IMAGE_ACCEL_INVALID;
}

int image_accel_poll(uint32_t ticket,image_accel_result_t *result)
{
    if(!__atomic_load_n(&opened,__ATOMIC_ACQUIRE) || !ticket)return IMAGE_ACCEL_INVALID;
    for(unsigned i=0;i<JOB_SLOTS;i++){
        accel_slot_t *slot=&slots[i];
        if(slot->ticket!=ticket)continue;
        const int rc=check_completion(slot);
        if(rc==IMAGE_ACCEL_PENDING)return rc;
#if defined(IMAGE_ACCEL_ENABLE_TNPU)
        if(rc<0 && slot->job.engine==IMAGE_ACCEL_TNPU && image_accel_tnpu_discard(0))
            return IMAGE_ACCEL_PENDING;
#endif
        if(result){
            *result=(image_accel_result_t){slot->job.engine,slot->submit_us,
                slot->job.engine==IMAGE_ACCEL_CPU?slot->submit_us:now_us()-slot->started};
        }
        slot->ticket=0;
        return rc?IMAGE_ACCEL_FAILED:0;
    }
    return IMAGE_ACCEL_INVALID;
}

int image_accel_discard(uint32_t ticket)
{
    if(!__atomic_load_n(&opened,__ATOMIC_ACQUIRE) || !ticket)return IMAGE_ACCEL_INVALID;
    for(unsigned i=0;i<JOB_SLOTS;i++){
        accel_slot_t *slot=&slots[i];
        if(slot->ticket!=ticket)continue;
#if defined(IMAGE_ACCEL_ENABLE_V0)
        if(slot->job.engine==IMAGE_ACCEL_V0 && image_accel_v0_discard(slot->device_ticket))
            return IMAGE_ACCEL_FAILED;
#endif
#if defined(IMAGE_ACCEL_ENABLE_TNPU)
        if(slot->job.engine==IMAGE_ACCEL_TNPU){
            const int rc=image_accel_tnpu_discard(0);
            if(rc)return rc==IMAGE_ACCEL_TNPU_PENDING?IMAGE_ACCEL_PENDING:IMAGE_ACCEL_FAILED;
        }
#endif
        slot->ticket=0;
        return 0;
    }
    return IMAGE_ACCEL_INVALID;
}
