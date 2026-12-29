#include "gfx_display.h"

typedef struct {
    uint16_t pages[2][8 * 4];
    unsigned front, scan, time;
} screen;

static int describe(void *arg, gfx_geometry_t *out)
{
    screen *s = arg;
    *out = (gfx_geometry_t){GFX_FMT_RGB565, 8, 4, 2, 0, 16, sizeof s->pages[0],
                            {s->pages[0], s->pages[1]}, true};
    return 0;
}
static int sync_ram(void *arg, unsigned slot, const gfx_damage_t *damage)
{
    (void)arg;
    (void)damage;
    return slot >= 2; /* coherent RAM */
}
static int latch(void *arg, unsigned slot)
{
    screen *s = arg;
    s->front = slot;
    s->scan++;
    s->time += 16667;
    return 0;
}
static bool count(void *arg, uint32_t *value)
{
    *value = ((screen *)arg)->scan;
    return true;
}
static gfx_scan_proof_t proof(void *arg, unsigned slot, bool enabled)
{
    screen *s = arg;
    return (gfx_scan_proof_t){.scan = s->scan, .scan_valid = true,
                              .confirmed = enabled && slot == s->front};
}
static int stop(void *arg) { ((screen *)arg)->front = 0; return 0; }
static uint32_t now(void *arg) { return ((screen *)arg)->time; }
static void yield_ms(void *arg) { ((screen *)arg)->time += 1000; }
static void single_thread(void *arg) { (void)arg; }

int main(void)
{
    const gfx_display_ops_t ops = {describe, sync_ram, latch, count, proof,
        stop, now, yield_ms, single_thread, single_thread};
    screen sim = {0};
    gfx_swapchain_t chain = {0};
    if (gfx_swapchain_open(&chain, &ops, &sim, false)) return 1;
    for (unsigned n = 1; n <= 4; ++n) {
        gfx_surface_t frame;
        if (gfx_swapchain_acquire(&chain, &frame)) return 2;
        if (frame.pixel_format != GFX_FMT_RGB565) {
            gfx_swapchain_discard(&chain);
            return 3;
        }
        uint16_t *row = frame.planes[0].data;
        row[0] = n;
        if (gfx_swapchain_present(&chain, 0, NULL) || sim.pages[sim.front][0] != n) return 4;
    }
    return gfx_swapchain_close(&chain);
}
