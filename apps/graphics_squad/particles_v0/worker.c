#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ipc_msg.h"
#include "squad_particles_wire.h"

int squad_v0_image_main(void);

static _Alignas(SQUAD_PARTICLES_V0_ALIGN) squad_particles_result_t result;

static error_code_t send_reply(uint32_t ticket, uint32_t cycles)
{
    const squad_particles_reply_t reply = {
        .abi = SQUAD_PARTICLES_ABI,
        .ticket = ticket,
        .address = (uint32_t)(uintptr_t)&result,
        .worker_cycles = cycles,
    };
    squad_particles_fence();
    return ipc_msg_reply(SQUAD_PARTICLES_REPLY, &reply, sizeof(reply));
}

static error_code_t on_hello(uint32_t type, const void *payload, uint32_t size, void *context)
{
    (void)type;
    (void)payload;
    (void)context;
    return size == 0U ? send_reply(0U, 0U) : IM_ERR_INVALID_PARAM;
}

static uint32_t cycle(void)
{
    uint32_t value;
    __asm__ volatile("csrr %0, mcycle" : "=r"(value));
    return value;
}

static error_code_t on_job(uint32_t type, const void *payload, uint32_t size, void *context)
{
    (void)type;
    (void)context;
    squad_particles_request_t request;
    if (size != sizeof(request))
        return IM_ERR_INVALID_PARAM;
    memcpy(&request, payload, sizeof(request));
    if (!request.ticket || request.job.count > SQUAD_PARTICLES_MAX_SOURCES)
        return IM_ERR_INVALID_PARAM;

    /* This runs in the worker's IPC interrupt. Work is bounded to four
     * short integer trail transforms per projected source and no waits. */
    const uint32_t start = cycle();
    squad_particles_reference(&request.job, &result);
    return send_reply(request.ticket, cycle() - start);
}

int main(void)
{
    if (ipc_msg_register_handler(SQUAD_PARTICLES_HELLO, on_hello, NULL) != IM_OK ||
        ipc_msg_register_handler(SQUAD_PARTICLES_JOB, on_job, NULL) != IM_OK)
        return 1;
    return squad_v0_image_main();
}
