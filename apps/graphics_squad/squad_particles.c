#include "squad_particles.h"

#include <stddef.h>

static const int8_t directions[16][2] = {
    {127,0}, {117,49}, {90,90}, {49,117}, {0,127}, {-49,117}, {-90,90}, {-117,49},
    {-127,0}, {-117,-49}, {-90,-90}, {-49,-117}, {0,-127}, {49,-117}, {90,-90}, {117,-49},
};

static uint32_t scatter(uint32_t x)
{
    x ^= x >> 16;
    x *= UINT32_C(0x7feb352d);
    x ^= x >> 15;
    x *= UINT32_C(0x846ca68b);
    return x ^ (x >> 16);
}

static int16_t saturate_i16(int value)
{
    if (value < INT16_MIN)
        return INT16_MIN;
    if (value > INT16_MAX)
        return INT16_MAX;
    return (int16_t)value;
}

void squad_particles_reference(const squad_particles_job_t *job, squad_particles_result_t *result)
{
    if (!result)
        return;
    *result = (squad_particles_result_t){0};
    if (!job || job->count > SQUAD_PARTICLES_MAX_SOURCES)
        return;

    for (unsigned emitter = 0U; emitter < job->count; ++emitter) {
        const squad_particle_source_t *source = job->sources + emitter;
        if (source->strength < 20U || source->radius < 3U)
            continue;
        for (unsigned i = 0U; i < 4U; ++i) {
            const uint32_t noise = scatter((uint32_t)source->seed + i * UINT32_C(0x9e3779b9));
            const unsigned age = (job->frame * (1U + ((noise >> 12) & 1U)) + (noise >> 17)) & 31U;
            const unsigned direction = ((noise & 15U) + (age >> 3)) & 15U;
            const unsigned prior = ((noise & 15U) + ((age > 5U ? age - 5U : 0U) >> 3)) & 15U;
            const int reach = ((int)source->radius * (int)(19U + age + ((noise >> 22) & 15U))) / 64 + 2;
            const int tail = reach - (int)(2U + source->radius / 10U);
            const int fall = ((int)source->radius * (int)(age * age)) / 2048;
            const int tail_fall = fall - (int)source->radius * (int)age / 256;
            const unsigned intensity = (unsigned)source->strength * (46U - age) / 64U;
            const int x1 = source->x + directions[direction][0] * reach / 128;
            const int y1 = source->y + directions[direction][1] * reach / 128 + fall;
            const int x0 = source->x + directions[prior][0] * tail / 128;
            const int y0 = source->y + directions[prior][1] * tail / 128 + tail_fall;
            result->trails[result->count++] = (squad_particle_trail_t){
                .x0 = saturate_i16(x0), .y0 = saturate_i16(y0),
                .x1 = saturate_i16(x1), .y1 = saturate_i16(y1),
                .strength = (uint8_t)intensity, .warm = source->warm != 0U,
            };
        }
    }
}

#if defined(__riscv) && !defined(SQUAD_PARTICLES_V0_WORKER)
#include "im_config.h"
#endif

#if defined(CONFIG_G32S10_V0_IPC) && !defined(SQUAD_PARTICLES_V0_WORKER)
#include <stdbool.h>
#include <string.h>

#include "im_time.h"
#include "ipc.h"
#include "ipc_msg.h"
#include "squad_particles_wire.h"

enum { HELLO_INTERVAL_MS = 160U, JOB_TIMEOUT_US = 200000U };

_Static_assert(sizeof(squad_particles_request_t) <= IPC_MSG_MAX_PAYLOAD,
               "The particle job must fit in one IPC message");

static volatile uintptr_t result_address;
static volatile uint32_t reply_ticket;
static volatile uint32_t active_ticket;
static volatile uint32_t reply_cycles, reply_us;
static uint32_t sent_us, submit_us, next_ticket, next_hello_ms, collected_ticket;
static squad_particles_timing_t collected_timing;
static bool registered, hello_sent, discarded;

static uint32_t time_us(void)
{
    return (uint32_t)sys_time_get_us();
}

static error_code_t on_reply(uint32_t type, const void *payload, uint32_t size, void *context)
{
    (void)type;
    (void)context;
    squad_particles_reply_t reply;
    if (size != sizeof(reply))
        return IM_ERR_INVALID_PARAM;
    memcpy(&reply, payload, sizeof(reply));
    if (reply.abi != SQUAD_PARTICLES_ABI ||
        reply.address < SQUAD_PARTICLES_V0_START ||
        reply.address > SQUAD_PARTICLES_V0_END - sizeof(squad_particles_result_t) ||
        reply.address % SQUAD_PARTICLES_V0_ALIGN != 0U)
        return IM_ERR_INVALID_PARAM;
    if (!reply.ticket) {
        if (result_address && result_address != reply.address)
            return IM_ERR_INVALID_STATE;
        result_address = reply.address;
    } else if (reply.ticket == active_ticket && reply.address == result_address) {
        reply_cycles = reply.worker_cycles;
        reply_us = time_us();
        squad_particles_fence();
        reply_ticket = reply.ticket;
    }
    return IM_OK;
}

static int prepare_peer(void)
{
    if (result_address)
        return 0;
    if (!registered) {
        if (ipc_msg_register_handler(SQUAD_PARTICLES_REPLY, on_reply, NULL) != IM_OK)
            return SQUAD_PARTICLES_UNAVAILABLE;
        registered = true;
    }
    if (ipc_init() != IM_OK)
        return SQUAD_PARTICLES_UNAVAILABLE;
    const uint32_t now = sys_time_get_ms();
    if (!hello_sent || (int32_t)(now - next_hello_ms) >= 0) {
        (void)ipc_msg_send_to_core(SQUAD_PARTICLES_HELLO, NULL, 0U);
        next_hello_ms = now + HELLO_INTERVAL_MS;
        hello_sent = true;
    }
    return result_address ? 0 : SQUAD_PARTICLES_UNAVAILABLE;
}

int squad_particles_submit(const squad_particles_job_t *job, uint32_t *ticket)
{
    if (!job || !ticket || job->count > SQUAD_PARTICLES_MAX_SOURCES)
        return SQUAD_PARTICLES_INVALID;
    *ticket = 0U;
    if (prepare_peer())
        return SQUAD_PARTICLES_UNAVAILABLE;
    /* The worker processes requests serially in IPC order. A discarded
     * result is never read, and a late reply can't complete a newer ticket. */
    if (active_ticket) {
        if (!discarded || (reply_ticket != active_ticket && time_us() - sent_us < JOB_TIMEOUT_US))
            return SQUAD_PARTICLES_BUSY;
        active_ticket = 0;
    }

    if (++next_ticket == 0U)
        ++next_ticket;
    squad_particles_request_t request = {.ticket = next_ticket};
    request.job.frame = job->frame;
    request.job.count = job->count;
    memcpy(request.job.sources, job->sources, job->count * sizeof(job->sources[0]));
    discarded = false;
    reply_ticket = 0U;
    active_ticket = next_ticket;
    sent_us = time_us();
    squad_particles_fence();
    const error_code_t rc = ipc_msg_send_to_core(SQUAD_PARTICLES_JOB, &request, sizeof(request));
    submit_us = time_us() - sent_us;
    if (rc != IM_OK) {
        active_ticket = 0;
        return rc == IM_ERR_BUSY ? SQUAD_PARTICLES_BUSY : SQUAD_PARTICLES_UNAVAILABLE;
    }
    *ticket = request.ticket;
    return 0;
}

int squad_particles_poll(uint32_t ticket, squad_particles_result_t *result)
{
    if (!ticket || ticket != active_ticket || discarded || !result)
        return SQUAD_PARTICLES_INVALID;
    if (reply_ticket != ticket) {
        if (time_us() - sent_us < JOB_TIMEOUT_US)
            return SQUAD_PARTICLES_PENDING;
        discarded = true;
        return SQUAD_PARTICLES_UNAVAILABLE;
    }
    squad_particles_fence();
    const squad_particles_result_t *shared = (const squad_particles_result_t *)result_address;
    const uint32_t count = shared->count;
    if (count > SQUAD_PARTICLES_MAX_TRAILS) {
        active_ticket = 0;
        return SQUAD_PARTICLES_INVALID;
    }
    result->count = count;
    memcpy(result->trails, shared->trails, count * sizeof(shared->trails[0]));
    memset(result->trails + count, 0,
           (SQUAD_PARTICLES_MAX_TRAILS - count) * sizeof(result->trails[0]));
    collected_timing = (squad_particles_timing_t){submit_us, reply_us - sent_us, reply_cycles};
    collected_ticket = ticket;
    active_ticket = 0;
    return 0;
}

int squad_particles_discard(uint32_t ticket)
{
    if (!ticket || ticket != active_ticket)
        return SQUAD_PARTICLES_INVALID;
    discarded = true;
    if (reply_ticket == ticket) {
        active_ticket = 0;
        return 0;
    }
    return SQUAD_PARTICLES_PENDING;
}

int squad_particles_timing(uint32_t ticket, squad_particles_timing_t *timing)
{
    if (!ticket || ticket != collected_ticket || !timing)
        return SQUAD_PARTICLES_INVALID;
    *timing = collected_timing;
    return 0;
}

#elif !defined(SQUAD_PARTICLES_V0_WORKER)
int squad_particles_submit(const squad_particles_job_t *job, uint32_t *ticket)
{
    (void)job;
    if (ticket)
        *ticket = 0U;
    return SQUAD_PARTICLES_UNAVAILABLE;
}

int squad_particles_poll(uint32_t ticket, squad_particles_result_t *result)
{
    (void)ticket;
    (void)result;
    return SQUAD_PARTICLES_UNAVAILABLE;
}

int squad_particles_discard(uint32_t ticket)
{
    (void)ticket;
    return SQUAD_PARTICLES_UNAVAILABLE;
}

int squad_particles_timing(uint32_t ticket, squad_particles_timing_t *timing)
{
    (void)ticket;
    (void)timing;
    return SQUAD_PARTICLES_UNAVAILABLE;
}
#endif
