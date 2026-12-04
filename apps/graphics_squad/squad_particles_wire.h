#ifndef GRAPHICS_SQUAD_PARTICLES_WIRE_H
#define GRAPHICS_SQUAD_PARTICLES_WIRE_H

#include "squad_particles.h"

/* Separate from the SDK image-acceleration service. */
#define SQUAD_PARTICLES_ABI 1U
#define SQUAD_PARTICLES_HELLO 0x53515010U
#define SQUAD_PARTICLES_JOB   0x53515011U
#define SQUAD_PARTICLES_REPLY 0x53515012U
#define SQUAD_PARTICLES_V0_START 0x12000000U
#define SQUAD_PARTICLES_V0_END   0x12010000U
#define SQUAD_PARTICLES_V0_ALIGN 64U

typedef struct {
    uint32_t ticket;
    squad_particles_job_t job;
} squad_particles_request_t;

typedef struct {
    uint32_t abi, ticket, address, worker_cycles;
} squad_particles_reply_t;

_Static_assert(sizeof(squad_particles_request_t) == 132U, "Unexpected particle request ABI");
_Static_assert(sizeof(squad_particles_result_t) == 484U, "Unexpected particle result ABI");
_Static_assert(sizeof(squad_particles_reply_t) == 16U, "Unexpected particle reply ABI");

static inline void squad_particles_fence(void)
{
    __asm__ volatile("fence iorw, iorw" ::: "memory");
}

#endif
