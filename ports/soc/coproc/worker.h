#ifndef LAB_WORKER_H
#define LAB_WORKER_H
#include "ipc.h"
#include "ipc_msg.h"
#include <stdint.h>
static inline void cp_fence(void)
{
    __asm__ volatile("fence iorw,iorw" ::: "memory");
}
static inline uint32_t cp_cycles(void)
{
    uint32_t n;
    __asm__ volatile("csrr %0,mcycle" : "=r"(n));
    return n;
}
static inline int cp_serve(uint32_t hello,ipc_msg_handler_t greet,
                           uint32_t job,ipc_msg_handler_t run)
{
    return ipc_msg_register_handler(hello,greet,NULL)!=IM_OK ||
           ipc_msg_register_handler(job,run,NULL)!=IM_OK;
}
static inline error_code_t cp_reply(uint32_t type,const void *packet,uint32_t size)
{
    cp_fence();
    return ipc_msg_reply(type,packet,size);
}
#endif
