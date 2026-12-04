/* Optional coarse-grained profiling. Owned by the single inference worker.
 * Projection includes its nested matrix and I/O work; never add it to them. */
#ifndef LLM_PROFILE_H
#define LLM_PROFILE_H
#include <stdint.h>
#ifdef LLM_PROFILE
#include "im_time.h"
typedef struct {
    uint64_t matrix_us, io_us, project_us, bytes, macs;
    uint32_t matrices, reads, projects;
    uint64_t async_us,async_wait_us,async_bytes;
    uint32_t async_jobs;
} llm_profile_t;
extern llm_profile_t llm_profile;
void llm_profile_reset(void);
void llm_profile_report(const char *engine,const char *phase,uint64_t elapsed);
#define LP_TIME() sys_time_get_us()
#define LP_MATRIX(t,k,n,b) do {llm_profile.matrix_us+=LP_TIME()-(t); \
    llm_profile.macs+=(uint64_t)(k)*(n)*(b);++llm_profile.matrices;} while(0)
#define LP_IO(t,n) do {llm_profile.io_us+=LP_TIME()-(t); \
    llm_profile.bytes+=(n);++llm_profile.reads;} while(0)
#define LP_ASYNC(us,wait,n) do {llm_profile.async_us+=(us);llm_profile.async_wait_us+=(wait); \
    llm_profile.async_bytes+=(n);++llm_profile.async_jobs;llm_profile.io_us+=(wait); \
    llm_profile.bytes+=(n);++llm_profile.reads;} while(0)
#define LP_PROJECT(t) do {llm_profile.project_us+=LP_TIME()-(t);++llm_profile.projects;} while(0)
#else
#define LP_TIME() UINT64_C(0)
#define LP_MATRIX(t,k,n,b) ((void)(t))
#define LP_IO(t,n) ((void)(t))
#define LP_PROJECT(t) ((void)(t))
#define LP_ASYNC(us,wait,n) do {(void)(us);(void)(wait);(void)(n);} while(0)
#define llm_profile_reset() ((void)0)
#define llm_profile_report(e,p,t) ((void)0)
#endif
#endif
