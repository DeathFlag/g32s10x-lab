#ifndef LAB_COPROC_H
#define LAB_COPROC_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
enum { CP_PENDING=1, CP_INVALID=-1, CP_OFFLINE=-2, CP_BUSY=-3, CP_TIMEOUT=-4 };
typedef struct {
    uint32_t abi, hello, ready, job, bytes, alignment;
    bool shared_completion; /* otherwise a reply contains the ticket */
} cp_service_t;
typedef struct {
    cp_service_t service;
    volatile uintptr_t address;
    volatile uint32_t active, reply, cycles, received;
    uint32_t next, sent, cost, last_try, next_hello;
    bool registered, cancelled, greeting;
} cp_channel_t;

/* One fixed-address channel per registered service. Channel storage must
 * outlive the interrupt handler. Only release returns the mailbox to the owner. */
bool cp_ready(cp_channel_t *);
int cp_submit(cp_channel_t *,void *request,size_t bytes);
int cp_poll(cp_channel_t *,uint32_t,const volatile uint32_t *completion,uint32_t timeout_us);
int cp_cancel(cp_channel_t *,uint32_t,const volatile uint32_t *completion);
int cp_release(cp_channel_t *,uint32_t);
bool cp_retry(cp_channel_t *,const void *,size_t,uint32_t delay_us);
#endif
