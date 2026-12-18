#ifndef TESTS_HOST_SIM_AIE_H
#define TESTS_HOST_SIM_AIE_H

/* Host-only simulation of the public 128-bit vector form used by the
 * IMAGE_ACCEL_AIE_BLEND path. Never included by production builds. */
typedef uint16_t aie_vuint16_t __attribute__((vector_size(16)));

#endif
