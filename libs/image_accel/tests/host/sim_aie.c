/* Host-only simulation translation unit. Built with __riscv_xingenicaie and
 * __RISCV_FEATURE_AIE_BITS=128. The real image_accel_reference.c is compiled
 * separately with -Dimage_accel_blend_cpu=image_accel_blend_cpu_reference so
 * scalar blend calls made by the queue can be counted without changing
 * production code or the reference implementation. */
#include "image_accel.h"

extern void image_accel_blend_cpu_reference(const image_accel_blend_t *job);
int sim_scalar_blend_calls;

void image_accel_blend_cpu(const image_accel_blend_t *job)
{
    ++sim_scalar_blend_calls;
    image_accel_blend_cpu_reference(job);
}

#include "test_image_accel.c"
