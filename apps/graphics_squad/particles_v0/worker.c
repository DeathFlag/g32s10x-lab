#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "worker.h"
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
    return cp_reply(SQUAD_PARTICLES_REPLY, &reply, sizeof(reply));
}

static error_code_t on_hello(uint32_t type, const void *payload, uint32_t size, void *context)
{
    (void)type;
    (void)payload;
    (void)context;
    return size == 0U ? send_reply(0U, 0U) : IM_ERR_INVALID_PARAM;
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
    const uint32_t start = cp_cycles();
    squad_particles_reference(&request.job, &result);
    return send_reply(request.ticket, cp_cycles() - start);
}

int main(void)
{
    if (cp_serve(SQUAD_PARTICLES_HELLO, on_hello, SQUAD_PARTICLES_JOB, on_job))
        return 1;
    return squad_v0_image_main();
}
