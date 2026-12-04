#ifndef ANIMA_PROBE_H
#define ANIMA_PROBE_H
#include <stdint.h>

typedef struct {
    unsigned groups, wrong_groups, workspace;
    uint64_t macs, read_us, compute_us;
} AnimaProbeResult;

int anima_probe_vae_tile(void);
int anima_probe(const char *path, uint64_t (*now)(void),
                void (*progress)(unsigned,unsigned), AnimaProbeResult *result);
#endif
