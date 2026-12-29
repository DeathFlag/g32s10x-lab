#include "mountain_ray_wire.h"
#include "worker.h"
#include "irqflags.h"
#include <string.h>

static _Alignas(64) mtn_ray_shared_t shared;
static mtn_ray_job_t requested;
static volatile unsigned pending;
static error_code_t hello(uint32_t type, const void *payload, uint32_t size, void *ctx)
{
    (void)type;
    (void)payload;
    (void)ctx;
    const mtn_ray_hello_t reply = {RT_ABI, (uint32_t)(uintptr_t)&shared, sizeof(shared)};
    return size ? IM_ERR_INVALID_PARAM : cp_reply(RT_READY, &reply, sizeof(reply));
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
    if (ticket <= shared.done || (pending && ticket == requested.ticket))
        return IM_OK;
    if (pending)
        return IM_ERR_BUSY;
    memcpy(&requested, payload, sizeof(requested));
    cp_fence();
    pending = 1;
    return IM_OK;
}
int main(void)
{
    if (cp_serve(RT_HELLO, hello, RT_JOB, job) || ipc_init() != IM_OK)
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
        cp_fence();
        mtn_ray_job_t j = requested;
        uint32_t start = cp_cycles();
        mountain_trace_tile(&shared.scene, &j, &shared.tile);
        shared.cycles = cp_cycles() - start;
        cp_fence();
        shared.done = j.ticket;
        cp_fence();
        pending = 0;
    }
}
