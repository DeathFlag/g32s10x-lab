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

#if defined(LAB_COPROC) && !defined(SQUAD_PARTICLES_V0_WORKER)
#include "coproc.h"
#include "squad_particles_wire.h"
#include <string.h>

static cp_channel_t channel={.service={SQUAD_PARTICLES_ABI,SQUAD_PARTICLES_HELLO,
    SQUAD_PARTICLES_REPLY,SQUAD_PARTICLES_JOB,sizeof(squad_particles_result_t),
    SQUAD_PARTICLES_V0_ALIGN,false}};
static uint32_t collected_ticket;
static squad_particles_timing_t collected_timing;
int squad_particles_submit(const squad_particles_job_t *job,uint32_t *ticket)
{
    if (!job || !ticket || job->count>SQUAD_PARTICLES_MAX_SOURCES)
        return SQUAD_PARTICLES_INVALID;
    *ticket=0;
    if (channel.active && (!channel.cancelled || cp_cancel(&channel,channel.active,NULL)))
        return SQUAD_PARTICLES_BUSY;
    squad_particles_request_t req={.job={.frame=job->frame,.count=job->count}};
    memcpy(req.job.sources,job->sources,job->count*sizeof(job->sources[0]));
    int rc=cp_submit(&channel,&req,sizeof(req));
    if (!rc) *ticket=req.ticket;
    return rc;
}
int squad_particles_poll(uint32_t ticket,squad_particles_result_t *result)
{
    if (!result || channel.cancelled) return SQUAD_PARTICLES_INVALID;
    int rc=cp_poll(&channel,ticket,NULL,200000U);
    if (rc==CP_TIMEOUT) {
        (void)cp_cancel(&channel,ticket,NULL);
        return SQUAD_PARTICLES_UNAVAILABLE;
    }
    if (rc) return rc;
    const squad_particles_result_t *shared=(const squad_particles_result_t *)channel.address;
    const uint32_t count=shared->count;
    if (count>SQUAD_PARTICLES_MAX_TRAILS) {
        cp_release(&channel,ticket);
        return SQUAD_PARTICLES_INVALID;
    }
    result->count=count;
    memcpy(result->trails,shared->trails,count*sizeof(shared->trails[0]));
    memset(result->trails+count,0,(SQUAD_PARTICLES_MAX_TRAILS-count)*sizeof(shared->trails[0]));
    collected_timing=(squad_particles_timing_t){channel.cost,channel.received-channel.sent,channel.cycles};
    collected_ticket=ticket;
    return cp_release(&channel,ticket);
}
int squad_particles_discard(uint32_t ticket) { return cp_cancel(&channel,ticket,NULL); }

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
