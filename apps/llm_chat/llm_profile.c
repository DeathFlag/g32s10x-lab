#include "llm_profile.h"
#ifdef LLM_PROFILE
#include "im_log.h"
#include <string.h>
#ifdef LLM_TNPU_BACKEND
#include "llm_tnpu.h"
#endif
llm_profile_t llm_profile;
void llm_profile_reset(void) {
    memset(&llm_profile,0,sizeof(llm_profile));
#ifdef LLM_TNPU_BACKEND
    chat_tnpu_profile_reset();
#endif
}
void llm_profile_report(const char *engine,const char *phase,uint64_t elapsed)
{
    uint64_t accounted=llm_profile.matrix_us+llm_profile.io_us;
    IM_LOGI("PROFILE|%s|%s|total_us=%lu|matrix_us=%lu|io_us=%lu|other_us=%lu|project_inclusive_us=%lu",
        engine,phase,(unsigned long)elapsed,(unsigned long)llm_profile.matrix_us,
        (unsigned long)llm_profile.io_us,(unsigned long)(elapsed>accounted?elapsed-accounted:0),
        (unsigned long)llm_profile.project_us);
    IM_LOGI("PROFILE_WORK|%s|%s|matrices=%lu|reads=%lu|bytes=%lu|mac_k=%lu|projects=%lu",
        engine,phase,(unsigned long)llm_profile.matrices,(unsigned long)llm_profile.reads,
        (unsigned long)llm_profile.bytes,(unsigned long)(llm_profile.macs/1000),
        (unsigned long)llm_profile.projects);
    IM_LOGI("PROFILE_IO|%s|%s|async_jobs=%lu|async_bytes=%lu|async_us=%lu|visible_wait_us=%lu",
        engine,phase,(unsigned long)llm_profile.async_jobs,(unsigned long)llm_profile.async_bytes,
        (unsigned long)llm_profile.async_us,(unsigned long)llm_profile.async_wait_us);
#ifdef LLM_TNPU_BACKEND
    chat_tnpu_profile_report();
#endif
}
#endif
