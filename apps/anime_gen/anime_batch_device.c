#include "anime_batch.h"
#include <stddef.h>

typedef void (*MatrixKernel)(uintptr_t,uintptr_t,uintptr_t,uintptr_t);

/* A depth job writes its first matrix into sum. Each later kernel writes
 * scratch and finishes before its signed int32 partial is added. A row
 * batch keeps each result separate. Both forms use the SDK matrix entry. */
void anime_batch_job(uintptr_t entry,uintptr_t list,uintptr_t count,uintptr_t status)
{
    volatile int32_t *done=(volatile int32_t *)status;
    if(!done)return;
    *done=-1;
    if(!entry || !list || !count)return;
    unsigned reuse=(count&AN_BATCH_RESIDENT_INPUT)!=0;
    count&=~(uintptr_t)AN_BATCH_RESIDENT_INPUT;
    if(!count)return;
    const AnBatchCall *calls=(const AnBatchCall *)list;
    int32_t *sum=NULL;
    const int32_t *partial=NULL;
    unsigned words=0;
    if(count==AN_DEPTH_SUM_FOUR || count==AN_DEPTH_SEPARATE_FOUR){
        const AnDepthBatch *job=(const AnDepthBatch *)list;
        if(!job->words || job->words>256*64 || !job->sum || !job->scratch ||
           job->sum==job->scratch || ((job->sum|job->scratch)&3u))return;
        /* With separate output tensors the application adds all four signed
         * results when it writes the consumer's output. No device-side sweep. */
        words=count==AN_DEPTH_SUM_FOUR?job->words:0;
        calls=job->calls;count=AN_DEPTH_SLICES;
        sum=(int32_t *)(uintptr_t)job->sum;
        partial=(const int32_t *)(uintptr_t)job->scratch;
    }else if(count>AN_BATCH_SLOTS)return;
    for(unsigned i=0;i<count;i++){
        const AnBatchCall *call=calls+i;
        if(!call->parameter || !call->workspace || !call->completed)return;
        ((MatrixKernel)entry)(call->parameter,call->workspace,reuse,call->completed);
        if(*(volatile int32_t *)(uintptr_t)call->completed!=1)return;
        if(i && words){
            __atomic_thread_fence(__ATOMIC_ACQUIRE);
            for(unsigned j=0;j<words;j++)sum[j]+=partial[j];
        }
    }
    if(words)__atomic_thread_fence(__ATOMIC_RELEASE);
    *done=(int32_t)count;
}
