/* Exercise the public CPU and automatic routes with a padded A8 tile. */
#include "gfx_device.h"
#include "im_time.h"
#include <stdio.h>
#include <string.h>

int main(void)
{
    uint8_t src[32][35], dst[32][37];
    gfx_context_t context = {0};
    gfx_job_t job = {
        .op = GFX_FILTER3,
        .input = {GFX_FMT_A8, 32, 32, {{src, sizeof src, sizeof *src}}},
        .output = {GFX_FMT_A8, 32, 32, {{dst, sizeof dst, sizeof *dst}}},
        .kernel = {0,0,0, -1,1,0, 0,0,0}
    };
    if (gfx_open(&context, NULL)) return 1;
    memset(dst, 0xcd, sizeof dst);
    for (unsigned y = 0; y < 32; ++y)
        for (unsigned x = 0; x < 35; ++x) src[y][x] = (y * 9 + x * 13) & 127;
    puts("route,iterations,host_cpu_us,pixels");
    const gfx_backend_t routes[] = {GFX_CPU, GFX_AUTO};
    for (unsigned r = 0; r < 2; ++r) {
        job.backend = routes[r];
        uint64_t ticket, begin = sys_time_get_us();
        for (unsigned i = 0; i < 1024; ++i) {
            gfx_result_t result;
            if (gfx_submit(&context, &job, &ticket)) return 2;
            int rc;
            do { rc = gfx_poll(&context, ticket, &result); } while (rc == GFX_PENDING);
            if (rc || result.backend != GFX_CPU) return 3;
        }
        uint64_t elapsed = sys_time_get_us() - begin;
        for (unsigned y = 0; y < 32; ++y)
            for (unsigned x = 0; x < 37; ++x) {
                int expected = x < 32 ? 128 + src[y][x] - (x ? src[y][x-1] : 0) : 0xcd;
                if (dst[y][x] != expected) return 4;
            }
        printf("%s,1024,%llu,1048576\n", r ? "auto" : "cpu", (unsigned long long)elapsed);
        if (gfx_poll(&context, ticket, NULL) != GFX_INVALID) return 5;
        gfx_job_t alias = job;
        alias.output = alias.input;
        if (gfx_submit(&context, &alias, &ticket) != GFX_INVALID) return 6;
    }
    return gfx_close(&context);
}
