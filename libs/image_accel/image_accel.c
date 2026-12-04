#include "image_accel.h"
#include "im_time.h"
#if defined(IMAGE_ACCEL_ENABLE_V0)
#include "image_accel_v0.h"
#endif
#if defined(IMAGE_ACCEL_ENABLE_TNPU)
#include "image_accel_tnpu.h"
#endif

#include <stdbool.h>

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

static int valid_job(const image_accel_job_t *job)
{
    switch(job->operation){
    case IMAGE_ACCEL_BLEND565:{
        const image_accel_blend_t *data=&job->work.blend;
        if(job->engine!=IMAGE_ACCEL_CPU && job->engine!=IMAGE_ACCEL_V0)return 0;
        if(!data->base || !data->tint || !data->alpha || !data->out ||
           data->count==0 || data->count>IMAGE_ACCEL_BLEND_MAX)return 0;
        for(unsigned i=0;i<data->count;i++)
            if(data->alpha[i]>32U)return 0;
        return 1;
    }
    case IMAGE_ACCEL_FILTER3:{
        const image_accel_filter_t *data=&job->work.filter;
        if(job->engine!=IMAGE_ACCEL_CPU && job->engine!=IMAGE_ACCEL_TNPU)return 0;
        return data->input && data->out && data->input!=data->out &&
               data->input_stride>=IMAGE_ACCEL_FILTER_EDGE && data->input_stride<=SIZE_MAX/IMAGE_ACCEL_FILTER_EDGE &&
               data->output_stride>=IMAGE_ACCEL_FILTER_EDGE && data->output_stride<=SIZE_MAX/IMAGE_ACCEL_FILTER_EDGE;
    }
    case IMAGE_ACCEL_FILTER_BANK3:{
        const image_accel_filter_bank_t *data=&job->work.bank;
        if(job->engine!=IMAGE_ACCEL_CPU && job->engine!=IMAGE_ACCEL_TNPU)return 0;
        return data->kernels && data->input && data->out && data->input!=data->out &&
               data->count && data->count<=IMAGE_ACCEL_FILTER_BANK_MAX &&
               data->input_stride>=IMAGE_ACCEL_FILTER_EDGE && data->input_stride<=SIZE_MAX/IMAGE_ACCEL_FILTER_EDGE &&
               data->output_stride>=IMAGE_ACCEL_FILTER_EDGE*data->count &&
               data->output_stride<=SIZE_MAX/IMAGE_ACCEL_FILTER_EDGE;
    }
    }
    return 0;
}

static int dispatch(accel_slot_t *slot)
{
    switch(slot->job.engine){
    case IMAGE_ACCEL_CPU:
        if(slot->job.operation==IMAGE_ACCEL_BLEND565)image_accel_blend_cpu(&slot->job.work.blend);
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
    available->started=now_us();
    const int rc=dispatch(available);
    if(rc)return rc;
    available->submit_us=now_us()-available->started;
    if(++next_ticket==0)next_ticket=1;
    available->ticket=next_ticket;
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
