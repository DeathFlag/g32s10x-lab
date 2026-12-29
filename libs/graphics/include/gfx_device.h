#ifndef GFX_DEVICE_H
#define GFX_DEVICE_H
#include "gfx.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Portable callers request GFX_AUTO, GFX_CPU or GFX_ACCEL_2D.
 * GFX_V0 and GFX_TNPU are reserved for G32S107 diagnostics. */
typedef enum { GFX_AUTO, GFX_CPU, GFX_V0, GFX_TNPU, GFX_ACCEL_2D } gfx_backend_t;
typedef enum { GFX_BLEND, GFX_FILTER3 } gfx_operation_t;
typedef enum { GFX_EXACT } gfx_quality_t;
typedef enum { GFX_CPU_VISIBLE, GFX_SHARED_COHERENT } gfx_cache_t;
typedef enum { GFX_ANY_SYNC, GFX_REQUIRE_ASYNC } gfx_sync_t;
enum { GFX_OK=0, GFX_PENDING=1, GFX_INVALID=-1, GFX_BUSY=-2, GFX_UNAVAILABLE=-3,
       GFX_FAILED=-4, GFX_CANCELLED=-5 };
typedef enum { GFX_DIRECT, GFX_UNSUPPORTED, GFX_LAYOUT, GFX_COHERENCY, GFX_OCCUPIED,
               GFX_NOT_READY, GFX_REJECTED, GFX_DEVICE_ERROR } gfx_reason_t;

/* Whole tile. Blend uses packed color spans and one Q5 weight [0,32] per pixel.
 * FILTER3 takes 32 x 32 A8, arbitrary valid byte strides, zero padding. */
typedef struct {
    gfx_operation_t op;
    gfx_backend_t backend;
    gfx_quality_t quality;
    gfx_sync_t sync;
    gfx_cache_t cache;
    gfx_surface_t input, output, tint, weights;
    int8_t kernel[9];
} gfx_job_t;

typedef struct {
    unsigned operations; /* 1u << op */
    gfx_format_t format;
    unsigned alignment, stride_multiple, max_width, max_height;
    bool coherent_only, asynchronous;
} gfx_caps_t;

typedef struct {
    gfx_caps_t caps;
    /* submit returns 0 iff accepted. Only PENDING retains buffers from poll.
     * cancel must return 0 to certify release. A failed cancel retains ownership. */
    int (*submit)(void *,const gfx_job_t *,uint64_t);
    int (*poll)(void *,uint64_t);
    int (*cancel)(void *,uint64_t);
    void *device;
} gfx_extension_t;

typedef struct {
    gfx_backend_t backend;
    gfx_reason_t reason;
    uint32_t elapsed_us;
} gfx_result_t;

/* Zero initialize once, serialize calls. Keep the job immutable and all its
 * buffers reserved until poll completes or cancel succeeds. A pending cancel
 * must be retried. Lifetime serial numbers are not reset on reopen. */
typedef struct {
    const gfx_extension_t *extension;
    const gfx_job_t *job;
    uint64_t serial;
    uint32_t native;
    gfx_result_t result;
    bool opened, entering, cancelling;
} gfx_context_t;
int gfx_open(gfx_context_t *,const gfx_extension_t *);
int gfx_close(gfx_context_t *);
int gfx_submit(gfx_context_t *,const gfx_job_t *,uint64_t *);
int gfx_poll(gfx_context_t *,uint64_t,gfx_result_t *);
int gfx_cancel(gfx_context_t *,uint64_t);
#ifdef __cplusplus
}
#endif
#endif
