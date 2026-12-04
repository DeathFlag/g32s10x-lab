#include "rt_worker.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__riscv)
#define RT_ON_BOARD 1
#include "im_cache.h"
#include "im_log.h"
#include "im_shell.h"
#include "im_time.h"
#include "os/os.h"
#include "FreeRTOS.h"
#include "portable.h"
#include "usb_display_hub.h"
#else
#define RT_ON_BOARD 0
#endif

#define RT_MAX_PIXELS        (RT_STRESS_W_MAX * RT_STRESS_H_MAX)
#define RT_SETTLE_DELAY_MS   80U
#define RT_LAT_RING          64U
#define RT_WORKER_STACK_B    24576U

typedef struct {
    rt_scene_t pose;
    uint16_t *rgb565;
    int width;
    int height;
    uint32_t version;
    uint32_t spp;
    uint32_t serial;             /* unique id for each actually committed frame */
    uint32_t event_id;           /* touch event bound to this frame, 0 = none */
    uint64_t event_us;           /* touch timestamp bound to this frame */
    bool is_preview;
    bool saver_rgb;
    bool has_event;
    bool valid;
} rt_frame_slot_t;

typedef struct {
    /* Owned PSRAM allocations */
    float *accum_rgb;            /* RT_MAX_PIXELS * 3 floats (~900 KiB) */
    uint16_t *fb_mem[2];         /* Each slot holds four panel dither phases for stills. */
    rt_frame_slot_t slots[2];
    int pub_idx;                 /* index currently safe for UI to read */
    int ui_hold_idx;             /* slot pinned by the UI reader, or -1 */

    /* Mutable scene state (protected by lock) */
    rt_scene_t scene, saved_scene, displayed_pose, held_pose;
    rt_play_t play, saved_play;
    uint64_t grab_time;
    uint32_t play_revision, geometry_revision, last_physics_us, physics_us;
    bool saved_pause, displayed_valid;
    uint32_t version, motion_epoch, lighting_version;
    bool match_resolution;
    bool dragging;
    bool paused;
    bool use_aie;
    bool perf_visible;
    rt_tool_mode_t tool;
    int preview_w, preview_h;
    int fine_w, fine_h;
    int tile_size;
    uint32_t max_spp;
    uint32_t last_edit_ms;
    uint64_t pending_event_us;
    uint32_t pending_event_id;
    bool has_pending_event;
    bool ui_dirty;
    bool frame_dirty;
    bool started;
    bool stop_req;

    /* Render state & metrics */
    rt_render_state_t state;
    uint64_t start_us;
    uint32_t boot_to_first_ms;
    bool first_frame_presented;

    uint32_t last_render_us;
    uint32_t last_saver_detail_us;
    uint32_t last_intersect_us;
    uint32_t last_shade_us;
    uint32_t last_tonemap_us;
    uint32_t last_blit_us;
    uint32_t last_present_us;
    rt_ray_counts_t last_rays;

    uint32_t preview_frames;
    uint32_t refine_passes;
    uint32_t cancel_count;
    uint32_t mixed_frames;
    uint32_t heap_min_free;

    /* Percentile rings for drag frame time and event-to-submit latency */
    uint32_t drag_us_ring[RT_LAT_RING];
    uint32_t drag_us_count;
    uint32_t drag_us_head;

    uint32_t ev_us_ring[RT_LAT_RING];
    uint32_t ev_us_count;
    uint32_t ev_us_head;

    /* Snapshot bound to the slot held by the UI at lock_frame() time and
     * consumed separately by record_present() after the display return. */
    bool held_valid;
    bool held_preview;
    int held_width, held_height;
    uint32_t held_serial;
    uint32_t held_version;
    uint32_t held_spp;
    uint64_t held_event_us;
    uint32_t held_event_id;
    bool held_has_event;

    uint32_t next_frame_serial;
    uint32_t next_event_id;

    /* One-shot present accounting guards */
    uint32_t last_present_serial;
    bool last_present_serial_valid;
    uint32_t last_present_spp;
    uint32_t last_present_version;
    bool last_present_version_valid;
    uint32_t last_counted_event_id;

    uint32_t presented_frames;
    uint32_t presented_samples;
    uint32_t present_monotonic_errors;

#if RT_ON_BOARD
    thread_ptr_t thread;
    semaphore_t wake_sem;
    rt_floor_view_buffer_t *floor_view_buffer;
    bool sem_ready;
    volatile bool reader_busy;
#endif
} rt_worker_ctx_t;

static rt_worker_ctx_t g_rt;

#if RT_ON_BOARD
/* Captured by the display return, so a repeated compose of the same slot
 * or a canceled render never counts as a delivered movement frame. */
static struct {
    bool active;
    int w, h;
    uint32_t frames, wrong_size, last_us, max_gap;
    uint32_t gaps[RT_LAT_RING], gap_n, gap_head;
    uint32_t ages[RT_LAT_RING], age_n, age_head;
} motion_probe;

#define RT_FAST_DRAG_W 120
#define RT_FAST_DRAG_H 214
#define RT_SCAN_MIN_US 19500U
#define RT_SCAN_MAX_US 21700U
/* Begin the next ray pass just before scan-end. With the measured render and
 * scaling times, this avoids their PSRAM traffic colliding and leaves a new
 * frame ready for the following display cycle. */
#define RT_SCAN_RENDER_LEAD_US   28400
#define RT_SCAN_LEAD_STEP_US     1900
#define RT_SCAN_LATE_PREVIEW_US  47000U
#define RT_SCAN_START_GRACE_US   2200

static struct {
    bool active;
    uint32_t start_us, first_us, last_us, max_gap_us, frames;
} refine_probe;

static volatile uint32_t scan_end_us;
static volatile uint32_t scan_period_us;
static uint32_t scan_feedback_epoch;
static unsigned scan_late_previews;
static unsigned scan_lead_steps;

void fb_dpu_on_scan_end(uint32_t stamp_us)
{
    uint32_t period = stamp_us - scan_end_us;
    scan_end_us = stamp_us;
    scan_period_us = period >= RT_SCAN_MIN_US && period <= RT_SCAN_MAX_US ? period : 0U;
}
#endif

static inline uint32_t now_ms(void)
{
#if RT_ON_BOARD
    return sys_time_get_ms();
#else
    return 0U;
#endif
}

static inline uint64_t now_us(void)
{
#if RT_ON_BOARD
    return sys_time_get_us();
#else
    return 0U;
#endif
}

static inline void rt_lock(void)
{
#if RT_ON_BOARD
    os_enter_critical();
#endif
}

static inline void rt_unlock(void)
{
#if RT_ON_BOARD
    os_exit_critical();
#endif
}

static inline void rt_wake(void)
{
#if RT_ON_BOARD
    if (g_rt.sem_ready) {
        os_semaphore_post(&g_rt.wake_sem);
    }
#endif
}

/* Called with rt_lock held. 0 is reserved for "no event". */
static uint32_t alloc_event_id_locked(void)
{
    g_rt.next_event_id++;
    if (g_rt.next_event_id == 0U) {
        g_rt.next_event_id = 1U;
    }
    return g_rt.next_event_id;
}

/* Called with rt_lock held. 0 is reserved for an invalid/uncommitted slot. */
static uint32_t alloc_frame_serial_locked(void)
{
    g_rt.next_frame_serial++;
    if (g_rt.next_frame_serial == 0U) {
        g_rt.next_frame_serial = 1U;
    }
    return g_rt.next_frame_serial;
}

/* Called with rt_lock held. Copies the event/version identity of the slot the
 * UI is about to read so the later display return does not depend on mutable
 * global pending-event state. */
static void bind_held_slot_locked(int idx)
{
    const rt_frame_slot_t *slot = &g_rt.slots[idx];
    g_rt.held_valid = slot->valid;
    g_rt.held_preview = slot->is_preview;
    g_rt.held_width = slot->width; g_rt.held_height = slot->height;
    g_rt.held_serial = slot->serial;
    g_rt.held_version = slot->version;
    g_rt.held_spp = slot->spp;
    g_rt.held_event_us = slot->event_us;
    g_rt.held_event_id = slot->event_id;
    g_rt.held_has_event = slot->valid && slot->has_event && slot->event_id != 0U;
}

static void record_ring(uint32_t *ring, uint32_t *count, uint32_t *head, uint32_t val)
{
    ring[*head] = val;
    *head = (*head + 1U) % RT_LAT_RING;
    if (*count < RT_LAT_RING) {
        (*count)++;
    }
}

static void compute_p50_p95(const uint32_t *ring, uint32_t count,
                            uint32_t *p50_out, uint32_t *p95_out)
{
    if (count == 0U) {
        *p50_out = 0U;
        *p95_out = 0U;
        return;
    }
    uint32_t tmp[RT_LAT_RING];
    if (count > RT_LAT_RING) count = RT_LAT_RING;
    memcpy(tmp, ring, count * sizeof(uint32_t));
    /* Insertion sort (N <= 64, ultra fast) */
    for (uint32_t i = 1; i < count; i++) {
        uint32_t v = tmp[i];
        uint32_t j = i;
        while (j > 0U && tmp[j - 1U] > v) {
            tmp[j] = tmp[j - 1U];
            j--;
        }
        tmp[j] = v;
    }
    uint32_t i50 = (count - 1U) / 2U;
    uint32_t i95 = ((count - 1U) * 95U + 50U) / 100U;
    if (i95 >= count) i95 = count - 1U;
    *p50_out = tmp[i50];
    *p95_out = tmp[i95];
}

static void init_defaults_unlocked(void)
{
    rt_scene_init_default(&g_rt.scene);
    rt_play_init(&g_rt.play);
    g_rt.version = 1U;
    g_rt.dragging = false;
    g_rt.paused = false;
    g_rt.use_aie = rt_core_has_aie();
    g_rt.perf_visible = false;
    g_rt.tool = RT_TOOL_CAMERA;
    /* Fullscreen 9:16 portrait defaults matching 480x854 display (exact 5x / 4x scale). */
    g_rt.match_resolution = true;
    g_rt.preview_w = RT_PORTRAIT_PREV_W_HI;
    g_rt.preview_h = RT_PORTRAIT_PREV_H_HI;
    g_rt.fine_w = RT_PORTRAIT_FINE_W_DEF;
    g_rt.fine_h = RT_PORTRAIT_FINE_H_DEF;
    g_rt.tile_size = 0;                  /* automatic motion tile size */
    g_rt.max_spp = RT_DEFAULT_MAX_SPP;
    g_rt.last_edit_ms = now_ms();
    g_rt.has_pending_event = false;
    g_rt.pending_event_us = 0U;
    g_rt.pending_event_id = 0U;
    g_rt.ui_dirty = true;
    g_rt.frame_dirty = false;
    g_rt.state = RT_STATE_PREVIEW;
    g_rt.ui_hold_idx = -1;
    g_rt.held_valid = false;
    g_rt.held_has_event = false;
    g_rt.last_present_serial_valid = false;
    g_rt.last_present_version_valid = false;
    g_rt.last_counted_event_id = 0U;
}

static bool ensure_buffers(void)
{
    if (g_rt.accum_rgb && g_rt.fb_mem[0] && g_rt.fb_mem[1]) {
        return true;
    }
    size_t acc_bytes = (size_t)RT_MAX_PIXELS * 3U * sizeof(float);
    size_t fb_bytes  = (size_t)RT_MAX_PIXELS * RT_PANEL_PHASES * sizeof(uint16_t);
#if RT_ON_BOARD
    g_rt.accum_rgb = (float *)sys_cache_aligned_malloc((uint32_t)acc_bytes);
    g_rt.fb_mem[0] = (uint16_t *)sys_cache_aligned_malloc((uint32_t)fb_bytes);
    g_rt.fb_mem[1] = (uint16_t *)sys_cache_aligned_malloc((uint32_t)fb_bytes);
#else
    g_rt.accum_rgb = (float *)calloc(1, acc_bytes);
    g_rt.fb_mem[0] = (uint16_t *)calloc(1, fb_bytes);
    g_rt.fb_mem[1] = (uint16_t *)calloc(1, fb_bytes);
#endif
    if (!g_rt.accum_rgb || !g_rt.fb_mem[0] || !g_rt.fb_mem[1]) {
        return false;
    }
#if RT_ON_BOARD
    if (rt_core_has_aie()) {
        g_rt.floor_view_buffer = sys_cache_aligned_malloc(sizeof(rt_floor_view_buffer_t));
    }
#endif
    g_rt.slots[0].rgb565 = g_rt.fb_mem[0];
    g_rt.slots[1].rgb565 = g_rt.fb_mem[1];
    g_rt.slots[0].valid = false;
    g_rt.slots[1].valid = false;
    g_rt.pub_idx = 0;
    return true;
}

#if RT_ON_BOARD
/* During one continuous gesture, finish the snapshot already in flight.
 * The next frame takes the newest pose. Release, scene and mode changes
 * invalidate the gesture token; a refine pass always needs an exact version. */
static bool valid_frame_locked(uint32_t ver, bool motion, uint32_t epoch)
{
    return !g_rt.stop_req && (ver == g_rt.version ||
           (motion && g_rt.dragging && epoch == g_rt.motion_epoch));
}

/* Render consecutive samples per tile, checking version at tile boundaries.
 * Returns true if completed cleanly without cancellation. */
static uint32_t saver_outline[RT_COVERAGE_WORDS(RT_MAX_PIXELS)];
static rt_saver_shadow_band_t saver_shadow_band;

static bool render_frame_samples(rt_prepared_scene_t *ps,
                             uint32_t job_version, uint32_t epoch,
                             uint32_t sample_idx,
                             uint32_t samples,
                             bool final_batch,
                             bool is_preview,
                             bool saver,
                             bool use_aie,
                             int tile_sz,
                             bool write_rgb565,
                             uint16_t *dst_rgb565,
                             rt_ray_counts_t *counts_out,
                             uint32_t *total_us_out, uint32_t *detail_us_out)
{
    const int W = ps->width;
    const int H = ps->height;
    if (tile_sz < 8) tile_sz = 8;
    if (tile_sz > 64) tile_sz = 64;

    uint64_t t0 = now_us();
    rt_ray_counts_t counts = {0};

    for (int ty = 0; ty < H; ty += tile_sz) {
        int y1 = (ty + tile_sz < H) ? (ty + tile_sz) : H;
        ps->saver_shadow_scanlines = saver && use_aie && !(tile_sz & 3) &&
            rt_prepare_saver_shadow_band(ps,ty,y1,&saver_shadow_band) ? &saver_shadow_band : NULL;
        for (int tx = 0; tx < W; tx += tile_sz) {
            /* Tile-boundary cancellation check */
            rt_lock();
            bool valid = valid_frame_locked(job_version, is_preview, epoch);
            rt_unlock();
            if (!valid) {
                ps->saver_shadow_scanlines = NULL;
                rt_lock();
                g_rt.cancel_count++;
                rt_unlock();
                return false;
            }

            int x1 = (tx + tile_sz < W) ? (tx + tile_sz) : W;
            rt_tile_job_t job = {
                .x0 = tx, .y0 = ty, .x1 = x1, .y1 = y1,
                .sample_idx = sample_idx,
                .total_samples = sample_idx + 1U,
                .area_light_sample = !is_preview,
                .subpixel_jitter = !is_preview,
                .use_aie = use_aie,
                .write_rgb565 = write_rgb565 && is_preview,
                .fuse_preview_rgb565 = is_preview
            };
            if (is_preview) {
                rt_render_tile(ps, &job, NULL, dst_rgb565, &counts, NULL, NULL, NULL);
            } else {
                /* A tile's samples accumulate in the original FP32 order.
                 * Only the last sample contributes to the published phases
                 * and the one-sample ray counters. */
                rt_render_refine_tile_batch(ps, &job, samples, final_batch, g_rt.accum_rgb,
                                            write_rgb565 ? dst_rgb565 : NULL, &counts);
            }
        }
        if (ps->motion && !saver) {
            /* Each silhouette is intersected once per row across the band. */
            const rt_tile_job_t band = {
                .x0 = 0, .x1 = W, .y0 = ty, .y1 = y1, .use_aie = use_aie
            };
            rt_antialias_motion(ps, &band, dst_rgb565, &counts);
        }
    }

    ps->saver_shadow_scanlines = NULL;
    if (saver) {
        const uint32_t t_detail = (uint32_t)now_us();
        const rt_tile_job_t full = {.x1=W,.y1=H,.use_aie=use_aie};
        rt_antialias_saver(ps,&full,dst_rgb565,&counts,saver_outline);
        *detail_us_out = (uint32_t)now_us()-t_detail;
    }

    uint32_t dt = (uint32_t)(now_us() - t0);
    *counts_out = counts;
    *total_us_out = dt;
    return true;
}

/* Pick the slot that is not visible to the UI and not currently pinned by it. */
static int acquire_back_slot(void)
{
    for (;;) {
        rt_lock();
        if (g_rt.stop_req) {
            rt_unlock();
            return -1;
        }
        int back = 1 - g_rt.pub_idx;
        bool held = g_rt.reader_busy && g_rt.ui_hold_idx == back;
        rt_unlock();
        if (!held) {
            return back;
        }
        /* The UI is still reading the slot we need; let it finish before
         * rendering into it, then re-evaluate pub_idx. */
        os_msleep(1U);
    }
}

/* Commit a completed pass. All slot metadata is written under rt_lock only
 * after the frame has been revalidated at the final commit point. */
static bool publish_back_slot(const rt_scene_t *pose, int back_idx, int w, int h, uint32_t ver, uint32_t epoch, uint32_t spp,
                              bool is_preview, bool saver_rgb, uint32_t render_us, const rt_ray_counts_t *counts,
                              bool had_event, uint64_t ev_us, uint32_t ev_id)
{
    for (;;) {
        rt_lock();
        if (g_rt.stop_req) {
            rt_unlock();
            return false;
        }
        if (!valid_frame_locked(ver, is_preview, epoch)) {
            /* The scene moved on while this pass was rendering/waiting. */
            g_rt.cancel_count++;
            rt_unlock();
            return false;
        }
        if (!g_rt.reader_busy || g_rt.ui_hold_idx != back_idx) {
            break;
        }
        /* Wait outside the critical section, then validate again above. */
        rt_unlock();
        os_msleep(1U);
    }

    /* Still holding rt_lock: final commit. */
    rt_frame_slot_t *slot = &g_rt.slots[back_idx];
    slot->pose = *pose;
    slot->width = w;
    slot->height = h;
    slot->version = ver;
    slot->spp = spp;
    slot->is_preview = is_preview;
    slot->saver_rgb = saver_rgb;

    slot->event_us = 0U;
    slot->event_id = 0U;
    slot->has_event = false;
    if (had_event && ev_id != 0U) {
        slot->event_us = ev_us;
        slot->event_id = ev_id;
        slot->has_event = true;
    } else {
        /* Carry an uncounted event forward when a newer frame of the same
         * version supersedes the slot that carried it. */
        const rt_frame_slot_t *prev = &g_rt.slots[1 - back_idx];
        if (prev->valid && prev->version == ver && prev->has_event &&
            prev->event_id != 0U && prev->event_id != g_rt.last_counted_event_id) {
            slot->event_us = prev->event_us;
            slot->event_id = prev->event_id;
            slot->has_event = true;
        }
    }

    slot->serial = alloc_frame_serial_locked();
    slot->valid = true;

    g_rt.pub_idx = back_idx;
    g_rt.last_render_us = render_us;
    g_rt.last_rays = *counts;
    if (is_preview) {
        g_rt.preview_frames++;
        record_ring(g_rt.drag_us_ring, &g_rt.drag_us_count, &g_rt.drag_us_head, render_us);
    }
    g_rt.frame_dirty = true;
    g_rt.ui_dirty = true;
    rt_unlock();
    return true;
}

static void update_pose_locked(uint64_t event_us);

/* Integrate off-lock. A gesture arriving during the solve wins. */
static void advance_simulation(void)
{
    uint32_t now = (uint32_t)now_us();
    rt_lock();
    if (g_rt.paused || !(g_rt.play.awake || g_rt.play.saver)) {
        g_rt.last_physics_us = now;
        rt_unlock();
        return;
    }
    uint32_t elapsed = now - g_rt.last_physics_us;
    if (elapsed < 16000U) { rt_unlock(); return; }
    uint32_t revision = g_rt.play_revision, version = g_rt.version;
    rt_scene_t scene = g_rt.scene;
    rt_play_t play = g_rt.play;
    rt_unlock();

    uint32_t start = (uint32_t)now_us();
    bool moved = rt_play_advance(&scene,&play,elapsed);
    uint32_t elapsed_compute = (uint32_t)now_us() - start;
    rt_lock();
    if (revision == g_rt.play_revision && version == g_rt.version && !g_rt.paused) {
        g_rt.scene = scene;
        g_rt.play = play;
        g_rt.last_physics_us = now;
        g_rt.physics_us = elapsed_compute;
        if (moved) {
            ++g_rt.geometry_revision;
            ++g_rt.lighting_version;
            update_pose_locked(0);
        }
    }
    rt_unlock();
}

static void rt_worker_thread(void *arg)
{
    (void)arg;
    rt_prepared_scene_t ps;
    static rt_floor_cache_t floor_cache;
    uint32_t cached_lighting = UINT32_MAX;
    uint32_t view_epoch = 0, view_geometry = 0;
    int view_width = 0, view_height = 0;
    bool view_ready = false;
    rt_camera_t view_camera = {0};
    rt_floor_view_buffer_t *view_buffer = g_rt.floor_view_buffer;
    rt_floor_view_t view = {
        .packets = view_buffer ? view_buffer->packets : NULL,
        .valid = view_buffer ? view_buffer->valid : NULL
    };
    uint32_t rendered_preview_ver = 0U;
    uint32_t refine_ver = 0U;
    uint32_t refine_spp = 0U;
    uint32_t refine_sample_us = 0U;
    uint32_t last_publish_ms = 0U;
    uint32_t drag_epoch = 0U;
    unsigned drag_frames = 0U;

    IM_LOGI("handheld_rt: worker up (aie=%d)", rt_core_has_aie() ? 1 : 0);

    while (!g_rt.stop_req) {
        advance_simulation();
        rt_scene_t snap;
        uint32_t ver, epoch, lighting, last_edit, max_spp, ev_id;
        bool camera, dynamic, fixed_view, saver;
        uint32_t geometry;
        bool dragging, paused, use_aie, had_ev;
        uint64_t ev_us;
        int pw, ph, fw, fh, tsz;

        rt_lock();
        const uint32_t edge = scan_end_us;
        const uint32_t period = scan_period_us;
        const int32_t lead = RT_SCAN_RENDER_LEAD_US +
            (scan_feedback_epoch == g_rt.motion_epoch ?
             (int32_t)scan_lead_steps * RT_SCAN_LEAD_STEP_US : 0);
        if (drag_epoch != g_rt.motion_epoch) {
            drag_epoch = g_rt.motion_epoch;
            drag_frames = 0U;
        }
        bool pace = drag_frames >= 2U && period && g_rt.dragging && !g_rt.paused &&
                    g_rt.version != rendered_preview_ver && g_rt.tool == RT_TOOL_CAMERA &&
                    g_rt.use_aie && g_rt.match_resolution &&
                    g_rt.fine_w == RT_FAST_DRAG_W && g_rt.fine_h == RT_FAST_DRAG_H;
        rt_unlock();
        if (pace) {
            uint32_t age = (uint32_t)now_us() - edge;
            if (age <= period + 1400U) {
                int32_t wait = (int32_t)period - (int32_t)age - lead;
                /* Allow one scan to acquire phase after the first two
                 * previews. Once locked, the wait is only a few ms. */
                while (wait < -RT_SCAN_START_GRACE_US) wait += (int32_t)period;
                if (wait > 1200) os_msleep((uint32_t)wait / 1000U);
            }
        }
        rt_lock();
        /* Sample input after waking so the preview uses the latest pose. */
        snap = g_rt.scene;
        ver = g_rt.version;
        epoch = g_rt.motion_epoch;
        lighting = g_rt.lighting_version;
        saver = g_rt.play.saver;
        dynamic = !g_rt.paused && (g_rt.play.awake || saver);
        camera = g_rt.tool == RT_TOOL_CAMERA && !dynamic;
        fixed_view = g_rt.tool == RT_TOOL_LIGHT && !dynamic;
        geometry = g_rt.geometry_revision;
        dragging = g_rt.dragging;
        paused = g_rt.paused;
        use_aie = g_rt.use_aie;
        fw = g_rt.fine_w; fh = g_rt.fine_h;
        pw = (saver || g_rt.match_resolution) ? fw : g_rt.preview_w;
        ph = (saver || g_rt.match_resolution) ? fh : g_rt.preview_h;
        tsz = g_rt.tile_size;
        max_spp = g_rt.max_spp;
        last_edit = g_rt.last_edit_ms;
        had_ev = g_rt.has_pending_event;
        ev_us = g_rt.pending_event_us;
        ev_id = g_rt.pending_event_id;
        if (had_ev && ver != rendered_preview_ver) {
            g_rt.has_pending_event = false;
        }
        rt_unlock();

        /* 1. Always render fresh preview immediately when scene version changes */
        if (ver != rendered_preview_ver) {
            rt_lock();
            g_rt.state = paused ? RT_STATE_PAUSED : RT_STATE_PREVIEW;
            rt_unlock();

            rt_scene_prepare(&snap, pw, ph, &ps);
            ps.motion = true;
            ps.saver_fast = saver;
            ps.saver_rgb = saver;
            ps.saver_reflect_aie = saver && use_aie;
            if (dynamic && (use_aie || saver)) rt_prepare_refine_visibility(&ps);
            if (camera) {
                if (cached_lighting != lighting) {
                    rt_prepare_floor_cache(&ps, &floor_cache);
                    cached_lighting = lighting;
                }
                ps.floor_cache = &floor_cache;
            } else if (fixed_view && dragging && use_aie && view_buffer &&
                       pw >= RT_PORTRAIT_FINE_W_FAST && pw <= RT_PORTRAIT_FINE_W_MAX &&
                       ph <= RT_PORTRAIT_FINE_H_MAX && !(pw & 3)) {
                view.fill = !view_ready || view_epoch != epoch || view_geometry != geometry ||
                            view_width != pw || view_height != ph ||
                            memcmp(&view_camera,&snap.cam,sizeof(view_camera)) != 0;
                if (view.fill) {
                    view_ready = false;
                    memset(view.valid,0,sizeof(view_buffer->valid));
                }
                rt_prepare_floor_view_shadows(&ps, &view);
                ps.floor_view = &view;
            }
            int back = acquire_back_slot();
            if (back < 0) {
                break;
            }
            rt_ray_counts_t counts;
            uint32_t dt_us = 0U, detail_us = 0U;
            int preview_tile = tsz ? tsz : 16;
            if (!tsz && use_aie && (dynamic || (dragging && (camera || ps.floor_view)))) {
                preview_tile = pw >= RT_PORTRAIT_FINE_W_MAX ? 48 : 32;
            }
            if (render_frame_samples(&ps, ver, epoch, 0U, 1U, true, true, saver, use_aie, preview_tile, true,
                                 g_rt.slots[back].rgb565, &counts, &dt_us, &detail_us)) {
                rt_lock(); g_rt.last_saver_detail_us = detail_us; rt_unlock();
                if (ps.floor_view && view.fill) {
                    view_epoch = epoch;
                    view_geometry = geometry;
                    view_width = pw;
                    view_height = ph;
                    view_camera = snap.cam;
                    view_ready = true;
                }
                if (publish_back_slot(&snap, back, pw, ph, ver, epoch, 1U, true, ps.saver_rgb, dt_us, &counts,
                                      had_ev, ev_us, ev_id)) {
                    rendered_preview_ver = ver;
                    if (dragging && epoch == drag_epoch && drag_frames < 2U) drag_frames++;
                    refine_ver = 0U;
                    refine_spp = 0U;
                    last_publish_ms = now_ms();
                }
            }
            continue;
        }

        /* 2. If dragging or paused, sleep until next touch or state change */
        if (dragging || paused || dynamic) {
            rt_lock();
            if (g_rt.paused) g_rt.state = RT_STATE_PAUSED;
            rt_unlock();
            (void)os_semaphore_wait_timeout(&g_rt.wake_sem, dynamic ? 8U : 30U);
            continue;
        }

        /* 3. Wait brief settle delay after release before starting fine accumulation */
        uint32_t since_edit = (uint32_t)(now_ms() - last_edit);
        if (refine_ver != ver && since_edit < RT_SETTLE_DELAY_MS) {
            uint32_t wait = RT_SETTLE_DELAY_MS - since_edit;
            if (wait > 20U) wait = 20U;
            (void)os_semaphore_wait_timeout(&g_rt.wake_sem, wait);
            continue;
        }

        /* 4. Progressive fine accumulation 1..max_spp */
        if (refine_ver != ver) {
            rt_scene_prepare(&snap, fw, fh, &ps);
            if (use_aie) rt_prepare_refine_visibility(&ps);
            refine_ver = ver;
            refine_spp = 0U;
            refine_sample_us = 0U;
            rt_lock();
            g_rt.state = RT_STATE_REFINE;
            g_rt.ui_dirty = true;
            rt_unlock();
        }

        if (refine_spp < max_spp) {
            /* Keep the cancellation window bounded to small tiles. */
            bool batch = use_aie && tsz <= 16;
            uint32_t remaining = max_spp - refine_spp;
            uint32_t samples = 1U;
            bool should_pub = remaining == 1U || refine_spp == 3U ||
                (refine_spp > 3U && (uint32_t)(now_ms() - last_publish_ms) >= 80U);
            if (batch) {
                /* First publish at four samples. Then choose a batch near
                 * 85 ms based on the latest measured per-sample cost. */
                if (refine_spp < 4U) {
                    samples = 4U - refine_spp;
                } else if (refine_sample_us) {
                    samples = (85000U + refine_sample_us / 2U) / refine_sample_us;
                }
                if (samples == 0U) samples = 1U;
                if (samples > 4U) samples = 4U;
                if (samples > remaining) samples = remaining;
                should_pub = true;
            }
            int back = -1;
            if (should_pub) {
                back = acquire_back_slot();
                if (back < 0) break;
            }
            rt_ray_counts_t counts;
            uint32_t dt_us = 0U;
            if (render_frame_samples(&ps, ver, epoch, refine_spp, samples,
                                 refine_spp + samples >= max_spp,
                                 false, false, use_aie, tsz ? tsz : 16, should_pub,
                                 should_pub ? g_rt.slots[back].rgb565 : NULL, &counts, &dt_us, NULL)) {
                uint32_t sample_us = dt_us / samples;
                refine_sample_us = refine_sample_us ? (refine_sample_us + sample_us) / 2U : sample_us;
                rt_lock();
                if (!valid_frame_locked(ver, false, epoch)) {
                    ++g_rt.cancel_count;
                    rt_unlock();
                    continue;
                }
                refine_spp += samples;
                g_rt.last_render_us = sample_us;
                g_rt.last_rays = counts;
                g_rt.refine_passes += samples;
                rt_unlock();
                if (should_pub) {
                    if (publish_back_slot(&snap, back, fw, fh, ver, epoch, refine_spp, false, false, sample_us,
                                          &counts, false, 0U, 0U)) {
                        last_publish_ms = now_ms();
                    }
                }
                if (refine_spp >= max_spp) {
                    rt_lock();
                    if (g_rt.version == ver && !g_rt.paused) {
                        g_rt.state = RT_STATE_DONE;
                        g_rt.ui_dirty = true;
                    }
                    rt_unlock();
                }
            }
            continue;
        }

        /* 5. Completed max_spp: idle deeply on semaphore until user interacts */
        (void)os_semaphore_wait_timeout(&g_rt.wake_sem, 100U);
    }

    IM_LOGI("handheld_rt: worker exit");
}
#endif /* RT_ON_BOARD */

void rt_worker_start(void)
{
    rt_core_init();
    if (g_rt.started) {
        return;
    }
    memset(&g_rt, 0, sizeof(g_rt));
    g_rt.start_us = now_us();
    init_defaults_unlocked();
    if (!ensure_buffers()) {
        return;
    }
    g_rt.started = true;
    g_rt.stop_req = false;

#if RT_ON_BOARD
    g_rt.sem_ready = (os_semaphore_init(&g_rt.wake_sem, 1U) == 0);
    g_rt.thread = os_thread_create("rt_worker", RT_WORKER_STACK_B, rt_worker_thread, NULL);
    if (g_rt.thread) {
        /* Run below touch/RX priority so touch and scanout stay silky smooth */
        os_thread_set_priority(g_rt.thread, OS_priority_low);
    }
#endif
}

void rt_worker_stop(void)
{
    if (!g_rt.started) {
        return;
    }
    rt_lock();
    g_rt.stop_req = true;
    rt_unlock();
    rt_wake();
#if RT_ON_BOARD
    if (g_rt.thread) {
        (void)os_thread_join(g_rt.thread, NULL);
        g_rt.thread = NULL;
    }
    if (g_rt.sem_ready) {
        os_semaphore_uninit(&g_rt.wake_sem);
        g_rt.sem_ready = false;
    }
    if (g_rt.floor_view_buffer) {
        sys_cache_free(g_rt.floor_view_buffer);
        g_rt.floor_view_buffer = NULL;
    }
    if (g_rt.accum_rgb) { sys_cache_free(g_rt.accum_rgb); g_rt.accum_rgb = NULL; }
    if (g_rt.fb_mem[0]) { sys_cache_free(g_rt.fb_mem[0]); g_rt.fb_mem[0] = NULL; }
    if (g_rt.fb_mem[1]) { sys_cache_free(g_rt.fb_mem[1]); g_rt.fb_mem[1] = NULL; }
#else
    free(g_rt.accum_rgb); g_rt.accum_rgb = NULL;
    free(g_rt.fb_mem[0]); g_rt.fb_mem[0] = NULL;
    free(g_rt.fb_mem[1]); g_rt.fb_mem[1] = NULL;
#endif
    g_rt.started = false;
}

static void update_pose_locked(uint64_t event_us)
{
    g_rt.version++;
    g_rt.last_edit_ms = now_ms();
    if (event_us > 0U) {
        g_rt.pending_event_us = event_us;
        g_rt.pending_event_id = alloc_event_id_locked();
        g_rt.has_pending_event = true;
    }
}

static void bump_scene_version_locked(uint64_t event_us)
{
    ++g_rt.motion_epoch;
    update_pose_locked(event_us);
    g_rt.ui_dirty = true;
}

rt_tool_mode_t rt_worker_tool(void)
{
    rt_lock();
    rt_tool_mode_t tool = g_rt.tool;
    rt_unlock();
    return tool;
}

void rt_worker_set_tool(rt_tool_mode_t tool)
{
    rt_lock();
    if (tool != g_rt.tool) ++g_rt.motion_epoch;
    g_rt.tool = tool;
    g_rt.ui_dirty = true;
    rt_unlock();
}

/* Pausing does not invalidate accumulation for an unchanged scene. */
static void set_pause_locked(bool paused)
{
    const rt_frame_slot_t *slot = &g_rt.slots[g_rt.pub_idx];
    bool finished = slot->valid && !slot->is_preview && slot->version == g_rt.version &&
                    slot->spp == g_rt.max_spp;
    g_rt.paused = paused;
    ++g_rt.play_revision;
    g_rt.last_physics_us = (uint32_t)now_us();
    g_rt.state = finished ? RT_STATE_DONE : RT_STATE_REFINE;
    if (paused) g_rt.state = RT_STATE_PAUSED;
    g_rt.ui_dirty = true;
}

void rt_worker_toggle_pause(void)
{
    rt_lock();
    set_pause_locked(!g_rt.paused);
    rt_unlock();
    rt_wake();
}

void rt_worker_set_paused(bool paused)
{
    rt_lock();
    set_pause_locked(paused);
    rt_unlock();
    rt_wake();
}

void rt_worker_select_scene(bool studio)
{
    rt_lock();
    ++g_rt.lighting_version;
    ++g_rt.geometry_revision;
    ++g_rt.play_revision;
    rt_play_init(&g_rt.play);
    g_rt.displayed_valid = false;
    if (studio) rt_scene_init_default(&g_rt.scene);
    else rt_scene_init_reference(&g_rt.scene);
    g_rt.paused = false;
    g_rt.dragging = false;
    bump_scene_version_locked(now_us());
    rt_unlock();
    rt_wake();
}

void rt_worker_reset(void)
{
    rt_worker_select_scene(true);
}

bool rt_worker_is_saver(void)
{
    rt_lock(); bool active = g_rt.play.saver; rt_unlock();
    return active;
}

void rt_worker_set_saver(bool enable)
{
    rt_lock();
    if (enable != g_rt.play.saver) {
        if (enable) {
            g_rt.saved_scene = g_rt.scene;
            g_rt.saved_play = g_rt.play;
            g_rt.saved_pause = g_rt.paused;
            g_rt.paused = false;
            rt_play_saver(&g_rt.scene,&g_rt.play,true);
        } else {
            g_rt.scene = g_rt.saved_scene;
            g_rt.play = g_rt.saved_play;
            g_rt.paused = g_rt.saved_pause;
        }
        g_rt.dragging = false;
        g_rt.last_physics_us = (uint32_t)now_us();
        ++g_rt.geometry_revision;
        ++g_rt.lighting_version;
        ++g_rt.play_revision;
        bump_scene_version_locked(0);
    }
    rt_unlock();
    rt_wake();
}

int rt_worker_add_ball(void)
{
    rt_lock();
    int i = rt_play_add(&g_rt.scene,&g_rt.play,NULL);
    if (i >= 0) {
        ++g_rt.geometry_revision;
        ++g_rt.lighting_version;
        ++g_rt.play_revision;
        g_rt.last_physics_us = (uint32_t)now_us();
        bump_scene_version_locked(now_us());
    }
    rt_unlock();
    rt_wake();
    return i;
}

void rt_worker_remove_ball(void)
{
    rt_lock();
    for (int i = RT_MAX_SPHERES-1; i >= 2; --i) {
        if (!g_rt.scene.spheres[i].enabled) continue;
        g_rt.scene.spheres[i].enabled = false;
        g_rt.play.held = -1;
        ++g_rt.geometry_revision;
        ++g_rt.lighting_version;
        ++g_rt.play_revision;
        bump_scene_version_locked(now_us());
        break;
    }
    rt_unlock();
    rt_wake();
}

void rt_worker_ball_down(int x, int y, uint64_t ev)
{
    rt_lock();
    rt_scene_t shown = g_rt.displayed_valid ? g_rt.displayed_pose : g_rt.scene;
    rt_play_t selection = g_rt.play;
    uint32_t epoch = g_rt.motion_epoch;
    rt_unlock();
    if (!rt_play_grab(&shown,&selection,x,y)) return;
    rt_lock();
    if (epoch == g_rt.motion_epoch && g_rt.tool == RT_TOOL_BALL &&
        g_rt.scene.spheres[selection.held].enabled) {
        g_rt.play.held = selection.held;
        g_rt.play.grab_offset = selection.grab_offset;
        g_rt.play.grab_depth = selection.grab_depth;
        g_rt.play.velocity[selection.held] = (rt_vec3_t){0,0,0};
        g_rt.grab_time = ev;
        ++g_rt.play_revision;
    }
    rt_unlock();
}

void rt_worker_ball_move(int x, int y, uint64_t ev)
{
    rt_lock();
    rt_scene_t scene = g_rt.scene;
    rt_play_t play = g_rt.play;
    uint64_t prior = g_rt.grab_time;
    uint32_t epoch = g_rt.motion_epoch;
    rt_unlock();
    if (!rt_play_drag(&scene,&play,x,y,(float)(ev-prior)*1e-6f)) return;
    rt_lock();
    if (epoch == g_rt.motion_epoch && g_rt.play.held == play.held) {
        g_rt.scene.spheres[play.held].center = scene.spheres[play.held].center;
        g_rt.play.velocity[play.held] = play.velocity[play.held];
        g_rt.play.awake = true;
        g_rt.grab_time = ev;
        ++g_rt.geometry_revision;
        ++g_rt.lighting_version;
        ++g_rt.play_revision;
        update_pose_locked(ev);
    }
    rt_unlock();
    rt_wake();
}

void rt_worker_ball_up(uint64_t ev)
{
    rt_lock();
    rt_play_release(&g_rt.play,ev-g_rt.grab_time < 110000U);
    ++g_rt.play_revision;
    rt_unlock();
    rt_wake();
}

void rt_worker_set_dragging(bool dragging, uint64_t event_us)
{
    rt_lock();
    bool was = g_rt.dragging;
    g_rt.dragging = dragging;
    if (was && !dragging) {
        g_rt.last_edit_ms = now_ms();
    }
    if (dragging != was) ++g_rt.motion_epoch;
    (void)event_us; /* A stationary press has no new pose to render. */
    rt_unlock();
    rt_wake();
}

void rt_worker_drag_camera(float dyaw, float dpitch, uint64_t event_us)
{
    rt_lock();
    rt_scene_orbit_camera(&g_rt.scene, dyaw, dpitch);
    update_pose_locked(event_us);
    rt_unlock();
    rt_wake();
}

void rt_worker_drag_light(float dx, float dz, uint64_t event_us)
{
    rt_lock();
    ++g_rt.lighting_version;
    rt_scene_move_light(&g_rt.scene, dx, dz);
    update_pose_locked(event_us);
    rt_unlock();
    rt_wake();
}

void rt_worker_set_light_size(float size, uint64_t event_us)
{
    rt_lock();
    ++g_rt.lighting_version;
    rt_scene_set_light_size(&g_rt.scene, size);
    update_pose_locked(event_us);
    rt_unlock();
    rt_wake();
}

void rt_worker_step_light_size(float delta, uint64_t event_us)
{
    rt_lock();
    ++g_rt.lighting_version;
    rt_scene_set_light_size(&g_rt.scene, g_rt.scene.light.size + delta);
    update_pose_locked(event_us);
    rt_unlock();
    rt_wake();
}

void rt_worker_toggle_preview_res(void)
{
    rt_lock();
    if (g_rt.match_resolution) {
        g_rt.match_resolution = false;
        g_rt.preview_w = RT_PORTRAIT_PREV_W_HI;
        g_rt.preview_h = RT_PORTRAIT_PREV_H_HI;
    } else if (g_rt.preview_w == RT_PORTRAIT_PREV_W_HI) {
        g_rt.preview_w = RT_PORTRAIT_PREV_W_FAST;
        g_rt.preview_h = RT_PORTRAIT_PREV_H_FAST;
    } else {
        g_rt.match_resolution = true;
    }
    bump_scene_version_locked(now_us());
    rt_unlock();
    rt_wake();
}

void rt_worker_set_preview_res(int w, int h)
{
    if (w * h > RT_MAX_PIXELS) return;
    rt_lock();
    g_rt.match_resolution = false;
    g_rt.preview_w = w;
    g_rt.preview_h = h;
    bump_scene_version_locked(now_us());
    rt_unlock();
    rt_wake();
}

void rt_worker_cycle_fine_res(void)
{
    rt_lock();
    if (g_rt.fine_w == RT_PORTRAIT_FINE_W_DEF) {
        g_rt.fine_w = RT_PORTRAIT_FINE_W_MAX;
        g_rt.fine_h = RT_PORTRAIT_FINE_H_MAX;
    } else if (g_rt.fine_w == RT_PORTRAIT_FINE_W_MAX) {
        g_rt.fine_w = RT_PORTRAIT_FINE_W_FAST;
        g_rt.fine_h = RT_PORTRAIT_FINE_H_FAST;
    } else {
        g_rt.fine_w = RT_PORTRAIT_FINE_W_DEF;
        g_rt.fine_h = RT_PORTRAIT_FINE_H_DEF;
    }
    bump_scene_version_locked(now_us());
    rt_unlock();
    rt_wake();
}

void rt_worker_set_fine_res(int w, int h)
{
    if (w * h > RT_MAX_PIXELS) return;
    rt_lock();
    g_rt.fine_w = w;
    g_rt.fine_h = h;
    bump_scene_version_locked(now_us());
    rt_unlock();
    rt_wake();
}

void rt_worker_toggle_aie(void)
{
    rt_lock();
    g_rt.use_aie = rt_core_has_aie() ? !g_rt.use_aie : false;
    bump_scene_version_locked(now_us());
    rt_unlock();
    rt_wake();
}

void rt_worker_set_aie(bool enable)
{
    rt_lock();
    g_rt.use_aie = rt_core_has_aie() && enable;
    bump_scene_version_locked(now_us());
    rt_unlock();
    rt_wake();
}

void rt_worker_set_tile_size(int tile)
{
    if (tile < 8) tile = 8;
    if (tile > 64) tile = 64;
    rt_lock();
    g_rt.tile_size = tile;
    rt_unlock();
}

void rt_worker_set_max_spp(uint32_t max_spp)
{
    if (max_spp < 1U) max_spp = 1U;
    if (max_spp > 64U) max_spp = 64U;
    rt_lock();
    g_rt.max_spp = max_spp;
    bump_scene_version_locked(now_us());
    rt_unlock();
    rt_wake();
}

void rt_worker_toggle_perf_panel(void)
{
    rt_lock();
    g_rt.perf_visible = !g_rt.perf_visible;
    g_rt.ui_dirty = true;
    rt_unlock();
}

bool rt_worker_perf_panel_visible(void)
{
    return g_rt.perf_visible;
}

bool rt_worker_needs_redraw(void)
{
    bool dirty;
    rt_lock();
    dirty = g_rt.frame_dirty || g_rt.ui_dirty;
    rt_unlock();
    return dirty;
}

bool hub_theme_has_live_motion(void)
{
    rt_lock();
    bool motion = g_rt.started && !g_rt.paused &&
        (g_rt.dragging || g_rt.play.saver || g_rt.play.awake);
    rt_unlock();
    return motion;
}

bool rt_worker_can_skip_idle(void)
{
    bool skip;
    rt_lock();
    skip = g_rt.started && !g_rt.frame_dirty && !g_rt.ui_dirty &&
           g_rt.slots[g_rt.pub_idx].valid;
    rt_unlock();
    return skip;
}

void rt_worker_mark_ui_dirty(void)
{
    rt_lock();
    g_rt.ui_dirty = true;
    rt_unlock();
}

void rt_worker_get_telemetry(rt_telemetry_t *t)
{
    memset(t, 0, sizeof(*t));
    rt_lock();
    const rt_frame_slot_t *slot = &g_rt.slots[g_rt.pub_idx];
    t->width = slot->valid ? slot->width : g_rt.preview_w;
    t->height = slot->valid ? slot->height : g_rt.preview_h;
    t->version = slot->valid ? slot->version : g_rt.version;
    t->spp = slot->valid ? slot->spp : 0U;
    t->target_spp = (slot->valid && slot->is_preview) ? 1U : g_rt.max_spp;
    t->state = g_rt.state;
    t->is_preview = !slot->valid || slot->is_preview;
    t->use_aie = g_rt.use_aie;
    t->paused = g_rt.paused;
    t->saver = g_rt.play.saver;
    t->saver_rgb = slot->valid && slot->saver_rgb;
    t->moving = g_rt.play.awake;
    t->balls = rt_scene_ball_count(&g_rt.scene);
    t->impacts = g_rt.play.collisions;
    t->physics_us = g_rt.physics_us;
    t->jet_launches = g_rt.play.jet_launches;
    t->roll_impacts = g_rt.play.roll_impacts;
    t->tool = g_rt.tool;
    t->studio = g_rt.scene.studio;
    t->light_size = g_rt.scene.light.size;
    t->light_x = g_rt.scene.light.center.x;
    t->light_z = g_rt.scene.light.center.z;
    t->cam_yaw_deg = g_rt.scene.cam.yaw * (180.0f / 3.14159265f);
    t->cam_pitch_deg = g_rt.scene.cam.pitch * (180.0f / 3.14159265f);

    t->frame_render_us = g_rt.last_render_us;
    t->saver_detail_us = g_rt.last_saver_detail_us;
    t->frame_intersect_us = g_rt.last_intersect_us;
    t->frame_shade_us = g_rt.last_shade_us;
    t->frame_tonemap_us = g_rt.last_tonemap_us;
    t->frame_blit_us = g_rt.last_blit_us;
    t->frame_present_us = g_rt.last_present_us;
    t->boot_to_first_ms = g_rt.boot_to_first_ms;
    t->preview_frames = g_rt.preview_frames;
    t->refine_passes = g_rt.refine_passes;
    t->cancel_count = g_rt.cancel_count;
    t->mixed_frames = g_rt.mixed_frames;
    t->presented_frames = g_rt.presented_frames;
    t->presented_samples = g_rt.presented_samples;
    t->present_monotonic_errors = g_rt.present_monotonic_errors;
    t->rays = g_rt.last_rays;
    t->match_resolution = g_rt.match_resolution;
    t->preview_w = g_rt.match_resolution ? g_rt.fine_w : g_rt.preview_w;
    t->preview_h = g_rt.match_resolution ? g_rt.fine_h : g_rt.preview_h;
    t->fine_w = g_rt.fine_w;
    t->fine_h = g_rt.fine_h;
    t->tile_size = g_rt.tile_size ? g_rt.tile_size : 16;

    compute_p50_p95(g_rt.drag_us_ring, g_rt.drag_us_count,
                    &t->drag_frame_p50_us, &t->drag_frame_p95_us);
    compute_p50_p95(g_rt.ev_us_ring, g_rt.ev_us_count,
                    &t->ev_to_submit_p50_us, &t->ev_to_submit_p95_us);
    if (t->drag_frame_p50_us > 0U) {
        t->drag_fps_x10 = (uint32_t)(10000000ULL / (uint64_t)t->drag_frame_p50_us);
    }
    rt_unlock();

#if RT_ON_BOARD
    t->heap_free = (uint32_t)xPortGetFreeHeapSize();
    uint32_t hw_min = (uint32_t)xPortGetMinimumEverFreeHeapSize();
    rt_lock();
    if (t->heap_free > 0U && (g_rt.heap_min_free == 0U || t->heap_free < g_rt.heap_min_free)) {
        g_rt.heap_min_free = t->heap_free;
    }
    t->heap_min_free = (hw_min > 0U && hw_min < g_rt.heap_min_free) ? hw_min : g_rt.heap_min_free;
    rt_unlock();
#endif
}

const uint16_t *rt_worker_lock_frame(int *out_w, int *out_h, rt_telemetry_t *out_tel)
{
    if (!g_rt.started) {
        /* Host test fallback (test_theme_contract calls render without hub_theme_start) */
        rt_core_init();
        if (!g_rt.version) {
            init_defaults_unlocked();
        }
        static uint16_t s_host_fb[RT_PREVIEW_W_FAST * RT_PREVIEW_H_FAST * RT_PANEL_PHASES];
        if (!g_rt.slots[0].valid) {
            rt_prepared_scene_t ps;
            rt_scene_prepare(&g_rt.scene, RT_PREVIEW_W_FAST, RT_PREVIEW_H_FAST, &ps);
            ps.motion = true;
            rt_tile_job_t j = {0, 0, RT_PREVIEW_W_FAST, RT_PREVIEW_H_FAST, 0, 1,
                               false, false, false, true, true};
            rt_ray_counts_t c = {0};
            rt_render_tile(&ps, &j, NULL, s_host_fb, &c, NULL, NULL, NULL);
            g_rt.slots[0].rgb565 = s_host_fb;
            g_rt.slots[0].width = RT_PREVIEW_W_FAST;
            g_rt.slots[0].height = RT_PREVIEW_H_FAST;
            g_rt.slots[0].spp = 1U;
            g_rt.slots[0].version = g_rt.version;
            g_rt.slots[0].is_preview = true;
            g_rt.slots[0].serial = alloc_frame_serial_locked();
            g_rt.slots[0].valid = true;
            g_rt.pub_idx = 0;
            g_rt.last_rays = c;
        }
        bind_held_slot_locked(0);
        if (out_w) *out_w = g_rt.slots[0].width;
        if (out_h) *out_h = g_rt.slots[0].height;
        if (out_tel) rt_worker_get_telemetry(out_tel);
        return g_rt.slots[0].rgb565;
    }

    rt_lock();
    int idx = g_rt.pub_idx;
#if RT_ON_BOARD
    g_rt.reader_busy = true;
#endif
    g_rt.ui_hold_idx = idx;
    g_rt.held_pose = g_rt.slots[idx].pose;
    bind_held_slot_locked(idx);
    g_rt.frame_dirty = false;
    g_rt.ui_dirty = false;
    rt_unlock();

    if (out_tel) {
        rt_worker_get_telemetry(out_tel);
    }
#if !RT_ON_BOARD
    if (!g_rt.slots[idx].valid && g_rt.fb_mem[0]) {
        rt_prepared_scene_t ps;
        int rw = g_rt.fine_w, rh = g_rt.fine_h;
        rt_scene_prepare(&g_rt.scene, rw, rh, &ps);
        rt_ray_counts_t c = {0};
        for (uint32_t sp = 0; sp < 8U; sp++) {
            rt_tile_job_t j = {0, 0, rw, rh, sp, sp + 1U, true, sp > 0U, false, sp == 7U, false};
            rt_render_tile(&ps, &j, g_rt.accum_rgb, g_rt.fb_mem[0], &c, NULL, NULL, NULL);
            if (sp == 7U) rt_pack_fine_tile(g_rt.accum_rgb, g_rt.fb_mem[0], rw, rh, &j);
        }
        g_rt.slots[0].rgb565 = g_rt.fb_mem[0];
        g_rt.slots[0].width = rw;
        g_rt.slots[0].height = rh;
        g_rt.slots[0].spp = 8U;
        g_rt.slots[0].version = g_rt.version;
        g_rt.slots[0].is_preview = false;
        g_rt.slots[0].serial = alloc_frame_serial_locked();
        g_rt.slots[0].valid = true;
        g_rt.pub_idx = 0;
        idx = 0;
        g_rt.last_rays = c;
        rt_lock();
        bind_held_slot_locked(idx);
        rt_unlock();
        if (out_tel) rt_worker_get_telemetry(out_tel);
    }
#endif
    if (!g_rt.slots[idx].valid) {
        if (out_w) *out_w = 0;
        if (out_h) *out_h = 0;
        return NULL;
    }
    if (out_tel) {
        /* A newer slot can publish while this slot remains pinned. Use the
         * held buffer's layout when choosing preview versus phased output. */
        const rt_frame_slot_t *slot = &g_rt.slots[idx];
        out_tel->width = slot->width;
        out_tel->height = slot->height;
        out_tel->version = slot->version;
        out_tel->is_preview = slot->is_preview;
        out_tel->saver_rgb = slot->saver_rgb;
        out_tel->spp = slot->spp;
        if (slot->is_preview) out_tel->target_spp = 1U;
        else { rt_lock(); out_tel->target_spp = g_rt.max_spp; rt_unlock(); }
    }
    if (out_w) *out_w = g_rt.slots[idx].width;
    if (out_h) *out_h = g_rt.slots[idx].height;
    return g_rt.slots[idx].rgb565;
}

void rt_worker_unlock_frame(void)
{
    rt_lock();
#if RT_ON_BOARD
    g_rt.reader_busy = false;
#endif
    g_rt.ui_hold_idx = -1;
    rt_unlock();
}

void rt_worker_record_present(uint32_t blit_us, uint32_t total_submit_us)
{
    uint64_t now = now_us();
    rt_lock();
    g_rt.last_blit_us = blit_us;
    g_rt.last_present_us = total_submit_us;
    if (!g_rt.first_frame_presented && g_rt.held_valid) {
        g_rt.first_frame_presented = true;
        g_rt.boot_to_first_ms = (uint32_t)((now - g_rt.start_us) / 1000ULL);
    }

    /* The metadata below belongs to the slot that was actually held by the
     * UI at lock_frame() time, not to whatever the worker has published since
     * then. This keeps event latency/version accounting tied to the frame that
     * reached the display. */
    if (g_rt.held_valid &&
        (!g_rt.last_present_serial_valid || g_rt.held_serial != g_rt.last_present_serial)) {
        g_rt.displayed_pose = g_rt.held_pose;
        g_rt.displayed_valid = true;
        g_rt.last_present_serial = g_rt.held_serial;
        g_rt.last_present_serial_valid = true;

#if RT_ON_BOARD
        if (refine_probe.active && !g_rt.held_preview && g_rt.held_version == g_rt.version) {
            uint32_t present = (uint32_t)now;
            if (refine_probe.frames == 0U) {
                refine_probe.first_us = present - refine_probe.start_us;
            } else {
                uint32_t gap = present - refine_probe.last_us;
                if (gap > refine_probe.max_gap_us) refine_probe.max_gap_us = gap;
            }
            refine_probe.last_us = present;
            ++refine_probe.frames;
        }

        if (motion_probe.active && g_rt.held_preview && g_rt.dragging && g_rt.held_has_event) {
            uint32_t gap = (uint32_t)now - motion_probe.last_us;
            motion_probe.last_us = (uint32_t)now;
            if (gap > motion_probe.max_gap) motion_probe.max_gap = gap;
            record_ring(motion_probe.gaps, &motion_probe.gap_n, &motion_probe.gap_head, gap);
            record_ring(motion_probe.ages, &motion_probe.age_n, &motion_probe.age_head,
                        (uint32_t)(now - g_rt.held_event_us));
            ++motion_probe.frames;
            if (g_rt.held_width != motion_probe.w || g_rt.held_height != motion_probe.h)
                ++motion_probe.wrong_size;
        }
#endif
        g_rt.presented_frames++;
        g_rt.presented_samples += g_rt.held_spp;

        /* Input can legitimately arrive during scanout. Compare actual
         * submissions to each other, including progress within a generation. */
        if (g_rt.last_present_version_valid) {
            int32_t delta = (int32_t)(g_rt.held_version - g_rt.last_present_version);
            if (delta < 0) g_rt.present_monotonic_errors++;
            if (delta < 0 || (delta == 0 && g_rt.held_spp < g_rt.last_present_spp))
                g_rt.mixed_frames++;
        }
        g_rt.last_present_spp = g_rt.held_spp;
        g_rt.last_present_version = g_rt.held_version;
        g_rt.last_present_version_valid = true;
    }

    /* Same event id may be carried on more than one slot of the same version.
     * Credit it only once, even if the UI re-renders/re-presents that slot. */
    if (g_rt.held_has_event && g_rt.held_event_id != 0U &&
        g_rt.held_event_id != g_rt.last_counted_event_id &&
        now >= g_rt.held_event_us) {
        uint32_t lat = (uint32_t)(now - g_rt.held_event_us);
#if RT_ON_BOARD
        if (g_rt.dragging && g_rt.use_aie && g_rt.tool == RT_TOOL_CAMERA &&
            g_rt.held_preview && g_rt.held_width == RT_FAST_DRAG_W &&
            g_rt.held_height == RT_FAST_DRAG_H) {
            if (scan_feedback_epoch != g_rt.motion_epoch) {
                scan_feedback_epoch = g_rt.motion_epoch;
                scan_late_previews = 0U;
                scan_lead_steps = 0U;
            }
            /* A late phase can persist at the full panel rate. Use actual
             * preview age to start earlier after repeated missed scans. */
            if (lat <= RT_SCAN_LATE_PREVIEW_US) {
                scan_late_previews = 0U;
            } else if (scan_lead_steps < 2U && ++scan_late_previews == 3U) {
                scan_lead_steps++;
                scan_late_previews = 0U;
            }
        }
#endif
        record_ring(g_rt.ev_us_ring, &g_rt.ev_us_count, &g_rt.ev_us_head, lat);
        g_rt.last_counted_event_id = g_rt.held_event_id;
        if (g_rt.pending_event_id == g_rt.held_event_id) {
            g_rt.has_pending_event = false;
        }
        for (int i = 0; i < 2; i++) {
            if (g_rt.slots[i].event_id == g_rt.held_event_id) {
                g_rt.slots[i].has_event = false;
            }
        }
    }
    rt_unlock();
}

/* ---------- On-Board Telemetry, Benchmark & Stress Shell Commands ---------- */

void rt_worker_print_status(void)
{
#if RT_ON_BOARD
    rt_telemetry_t t;
    rt_worker_get_telemetry(&t);
    static const char *const state_names[] = {"preview", "refine", "done", "paused"};
    im_shell_printf(
        "RT state=%s res=%dx%d spp=%lu/%lu aie=%u(avail=%u) tool=%s scene=%s light_sz=%.2f\r\n",
        state_names[t.state & 3], t.width, t.height,
        (unsigned long)t.spp, (unsigned long)t.target_spp,
        t.use_aie ? 1U : 0U, rt_core_has_aie() ? 1U : 0U,
        t.tool == RT_TOOL_CAMERA ? "cam" : (t.tool == RT_TOOL_BALL ? "ball" : "light"), t.studio ? "studio" : "classic",
        (double)t.light_size);
    im_shell_printf("RT play balls=%u/%u saver=%u moving=%u impacts=%u yaw=%.2f light=%.2f,%.2f frames=%lu physics_us=%lu detail_us=%lu jet_launches=%u roll_impacts=%u\r\n",
        t.balls, RT_MAX_SPHERES, t.saver, t.moving, t.impacts, (double)t.cam_yaw_deg,
        (double)t.light_x, (double)t.light_z, (unsigned long)t.presented_frames, (unsigned long)t.physics_us, (unsigned long)t.saver_detail_us, t.jet_launches, t.roll_impacts);
    im_shell_printf(
        "RT render_us=%lu blit_us=%lu submit_us=%lu boot_first_ms=%lu drag_p50_us=%lu drag_p95_us=%lu ev_p50_us=%lu ev_p95_us=%lu\r\n",
        (unsigned long)t.frame_render_us, (unsigned long)t.frame_blit_us,
        (unsigned long)t.frame_present_us, (unsigned long)t.boot_to_first_ms,
        (unsigned long)t.drag_frame_p50_us, (unsigned long)t.drag_frame_p95_us,
        (unsigned long)t.ev_to_submit_p50_us, (unsigned long)t.ev_to_submit_p95_us);
    im_shell_printf(
        "RT rays(pri=%lu sh=%lu refl=%lu warm=%lu) frames(prev=%lu ref=%lu cancel=%lu mix=%lu) heap_free=%lu min_free=%lu\r\n",
        (unsigned long)t.rays.primary_rays, (unsigned long)t.rays.shadow_rays,
        (unsigned long)t.rays.reflect_rays, (unsigned long)t.rays.mirror_hits_warm,
        (unsigned long)t.preview_frames, (unsigned long)t.refine_passes,
        (unsigned long)t.cancel_count, (unsigned long)t.mixed_frames,
        (unsigned long)t.heap_free, (unsigned long)t.heap_min_free);
#endif
}

#if RT_ON_BOARD
static void run_stage_bench(const rt_scene_t *sc, int w, int h, uint32_t spp,
                            bool area_light, bool use_aie, int tile_sz, const char *label)
{
    static rt_prepared_scene_t ps;
    static rt_prepared_scene_t ps_geo;
    rt_scene_prepare(sc, w, h, &ps);

    /* Allocate temporary scratch only if worker isn't running, else reuse worker buffers
     * while worker is paused. */
    uint16_t *out_fb = g_rt.fb_mem[1 - g_rt.pub_idx];
    float *acc = g_rt.accum_rgb;
    if (!out_fb || !acc) {
        im_shell_printf("RT bench: buffers not ready\r\n");
        return;
    }

    /* Measure pure geometry intersection cost (shadow off, mirror depth 0) */
    rt_scene_t sc_geo = *sc;
    sc_geo.shadows_enabled = false;
    sc_geo.max_mirror_depth = 0U;
    rt_scene_prepare(&sc_geo, w, h, &ps_geo);

    rt_ray_counts_t geo_c = {0};
    uint64_t t_geo0 = sys_time_get_us();
    rt_tile_job_t jgeo = {0, 0, w, h, 0, 1, false, false, use_aie, false, false};
    rt_render_tile(&ps_geo, &jgeo, acc, out_fb, &geo_c, NULL, NULL, NULL);
    uint32_t geo_1spp_us = (uint32_t)(sys_time_get_us() - t_geo0);

    /* Measure full render across spp passes */
    rt_ray_counts_t tot = {0};
    uint64_t t0 = sys_time_get_us();
    uint32_t t_1spp = 0U, t_4spp = 0U;
    for (uint32_t s = 0; s < spp; s++) {
        bool fused = (spp == 1U && !area_light);
        bool write_out = (s == 0U || s == 3U || s + 1U == spp);
        for (int ty = 0; ty < h; ty += tile_sz) {
            int y1 = (ty + tile_sz < h) ? ty + tile_sz : h;
            for (int tx = 0; tx < w; tx += tile_sz) {
                int x1 = (tx + tile_sz < w) ? tx + tile_sz : w;
                rt_tile_job_t j = {tx, ty, x1, y1, s, s + 1U, area_light, area_light,
                                   use_aie, write_out, fused};
                rt_render_tile(&ps, &j, fused ? NULL : acc, out_fb, &tot, NULL, NULL, NULL);
            }
        }
        uint32_t elapsed = (uint32_t)(sys_time_get_us() - t0);
        if (s == 0U) t_1spp = elapsed;
        if (s == 3U) t_4spp = elapsed;
    }
    uint32_t total_us = (uint32_t)(sys_time_get_us() - t0);

    /* Measure standalone tonemap pass (3-plane SoA accum) */
    uint64_t tm0 = sys_time_get_us();
    float inv = 1.0f / (float)spp;
    int plane = w * h;
    for (int y = 0; y < h; y++) {
        int row = y * w;
        for (int x = 0; x < w; x++) {
            int idx = row + x;
            out_fb[idx] = rt_tonemap_pixel_rgb565(
                acc[idx] * inv, acc[idx + plane] * inv, acc[idx + plane * 2] * inv, x, y);
        }
    }
    uint32_t tonemap_us = (uint32_t)(sys_time_get_us() - tm0);

    /* Measure standalone upscale to 448x336 into a temporary row/fb buffer */
    uint16_t *tmp_dst = (uint16_t *)sys_cache_aligned_malloc(448U * 336U * 2U);
    uint32_t upscale_us = 0U;
    if (tmp_dst) {
        uint64_t up0 = sys_time_get_us();
        rt_upscale_rgb565(out_fb, w, h, tmp_dst, 448, 0, 0, 448, 336, 100U);
        upscale_us = (uint32_t)(sys_time_get_us() - up0);
        sys_cache_free(tmp_dst);
    }

    uint32_t shade_1spp_us = (t_1spp > geo_1spp_us) ? (t_1spp - geo_1spp_us) : 0U;
    uint32_t fps_x10 = (t_1spp > 0U) ? (uint32_t)(10000000ULL / (uint64_t)t_1spp) : 0U;

    im_shell_printf(
        "BENCH %-14s %dx%d spp=%lu aie=%u tile=%d | total=%luus (1spp=%luus 4spp=%luus fps=%lu.%lu) "
        "| geo=%luus sh_ref=%luus tm=%luus up448=%luus | rays=%lu/%lu/%lu warm=%lu\r\n",
        label, w, h, (unsigned long)spp, use_aie ? 1U : 0U, tile_sz,
        (unsigned long)total_us, (unsigned long)t_1spp, (unsigned long)t_4spp,
        (unsigned long)(fps_x10 / 10U), (unsigned long)(fps_x10 % 10U),
        (unsigned long)geo_1spp_us, (unsigned long)shade_1spp_us,
        (unsigned long)tonemap_us, (unsigned long)upscale_us,
        (unsigned long)tot.primary_rays, (unsigned long)tot.shadow_rays,
        (unsigned long)tot.reflect_rays, (unsigned long)tot.mirror_hits_warm);
}

static unsigned long profile_saver_frame(rt_prepared_scene_t *ps, uint16_t *pixels,
                                         uint32_t *outline, bool fast, const char *label)
{
    ps->saver_fast = fast;
    ps->saver_rgb = fast;
    ps->saver_reflect_aie = fast;
    rt_prepare_refine_visibility(ps);
    const uint64_t start = sys_time_get_us();
    const int w = ps->width, h = ps->height;
    const int tile = w >= 192 ? 48 : 32;
    static rt_saver_shadow_band_t profile_shadow_band;
    rt_ray_counts_t counts = {0};
    for (int y = 0; y < h; y += tile) {
        int end_y = y + tile < h ? y + tile : h;
        ps->saver_shadow_scanlines = fast &&
            rt_prepare_saver_shadow_band(ps,y,end_y,&profile_shadow_band) ? &profile_shadow_band : NULL;
        for (int x = 0; x < w; x += tile) {
            int end_x = x + tile < w ? x + tile : w;
            rt_tile_job_t job = {x,y,end_x,end_y,0,1,false,false,true,true,true};
            rt_render_tile(ps,&job,NULL,pixels,&counts,NULL,NULL,NULL);
        }
    }
    ps->saver_shadow_scanlines = NULL;
    rt_ray_counts_t base = counts;
    const uint64_t shade_end = sys_time_get_us();
    const rt_tile_job_t full = {.x1=w,.y1=h,.use_aie=true};
    if (fast) {
        rt_antialias_saver(ps,&full,pixels,&counts,outline);
    } else {
        rt_antialias_motion(ps,&full,pixels,&counts);
        rt_antialias_saver_details(ps,&full,pixels,&counts);
    }
    const uint64_t end = sys_time_get_us();
    if (label) {
        im_shell_printf("RT SAVER PROFILE %s base_us=%lu detail_us=%lu rays=%lu+%lu shadows=%lu+%lu mirror=%lu+%lu contour_floor=%lu contour_diffuse=%lu contour_mirror=%lu\r\n",
            label,(unsigned long)(shade_end-start),(unsigned long)(end-shade_end),
            (unsigned long)base.primary_rays,(unsigned long)(counts.primary_rays-base.primary_rays),
            (unsigned long)base.shadow_rays,(unsigned long)(counts.shadow_rays-base.shadow_rays),
            (unsigned long)base.reflect_rays,(unsigned long)(counts.reflect_rays-base.reflect_rays),
            (unsigned long)counts.saver_contour_floor,(unsigned long)counts.saver_contour_diffuse,
            (unsigned long)counts.saver_contour_mirror);
    }
    return (unsigned long)(end-start);
}

static unsigned verify_saver_pixels(const rt_scene_t *scene, int w, int h, bool profile)
{
    static rt_prepared_scene_t ps;
    unsigned diff = 0U;
    uint32_t *outline = sys_cache_aligned_malloc((uint32_t)(RT_COVERAGE_WORDS((unsigned)(w*h))*sizeof(uint32_t)));
    uint16_t *buffers[2] = {
        sys_cache_aligned_malloc((uint32_t)(w*h*RT_PANEL_PHASES*sizeof(uint16_t))),
        sys_cache_aligned_malloc((uint32_t)(w*h*RT_PANEL_PHASES*sizeof(uint16_t)))
    };
    if (!outline || !buffers[0] || !buffers[1]) {
        if (outline) sys_cache_free(outline);
        if (buffers[0]) sys_cache_free(buffers[0]);
        if (buffers[1]) sys_cache_free(buffers[1]);
        im_shell_printf("RT SAVER CORE FAIL allocation\r\n");
        return 1U;
    }
    rt_scene_prepare(scene,w,h,&ps);
    ps.motion = true;
    unsigned long elapsed[2];
    for (int layout = 0; layout < 2; ++layout) {
        elapsed[layout] = profile_saver_frame(&ps,buffers[layout],outline,layout != 0,NULL);
    }
    unsigned max_error = 0U, total_error = 0U, above_two = 0U;
    for (int y=0; y<h; ++y) {
        for (int x=0; x<w; ++x) {
            uint32_t ref = rt_reconstruct_pixel(buffers[0],false,w,h,w,h,x,y);
            uint32_t got = rt_reconstruct_pixel(buffers[1],true,w,h,w,h,x,y);
            if (ref == got) continue;
            ++diff;
            unsigned peak = 0U;
            for (unsigned shift = 0; shift < 24; shift += 8) {
                unsigned error = (unsigned)abs((int)((ref >> shift)&255U)-(int)((got >> shift)&255U));
                total_error += error;
                if (error > peak) peak = error;
            }
            above_two += peak > 2U;
            if (peak > max_error) max_error = peak;
        }
    }
    im_shell_printf("RT SAVER CORE %s diff=%u/%d generic_us=%lu fast_us=%lu src=%dx%d max=%u above2=%u total_error=%u\r\n",
        diff ? "FAIL" : "PASS",diff,w*h,elapsed[0],elapsed[1],w,h,max_error,above_two,total_error);
    if (profile) {
        profile_saver_frame(&ps,buffers[1],outline,true,"full");
        bool shadows = ps.shadows_enabled;
        ps.shadows_enabled = false;
        profile_saver_frame(&ps,buffers[1],outline,true,"skip-shadow");
        ps.shadows_enabled = shadows;
        unsigned depth = ps.max_mirror_depth;
        ps.max_mirror_depth = 0;
        profile_saver_frame(&ps,buffers[1],outline,true,"skip-reflection");
        ps.max_mirror_depth = depth;
    }
    sys_cache_free(buffers[0]);
    sys_cache_free(buffers[1]);
    sys_cache_free(outline);
    return diff;
}

static void run_board_verify(bool studio, bool motion, bool multi)
{
    static rt_prepared_scene_t ps;
    static rt_prepared_scene_t ps2;
    rt_scene_t sc;
    if (studio) rt_scene_init_default(&sc);
    else rt_scene_init_reference(&sc);
    if (multi) {
        rt_play_t play;
        rt_play_init(&play);
        while (rt_play_add(&sc,&play,NULL) >= 0) {}
        for (int tick=0; tick<45; ++tick) rt_play_advance(&sc,&play,8333);
    }
    const int h = studio ? 170 : 72;
    const int n = 96 * h;
    const unsigned expected = studio ? 115U : 42U;
    rt_scene_prepare(&sc, 96, h, &ps);

    ps.motion = motion;
    rt_floor_cache_t *cache = motion && !multi ? sys_cache_aligned_malloc(sizeof(*cache)) : NULL;
    if (motion && !multi && !cache) { im_shell_printf("RT VERIFY FAIL cache allocation\r\n"); return; }
    if (multi) rt_prepare_refine_visibility(&ps);
    if (cache) { rt_prepare_floor_cache(&ps,cache); ps.floor_cache = cache; }
    int words = n * (motion ? RT_PANEL_PHASES : 1);
    uint16_t *fb_sc = (uint16_t *)sys_cache_aligned_malloc((uint32_t)words * sizeof(uint16_t));
    uint16_t *fb_aie = (uint16_t *)sys_cache_aligned_malloc((uint32_t)words * sizeof(uint16_t));
    if (!fb_sc || !fb_aie) {
        if (fb_sc) sys_cache_free(fb_sc);
        if (fb_aie) sys_cache_free(fb_aie);
        if (cache) sys_cache_free(cache);
        im_shell_printf("RT verify: OOM\r\n");
        return;
    }

    rt_ray_counts_t c_sc = {0}, c_aie = {0};
    rt_tile_job_t j_sc  = {0, 0, 96, h, 0, 1, false, false, false, true, true};
    rt_tile_job_t j_aie = {0, 0, 96, h, 0, 1, false, false, true,  true, true};
    rt_render_tile(&ps, &j_sc, NULL, fb_sc, &c_sc, NULL, NULL, NULL);
    rt_render_tile(&ps, &j_aie, NULL, fb_aie, &c_aie, NULL, NULL, NULL);

    if (motion) {
        rt_antialias_motion(&ps, &j_sc, fb_sc, &c_sc);
        rt_antialias_motion(&ps, &j_aie, fb_aie, &c_aie);
    }
    int diff_px = 0, max_ch_diff = 0, above_one = 0;
    for (int i = 0; i < words; i++) {
        if (fb_sc[i] != fb_aie[i]) {
            diff_px++;
            int dr = abs((int)((fb_sc[i] >> 11) & 31) - (int)((fb_aie[i] >> 11) & 31));
            int dg = abs((int)((fb_sc[i] >> 5) & 63) - (int)((fb_aie[i] >> 5) & 63));
            int db = abs((int)(fb_sc[i] & 31) - (int)(fb_aie[i] & 31));
            above_one += dr > 1 || dg > 1 || db > 1;
            if (dr > max_ch_diff) max_ch_diff = dr;
            if (dg > max_ch_diff) max_ch_diff = dg;
            if (db > max_ch_diff) max_ch_diff = db;
        }
    }

    unsigned cull_diff = 0;
    if (multi && motion) {
        /* Use the same 4-lane renderer and packed output to isolate the
         * moving shadow bounds from scalar/AIE floating-point rounding. */
        rt_ray_counts_t uncull = {0};
        ps2 = ps;
        ps2.refine_visibility_ready = false;
        memset(ps2.refine_sh_world,0,sizeof(ps2.refine_sh_world));
        const uint64_t t0 = sys_time_get_us();
        rt_render_tile(&ps2,&j_aie,NULL,fb_sc,&uncull,NULL,NULL,NULL);
        const unsigned long uncull_us = (unsigned long)(sys_time_get_us()-t0);
        rt_antialias_motion(&ps2,&j_aie,fb_sc,&uncull);
        rt_ray_counts_t cull = {0};
        const uint64_t t1 = sys_time_get_us();
        /* Render again to avoid charging AA bookkeeping to only one path. */
        rt_render_tile(&ps,&j_aie,NULL,fb_aie,&cull,NULL,NULL,NULL);
        const unsigned long cull_us = (unsigned long)(sys_time_get_us()-t1);
        rt_antialias_motion(&ps,&j_aie,fb_aie,&cull);
        for (int i=0; i<words; ++i) cull_diff += fb_sc[i] != fb_aie[i];
        im_shell_printf("RT CULL %s uncull_us=%lu cull_us=%lu diff=%u/%d\r\n",
            cull_diff ? "FAIL" : "PASS",uncull_us,cull_us,cull_diff,words);
    }

    unsigned saver_diff = 0U;
    if (multi && motion) {
        saver_diff = verify_saver_pixels(&sc,96,170,false) + verify_saver_pixels(&sc,192,342,true);
        rt_scene_t orbit = sc;
        rt_play_t play;
        rt_play_init(&play);
        rt_play_saver(&orbit,&play,true);
        for (int pose=0; pose<4; ++pose) {
            for (int step=0; step<660; ++step) rt_play_advance(&orbit,&play,8333U);
            saver_diff += verify_saver_pixels(&orbit,160,284,false);
            saver_diff += verify_saver_pixels(&orbit,192,342,false);
        }
    }

    /* Verify warm sphere removal drops mirror_hits_warm to 0 */
    rt_scene_t sc2 = sc;
    sc2.spheres[1].enabled = false;
    rt_scene_prepare(&sc2, 96, h, &ps2);
    rt_ray_counts_t c_nw = {0};
    rt_render_tile(&ps2, &j_sc, NULL, fb_sc, &c_nw, NULL, NULL, NULL);

    sys_cache_free(fb_sc);
    sys_cache_free(fb_aie);
    if (cache) sys_cache_free(cache);

    bool geometry = motion ? (c_sc.primary_rays > (uint32_t)n && c_sc.mirror_hits_warm >= expected) :
                             (c_sc.primary_rays == (uint32_t)n && c_sc.mirror_hits_warm == expected);
    if (multi) geometry = c_sc.mirror_hits_warm > 0U && ps.sphere_end == RT_MAX_SPHERES;
    /* Mixed full-packet and scalar fallback shading can quantize an otherwise
     * identical FP32 color one bin apart. Keep separate budgets for that
     * and larger channel errors on the uncached moving multi-ball frame. */
    bool color_ok = multi && motion ?
        (diff_px <= words/100 && above_one <= words/2000 && max_ch_diff <= 4) :
        (diff_px <= words/200);
    bool ok = geometry && c_aie.mirror_hits_warm == c_sc.mirror_hits_warm &&
              c_nw.mirror_hits_warm == 0U && color_ok && cull_diff == 0 && saver_diff == 0;

    uint32_t match_x100 = (uint32_t)((uint64_t)(words - diff_px) * 10000ULL / (unsigned)words);
    im_shell_printf(
        "RT VERIFY %s scene=%s scalar_warm=%lu aie_warm=%lu nowarm=%lu exact=%lu.%02lu%% aie_diff_px=%d/%d max_ch_diff=%d above_one=%d aie_built=%u\r\n",
        ok ? "PASS" : "FAIL", multi ? (motion ? "multi-motion" : "multi-still") : motion ? "motion" : (studio ? "studio" : "classic"),
        (unsigned long)c_sc.mirror_hits_warm, (unsigned long)c_aie.mirror_hits_warm,
        (unsigned long)c_nw.mirror_hits_warm,
        (unsigned long)(match_x100 / 100U), (unsigned long)(match_x100 % 100U),
        diff_px, words, max_ch_diff, above_one, rt_core_has_aie() ? 1U : 0U);
}

static void run_drag_sequence_bench(int steps)
{
    if (steps < 10) steps = 10;
    if (steps > 200) steps = 200;
    rt_worker_reset();
    os_msleep(120U);

    uint32_t heap0 = (uint32_t)xPortGetFreeHeapSize();
    rt_lock();
    g_rt.drag_us_count = 0U; g_rt.drag_us_head = 0U;
    g_rt.ev_us_count = 0U;   g_rt.ev_us_head = 0U;
    rt_unlock();

    rt_worker_set_dragging(true, sys_time_get_us());
    for (int i = 0; i < steps; i++) {
        uint64_t ev = sys_time_get_us();
        if (i < steps / 2) {
            rt_worker_drag_camera(0.06f, (i & 1) ? 0.015f : -0.015f, ev);
        } else {
            rt_worker_drag_light((i & 1) ? 0.08f : -0.04f, 0.03f, ev);
        }
        /* Wait until frame for this version is published or 80ms timeout */
        uint32_t target_ver = g_rt.version;
        uint32_t wait0 = sys_time_get_ms();
        while ((uint32_t)(sys_time_get_ms() - wait0) < 80U) {
            if (g_rt.slots[g_rt.pub_idx].version >= target_ver && !g_rt.frame_dirty) {
                break;
            }
            os_msleep(2U);
        }
    }
    rt_worker_set_dragging(false, sys_time_get_us());
    /* Allow fine refinement to reach 16 spp */
    uint32_t ref0 = sys_time_get_ms();
    while ((uint32_t)(sys_time_get_ms() - ref0) < 15000U) {
        rt_telemetry_t t;
        rt_worker_get_telemetry(&t);
        if (t.state == RT_STATE_DONE) break;
        os_msleep(25U);
    }
    uint32_t refine_ms = (uint32_t)(sys_time_get_ms() - ref0);
    rt_telemetry_t t;
    rt_worker_get_telemetry(&t);
    im_shell_printf(
        "RT DRAG_SEQ steps=%d res=%dx%d aie=%u | drag_p50=%luus drag_p95=%luus fps=%lu.%lu | ev_submit_p50=%luus ev_submit_p95=%luus | refine16_ms=%lu | heap=%lu->%lu min=%lu mix=%lu\r\n",
        steps, t.preview_w, t.preview_h, t.use_aie ? 1U : 0U,
        (unsigned long)t.drag_frame_p50_us, (unsigned long)t.drag_frame_p95_us,
        (unsigned long)(t.drag_fps_x10 / 10U), (unsigned long)(t.drag_fps_x10 % 10U),
        (unsigned long)t.ev_to_submit_p50_us, (unsigned long)t.ev_to_submit_p95_us,
        (unsigned long)refine_ms, (unsigned long)heap0, (unsigned long)t.heap_free,
        (unsigned long)t.heap_min_free, (unsigned long)t.mixed_frames);
}

static void run_stress_test(int seconds)
{
    if (seconds < 5) seconds = 5;
    if (seconds > 600) seconds = 600;
    uint32_t heap_start = (uint32_t)xPortGetFreeHeapSize();
    uint32_t t_end = sys_time_get_ms() + (uint32_t)seconds * 1000U;
    uint32_t cycles = 0U, resets = 0U, pauses = 0U, drags = 0U;

    im_shell_printf("RT STRESS start duration=%ds heap_start=%lu\r\n",
                    seconds, (unsigned long)heap_start);
    while ((int32_t)(t_end - sys_time_get_ms()) > 0) {
        /* 1. Camera drag burst */
        rt_worker_set_tool(RT_TOOL_CAMERA);
        rt_worker_set_dragging(true, sys_time_get_us());
        for (int i = 0; i < 12; i++) {
            rt_worker_drag_camera(0.08f, (i < 6) ? 0.02f : -0.02f, sys_time_get_us());
            drags++;
            os_msleep(25U);
        }
        rt_worker_set_dragging(false, sys_time_get_us());
        os_msleep(600U); /* let progressive refine run several passes */

        /* 2. Light drag + size resize burst */
        rt_worker_set_tool(RT_TOOL_LIGHT);
        rt_worker_set_dragging(true, sys_time_get_us());
        for (int i = 0; i < 10; i++) {
            rt_worker_drag_light((cycles & 1U) ? 0.12f : -0.12f,
                                 (i & 1) ? 0.08f : -0.06f, sys_time_get_us());
            drags++;
            os_msleep(25U);
        }
        rt_worker_set_light_size((cycles & 1U) ? 1.35f : 0.30f, sys_time_get_us());
        rt_worker_set_dragging(false, sys_time_get_us());
        os_msleep(800U);

        /* 3. Pause + drag while paused + resume */
        rt_worker_set_paused(true);
        pauses++;
        os_msleep(100U);
        rt_worker_drag_camera(-0.15f, 0.03f, sys_time_get_us());
        drags++;
        os_msleep(150U);
        rt_worker_set_paused(false);
        os_msleep(500U);

        /* 4. Periodic reset */
        if ((cycles % 3U) == 2U) {
            rt_worker_reset();
            resets++;
            os_msleep(400U);
        }
        cycles++;
    }

    rt_worker_reset();
    os_msleep(300U);
    rt_telemetry_t t;
    rt_worker_get_telemetry(&t);
    int32_t heap_delta = (int32_t)t.heap_free - (int32_t)heap_start;
    im_shell_printf(
        "RT STRESS DONE dur=%ds cycles=%lu drags=%lu pauses=%lu resets=%lu | "
        "heap_start=%lu heap_end=%lu delta=%ld min_free=%lu | ev_p95=%luus drag_p95=%luus mix=%lu cancel=%lu\r\n",
        seconds, (unsigned long)cycles, (unsigned long)drags, (unsigned long)pauses,
        (unsigned long)resets, (unsigned long)heap_start, (unsigned long)t.heap_free,
        (long)heap_delta, (unsigned long)t.heap_min_free,
        (unsigned long)t.ev_to_submit_p95_us, (unsigned long)t.drag_frame_p95_us,
        (unsigned long)t.mixed_frames, (unsigned long)t.cancel_count);
}
/* ---------- Real touch-driven reverse stress ---------- */

#define RT_REVERSE_Y                  427
#define RT_REVERSE_X_LEFT             70
#define RT_REVERSE_X_RIGHT            410
#define RT_REVERSE_STEPS              8
#define RT_REVERSE_REFINE_TIMEOUT_MS  3000U
#define RT_REVERSE_DONE_TIMEOUT_MS    30000U

static bool reverse_wait_refine_start(uint32_t passes_before, uint32_t timeout_ms)
{
    uint32_t t0 = sys_time_get_ms();
    while ((uint32_t)(sys_time_get_ms() - t0) < timeout_ms) {
        rt_telemetry_t t;
        rt_worker_get_telemetry(&t);
        if (t.state == RT_STATE_REFINE && t.refine_passes > passes_before) {
            return true;
        }
        os_msleep(2U);
    }
    return false;
}

/* Inject one fast horizontal burst through the real hub touch path. The
 * release is explicit so the worker starts its settle/refine sequence. */
static bool reverse_burst(bool left)
{
    int start = left ? RT_REVERSE_X_RIGHT : RT_REVERSE_X_LEFT;
    int end = left ? RT_REVERSE_X_LEFT : RT_REVERSE_X_RIGHT;

    if (!usb_hub_touch(true, start, RT_REVERSE_Y)) {
        return false;
    }
    for (int i = 1; i <= RT_REVERSE_STEPS; i++) {
        int x = start + (end - start) * i / RT_REVERSE_STEPS;
        (void)usb_hub_touch(true, x, RT_REVERSE_Y);
        os_msleep(1U);
    }
    (void)usb_hub_touch(false, end, RT_REVERSE_Y);
    return true;
}

static bool wait_final_present(void)
{
    uint32_t start = now_ms();
    while (now_ms()-start < 5000U) {
        rt_lock();
        bool done = g_rt.state == RT_STATE_DONE && g_rt.last_present_version_valid &&
                    g_rt.last_present_version == g_rt.version && g_rt.last_present_spp == g_rt.max_spp;
        rt_unlock();
        if (done) return true;
        os_msleep(4U);
    }
    return false;
}

static void run_live_drag(int w, rt_tool_mode_t tool)
{
    int h = w == 120 ? 214 : (w == 192 ? 342 : 284);
    if (w != 120 && w != 192) w = 160;
    rt_worker_reset();
    rt_worker_set_tool(tool);
    rt_lock();
    g_rt.match_resolution = true;
    rt_unlock();
    rt_worker_set_fine_res(w,h);
    if (!wait_final_present()) { im_shell_printf("RT LIVE FAIL initial still\r\n"); return; }

    rt_lock();
    uint32_t held = g_rt.last_present_serial, mix = g_rt.mixed_frames;
    rt_unlock();
    bool accepted = usb_hub_touch(true,200,420);
    os_msleep(120U);
    rt_lock();
    bool steady = held == g_rt.last_present_serial && g_rt.last_present_spp == g_rt.max_spp;
    memset(&motion_probe,0,sizeof(motion_probe));
    motion_probe.w = w; motion_probe.h = h;
    motion_probe.last_us = (uint32_t)now_us();
    motion_probe.active = true;
    rt_unlock();

    uint32_t start = now_ms(), moves = 0;
    int x = 200, y = 420;
    while (now_ms()-start < 3500U) {
        int phase = (int)(moves % 80U);
        x = 200 + 3 * (phase < 40 ? phase : 80-phase);
        y = 420 + (phase < 40 ? phase : 80-phase);
        accepted &= usb_hub_touch(true,x,y);
        ++moves;
        os_msleep(8U); /* Independent input clock; never wait for a rendered frame. */
    }
    uint32_t span = now_ms()-start;
    rt_lock();
    motion_probe.active = false;
    uint64_t released = now_us();
    memset(&refine_probe, 0, sizeof(refine_probe));
    refine_probe.start_us = (uint32_t)released;
    refine_probe.active = true;
    rt_unlock();
    accepted &= usb_hub_touch(false,x,y);
    bool done = wait_final_present();
    uint32_t settle_us = (uint32_t)(now_us() - released);
    uint32_t gap50, gap95, age50, age95;
    compute_p50_p95(motion_probe.gaps,motion_probe.gap_n,&gap50,&gap95);
    compute_p50_p95(motion_probe.ages,motion_probe.age_n,&age50,&age95);
    rt_lock();
    uint32_t regress = g_rt.mixed_frames-mix;
    refine_probe.active = false;
    uint32_t first = refine_probe.first_us, refine_gap = refine_probe.max_gap_us;
    uint32_t refine_frames = refine_probe.frames;
    rt_unlock();
    bool ok = accepted && steady && done && regress == 0 && !motion_probe.wrong_size &&
              motion_probe.frames >= 20 && gap95 < 125000U && age95 < 150000U;
    im_shell_printf("RT LIVE %s size=%dx%d hold=%u inputs=%lu frames=%lu span_ms=%lu "
                    "gap_p50_us=%lu gap_p95_us=%lu max_gap_us=%lu age_p95_us=%lu "
                    "size_errors=%lu regress=%lu final16=%u settle_us=%lu first_us=%lu fine_gap_us=%lu fine_frames=%lu\r\n",
                    ok?"PASS":"FAIL",w,h,steady,(unsigned long)moves,
                    (unsigned long)motion_probe.frames,(unsigned long)span,
                    (unsigned long)gap50,(unsigned long)gap95,(unsigned long)motion_probe.max_gap,
                    (unsigned long)age95,(unsigned long)motion_probe.wrong_size,(unsigned long)regress,done,
                    (unsigned long)settle_us,(unsigned long)first,(unsigned long)refine_gap,(unsigned long)refine_frames);
}

static void run_reverse_test(int bursts)
{
    if (bursts < 2) bursts = 2;
    if (bursts > 10) bursts = 10;

    rt_worker_reset();
    rt_worker_set_tool(RT_TOOL_CAMERA);
    os_msleep(150U);

    rt_telemetry_t t0;
    rt_worker_get_telemetry(&t0);
    uint32_t frames0 = t0.presented_frames;
    uint32_t samples0 = t0.presented_samples;
    uint32_t mono0 = t0.present_monotonic_errors;
    uint32_t mixed0 = t0.mixed_frames;

    bool touch_ok = true;
    bool refine_ok = true;
    int completed = 0;

    for (int i = 0; i < bursts; i++) {
        bool left = ((i & 1) == 0);
        if (!reverse_burst(left)) {
            touch_ok = false;
            break;
        }
        completed++;

        rt_telemetry_t t;
        rt_worker_get_telemetry(&t);
        uint32_t passes_before = t.refine_passes;
        rt_lock();
        uint32_t version = g_rt.version;
        rt_unlock();

        if (i + 1 < bursts) {
            /* Do not wait for this refine to finish: as soon as a new
             * progressive refine starts, immediately reverse direction. */
            if (!reverse_wait_refine_start(passes_before,
                                           RT_REVERSE_REFINE_TIMEOUT_MS)) {
                refine_ok = false;
            }
        } else {
            /* Last burst: let the final progressive refine reach DONE. */
            uint32_t start_ms = sys_time_get_ms();
            while ((uint32_t)(sys_time_get_ms() - start_ms) < RT_REVERSE_DONE_TIMEOUT_MS) {
                rt_worker_get_telemetry(&t);
                rt_lock();
                bool shown = g_rt.last_present_version_valid && g_rt.last_present_version == version &&
                             g_rt.last_present_spp == g_rt.max_spp;
                rt_unlock();
                if (shown && t.state == RT_STATE_DONE && t.version == version) {
                    break;
                }
                os_msleep(10U);
            }
        }
    }

    rt_telemetry_t t;
    rt_worker_get_telemetry(&t);
    uint32_t frames = t.presented_frames - frames0;
    uint32_t samples = t.presented_samples - samples0;
    uint32_t mono = t.present_monotonic_errors - mono0;
    uint32_t mixed = t.mixed_frames - mixed0;
    rt_lock();
    bool final_shown = g_rt.last_present_version == g_rt.version && g_rt.last_present_spp == g_rt.max_spp;
    rt_unlock();
    bool ok = final_shown && mixed == 0U && t.state == RT_STATE_DONE && t.spp == t.target_spp &&
              touch_ok && refine_ok && completed == bursts &&
              frames > 0U && samples > 0U && mono == 0U;
    static const char *const state_names[] = {"preview", "refine", "done", "paused"};

    im_shell_printf(
        "RT REVERSE %s bursts=%d/%d touch=%u refine=%u frames=%lu samples=%lu "
        "mono_err=%lu mixed=%lu spp=%lu/%lu state=%s\r\n",
        ok ? "PASS" : "FAIL", completed, bursts,
        touch_ok ? 1U : 0U, refine_ok ? 1U : 0U,
        (unsigned long)frames, (unsigned long)samples,
        (unsigned long)mono, (unsigned long)mixed,
        (unsigned long)t.spp, (unsigned long)t.target_spp,
        state_names[t.state & 3]);
}

#endif /* RT_ON_BOARD */

int rt_worker_shell_cmd(int argc, char *argv[])
{
#if RT_ON_BOARD
    const char *sub = (argc >= 1) ? argv[0] : "status";
    if (strcmp(sub, "status") == 0) {
        rt_worker_print_status();
        return 0;
    }
    if (strcmp(sub, "aietest") == 0) {
        char buf[220];
        rt_core_aie_diag(buf, (int)sizeof(buf));
        im_shell_printf("AIE DIAG: %s\r\n", buf);
        return 0;
    }
    if (strcmp(sub, "verify") == 0) {
        bool was_paused = g_rt.paused;
        rt_worker_set_paused(true);
        os_msleep(60U);
        run_board_verify(false,false,false);
        run_board_verify(true,false,false);
        run_board_verify(true,true,false);
        run_board_verify(true,false,true);
        run_board_verify(true,true,true);
        rt_worker_set_paused(was_paused);
        return 0;
    }
    if (strcmp(sub, "live") == 0) {
        rt_tool_mode_t tool = argc >= 3 && strcmp(argv[2], "light") == 0 ?
                                  RT_TOOL_LIGHT : RT_TOOL_CAMERA;
        run_live_drag(argc >= 2 ? atoi(argv[1]) : 160,tool);
        return 0;
    }
    if (strcmp(sub, "reverse") == 0) {
        int bursts = (argc >= 2) ? atoi(argv[1]) : 4;
        run_reverse_test(bursts);
        return 0;
    }
    if (strcmp(sub, "bench") == 0) {
        bool was_paused = g_rt.paused;
        rt_worker_set_paused(true);
        os_msleep(80U);
        rt_scene_t sc;
        rt_scene_init_default(&sc);
        im_shell_printf("=== RT BENCH (aie_avail=%u) ===\r\n", rt_core_has_aie() ? 1U : 0U);
        run_stage_bench(&sc, 96, 72, 1U, false, false, 16, "96x72_sc");
        if (rt_core_has_aie()) {
            run_stage_bench(&sc, 96, 72, 1U, false, true, 16, "96x72_aie");
        }
        run_stage_bench(&sc, 128, 96, 1U, false, false, 16, "128x96_sc");
        if (rt_core_has_aie()) {
            run_stage_bench(&sc, 128, 96, 1U, false, true, 16, "128x96_aie");
        }
        run_stage_bench(&sc, 160, 120, 16U, true, false, 16, "160x120_sc16");
        if (rt_core_has_aie()) {
            run_stage_bench(&sc, 160, 120, 16U, true, true, 16, "160x120_aie16");
            run_stage_bench(&sc, 80,  142, 1U,  false, true, 16, "80x142_aie");
            run_stage_bench(&sc, 96,  170, 1U,  false, true, 16, "96x170_aie");
            run_stage_bench(&sc, 120, 214, 16U, true, true, 16, "120x214_aie16");
            run_stage_bench(&sc, 160, 284, 4U,  true, true, 16, "160x284_aie4");
        }
        rt_worker_set_paused(was_paused);
        rt_lock();
        bool saved_match = g_rt.match_resolution;
        int saved_w = g_rt.preview_w, saved_h = g_rt.preview_h;
        rt_unlock();
        rt_worker_set_preview_res(RT_PORTRAIT_PREV_W_FAST, RT_PORTRAIT_PREV_H_FAST);
        run_drag_sequence_bench(30);
        rt_worker_set_preview_res(RT_PORTRAIT_PREV_W_HI, RT_PORTRAIT_PREV_H_HI);
        run_drag_sequence_bench(30);
        rt_worker_set_preview_res(saved_w, saved_h);
        rt_lock(); g_rt.match_resolution = saved_match; rt_unlock();
        if (saved_match) run_drag_sequence_bench(30);
        rt_worker_reset();
        return 0;
    }
    if (strcmp(sub, "stress") == 0) {
        int sec = (argc >= 2) ? atoi(argv[1]) : 300;
        run_stress_test(sec);
        return 0;
    }
    if (strcmp(sub, "touch") == 0 && argc >= 4) {
        bool down = (strcmp(argv[1], "up") != 0);
        int x = atoi(argv[2]);
        int y = atoi(argv[3]);
        bool c = usb_hub_touch(down, x, y);
        im_shell_printf("RT TOUCH %s (%d,%d) consumed=%u\r\n",
                        down ? "DOWN" : "UP", x, y, c ? 1U : 0U);
        return 0;
    }
    if (strcmp(sub, "mode") == 0 && argc >= 2) {
        const char *m = argv[1];
        if (strcmp(m,"saver") == 0) rt_worker_set_saver(true);
        else if (strcmp(m,"wake") == 0) rt_worker_set_saver(false);
        else if (strcmp(m,"ball") == 0) rt_worker_set_tool(RT_TOOL_BALL);
        else if (strcmp(m,"add") == 0) rt_worker_add_ball();
        else if (strcmp(m,"drop") == 0) rt_worker_remove_ball();
        else if (strcmp(m,"portrait120") == 0) rt_worker_set_fine_res(120,214);
        else if (strcmp(m,"portrait160") == 0) rt_worker_set_fine_res(160,284);
        else if (strcmp(m,"portrait192") == 0) rt_worker_set_fine_res(192,342);
        else if (strcmp(m, "cam") == 0) rt_worker_set_tool(RT_TOOL_CAMERA);
        else if (strcmp(m, "light") == 0) rt_worker_set_tool(RT_TOOL_LIGHT);
        else if (strcmp(m, "pause") == 0) rt_worker_set_paused(true);
        else if (strcmp(m, "resume") == 0) rt_worker_set_paused(false);
        else if (strcmp(m, "reset") == 0 || strcmp(m, "studio") == 0) rt_worker_reset();
        else if (strcmp(m, "classic") == 0) rt_worker_select_scene(false);
        else if (strcmp(m, "res96") == 0) rt_worker_set_preview_res(96, 72);
        else if (strcmp(m, "res128") == 0) rt_worker_set_preview_res(128, 96);
        else if (strcmp(m, "fine160") == 0) rt_worker_set_fine_res(160, 120);
        else if (strcmp(m, "fine240") == 0) rt_worker_set_fine_res(240, 180);
        else if (strcmp(m, "fine320") == 0) rt_worker_set_fine_res(320, 240);
        else if (strcmp(m, "aie0") == 0) rt_worker_set_aie(false);
        else if (strcmp(m, "aie1") == 0) rt_worker_set_aie(true);
        else if (strcmp(m, "tile8") == 0) rt_worker_set_tile_size(8);
        else if (strcmp(m, "tile16") == 0) rt_worker_set_tile_size(16);
        else { im_shell_printf("unknown mode: %s\r\n", m); return -1; }
        rt_worker_print_status();
        return 0;
    }
    im_shell_printf("usage: usb_display rt [status|verify|live [120/160/192] [light]|reverse [bursts]|bench|stress <sec>|mode <...>]\r\n");
    return -1;
#else
    (void)argc; (void)argv;
    return 0;
#endif
}
