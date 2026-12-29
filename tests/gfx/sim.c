/* Synchronous, RAM-only port for the Space Sandbox profile switch test. */
#include "evb_display.h"
#include "sandbox_board.h"

static gfx_swapchain_t chain;
static uint16_t frames[2][SANDBOX_HEIGHT][SANDBOX_WIDTH];
static uint32_t sequence;

static int geometry(void *ctx, gfx_geometry_t *g)
{
    (void)ctx;
    *g = (gfx_geometry_t){GFX_FMT_RGB565, SANDBOX_WIDTH, SANDBOX_HEIGHT, 2, 0,
        sizeof frames[0][0], sizeof frames[0], {frames[0], frames[1]}, false};
    return 0;
}
static int sync_page(void *ctx, unsigned slot, const gfx_damage_t *damage)
{
    (void)ctx;
    (void)damage;
    return slot < 2 ? 0 : -1;
}
static int commit(void *ctx, unsigned slot)
{
    (void)ctx;
    if (slot >= 2) return -1;
    ++sequence;
    return 0;
}
static bool count(void *ctx, uint32_t *n) { (void)ctx; *n = sequence; return true; }
static gfx_scan_proof_t proof(void *ctx, unsigned slot, bool enabled)
{
    (void)ctx;
    (void)slot;
    (void)enabled;
    return (gfx_scan_proof_t){.scan = sequence, .scan_valid = true};
}
static int stop(void *ctx) { (void)ctx; return 0; }
static uint32_t now(void *ctx) { (void)ctx; return sequence * 20000u; }
static void idle(void *ctx) { (void)ctx; }
static const gfx_display_ops_t ops = {
    geometry, sync_page, commit, count, proof, stop, now, idle, idle, idle
};

gfx_swapchain_t *gfx_panel_chain(void) { return &chain; }
bool evb_chain_active(void) { return chain.ops != NULL; }
int evb_chain_stop(void) { return gfx_swapchain_close(&chain); }
int evb_chain_start(unsigned w, unsigned h, unsigned hz, bool triple)
{
    (void)hz;
    if (w != SANDBOX_WIDTH || h != SANDBOX_HEIGHT || triple) return -1;
    return gfx_swapchain_open(&chain, &ops, &sequence, false);
}
