#include "mountain_ray_wire.h"
#include "ipc.h"
#include "irqflags.h"
#include "ipc_msg.h"
#include <string.h>

static _Alignas(64) mtn_ray_shared_t shared;
static mtn_ray_job_t requested;
static volatile unsigned pending;
static inline void fence(void)
{
    __asm__ volatile("fence iorw,iorw" ::: "memory");
}
static inline uint32_t cycles(void)
{
    uint32_t n;
    __asm__ volatile("csrr %0,mcycle" : "=r"(n));
    return n;
}

static error_code_t hello(uint32_t type, const void *payload, uint32_t size, void *ctx)
{
    (void)type;
    (void)payload;
    (void)ctx;
    const mtn_ray_hello_t reply = {RT_ABI, (uint32_t)(uintptr_t)&shared, sizeof(shared)};
    return size ? IM_ERR_INVALID_PARAM : ipc_msg_reply(RT_READY, &reply, sizeof(reply));
}
static error_code_t job(uint32_t type, const void *payload, uint32_t size, void *ctx)
{
    (void)type;
    (void)ctx;
    if (size != sizeof(requested))
        return IM_ERR_INVALID_PARAM;
    uint32_t ticket;
    memcpy(&ticket, payload, sizeof(ticket));
    if (!ticket)
        return IM_ERR_INVALID_PARAM;
    if (ticket == shared.done || (pending && ticket == requested.ticket))
        return IM_OK;
    if (pending)
        return IM_ERR_BUSY;
    memcpy(&requested, payload, sizeof(requested));
    fence();
    pending = 1;
    return IM_OK;
}
int main(void)
{
    if (ipc_msg_register_handler(RT_HELLO, hello, NULL) != IM_OK ||
        ipc_msg_register_handler(RT_JOB, job, NULL) != IM_OK || ipc_init() != IM_OK)
        return 1;
    for (;;) {
        unsigned long irq;
        local_irq_save(irq);
        if (!pending) {
            __asm__ volatile("wfi" ::: "memory");
            local_irq_restore(irq);
            continue;
        }
        local_irq_restore(irq);
        fence();
        mtn_ray_job_t j = requested;
        uint32_t start = cycles();
        mountain_trace_tile(&shared.scene, &j, &shared.tile);
        shared.cycles = cycles() - start;
        pending = 0;
        fence();
        shared.done = j.ticket;
        fence();
    }
}
