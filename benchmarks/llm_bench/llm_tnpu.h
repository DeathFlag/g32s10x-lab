#ifndef LLM_TNPU_H
#define LLM_TNPU_H
#include <stdint.h>
/* 0 complete, 1 use CPU fallback, -1 cancelled (partial output is invalid).
 * Single inference owner; call only while no other TNPU user is active. */
int chat_tnpu_matmul(uint32_t type,const uint8_t *weights,const float *x,float *y,
                     uint32_t inputs,uint32_t outputs,uint32_t tokens,int (*cancel)(void));
void chat_tnpu_profile_reset(void);
void chat_tnpu_profile_report(void);
int chat_tnpu_kernel_check(void);
#ifdef CHAT_REVIEW_SELFTEST
/* Quiesce inference before changing the override. Job readout is atomic. */
void chat_tnpu_review_cpu(int cpu_only);
void chat_tnpu_review_release(void);
uint32_t chat_tnpu_review_jobs(void);
#endif
#endif
