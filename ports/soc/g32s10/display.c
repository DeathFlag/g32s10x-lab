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

/* One hardware panel. Additional/offscreen instances use gfx_swapchain_open. */
static gfx_swapchain_t panel;
static fb_handle_t *display;
static fb_info_t info;
static uint16_t *planes[3];
static uintptr_t physical_spans[3];
static size_t raster_bytes;
static bool site_usable;
static DEFINE_MUTEX(display_lock);
static unsigned pages;
static bool suspended;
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

/* DC_LAY0_SITE reports the DDR address of the current layer pixel. This
 * proof starts only after the SDK observes DISPLAY_END for the submission.
 * Require physical address progress in the new plane, so a frozen/stale
 * SITE value does not release the old plane or descriptor. */
static gfx_scan_proof_t prove_scan(int slot, bool enabled)
{
    gfx_scan_proof_t proof = {0};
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

/* Use the very same virtual-to-physical mapping as DPU layer descriptors.
 * Require contiguous and disjoint physical ranges before accepting SITE. */
static bool init_spans(void)
{
    raster_bytes = (size_t)info.bytes_per_line * info.height;
    if (!raster_bytes || raster_bytes > UINT32_MAX)
        return false;
    const size_t last = raster_bytes - 1U;
    for (unsigned i = 0; i < pages; i++) {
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


static int geometry(void *dev, gfx_geometry_t *out)
{
    if (dev != display) return -1;
    *out = (gfx_geometry_t){GFX_FMT_RGB565,info.width,info.height,pages,0,
        info.bytes_per_line,info.bytes_per_frame,{planes[0],planes[1],planes[2]},site_usable};
    return 0;
}
static int sync_plane(void *dev, unsigned slot, const gfx_damage_t *damage)
{
    /* fb_dpu_pan_display calls fb_dpu_clean_memory_layer before handing
     * the descriptor to hardware. Full clean is fused with commit. */
    (void)damage;
    return dev == display && slot < pages ? 0 : -1;
}
static int commit(void *dev, unsigned slot) {return fb_pan_display(dev,slot);}
static bool count(void *dev, uint32_t *v) {(void)dev;return read_scan_count(v);}
static gfx_scan_proof_t proof(void *dev, unsigned slot, bool enabled)
{(void)dev;return prove_scan((int)slot,enabled);}
static int drain(void *dev) {return fb_disable(dev);}
static uint32_t timer(void *dev) {(void)dev;return now_us();}
static void delay(void *dev) {(void)dev;os_msleep(1U);}
static void lock(void *dev) {(void)dev;os_mutex_lock(&display_lock);}
static void unlock(void *dev) {(void)dev;os_mutex_unlock(&display_lock);}
static const gfx_display_ops_t ops = {geometry,sync_plane,commit,count,proof,drain,timer,delay,lock,unlock};
static void presenter(void *arg)
{
    for (;;) {
        if (__atomic_load_n(&suspended,__ATOMIC_ACQUIRE) || gfx_swapchain_pump(arg)!=1)
            os_msleep(1U);
    }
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

    pages = planes[2] ? 3 : 2;
    site_usable = init_spans();
    if (gfx_swapchain_open(&panel,&ops,display,pages==3)) {
        display = NULL;
        planes[2] = NULL;
        return -1;
    }
    if (pages==3 && !os_thread_create("gfx565_present",6144,presenter,&panel)) {
        pages = panel.pipeline.buffers = panel.info.pages = 2;
        panel.pipeline.async = false;
        panel.info.supports_proof = site_usable = init_spans();
    }
    return 0;
}

gfx_swapchain_t *gfx_panel_chain(void) {return &panel;}

bool gfx_panel_suspended(void)
{
    return __atomic_load_n(&suspended, __ATOMIC_ACQUIRE);
}

/* The application serializes the producer. A presenter only holds a
 * submission outside the mutex while presenting>=0. Park it under lock. */
int gfx_panel_suspend(void)
{
    bool enabled;
    const bool parked = gfx_panel_suspended();
    if (!parked && gfx_swapchain_wait_idle(&panel)) return -1;
    lock(display);
    if (panel.pipeline.drawing >= 0) {
        unlock(display);
        return -1;
    }
    /* A retry after a failed resume may already be off. Never clear a
     * previous suspension until a new front has been established. */
    int rc = IM_OK;
    if (parked) rc = fb_is_enabled(display, &enabled);
    if (rc == IM_OK && (!parked || enabled)) {
        rc = drain(display);
        /* SDK cleanup can fail after it has cleared is_enabled. Only a
         * confirmed live controller may retain an active producer. */
        if (rc && fb_is_enabled(display, &enabled) == IM_OK && enabled) {
            unlock(display);
            return rc;
        }
    }
    panel.pipeline.failed = true;
    __atomic_store_n(&suspended, true, __ATOMIC_RELEASE);
    unlock(display);
    return rc;
}
int gfx_panel_resume(void)
{
    if (!gfx_panel_suspended()) return -1;
    lock(display);
    /* Re-establish a known front after controller restart. */
    int rc=commit(display,0);
    if (!rc) {
        panel.pipeline.front=0;
        panel.pipeline.failed=false;
        for (unsigned i=0;i<pages;++i) panel.contents[i].background=NULL;
        __atomic_store_n(&suspended,false,__ATOMIC_RELEASE);
    }
    unlock(display);
    return rc;
}

static gfx_surface_t convert(const graphics565_surface_t *s)
{
    if (!s || s->pixel_count > SIZE_MAX/2 || s->stride > UINT32_MAX/2)
        return (gfx_surface_t){0};
    return (gfx_surface_t){GFX_FMT_RGB565,s->width,s->height,{{s->pixels,2*s->pixel_count,2*s->stride}}};
}
int graphics565_swapchain_acquire(graphics565_surface_t *out)
{
    gfx_surface_t s;
    if (!out) return -1;
    *out = (graphics565_surface_t){0};
    int rc=gfx_swapchain_acquire(&panel,&s);
    if (!rc) *out=(graphics565_surface_t){s.planes[0].data,s.planes[0].bytes/2,s.width,s.height,
                                        (uint32_t)(s.planes[0].stride/2)};
    return rc;
}
int graphics565_swapchain_restore_background(const graphics565_surface_t *s,uint32_t gen,size_t *n)
{gfx_surface_t bg=convert(s);return gfx_swapchain_restore(&panel,&bg,gen,n);}
int graphics565_swapchain_copy_front(const graphics565_surface_t *s,uint32_t step)
{gfx_surface_t dest=convert(s);return gfx_swapchain_copy_front(&panel,&dest,step);}
void graphics565_swapchain_discard(void) {gfx_swapchain_discard(&panel);}
uint32_t graphics565_swapchain_stride(void) {return info.bytes_per_line/2;}
int graphics565_swapchain_present(uint32_t us) {return gfx_swapchain_present(&panel,us,NULL);}
int graphics565_swapchain_present_damage(uint32_t us,const graphics565_damage_t *r)
{return gfx_swapchain_present(&panel,us,r);}
int graphics565_swapchain_wait_idle(void) {return gfx_swapchain_wait_idle(&panel);}
int graphics565_swapchain_set_async(bool b) {return gfx_swapchain_set_async(&panel,b);}
int graphics565_swapchain_set_site(bool b) {return gfx_swapchain_set_proof(&panel,b);}
unsigned graphics565_swapchain_measure(graphics565_swapchain_state_t *s,uint32_t first,
                                       uint32_t *draws,uint32_t *pans,unsigned cap)
{return gfx_swapchain_measure(&panel,s,first,draws,pans,cap);}
unsigned graphics565_swapchain_observe(unsigned mask,graphics565_swapchain_observe_t *s)
{return gfx_swapchain_observe(&panel,mask,s);}
