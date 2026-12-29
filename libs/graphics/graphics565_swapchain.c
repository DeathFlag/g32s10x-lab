#include "gfx_display.h"
#include "graphics565_damage.h"

enum { DISPLAY_WAIT_US = 250000U };

int gfx_swapchain_open(gfx_swapchain_t *c, const gfx_display_ops_t *ops, void *dev, bool triple)
{
    gfx_geometry_t g = {0};
    if (!c || c->ops || !ops || !ops->get_geometry || !ops->cache_sync || !ops->commit ||
        !ops->query_retire || !ops->prove_scanout || !ops->drain_and_reset ||
        !ops->now_us || !ops->yield_ms || !ops->lock || !ops->unlock ||
        ops->get_geometry(dev, &g) || g.pages < 2 || g.pages > 3 ||
        g.rotation >= 360 || g.rotation % 90 || g.stride > UINT32_MAX ||
        (g.pixel_format != GFX_FMT_RGB565 && g.pixel_format != GFX_FMT_A8))
        return -1;
    unsigned n = triple ? g.pages : 2;
    for (unsigned i=0; i<n; ++i) {
        gfx_surface_t s={g.pixel_format,g.width,g.height,{{g.plane[i],g.page_bytes,g.stride}}};
        if (!gfx_surface_valid(&s)) return -1;
        for (unsigned j=0; j<i; ++j) {
            uintptr_t a=(uintptr_t)g.plane[i], b=(uintptr_t)g.plane[j];
            if (a < b+g.page_bytes && b < a+g.page_bytes) return -1;
        }
    }
    c->ops=ops;
    c->device=dev;
    c->info=g;
    c->pipeline=(gfx_pipeline_t){.drawing=-1,.queued=-1,.presenting=-1,.retiring=-1,
        .use_site=g.supports_proof,.async=n==3,.buffers=n};
    return 0;
}

int gfx_swapchain_close(gfx_swapchain_t *c)
{
    /* Pump must have joined. A failed commit can only be cleared by an
     * independent hardware stop, never by a timeout or a stale event. */
    if (!c || !c->ops || c->pipeline.drawing>=0 ||
        (!c->pipeline.failed && c->pipeline.presenting>=0)) return -1;
    c->pipeline.failed=true;
    if (c->ops->drain_and_reset(c->device)) return -1;
    *c=(gfx_swapchain_t){0};
    return 0;
}
static bool rgb_surface(const gfx_surface_t *s, graphics565_surface_t *o)
{
    if (!gfx_surface_valid(s) || s->pixel_format!=GFX_FMT_RGB565 || s->planes[0].stride>UINT32_MAX)
        return false;
    *o=(graphics565_surface_t){s->planes[0].data,s->planes[0].bytes/2,s->width,s->height,
                               (uint32_t)(s->planes[0].stride/2)};
    return true;
}
static bool damage_valid(gfx_swapchain_t *c, const gfx_damage_t *damage)
{
    if (!damage || damage->count > GRAPHICS565_DAMAGE_MAX_RECTS)
        return false;
    for (size_t i = 0; i < damage->count; ++i) {
        const graphics565_rect_t r = damage->rects[i];
        if (!r.width || !r.height || r.x >= c->info.width || r.y >= c->info.height ||
            r.width > c->info.width - r.x || r.height > c->info.height - r.y)
            return false;
    }
    return true;
}

static void retire_finished(gfx_swapchain_t *c)
{
    uint32_t count;
    if (c->pipeline.retiring < 0)
        return;
    if (!c->ops->query_retire(c->device, &count)) {
        c->pipeline.obs_scan_count_errors++;
        return;
    }
    if (!c->pipeline.retire_scan_valid) {
        c->pipeline.retire_scan = count;
        c->pipeline.retire_scan_valid = true;
    } else if ((int32_t)(count - c->pipeline.retire_scan) > 0) {
        c->pipeline.retiring = -1;
        c->pipeline.obs_retire_released++;
    }
}

static void complete(gfx_swapchain_t *c, int rc, uint32_t draw, uint32_t elapsed, gfx_scan_proof_t proof)
{
    /* Caller holds display_lock. Even a timeout after commit may have handed
     * the descriptor to the panel. Refuse to recycle any buffer in that case. */
    c->pipeline.obs_scan_count_errors += proof.count_errors;
    if (rc != 0) {
        c->pipeline.errors++;
        c->pipeline.failed = true;
        return;
    }
    c->pipeline.retiring = proof.confirmed ? -1 : c->pipeline.front;
    c->pipeline.retire_scan = proof.scan;
    c->pipeline.retire_scan_valid = proof.scan_valid;
    c->pipeline.last_site = proof.address;
    if (proof.confirmed) {
        c->pipeline.confirmed++;
        c->pipeline.obs_retire_confirmed++;
    } else {
        c->pipeline.fallback++;
        c->pipeline.obs_retire_conservative++;
    }
    c->pipeline.front = c->pipeline.presenting;
    c->pipeline.presenting = -1;
    c->history[c->pipeline.presented % GFX_HISTORY] = (gfx_frame_sample_t){draw, elapsed};
    c->pipeline.presented++;
}

/* Submit outside display_lock so the producer can render during scanout. */
static int submit_slot(gfx_swapchain_t *c, int slot, bool site_enabled, uint32_t draw_us)
{
    const uint32_t start = c->ops->now_us(c->device);
    const gfx_damage_t *dirty = c->contents[slot].background && !c->needs_full[slot] ?
                              &c->contents[slot].damage : NULL;
    int rc = c->ops->cache_sync(c->device,slot,dirty);
    if (!rc) rc = c->ops->commit(c->device,slot);
    const gfx_scan_proof_t proof = rc == 0 ? c->ops->prove_scanout(c->device,slot, site_enabled) : (gfx_scan_proof_t){0};
    const uint32_t elapsed = c->ops->now_us(c->device) - start;
    c->ops->lock(c->device);
    if (rc == 0) {
        c->pipeline.obs_submit_ok++;
        c->pipeline.obs_full_pans++;
    } else {
        c->pipeline.obs_submit_failed++;
    }
    complete(c, rc, draw_us, elapsed, proof);
    c->ops->unlock(c->device);
    return rc == 0 ? 0 : -1;
}


int gfx_swapchain_pump(gfx_swapchain_t *c)
{
    if ((!c || !c->ops)) return -1;
    c->ops->lock(c->device);
    retire_finished(c);
    if (c->pipeline.failed || c->pipeline.queued < 0 || c->pipeline.retiring >= 0 || c->pipeline.presenting >= 0) {
        int rc=c->pipeline.failed ? -1 : 0;
        c->ops->unlock(c->device);
        return rc;
    }
    const int slot = c->pipeline.queued;
    const uint32_t draw = c->pipeline.next_draw_us;
    const bool enabled = c->pipeline.use_site;
    c->pipeline.queued = -1;
    c->pipeline.presenting = slot;
    c->pipeline.submitted++;
    c->ops->unlock(c->device);
    return submit_slot(c, slot,enabled,draw) ? -1 : 1;
}
static graphics565_surface_t surface_for_slot(gfx_swapchain_t *c, unsigned slot)
{
    return (graphics565_surface_t){
        .pixels = c->info.plane[slot],
        .pixel_count = c->info.page_bytes / sizeof(uint16_t),
        .width = c->info.width,
        .height = c->info.height,
        .stride = (uint32_t)(c->info.stride/2),
    };
}

int gfx_swapchain_acquire(gfx_swapchain_t *c, gfx_surface_t *surface)
{
    if ((!c || !c->ops) || !surface)
        return -1;
    *surface = (gfx_surface_t){0};
    const uint32_t start = c->ops->now_us(c->device);
    do {
        c->ops->lock(c->device);
        retire_finished(c);
        if (c->pipeline.failed || c->pipeline.drawing >= 0) {
            c->ops->unlock(c->device);
            return -1;
        }
        for (unsigned slot = 0; slot < c->pipeline.buffers; slot++) {
            const int i = (int)slot;
            if (i != c->pipeline.front && i != c->pipeline.queued &&
                i != c->pipeline.presenting && i != c->pipeline.retiring) {
                c->pipeline.drawing = i;
                c->lease_restored = false;
                *surface = (gfx_surface_t){c->info.pixel_format, c->info.width, c->info.height, {{c->info.plane[slot],c->info.page_bytes,c->info.stride}}};
                c->ops->unlock(c->device);
                return 0;
            }
        }
        c->ops->unlock(c->device);
        c->ops->yield_ms(c->device);
    } while (c->ops->now_us(c->device) - start < DISPLAY_WAIT_US);
    return -1;
}

int gfx_swapchain_restore(gfx_swapchain_t *c, const gfx_surface_t *bg,
                                              uint32_t generation, size_t *pixels_restored)
{
    if (pixels_restored)
        *pixels_restored = 0;
    graphics565_surface_t converted;
    const graphics565_surface_t *background=&converted;
    if ((!c || !c->ops) || c->info.pixel_format!=GFX_FMT_RGB565 || !rgb_surface(bg,&converted))
        return -1;
    c->ops->lock(c->device);
    const int slot = c->pipeline.drawing;
    const bool ready = slot >= 0 && !c->pipeline.failed && !c->lease_restored;
    c->ops->unlock(c->device);
    if (!ready)
        return -1;

    /* The sole producer still holds this slot, and the presenter can continue
     * scanning another slot during the copy. */
    gfx_slot_content_t *content = &c->contents[slot];
    const graphics565_surface_t surface = surface_for_slot(c, (unsigned)slot);
    const bool same_background = content->background == background->pixels &&
                                 content->generation == generation &&
                                 content->stride == background->stride;
    const gfx_damage_t *damaged = same_background ? &content->damage : NULL;
    if (graphics565_damage_copy(&surface, background, damaged, pixels_restored) != GRAPHICS565_OK) {
        return -1;
    }

    c->needs_full[slot] = !same_background || content->damage.count != 0;
    /* Entries beyond count are private and never read. Avoid clearing
     * a whole 48-rectangle list on every restored frame. */
    content->background = background->pixels;
    content->generation = generation;
    content->stride = background->stride;
    content->damage.count = 0;
    c->lease_restored = true;
    return 0;
}

/* Caller holds display_lock. Writes during an abandoned lease are unknown. */
static void discard_lease(gfx_swapchain_t *c)
{
    if (c->pipeline.drawing >= 0) {
        c->contents[c->pipeline.drawing].background = NULL;
    }
    c->pipeline.drawing = -1;
    c->lease_restored = false;
}

void gfx_swapchain_discard(gfx_swapchain_t *c)
{
    if ((!c || !c->ops))
        return;
    c->ops->lock(c->device);
    discard_lease(c);
    c->ops->unlock(c->device);
}

static int wait_pending(gfx_swapchain_t *c, bool wait_retired)
{
    if ((!c || !c->ops))
        return -1;
    const uint32_t start = c->ops->now_us(c->device);
    bool waited = false;
    do {
        c->ops->lock(c->device);
        retire_finished(c);
        const bool stopped = c->pipeline.failed;
        const bool idle = c->pipeline.queued < 0 && c->pipeline.presenting < 0 &&
                          (!wait_retired || c->pipeline.retiring < 0);
        if (!stopped && !idle && !waited) {
            waited = true;
            c->pipeline.obs_pending_waits++;
        }
        c->ops->unlock(c->device);
        if (stopped)
            return -1;
        if (idle)
            return 0;
        c->ops->yield_ms(c->device);
    } while (c->ops->now_us(c->device) - start < DISPLAY_WAIT_US);
    c->ops->lock(c->device);
    c->pipeline.obs_pending_timeouts++;
    c->ops->unlock(c->device);
    return -1;
}

int gfx_swapchain_wait_idle(gfx_swapchain_t *c)
{
    return wait_pending(c, true);
}

int gfx_swapchain_present(gfx_swapchain_t *c, uint32_t draw_us, const gfx_damage_t *damage)
{
    if ((!c || !c->ops))
        return -1;
    const uint32_t queue_start = c->ops->now_us(c->device);
    bool queue_waited = false;
    c->ops->lock(c->device);
    while (!c->pipeline.failed && c->pipeline.drawing >= 0 && c->pipeline.queued >= 0 &&
           c->ops->now_us(c->device) - queue_start < DISPLAY_WAIT_US) {
        if (!queue_waited) {
            queue_waited = true;
            c->pipeline.obs_queue_waits++;
        }
        c->ops->unlock(c->device);
        c->ops->yield_ms(c->device);
        c->ops->lock(c->device);
    }
    if (c->pipeline.failed || c->pipeline.drawing < 0 || c->pipeline.queued >= 0) {
        if (queue_waited && c->pipeline.drawing >= 0 && c->pipeline.queued >= 0)
            c->pipeline.obs_queue_timeouts++;
        if (!c->pipeline.failed)
            c->pipeline.errors++;
        /* This lease has never been handed to the DPU. */
        discard_lease(c);
        c->ops->unlock(c->device);
        return -1;
    }
    const int slot = c->pipeline.drawing;
    const bool valid_damage = c->lease_restored && damage_valid(c, damage);
    if (valid_damage)
        c->contents[slot].damage = *damage;
    else
        c->contents[slot].background = NULL;
    c->pipeline.drawing = -1;
    c->lease_restored = false;
    if (c->pipeline.buffers == 3) {
        c->pipeline.next_draw_us = draw_us;
        c->pipeline.queued = slot;
        c->pipeline.obs_queued++;
        const bool async = c->pipeline.async;
        c->ops->unlock(c->device);
        return async ? 0 : wait_pending(c, false);
    }
    c->pipeline.presenting = slot;
    c->pipeline.submitted++;
    const bool site_enabled = c->pipeline.use_site;
    c->ops->unlock(c->device);
    return submit_slot(c, slot, site_enabled, draw_us);
}

unsigned gfx_swapchain_measure(gfx_swapchain_t *c, gfx_swapchain_state_t *state, uint32_t first,
                                       uint32_t *draws, uint32_t *pans, unsigned capacity)
{
    if (!state)
        return 0U;
    if ((!c || !c->ops)) {
        *state = (gfx_swapchain_state_t){0};
        return 0U;
    }
    if (!draws || !pans)
        capacity = 0U;
    c->ops->lock(c->device);
    uint32_t scans = 0;
    if (!c->ops->query_retire(c->device, &scans))
        c->pipeline.obs_scan_count_errors++;
    *state = (gfx_swapchain_state_t){
        .submitted = c->pipeline.submitted,
        .presented = c->pipeline.presented,
        .errors = c->pipeline.errors,
        .scans = scans,
        .time_us = c->ops->now_us(c->device),
        .buffers = c->pipeline.buffers,
        .asynchronous = c->pipeline.async,
        .site_confirmed = c->pipeline.confirmed,
        .site_fallback = c->pipeline.fallback,
        .last_site = c->pipeline.last_site,
        .site_enabled = c->pipeline.use_site && c->info.supports_proof,
    };
    uint32_t count = c->pipeline.presented - first;
    if (count > GFX_HISTORY)
        count = GFX_HISTORY;
    if (count > capacity)
        count = capacity;
    for (unsigned i = 0; i < count; i++) {
        const gfx_frame_sample_t sample = c->history[(c->pipeline.presented - count + i) % GFX_HISTORY];
        draws[i] = sample.draw_us;
        pans[i] = sample.present_us;
    }
    c->ops->unlock(c->device);
    return (unsigned)count;
}

unsigned gfx_swapchain_observe(gfx_swapchain_t *c, unsigned sections,
                                       gfx_swapchain_observe_t *state)
{
    if (!state)
        return 0U;
    *state = (gfx_swapchain_observe_t){0};
    sections &= GFX_OBSERVE_ALL;
    if ((!c || !c->ops) || !sections)
        return 0U;
    c->ops->lock(c->device);
    if (sections & GFX_OBSERVE_QUEUE) {
        state->queued = c->pipeline.obs_queued;
        state->queue_waits = c->pipeline.obs_queue_waits;
        state->queue_timeouts = c->pipeline.obs_queue_timeouts;
    }
    if (sections & GFX_OBSERVE_SUBMIT) {
        state->submit_ok = c->pipeline.obs_submit_ok;
        state->submit_failed = c->pipeline.obs_submit_failed;
        state->full_pans = c->pipeline.obs_full_pans;
    }
    if (sections & GFX_OBSERVE_WAIT) {
        state->pending_waits = c->pipeline.obs_pending_waits;
        state->pending_timeouts = c->pipeline.obs_pending_timeouts;
    }
    if (sections & GFX_OBSERVE_RETIRE) {
        state->retire_confirmed = c->pipeline.obs_retire_confirmed;
        state->retire_conservative = c->pipeline.obs_retire_conservative;
        state->retire_released = c->pipeline.obs_retire_released;
        state->scan_count_errors = c->pipeline.obs_scan_count_errors;
    }
    c->ops->unlock(c->device);
    return sections;
}

int gfx_swapchain_set_async(gfx_swapchain_t *c, bool active)
{
    if (gfx_swapchain_wait_idle(c))
        return -1;
    c->ops->lock(c->device);
    const int rc = active && c->pipeline.buffers < 3 ? -1 : 0;
    if (!rc)
        c->pipeline.async = active;
    c->ops->unlock(c->device);
    return rc;
}

int gfx_swapchain_set_proof(gfx_swapchain_t *c, bool active)
{
    if (gfx_swapchain_wait_idle(c))
        return -1;
    c->ops->lock(c->device);
    const int rc = active && !c->info.supports_proof ? -1 : 0;
    if (!rc)
        c->pipeline.use_site = active;
    c->ops->unlock(c->device);
    return rc;
}

int gfx_swapchain_copy_front(gfx_swapchain_t *c,const gfx_surface_t *dst, uint32_t step)
{
    graphics565_surface_t converted;
    const graphics565_surface_t *destination=&converted;
    if ((!c || !c->ops) || c->info.pixel_format!=GFX_FMT_RGB565 || !rgb_surface(dst,&converted) || !destination->pixels || !step ||
        (uintptr_t)destination->pixels % _Alignof(uint16_t) ||
        !destination->width || !destination->height ||
        destination->stride < destination->width ||
        destination->width - 1U > (c->info.width - 1U) / step ||
        destination->height - 1U > (c->info.height - 1U) / step)
        return -1;

    const uint32_t last_row = destination->height - 1U;
    if (last_row && destination->stride > (SIZE_MAX - destination->width) / last_row)
        return -1;
    const size_t used = (size_t)last_row * destination->stride + destination->width;
    const uintptr_t start = (uintptr_t)destination->pixels;
    if (used > destination->pixel_count || used > (UINTPTR_MAX - start) / sizeof(uint16_t))
        return -1;
    const uintptr_t end = start + used * sizeof(uint16_t);
    for (unsigned slot = 0; slot < c->pipeline.buffers; ++slot) {
        const uintptr_t base = (uintptr_t)c->info.plane[slot];
        if (start < base + c->info.page_bytes && end > base)
            return -1;
    }

    c->ops->lock(c->device);
    if (!c->pipeline.presented || c->pipeline.failed) {
        c->ops->unlock(c->device);
        return -1;
    }
    const uint16_t *source = c->info.plane[c->pipeline.front];
    const uint32_t stride = (uint32_t)(c->info.stride/2);
    for (uint32_t y = 0; y < destination->height; ++y) {
        const uint16_t *src = source + (size_t)y * step * stride;
        uint16_t *dst = destination->pixels + (size_t)y * destination->stride;
        for (uint32_t x = 0; x < destination->width; ++x)
            dst[x] = src[x * step];
    }
    c->ops->unlock(c->device);
    return 0;
}
