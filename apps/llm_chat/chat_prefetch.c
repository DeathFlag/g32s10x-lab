/* One persistent I/O worker, one outstanding read. Semaphores publish request
 * and completion fields; the inference owner alone changes busy/source or
 * profiling state. Source lifetime extends through wait, even after errors. */
#include "chat_prefetch.h"
#include "chat_task.h"
#include "llm_profile.h"
#include "im_time.h"
#include "im_log.h"
#include "os/os.h"
#include <string.h>
static struct {
    semaphore_t request,complete;
    chat_storage *source;
    uint64_t offset,elapsed;
    uint8_t *dst;
    uint32_t bytes;
    int result,initialized,busy;
#ifdef LLM_PROFILE
    uint32_t headroom,reported_headroom;
#endif
#ifdef CHAT_REVIEW_SELFTEST
    int running;
    uint32_t jobs;
#endif
} s_io;
static void io_thread(void *unused)
{
    (void)unused;
    for(;;) {
        os_semaphore_wait(&s_io.request);
#ifdef CHAT_REVIEW_SELFTEST
        __atomic_store_n(&s_io.running,1,__ATOMIC_RELEASE);
#endif
        uint64_t start=sys_time_get_us();
        s_io.result=chat_storage_read_background(s_io.source,s_io.offset,s_io.dst,
            s_io.bytes,chat_task_cancel_requested);
        s_io.elapsed=sys_time_get_us()-start;
#ifdef LLM_PROFILE
        {extern unsigned long uxTaskGetStackHighWaterMark(void *);
        s_io.headroom=(uint32_t)(uxTaskGetStackHighWaterMark(NULL)*4UL);}
#endif
#ifdef CHAT_REVIEW_SELFTEST
        if(!s_io.result)__atomic_fetch_add(&s_io.jobs,1,__ATOMIC_RELAXED);
        __atomic_store_n(&s_io.running,0,__ATOMIC_RELEASE);
#endif
        os_semaphore_post(&s_io.complete);
    }
}
static int io_start(void *context,uint64_t offset,uint8_t *dst,uint32_t bytes)
{
    (void)context;
    if(!s_io.initialized || !s_io.source || s_io.busy || !dst || !bytes)return -1;
    s_io.offset=offset;s_io.dst=dst;s_io.bytes=bytes;s_io.busy=1;
    os_semaphore_post(&s_io.request);return 0;
}
static int io_wait(void *context)
{
    (void)context;
    if(!s_io.busy)return -1;
    uint64_t start=sys_time_get_us();
    os_semaphore_wait(&s_io.complete);
    uint64_t wait=sys_time_get_us()-start;
    LP_ASYNC(s_io.elapsed,wait,s_io.result?0:s_io.bytes);
#ifdef LLM_PROFILE
    if(!s_io.reported_headroom || s_io.headroom<s_io.reported_headroom) {
        s_io.reported_headroom=s_io.headroom;
        IM_LOGI("PROFILE_IO_STACK|headroom_bytes=%u",(unsigned)s_io.headroom);
    }
#endif
    s_io.busy=0;return s_io.result;
}
int chat_prefetch_bind(chat_storage *source,sp_prefetch_ops *ops)
{
    if(!source || !ops || s_io.busy)return -1;
    if(!s_io.initialized) {
        if(os_semaphore_init(&s_io.request,0))return -1;
        if(os_semaphore_init(&s_io.complete,0)) {
            os_semaphore_uninit(&s_io.request);return -1;
        }
        thread_ptr_t t=os_thread_create("llm-io",8192,io_thread,NULL);
        if(!t) {
            os_semaphore_uninit(&s_io.complete);os_semaphore_uninit(&s_io.request);return -1;
        }
        os_thread_set_priority(t,OS_priority_normal);
        s_io.initialized=1;
    }
    s_io.source=source;*ops=(sp_prefetch_ops){NULL,io_start,io_wait};return 0;
}
void chat_prefetch_unbind(void)
{
    if(s_io.busy)(void)io_wait(NULL);
    s_io.source=NULL;
}
#ifdef CHAT_REVIEW_SELFTEST
int chat_prefetch_running(void) {return __atomic_load_n(&s_io.running,__ATOMIC_ACQUIRE);}
uint32_t chat_prefetch_jobs(void) {return __atomic_load_n(&s_io.jobs,__ATOMIC_RELAXED);}
#endif
