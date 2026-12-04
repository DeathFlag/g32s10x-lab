#ifndef HANDHELD_RT_WORKER_H
#define HANDHELD_RT_WORKER_H

#include "rt_core.h"
#include "rt_scene.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    RT_TOOL_CAMERA = 0,
    RT_TOOL_LIGHT  = 1,
    RT_TOOL_BALL = 2
} rt_tool_mode_t;

typedef enum {
    RT_STATE_PREVIEW = 0,
    RT_STATE_REFINE  = 1,
    RT_STATE_DONE    = 2,
    RT_STATE_PAUSED  = 3
} rt_render_state_t;

typedef struct {
    /* Current published frame metadata */
    int width;
    int height;
    uint32_t version;
    uint32_t spp;
    uint32_t target_spp;
    rt_render_state_t state;
    bool is_preview;
    bool studio;
    bool match_resolution;
    bool use_aie;
    bool paused;
    unsigned balls, impacts, physics_us, jet_launches, roll_impacts;
    bool saver, moving;
    bool saver_rgb;
    rt_tool_mode_t tool;
    float light_size;
    float light_x;
    float light_z;
    float cam_yaw_deg;
    float cam_pitch_deg;

    /* Per-frame timing breakdown (microseconds) */
    uint32_t frame_render_us;
    uint32_t saver_detail_us;
    uint32_t frame_intersect_us;
    uint32_t frame_shade_us;
    uint32_t frame_tonemap_us;
    uint32_t frame_blit_us;
    uint32_t frame_present_us;

    /* Cumulative/percentile stats */
    uint32_t boot_to_first_ms;
    uint32_t drag_fps_x10;
    uint32_t drag_frame_p50_us;
    uint32_t drag_frame_p95_us;
    uint32_t ev_to_submit_p50_us;
    uint32_t ev_to_submit_p95_us;
    uint32_t preview_frames;
    uint32_t refine_passes;
    uint32_t cancel_count;
    uint32_t mixed_frames;

    /* Presentation accounting. A frame/sample is counted once per submitted
     * frame (serial), even if the UI re-renders the same held slot repeatedly.
     * monotonic_errors counts out-of-order submissions, mixed_frames counts a
     * submission whose version is older than the current scene version. */
    uint32_t presented_frames;
    uint32_t presented_samples;
    uint32_t present_monotonic_errors;

    /* Last completed pass ray counts */
    rt_ray_counts_t rays;

    /* Heap & config */
    uint32_t heap_free;
    uint32_t heap_min_free;
    int preview_w;
    int preview_h;
    int fine_w;
    int fine_h;
    int tile_size;
} rt_telemetry_t;

/* Lifecycle */
void rt_worker_start(void);
void rt_worker_stop(void);

/* Scene controls (thread-safe; bump version and wake worker immediately) */
rt_tool_mode_t rt_worker_tool(void);
void rt_worker_set_tool(rt_tool_mode_t tool);
void rt_worker_toggle_pause(void);
void rt_worker_set_paused(bool paused);
void rt_worker_reset(void);
void rt_worker_set_saver(bool enable);
bool rt_worker_is_saver(void);
int rt_worker_add_ball(void);
void rt_worker_remove_ball(void);
void rt_worker_ball_down(int x, int y, uint64_t ev_us);
void rt_worker_ball_move(int x, int y, uint64_t ev_us);
void rt_worker_ball_up(uint64_t ev_us);
void rt_worker_select_scene(bool studio);
void rt_worker_set_dragging(bool dragging, uint64_t event_us);
void rt_worker_drag_camera(float dyaw, float dpitch, uint64_t event_us);
void rt_worker_drag_light(float dx, float dz, uint64_t event_us);
void rt_worker_set_light_size(float size, uint64_t event_us);
void rt_worker_step_light_size(float delta, uint64_t event_us);
void rt_worker_toggle_preview_res(void);
void rt_worker_set_preview_res(int w, int h);
void rt_worker_cycle_fine_res(void);
void rt_worker_set_fine_res(int w, int h);
void rt_worker_toggle_aie(void);
void rt_worker_set_aie(bool enable);
void rt_worker_set_tile_size(int tile);
void rt_worker_set_max_spp(uint32_t max_spp);
void rt_worker_toggle_perf_panel(void);
bool rt_worker_perf_panel_visible(void);

/* Display integration (called from RX/UI thread) */
bool rt_worker_needs_redraw(void);
bool rt_worker_can_skip_idle(void);
void rt_worker_mark_ui_dirty(void);

/* Acquire read-only pointer to latest complete RGB565 frame.
 * Returns pointer and fills w/h/telemetry. On host (no worker thread), renders
 * a synchronous 1 spp preview frame on demand if none exists yet. */
const uint16_t *rt_worker_lock_frame(int *out_w, int *out_h, rt_telemetry_t *out_tel);
void rt_worker_unlock_frame(void);
void rt_worker_record_present(uint32_t blit_us, uint32_t total_submit_us);

/* Telemetry & shell commands */
void rt_worker_get_telemetry(rt_telemetry_t *out_tel);
void rt_worker_print_status(void);
int  rt_worker_shell_cmd(int argc, char *argv[]);

#ifdef __cplusplus
}
#endif

#endif /* HANDHELD_RT_WORKER_H */
