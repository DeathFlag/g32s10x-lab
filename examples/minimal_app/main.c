#include "gfx_device.h"

#ifdef WITH_EXTENSION
extern const gfx_extension_t device;
#define OPTIONAL_DEVICE (&device)
#else
#define OPTIONAL_DEVICE NULL
#endif

int main(void)
{
    gfx_context_t context = {0};
    uint16_t a[] = {0, 0xffff}, b[] = {0xffff, 0}, pixels[2] = {0};
    uint8_t alpha[] = {16, 32};
    const gfx_job_t blend = {
        .op = GFX_BLEND, .backend = GFX_AUTO,
        .input = {GFX_FMT_RGB565, 2, 1, {{a, sizeof a, 4}}},
        .tint = {GFX_FMT_RGB565, 2, 1, {{b, sizeof b, 4}}},
        .weights = {GFX_FMT_A8, 2, 1, {{alpha, sizeof alpha, 2}}},
        .output = {GFX_FMT_RGB565, 2, 1, {{pixels, sizeof pixels, 4}}}
    };
    uint64_t ticket;
    gfx_result_t result;
    if (gfx_open(&context, OPTIONAL_DEVICE)) return 1;
    if (gfx_submit(&context, &blend, &ticket)) return 2;
    int rc;
    do {
        rc = gfx_poll(&context, ticket, &result);
    } while (rc == GFX_PENDING);
    const gfx_backend_t expected = context.extension ? GFX_ACCEL_2D : GFX_CPU;
    if (rc || gfx_close(&context)) return 3;
    if (result.backend != expected) return 4;
    return pixels[0] != 0x7bef || pixels[1] != 0;
}
