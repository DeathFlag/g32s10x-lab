#ifndef GRAPHICS_SQUAD_PARTICLES_H
#define GRAPHICS_SQUAD_PARTICLES_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    SQUAD_PARTICLES_MAX_SOURCES = 12,
    SQUAD_PARTICLES_MAX_TRAILS = 48,
    SQUAD_PARTICLES_PENDING = 1,
    SQUAD_PARTICLES_INVALID = -1,
    SQUAD_PARTICLES_UNAVAILABLE = -2,
    SQUAD_PARTICLES_BUSY = -3,
};

typedef struct {
    int16_t x, y;
    uint16_t seed;
    uint8_t radius, strength, warm;
} squad_particle_source_t;

typedef struct {
    uint32_t frame;
    uint8_t count;
    squad_particle_source_t sources[SQUAD_PARTICLES_MAX_SOURCES];
} squad_particles_job_t;

typedef struct {
    int16_t x0, y0, x1, y1;
    uint8_t strength, warm;
} squad_particle_trail_t;

typedef struct {
    uint32_t count;
    squad_particle_trail_t trails[SQUAD_PARTICLES_MAX_TRAILS];
} squad_particles_result_t;

typedef struct {
    uint32_t submit_us, ready_us, worker_cycles;
} squad_particles_timing_t;

/* Deterministic projected trails. Both CPUs run this same integer kernel. */
void squad_particles_reference(const squad_particles_job_t *job, squad_particles_result_t *result);

/*
 * One producer and one V0 ticket at a time. Submit copies the job and returns
 * zero only when a ticket has been accepted. Poll is nonblocking and consumes
 * a terminal result. Discard after a missed deadline before taking CPU fallback.
 * A missing or older V0 worker leaves the reference path usable.
 */
int squad_particles_submit(const squad_particles_job_t *job, uint32_t *ticket);
int squad_particles_poll(uint32_t ticket, squad_particles_result_t *result);
int squad_particles_discard(uint32_t ticket);

/* Timing for the last successful collection. ready_us ends at the reply ISR. */
int squad_particles_timing(uint32_t ticket, squad_particles_timing_t *timing);

#ifdef __cplusplus
}
#endif

#endif
