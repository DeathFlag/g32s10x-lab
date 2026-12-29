#include "gfx_device.h"

/* One in-flight tile. A real driver starts DMA here and checks completion in poll. */
static uint64_t complete;

static int start(void *opaque, const gfx_job_t *job, uint64_t ticket)
{
    (void)opaque;
    if (complete) return GFX_BUSY;
    const uint16_t *base = job->input.planes[0].data, *tint = job->tint.planes[0].data;
    const uint8_t *alpha = job->weights.planes[0].data;
    uint16_t *dst = job->output.planes[0].data;
    for (unsigned i = 0; i < job->input.width * job->input.height; ++i) {
        unsigned u = alpha[i], v = 32 - u;
        unsigned rb = (base[i] & 0xf81f) * v + (tint[i] & 0xf81f) * u;
        unsigned g = (base[i] & 0x07e0) * v + (tint[i] & 0x07e0) * u;
        dst[i] = ((rb >> 5) & 0xf81f) | ((g >> 5) & 0x07e0);
    }
    complete = ticket;
    return GFX_OK;
}

static int release(void *opaque, uint64_t ticket)
{
    (void)opaque;
    if (!ticket || complete != ticket) return GFX_INVALID;
    complete = 0;
    return GFX_OK;
}

const gfx_extension_t device = {
    .caps = {1u << GFX_BLEND, GFX_FMT_RGB565, 1, 1, 64, 64, false, false},
    .submit = start, .poll = release, .cancel = release
};
