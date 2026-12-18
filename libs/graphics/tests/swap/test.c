#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "dpu_regs.h"
#include "graphics565_swapchain.h"
#include "mock.h"
#include "os/os.h"

enum { W = 8, H = 4, STRIDE = 8, FRAME_PIXELS = W * H };
static uint16_t fb_mem[3 * FRAME_PIXELS];
static uint16_t background_pixels[FRAME_PIXELS];
static uint16_t background2_pixels[FRAME_PIXELS];

static void setup_fb(uint32_t frames)
{
    mock_reset();
    mock_config_fb(fb_mem, frames, W, H, STRIDE);
    memset(fb_mem, 0, sizeof(fb_mem));
    for (unsigned i = 0; i < FRAME_PIXELS; ++i) {
        background_pixels[i] = (uint16_t)(0x1000U + i);
        background2_pixels[i] = (uint16_t)(0x2000U + i);
    }
}

static graphics565_surface_t background_surface(const uint16_t *pixels)
{
    return (graphics565_surface_t){
        .pixels = (uint16_t *)pixels,
        .pixel_count = FRAME_PIXELS,
        .width = W,
        .height = H,
        .stride = STRIDE,
    };
}

static unsigned slot_of(const graphics565_surface_t *s)
{
    return (unsigned)((s->pixels - fb_mem) / FRAME_PIXELS);
}

static void fill_surface(const graphics565_surface_t *s, uint16_t value)
{
    for (uint32_t y = 0; y < s->height; ++y)
        for (uint32_t x = 0; x < s->width; ++x)
            s->pixels[y * s->stride + x] = value;
}

static void init_ok(bool triple)
{
    assert(graphics565_swapchain_init(mock_handle(), triple) == 0);
}

static void present_ok(uint32_t draw)
{
    assert(graphics565_swapchain_present(draw) == 0);
}

static graphics565_swapchain_observe_t observe_all_once(void)
{
    graphics565_swapchain_observe_t state;
    assert(graphics565_swapchain_observe(GRAPHICS565_SWAPCHAIN_OBSERVE_ALL, &state) ==
           GRAPHICS565_SWAPCHAIN_OBSERVE_ALL);
    return state;
}

static void scenario_init_checks(void)
{
    /* Invalid inputs are rejected before ownership is taken. */
    mock_reset();
    assert(graphics565_swapchain_init(NULL, false) == -1);
    mock_reset();
    assert(graphics565_swapchain_init(mock_handle(), false) == -1); /* no fb config */

    setup_fb(1);
    assert(graphics565_swapchain_init(mock_handle(), false) == -1); /* single page */
    setup_fb(3);
    assert(graphics565_swapchain_init(mock_handle(), true) == 0);
    graphics565_swapchain_state_t state;
    graphics565_swapchain_measure(&state, 0, NULL, NULL, 0);
    assert(state.buffers == 3 && state.asynchronous);

    /* Separate process scenarios cover the other rejections. */
}

static void scenario_double_sync(void)
{
    setup_fb(2);
    init_ok(false);
    graphics565_swapchain_state_t state;
    graphics565_swapchain_measure(&state, 0, NULL, NULL, 0);
    assert(state.buffers == 2 && !state.asynchronous);
    assert(graphics565_swapchain_set_async(true) == -1);

    graphics565_surface_t s;
    assert(graphics565_swapchain_acquire(&s) == 0);
    assert(slot_of(&s) == 1U); /* slot 0 is the initial front */
    fill_surface(&s, 0x1234);
    assert(graphics565_swapchain_acquire(&s) == -1); /* single producer lease */
    const uint32_t before = 0;
    (void)before;
    /* Acquire refused without disturbing the active lease. */
    present_ok(11);
    assert(graphics565_swapchain_wait_idle() == 0);
    graphics565_swapchain_measure(&state, 0, NULL, NULL, 0);
    assert(state.buffers == 2 && state.submitted == 1 && state.presented == 1);
    assert(state.errors == 0);

    uint16_t capture[FRAME_PIXELS];
    const graphics565_surface_t dst = {
        .pixels = capture,
        .pixel_count = FRAME_PIXELS,
        .width = W,
        .height = H,
        .stride = STRIDE,
    };
    assert(graphics565_swapchain_copy_front(&dst, 1U) == 0);
    for (unsigned i = 0; i < FRAME_PIXELS; ++i)
        assert(capture[i] == 0x1234);

    const graphics565_swapchain_observe_t obs = observe_all_once();
    assert(obs.submit_ok == 1 && obs.submit_failed == 0 && obs.full_pans == 1);
    assert(obs.retire_confirmed == 1 && obs.retire_conservative == 0);
    assert(obs.retire_released == 0 && obs.scan_count_errors == 0);
    assert(obs.queued == 0 && obs.queue_waits == 0 && obs.queue_timeouts == 0);
    assert(obs.pending_waits == 0 && obs.pending_timeouts == 0);
}

static void scenario_triple_fallback(void)
{
    setup_fb(3);
    mock_thread_fail = true;
    assert(graphics565_swapchain_init(mock_handle(), true) == 0);
    graphics565_swapchain_state_t state;
    graphics565_swapchain_measure(&state, 0, NULL, NULL, 0);
    assert(state.buffers == 2 && !state.asynchronous);
    assert(graphics565_swapchain_set_async(true) == -1);
    assert(graphics565_swapchain_set_async(false) == 0);
    graphics565_surface_t s;
    assert(graphics565_swapchain_acquire(&s) == 0);
    present_ok(5);
    assert(graphics565_swapchain_wait_idle() == 0);
    const graphics565_swapchain_observe_t obs = observe_all_once();
    assert(obs.submit_ok == 1 && obs.full_pans == 1 && obs.queued == 0);
}

static void scenario_triple_async(void)
{
    enum { FRAMES = 64 };
    setup_fb(3);
    mock_set_auto_frames(true);
    assert(graphics565_swapchain_init(mock_handle(), true) == 0);
    graphics565_swapchain_state_t state;
    graphics565_swapchain_measure(&state, 0, NULL, NULL, 0);
    assert(state.buffers == 3 && state.asynchronous);

    unsigned slots[FRAMES];
    for (unsigned i = 0; i < FRAMES; ++i) {
        graphics565_surface_t s;
        assert(graphics565_swapchain_acquire(&s) == 0);
        slots[i] = slot_of(&s);
        fill_surface(&s, (uint16_t)(0x3000U + i));
        assert(graphics565_swapchain_present_damage(i, NULL) == 0);
    }
    assert(graphics565_swapchain_wait_idle() == 0);
    graphics565_swapchain_measure(&state, 0, NULL, NULL, 0);
    assert(state.submitted == FRAMES && state.presented == FRAMES && state.errors == 0);
    assert(mock_pan_call_count() == FRAMES);
    for (unsigned i = 0; i < FRAMES; ++i) {
        const mock_pan_call_t *call = mock_pan_call(i);
        assert(call && call->slot == slots[i] && call->rc == 0);
    }
    const graphics565_swapchain_observe_t obs = observe_all_once();
    assert(obs.queued == FRAMES && obs.queue_waits >= 1);
    assert(obs.queue_timeouts == 0);
    assert(obs.submit_ok == FRAMES && obs.submit_failed == 0 && obs.full_pans == FRAMES);

    /* Sync mode on three buffers still waits for the same submission path. */
    assert(graphics565_swapchain_set_async(false) == 0);
    graphics565_surface_t s;
    assert(graphics565_swapchain_acquire(&s) == 0);
    fill_surface(&s, 0x7777);
    present_ok(1);
    assert(graphics565_swapchain_wait_idle() == 0);
    graphics565_swapchain_measure(&state, 0, NULL, NULL, 0);
    assert(state.submitted == FRAMES + 1 && state.presented == FRAMES + 1);
}

static void scenario_frozen_wait(void)
{
    setup_fb(2);
    init_ok(false);
    assert(graphics565_swapchain_set_site(false) == 0);
    graphics565_surface_t s;
    assert(graphics565_swapchain_acquire(&s) == 0);
    fill_surface(&s, 0x0101);
    present_ok(3); /* pan commits, SITE proof disabled, frame count frozen */

    assert(graphics565_swapchain_wait_idle() == -1); /* retirement never observed */

    /* WAIT section alone must report the timeout without submit counters. */
    graphics565_swapchain_observe_t wait_only;
    memset(&wait_only, 0x5a, sizeof(wait_only));
    assert(graphics565_swapchain_observe(GRAPHICS565_SWAPCHAIN_OBSERVE_WAIT, &wait_only) ==
           GRAPHICS565_SWAPCHAIN_OBSERVE_WAIT);
    assert(wait_only.pending_waits >= 1 && wait_only.pending_timeouts == 1);
    assert(wait_only.submit_ok == 0 && wait_only.submit_failed == 0 &&
           wait_only.full_pans == 0 && wait_only.queued == 0 &&
           wait_only.retire_released == 0);

    /* SUBMIT section alone must not leak the WAIT fields. */
    graphics565_swapchain_observe_t submit_only;
    memset(&submit_only, 0x5a, sizeof(submit_only));
    assert(graphics565_swapchain_observe(GRAPHICS565_SWAPCHAIN_OBSERVE_SUBMIT, &submit_only) ==
           GRAPHICS565_SWAPCHAIN_OBSERVE_SUBMIT);
    assert(submit_only.submit_ok == 1 && submit_only.submit_failed == 0 &&
           submit_only.full_pans == 1);
    assert(submit_only.pending_waits == 0 && submit_only.pending_timeouts == 0);
    assert(submit_only.retire_confirmed == 0 && submit_only.retire_released == 0);
    assert(submit_only.queued == 0 && submit_only.queue_waits == 0);

    /* Unfreeze and advance one frame end: retirement releases conservatively. */
    mock_advance_frames(1);
    assert(graphics565_swapchain_wait_idle() == 0);
    const graphics565_swapchain_observe_t all = observe_all_once();
    assert(all.pending_waits >= 1 && all.pending_timeouts == 1);
    assert(all.submit_ok == 1 && all.full_pans == 1);
    assert(all.retire_conservative == 1 && all.retire_confirmed == 0);
    assert(all.retire_released == 1 && all.scan_count_errors == 0);
}

static void scenario_site_modes(void)
{
    setup_fb(2);
    init_ok(false);
    graphics565_surface_t s;
    assert(graphics565_swapchain_acquire(&s) == 0);
    present_ok(1);
    assert(graphics565_swapchain_wait_idle() == 0);
    graphics565_swapchain_observe_t obs = observe_all_once();
    assert(obs.retire_confirmed == 1 && obs.retire_conservative == 0 &&
           obs.retire_released == 0);

    /* Frozen SITE: proof must not release the plane, only the frame count can. */
    mock_set_dpu(MOCK_DPU_FROZEN);
    assert(graphics565_swapchain_acquire(&s) == 0);
    present_ok(2);
    assert(graphics565_swapchain_wait_idle() == -1);
    obs = observe_all_once();
    assert(obs.retire_confirmed == 1 && obs.retire_conservative == 1);
    assert(obs.retire_released == 0 && obs.pending_timeouts == 1);
    mock_advance_frames(1);
    assert(graphics565_swapchain_wait_idle() == 0);
    obs = observe_all_once();
    assert(obs.retire_released == 1 && obs.retire_conservative == 1);

    /* Wrong plane address must also fail SITE proof and release conservatively. */
    mock_set_dpu(MOCK_DPU_WRONG_PLANE);
    assert(graphics565_swapchain_acquire(&s) == 0);
    present_ok(3);
    assert(graphics565_swapchain_wait_idle() == -1);
    obs = observe_all_once();
    assert(obs.retire_confirmed == 1 && obs.retire_conservative == 2);
    mock_advance_frames(1);
    assert(graphics565_swapchain_wait_idle() == 0);
    obs = observe_all_once();
    assert(obs.retire_released == 2 && obs.retire_confirmed == 1);

    /* Stopped DPU status likewise falls back. */
    mock_set_dpu(MOCK_DPU_STOPPED);
    assert(graphics565_swapchain_acquire(&s) == 0);
    present_ok(4);
    assert(graphics565_swapchain_wait_idle() == -1);
    mock_advance_frames(1);
    assert(graphics565_swapchain_wait_idle() == 0);
    obs = observe_all_once();
    assert(obs.retire_confirmed == 1 && obs.retire_conservative == 3 &&
           obs.retire_released == 3);

    /* SITE can be disabled and re-enabled. */
    assert(graphics565_swapchain_set_site(false) == 0);
    assert(graphics565_swapchain_set_site(true) == 0);
}

static void scenario_frame_error(void)
{
    setup_fb(2);
    init_ok(false);
    mock_set_frame_error(true);
    graphics565_surface_t s;
    assert(graphics565_swapchain_acquire(&s) == 0);
    present_ok(1);
    assert(graphics565_swapchain_wait_idle() == -1);
    graphics565_swapchain_observe_t obs = observe_all_once();
    assert(obs.submit_ok == 1 && obs.submit_failed == 0 && obs.full_pans == 1);
    assert(obs.retire_confirmed == 0 && obs.retire_conservative == 1);
    assert(obs.retire_released == 0 && obs.scan_count_errors >= 1);
    graphics565_swapchain_state_t state;
    graphics565_swapchain_measure(&state, 0, NULL, NULL, 0);
    assert(state.errors == 0 && state.site_confirmed == 0);

    mock_set_frame_error(false);
    mock_set_auto_frames(true);
    assert(graphics565_swapchain_wait_idle() == 0);
    obs = observe_all_once();
    assert(obs.retire_released == 1 && obs.scan_count_errors >= 1);
}

static void scenario_phys_overlap(void)
{
    setup_fb(2);
    mock_set_contiguous_phys(false);
    init_ok(false);
    assert(graphics565_swapchain_set_site(true) == -1);
    graphics565_surface_t s;
    assert(graphics565_swapchain_acquire(&s) == 0);
    present_ok(1);
    assert(graphics565_swapchain_wait_idle() == -1);
    mock_advance_frames(1);
    assert(graphics565_swapchain_wait_idle() == 0);
    const graphics565_swapchain_observe_t obs = observe_all_once();
    assert(obs.submit_ok == 1 && obs.retire_confirmed == 0 &&
           obs.retire_conservative == 1 && obs.retire_released == 1);
}

static void scenario_full_failure(void)
{
    setup_fb(2);
    init_ok(false);
    graphics565_surface_t s;
    assert(graphics565_swapchain_acquire(&s) == 0);
    present_ok(1);
    assert(graphics565_swapchain_wait_idle() == 0);
    assert(mock_pan_call_count() == 1);

    mock_fail_call(2, -9);
    assert(graphics565_swapchain_acquire(&s) == 0);
    assert(graphics565_swapchain_present(2) == -1);
    assert(mock_pan_call_count() == 2); /* never retried */
    assert(graphics565_swapchain_acquire(&s) == -1); /* latched failure */
    assert(graphics565_swapchain_wait_idle() == -1);
    assert(mock_pan_call_count() == 2);
    graphics565_swapchain_observe_t obs = observe_all_once();
    assert(obs.submit_ok == 1 && obs.submit_failed == 1 && obs.full_pans == 1);
    assert(obs.retire_confirmed == 1 && obs.retire_conservative == 0);
    graphics565_swapchain_state_t state;
    graphics565_swapchain_measure(&state, 0, NULL, NULL, 0);
    assert(state.errors == 1);
}

static void scenario_async_fifo_and_busy(void)
{
    setup_fb(3);
    mock_set_auto_frames(true);
    mock_pause_presenter_thread(true);
    assert(graphics565_swapchain_init(mock_handle(), true) == 0);
    /* Let the presenter reach its sleep loop while paused. */
    os_msleep(20U);
    assert(graphics565_swapchain_set_site(false) == 0);

    graphics565_surface_t s;
    assert(graphics565_swapchain_acquire(&s) == 0);
    const uint32_t a = slot_of(&s);
    fill_surface(&s, 0x1010);
    assert(graphics565_swapchain_present(1) == 0); /* admitted to the queue */

    /* Second lease on another slot; present must wait for queue space, time
     * out, and discard this lease without panning it. */
    assert(graphics565_swapchain_acquire(&s) == 0);
    const uint32_t b = slot_of(&s);
    assert(b != a);
    fill_surface(&s, 0x2020);
    assert(graphics565_swapchain_present(2) == -1);
    assert(mock_pan_call_count() == 0);
    graphics565_swapchain_observe_t obs = observe_all_once();
    assert(obs.queue_waits == 1 && obs.queue_timeouts == 1);
    assert(obs.queued == 1 && obs.submit_ok == 0);
    graphics565_swapchain_state_t state;
    graphics565_swapchain_measure(&state, 0, NULL, NULL, 0);
    assert(state.errors == 1 && state.submitted == 0 && state.presented == 0);

    /* Present without a lease consumes nothing and does not pan. */
    assert(graphics565_swapchain_present(3) == -1);
    assert(mock_pan_call_count() == 0);

    /* Resume: the queued frame is submitted once and drained. */
    mock_pause_presenter_thread(false);
    assert(graphics565_swapchain_wait_idle() == 0);
    assert(mock_pan_call_count() == 1);
    assert(mock_pan_call(0)->slot == a && mock_pan_call(0)->rc == 0);
    obs = observe_all_once();
    assert(obs.submit_ok == 1 && obs.submit_failed == 0 && obs.full_pans == 1);
    assert(obs.queued == 1 && obs.retire_conservative == 1 &&
           obs.retire_released == 1);
    graphics565_swapchain_measure(&state, 0, NULL, NULL, 0);
    assert(state.submitted == 1 && state.presented == 1);

    /* Continue with three frames: FIFO slot order and no early reuse. */
    uint32_t seq[3];
    for (unsigned i = 0; i < 3; ++i) {
        assert(graphics565_swapchain_acquire(&s) == 0);
        seq[i] = slot_of(&s);
        fill_surface(&s, (uint16_t)(0x4000U + i));
        assert(graphics565_swapchain_present_damage(i, NULL) == 0);
    }
    assert(graphics565_swapchain_wait_idle() == 0);
    assert(mock_pan_call_count() == 4);
    for (unsigned i = 0; i < 3; ++i)
        assert(mock_pan_call(1 + i)->slot == seq[i]);
    obs = observe_all_once();
    assert(obs.submit_ok == 4 && obs.submit_failed == 0);
    assert(obs.queued == 4 && obs.queue_timeouts == 1);
}

static void scenario_async_submit_failure(void)
{
    setup_fb(3);
    mock_set_auto_frames(true);
    assert(graphics565_swapchain_init(mock_handle(), true) == 0);
    /* First commit succeeds, second commit fails inside the presenter. */
    mock_fail_call(2, -9);
    graphics565_surface_t s;
    assert(graphics565_swapchain_acquire(&s) == 0);
    fill_surface(&s, 0x1111);
    assert(graphics565_swapchain_present(1) == 0);
    assert(graphics565_swapchain_wait_idle() == 0);
    assert(graphics565_swapchain_acquire(&s) == 0);
    fill_surface(&s, 0x2222);
    assert(graphics565_swapchain_present(2) == 0); /* queued; failure is async */
    /* Wait for the presenter to latch the commit error. */
    for (unsigned i = 0; i < 1000 && mock_pan_call_count() < 2; ++i)
        os_msleep(1U);
    assert(mock_pan_call_count() == 2);
    assert(graphics565_swapchain_wait_idle() == -1);
    assert(graphics565_swapchain_acquire(&s) == -1);
    assert(mock_pan_call_count() == 2); /* no retry */
    const graphics565_swapchain_observe_t obs = observe_all_once();
    assert(obs.submit_ok == 1 && obs.submit_failed == 1 && obs.full_pans == 1);
    const mock_pan_call_t *second = mock_pan_call(1);
    assert(second && second->rc == -9);
    graphics565_swapchain_state_t state;
    graphics565_swapchain_measure(&state, 0, NULL, NULL, 0);
    assert(state.errors == 1);
}

static void scenario_damage_restore(void)
{
    setup_fb(2);
    mock_set_auto_frames(true);
    init_ok(false);
    const graphics565_surface_t bg = background_surface(background_pixels);
    const graphics565_rect_t r = {0, 0, 3, 2};
    graphics565_damage_t damage = {0};
    graphics565_damage_add(&damage, r, W, H);
    graphics565_surface_t s;
    size_t restored = 0;
    for (unsigned f = 0; f < 5; ++f) {
        assert(graphics565_swapchain_acquire(&s) == 0);
        assert(graphics565_swapchain_restore_background(&bg, 0, &restored) == 0);
        assert(graphics565_swapchain_present_damage(f, &damage) == 0);
        assert(graphics565_swapchain_wait_idle() == 0);
        const int calls = mock_pan_call_count();
        assert(mock_pan_call((unsigned)(calls - 1))->rc == 0);
    }
    assert(mock_pan_call_count() == 5);
    const graphics565_swapchain_observe_t obs = observe_all_once();
    assert(obs.full_pans == 5);
    assert(obs.submit_ok == 5 && obs.submit_failed == 0);
}

int main(int argc, char **argv)
{
    const char *name = argc > 1 ? argv[1] : "";
    if (strcmp(name, "init_checks") == 0)
        scenario_init_checks();
    else if (strcmp(name, "double_sync") == 0)
        scenario_double_sync();
    else if (strcmp(name, "triple_fallback") == 0)
        scenario_triple_fallback();
    else if (strcmp(name, "triple_async") == 0)
        scenario_triple_async();
    else if (strcmp(name, "frozen_wait") == 0)
        scenario_frozen_wait();
    else if (strcmp(name, "site_modes") == 0)
        scenario_site_modes();
    else if (strcmp(name, "frame_error") == 0)
        scenario_frame_error();
    else if (strcmp(name, "phys_overlap") == 0)
        scenario_phys_overlap();
    else if (strcmp(name, "full_failure") == 0)
        scenario_full_failure();
    else if (strcmp(name, "async_fifo") == 0)
        scenario_async_fifo_and_busy();
    else if (strcmp(name, "async_submit_failure") == 0)
        scenario_async_submit_failure();
    else if (strcmp(name, "damage_restore") == 0)
        scenario_damage_restore();
    else {
        fprintf(stderr, "unknown scenario: %s\n", name);
        return 2;
    }
    puts(name);
    return 0;
}
