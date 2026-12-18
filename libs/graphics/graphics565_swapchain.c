#include "graphics565_swapchain.h"

#include "dpu_regs.h"
#include "im_cache.h"
#include "im_error.h"
#include "im_mmio.h"
#include "im_time.h"
#include "os/os.h"

#include <stddef.h>

enum { DISPLAY_WAIT_US = 250000U, SITE_PROOF_US = 25000U };

_Static_assert(offsetof(dpu_regs_t, layer_site) == 0x3100,
               "SDK offset for DC_LAY0_SITE differs from the G32S10 manual");

typedef struct {
    uint32_t scan, address;
    bool scan_valid, confirmed;
    uint32_t count_errors;
} scan_proof_t;

typedef struct {
    uint32_t draw_us, present_us;
} frame_sample_t;

typedef struct {
    /* Only drawing is writable by the producer. The other indices, including
     * retiring, stay reserved until the presenter proves them safe to reuse. */
    int front, drawing, queued, presenting, retiring;
    uint32_t next_draw_us, retire_scan, submitted, presented, errors;
    uint32_t confirmed, fallback, last_site;
    bool failed, async, use_site, retire_scan_valid;
    unsigned buffers;
    /* Observation counters, updated at events under display_lock. */
    uint32_t obs_queued, obs_queue_waits, obs_queue_timeouts;
    uint32_t obs_submit_ok, obs_submit_failed, obs_full_pans;
    uint32_t obs_pending_waits, obs_pending_timeouts;
    uint32_t obs_retire_confirmed, obs_retire_conservative, obs_retire_released;
    uint32_t obs_scan_count_errors;
} pipeline_t;

typedef struct {
    const uint16_t *background;
    uint32_t generation, stride;
    graphics565_damage_t damage;
} slot_content_t;

static fb_handle_t *display;
static fb_info_t info;
static uint16_t *planes[3];
/* Only the single drawing producer changes content records. */
static slot_content_t contents[3];
static bool lease_restored;
static uintptr_t physical_spans[3];
static size_t raster_bytes;
static bool site_usable;
static DEFINE_MUTEX(display_lock);

static pipeline_t pipeline = {
    .front = 0,
    .drawing = -1,
    .queued = -1,
    .presenting = -1,
    .retiring = -1,
    .use_site = true,
    .buffers = 2,
};
static frame_sample_t history[GRAPHICS565_SWAPCHAIN_HISTORY];

static bool damage_valid(const graphics565_damage_t *damage)
{
    if (!damage || damage->count > GRAPHICS565_DAMAGE_MAX_RECTS)
        return false;
    for (size_t i = 0; i < damage->count; ++i) {
        const graphics565_rect_t r = damage->rects[i];
        if (!r.width || !r.height || r.x >= info.width || r.y >= info.height ||
            r.width > info.width - r.x || r.height > info.height - r.y)
            return false;
    }
    return true;
}

static uint32_t now_us(void)
{
    return (uint32_t)sys_time_get_us();
}

static bool read_scan_count(uint32_t *count)
{
    uint64_t frames;
    if (fb_get_frame_end_count(display, &frames) != IM_OK)
        return false;
    *count = (uint32_t)frames;
    return true;
}

static void retire_finished(void)
{
    uint32_t count;
    if (pipeline.retiring < 0)
        return;
    if (!read_scan_count(&count)) {
        pipeline.obs_scan_count_errors++;
        return;
    }
    if (!pipeline.retire_scan_valid) {
        pipeline.retire_scan = count;
        pipeline.retire_scan_valid = true;
    } else if (count != pipeline.retire_scan) {
        pipeline.retiring = -1;
        pipeline.obs_retire_released++;
    }
}

/* DC_LAY0_SITE reports the DDR address of the current layer pixel. This
 * proof starts only after the SDK observes DISPLAY_END for the submission.
 * Require physical address progress in the new plane, so a frozen/stale
 * SITE value does not release the old plane or descriptor. */
static scan_proof_t prove_scan(int slot, bool enabled)
{
    scan_proof_t proof = {0};
    proof.scan_valid = read_scan_count(&proof.scan);
    if (!proof.scan_valid) {
        proof.count_errors++;
        return proof;
    }
    if (!enabled || !site_usable)
        return proof;
    const uintptr_t base = physical_spans[slot];
    const uint32_t begin = now_us();
    uint32_t previous = 0;
    bool seen = false;
    do {
        proof.address = DPU->layer_site;
        if ((DPU->status & DPU_STATUS_WORKING_MASK) && proof.address >= base &&
            (uintptr_t)proof.address - base < raster_bytes) {
            if (seen && proof.address != previous) {
                proof.confirmed = true;
                break;
            }
            previous = proof.address;
            seen = true;
        } else {
            seen = false;
        }
        uint32_t count;
        if (!read_scan_count(&count)) {
            proof.count_errors++;
            break;
        }
        if (count != proof.scan)
            break;
        os_msleep(1U);
    } while (now_us() - begin < SITE_PROOF_US);
    return proof;
}

static void complete(int rc, uint32_t draw, uint32_t elapsed, scan_proof_t proof)
{
    /* Caller holds display_lock. Even a timeout after commit may have handed
     * the descriptor to the panel. Refuse to recycle any buffer in that case. */
    pipeline.obs_scan_count_errors += proof.count_errors;
    if (rc != IM_OK) {
        pipeline.errors++;
        pipeline.failed = true;
        return;
    }
    pipeline.retiring = proof.confirmed ? -1 : pipeline.front;
    pipeline.retire_scan = proof.scan;
    pipeline.retire_scan_valid = proof.scan_valid;
    pipeline.last_site = proof.address;
    if (proof.confirmed) {
        pipeline.confirmed++;
        pipeline.obs_retire_confirmed++;
    } else {
        pipeline.fallback++;
        pipeline.obs_retire_conservative++;
    }
    pipeline.front = pipeline.presenting;
    pipeline.presenting = -1;
    history[pipeline.presented % GRAPHICS565_SWAPCHAIN_HISTORY] = (frame_sample_t){draw, elapsed};
    pipeline.presented++;
}

/* Submit outside display_lock so the producer can render during scanout. */
static int submit_slot(int slot, bool site_enabled, uint32_t draw_us)
{
    const uint32_t start = now_us();
    const int rc = (int)fb_pan_display(display, (uint32_t)slot);
    const scan_proof_t proof = rc == IM_OK ? prove_scan(slot, site_enabled) : (scan_proof_t){0};
    const uint32_t elapsed = now_us() - start;
    os_mutex_lock(&display_lock);
    if (rc == IM_OK) {
        pipeline.obs_submit_ok++;
        pipeline.obs_full_pans++;
    } else {
        pipeline.obs_submit_failed++;
    }
    complete(rc, draw_us, elapsed, proof);
    os_mutex_unlock(&display_lock);
    return rc == IM_OK ? 0 : -1;
}

static void presenter(void *arg)
{
    (void)arg;
    for (;;) {
        os_mutex_lock(&display_lock);
        retire_finished();
        if (pipeline.failed || pipeline.queued < 0 || pipeline.retiring >= 0) {
            os_mutex_unlock(&display_lock);
            os_msleep(1U);
            continue;
        }
        const int slot = pipeline.queued;
        const uint32_t draw = pipeline.next_draw_us;
        const bool site_enabled = pipeline.use_site;
        pipeline.queued = -1;
        pipeline.presenting = slot;
        pipeline.submitted++;
        os_mutex_unlock(&display_lock);
        (void)submit_slot(slot, site_enabled, draw);
    }
}

/* Use the very same virtual-to-physical mapping as DPU layer descriptors.
 * Require contiguous and disjoint physical ranges before accepting SITE. */
static bool init_spans(void)
{
    raster_bytes = (size_t)info.bytes_per_line * info.height;
    if (!raster_bytes || raster_bytes > UINT32_MAX)
        return false;
    const size_t last = raster_bytes - 1U;
    for (unsigned i = 0; i < pipeline.buffers; i++) {
        const uint8_t *plane = (const uint8_t *)planes[i];
        const uintptr_t physical = im_mmio_virt_to_phys(plane);
        if (physical > UINT32_MAX - last || im_mmio_virt_to_phys(plane + last) != physical + last)
            return false;
        physical_spans[i] = physical;
        for (unsigned j = 0; j < i; j++) {
            const uintptr_t old = physical_spans[j];
            if (physical <= old + last && old <= physical + last)
                return false;
        }
    }
    return true;
}

int graphics565_swapchain_init(fb_handle_t *handle, bool try_triple_buffer)
{
    fb_info_t candidate;
    fb_layer_source_t source;
    bool enabled;
    if (display || !handle || fb_is_enabled(handle, &enabled) != IM_OK || !enabled ||
        fb_get_input_source(handle, &source) != IM_OK || source != FB_LAYER_SOURCE_MEMORY ||
        fb_get_info(handle, &candidate) != IM_OK || !candidate.fb_mem ||
        candidate.frame_count < 2U || candidate.format != FB_PIXEL_FORMAT_RGB565 ||
        !candidate.width || !candidate.height ||
        (((uintptr_t)candidate.fb_mem | candidate.bytes_per_line | candidate.bytes_per_frame) & 1U) ||
        candidate.bytes_per_line < (uint32_t)candidate.width * sizeof(uint16_t) ||
        candidate.bytes_per_line > candidate.bytes_per_frame / candidate.height ||
        candidate.bytes_per_frame > (UINTPTR_MAX - (uintptr_t)candidate.fb_mem) / 2U)
        return -1;

    display = handle;
    info = candidate;
    planes[0] = info.fb_mem;
    planes[1] = (uint16_t *)((uint8_t *)info.fb_mem + info.bytes_per_frame);
    os_mutex_init(&display_lock);
    if (try_triple_buffer && info.frame_count >= 3U &&
        info.bytes_per_frame <= (UINTPTR_MAX - (uintptr_t)info.fb_mem) / 3U)
        planes[2] = (uint16_t *)((uint8_t *)info.fb_mem + 2U * info.bytes_per_frame);
    if (planes[2]) {
        pipeline.buffers = 3;
        pipeline.async = true;
        site_usable = init_spans();
        if (!os_thread_create("gfx565_present", 6144, presenter, NULL)) {
            pipeline.buffers = 2;
            pipeline.async = false;
            planes[2] = NULL;
        }
    }
    if (pipeline.buffers == 2)
        site_usable = init_spans();
    return 0;
}

static graphics565_surface_t surface_for_slot(unsigned slot)
{
    return (graphics565_surface_t){
        .pixels = planes[slot],
        .pixel_count = info.bytes_per_frame / sizeof(uint16_t),
        .width = info.width,
        .height = info.height,
        .stride = graphics565_swapchain_stride(),
    };
}

int graphics565_swapchain_acquire(graphics565_surface_t *surface)
{
    if (!display || !surface)
        return -1;
    *surface = (graphics565_surface_t){0};
    const uint32_t start = now_us();
    do {
        os_mutex_lock(&display_lock);
        retire_finished();
        if (pipeline.failed || pipeline.drawing >= 0) {
            os_mutex_unlock(&display_lock);
            return -1;
        }
        for (unsigned slot = 0; slot < pipeline.buffers; slot++) {
            const int i = (int)slot;
            if (i != pipeline.front && i != pipeline.queued &&
                i != pipeline.presenting && i != pipeline.retiring) {
                pipeline.drawing = i;
                lease_restored = false;
                *surface = surface_for_slot(slot);
                os_mutex_unlock(&display_lock);
                return 0;
            }
        }
        os_mutex_unlock(&display_lock);
        os_msleep(1U);
    } while (now_us() - start < DISPLAY_WAIT_US);
    return -1;
}

int graphics565_swapchain_restore_background(const graphics565_surface_t *background,
                                              uint32_t generation, size_t *pixels_restored)
{
    if (pixels_restored)
        *pixels_restored = 0;
    if (!display || !background)
        return -1;
    os_mutex_lock(&display_lock);
    const int slot = pipeline.drawing;
    const bool ready = slot >= 0 && !pipeline.failed && !lease_restored;
    os_mutex_unlock(&display_lock);
    if (!ready)
        return -1;

    /* The sole producer still holds this slot, and the presenter can continue
     * scanning another slot during the copy. */
    slot_content_t *content = &contents[slot];
    const graphics565_surface_t surface = surface_for_slot((unsigned)slot);
    const bool same_background = content->background == background->pixels &&
                                 content->generation == generation &&
                                 content->stride == background->stride;
    const graphics565_damage_t *damaged = same_background ? &content->damage : NULL;
    if (graphics565_damage_copy(&surface, background, damaged, pixels_restored) != GRAPHICS565_OK) {
        return -1;
    }

    *content = (slot_content_t){
        .background = background->pixels,
        .generation = generation,
        .stride = background->stride,
    };
    lease_restored = true;
    return 0;
}

/* Caller holds display_lock. Writes during an abandoned lease are unknown. */
static void discard_lease(void)
{
    if (pipeline.drawing >= 0) {
        contents[pipeline.drawing].background = NULL;
    }
    pipeline.drawing = -1;
    lease_restored = false;
}

void graphics565_swapchain_discard(void)
{
    if (!display)
        return;
    os_mutex_lock(&display_lock);
    discard_lease();
    os_mutex_unlock(&display_lock);
}

uint32_t graphics565_swapchain_stride(void)
{
    return info.bytes_per_line / sizeof(uint16_t);
}

static int wait_pending(bool wait_retired)
{
    if (!display)
        return -1;
    const uint32_t start = now_us();
    bool waited = false;
    do {
        os_mutex_lock(&display_lock);
        retire_finished();
        const bool stopped = pipeline.failed;
        const bool idle = pipeline.queued < 0 && pipeline.presenting < 0 &&
                          (!wait_retired || pipeline.retiring < 0);
        if (!stopped && !idle && !waited) {
            waited = true;
            pipeline.obs_pending_waits++;
        }
        os_mutex_unlock(&display_lock);
        if (stopped)
            return -1;
        if (idle)
            return 0;
        os_msleep(1U);
    } while (now_us() - start < DISPLAY_WAIT_US);
    os_mutex_lock(&display_lock);
    pipeline.obs_pending_timeouts++;
    os_mutex_unlock(&display_lock);
    return -1;
}

int graphics565_swapchain_wait_idle(void)
{
    return wait_pending(true);
}

int graphics565_swapchain_present(uint32_t draw_us)
{
    return graphics565_swapchain_present_damage(draw_us, NULL);
}

int graphics565_swapchain_present_damage(uint32_t draw_us, const graphics565_damage_t *damage)
{
    if (!display)
        return -1;
    const uint32_t queue_start = now_us();
    bool queue_waited = false;
    os_mutex_lock(&display_lock);
    while (!pipeline.failed && pipeline.drawing >= 0 && pipeline.queued >= 0 &&
           now_us() - queue_start < DISPLAY_WAIT_US) {
        if (!queue_waited) {
            queue_waited = true;
            pipeline.obs_queue_waits++;
        }
        os_mutex_unlock(&display_lock);
        os_msleep(1U);
        os_mutex_lock(&display_lock);
    }
    if (pipeline.failed || pipeline.drawing < 0 || pipeline.queued >= 0) {
        if (queue_waited && pipeline.drawing >= 0 && pipeline.queued >= 0)
            pipeline.obs_queue_timeouts++;
        if (!pipeline.failed)
            pipeline.errors++;
        /* This lease has never been handed to the DPU. */
        discard_lease();
        os_mutex_unlock(&display_lock);
        return -1;
    }
    const int slot = pipeline.drawing;
    const bool valid_damage = lease_restored && damage_valid(damage);
    if (valid_damage)
        contents[slot].damage = *damage;
    else
        contents[slot].background = NULL;
    pipeline.drawing = -1;
    lease_restored = false;
    if (pipeline.buffers == 3) {
        pipeline.next_draw_us = draw_us;
        pipeline.queued = slot;
        pipeline.obs_queued++;
        const bool async = pipeline.async;
        os_mutex_unlock(&display_lock);
        return async ? 0 : wait_pending(false);
    }
    pipeline.presenting = slot;
    pipeline.submitted++;
    const bool site_enabled = pipeline.use_site;
    os_mutex_unlock(&display_lock);
    return submit_slot(slot, site_enabled, draw_us);
}

unsigned graphics565_swapchain_measure(graphics565_swapchain_state_t *state, uint32_t first,
                                       uint32_t *draws, uint32_t *pans, unsigned capacity)
{
    if (!state)
        return 0U;
    if (!display) {
        *state = (graphics565_swapchain_state_t){0};
        return 0U;
    }
    if (!draws || !pans)
        capacity = 0U;
    os_mutex_lock(&display_lock);
    uint32_t scans = 0;
    if (!read_scan_count(&scans))
        pipeline.obs_scan_count_errors++;
    *state = (graphics565_swapchain_state_t){
        .submitted = pipeline.submitted,
        .presented = pipeline.presented,
        .errors = pipeline.errors,
        .scans = scans,
        .time_us = now_us(),
        .buffers = pipeline.buffers,
        .asynchronous = pipeline.async,
        .site_confirmed = pipeline.confirmed,
        .site_fallback = pipeline.fallback,
        .last_site = pipeline.last_site,
        .site_enabled = pipeline.use_site && site_usable,
    };
    uint32_t count = pipeline.presented - first;
    if (count > GRAPHICS565_SWAPCHAIN_HISTORY)
        count = GRAPHICS565_SWAPCHAIN_HISTORY;
    if (count > capacity)
        count = capacity;
    for (unsigned i = 0; i < count; i++) {
        const frame_sample_t sample = history[(pipeline.presented - count + i) % GRAPHICS565_SWAPCHAIN_HISTORY];
        draws[i] = sample.draw_us;
        pans[i] = sample.present_us;
    }
    os_mutex_unlock(&display_lock);
    return (unsigned)count;
}

unsigned graphics565_swapchain_observe(unsigned sections,
                                       graphics565_swapchain_observe_t *state)
{
    if (!state)
        return 0U;
    *state = (graphics565_swapchain_observe_t){0};
    sections &= GRAPHICS565_SWAPCHAIN_OBSERVE_ALL;
    if (!display || !sections)
        return 0U;
    os_mutex_lock(&display_lock);
    if (sections & GRAPHICS565_SWAPCHAIN_OBSERVE_QUEUE) {
        state->queued = pipeline.obs_queued;
        state->queue_waits = pipeline.obs_queue_waits;
        state->queue_timeouts = pipeline.obs_queue_timeouts;
    }
    if (sections & GRAPHICS565_SWAPCHAIN_OBSERVE_SUBMIT) {
        state->submit_ok = pipeline.obs_submit_ok;
        state->submit_failed = pipeline.obs_submit_failed;
        state->full_pans = pipeline.obs_full_pans;
    }
    if (sections & GRAPHICS565_SWAPCHAIN_OBSERVE_WAIT) {
        state->pending_waits = pipeline.obs_pending_waits;
        state->pending_timeouts = pipeline.obs_pending_timeouts;
    }
    if (sections & GRAPHICS565_SWAPCHAIN_OBSERVE_RETIRE) {
        state->retire_confirmed = pipeline.obs_retire_confirmed;
        state->retire_conservative = pipeline.obs_retire_conservative;
        state->retire_released = pipeline.obs_retire_released;
        state->scan_count_errors = pipeline.obs_scan_count_errors;
    }
    os_mutex_unlock(&display_lock);
    return sections;
}

int graphics565_swapchain_set_async(bool active)
{
    if (graphics565_swapchain_wait_idle())
        return -1;
    os_mutex_lock(&display_lock);
    const int rc = active && pipeline.buffers < 3 ? -1 : 0;
    if (!rc)
        pipeline.async = active;
    os_mutex_unlock(&display_lock);
    return rc;
}

int graphics565_swapchain_set_site(bool active)
{
    if (graphics565_swapchain_wait_idle())
        return -1;
    os_mutex_lock(&display_lock);
    const int rc = active && !site_usable ? -1 : 0;
    if (!rc)
        pipeline.use_site = active;
    os_mutex_unlock(&display_lock);
    return rc;
}

int graphics565_swapchain_copy_front(const graphics565_surface_t *destination, uint32_t step)
{
    if (!display || !destination || !destination->pixels || !step ||
        (uintptr_t)destination->pixels % _Alignof(uint16_t) ||
        !destination->width || !destination->height ||
        destination->stride < destination->width ||
        destination->width - 1U > (info.width - 1U) / step ||
        destination->height - 1U > (info.height - 1U) / step)
        return -1;

    const uint32_t last_row = destination->height - 1U;
    if (last_row && destination->stride > (SIZE_MAX - destination->width) / last_row)
        return -1;
    const size_t used = (size_t)last_row * destination->stride + destination->width;
    const uintptr_t start = (uintptr_t)destination->pixels;
    if (used > destination->pixel_count || used > (UINTPTR_MAX - start) / sizeof(uint16_t))
        return -1;
    const uintptr_t end = start + used * sizeof(uint16_t);
    for (unsigned slot = 0; slot < pipeline.buffers; ++slot) {
        const uintptr_t base = (uintptr_t)planes[slot];
        if (start < base + info.bytes_per_frame && end > base)
            return -1;
    }

    os_mutex_lock(&display_lock);
    if (!pipeline.presented || pipeline.failed) {
        os_mutex_unlock(&display_lock);
        return -1;
    }
    const uint16_t *source = planes[pipeline.front];
    const uint32_t stride = graphics565_swapchain_stride();
    for (uint32_t y = 0; y < destination->height; ++y) {
        const uint16_t *src = source + (size_t)y * step * stride;
        uint16_t *dst = destination->pixels + (size_t)y * destination->stride;
        for (uint32_t x = 0; x < destination->width; ++x)
            dst[x] = src[x * step];
    }
    os_mutex_unlock(&display_lock);
    return 0;
}
