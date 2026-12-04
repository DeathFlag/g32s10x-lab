#ifndef HANDHELD_RT_SCENE_H
#define HANDHELD_RT_SCENE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RT_DEFAULT_SEED         0x52543130U /* "RT10" */
#define RT_MAX_SPHERES          8
#define RT_MAX_REFLECT_DEPTH    3

#define RT_PREVIEW_W_FAST       96
#define RT_PREVIEW_H_FAST       72
#define RT_PREVIEW_W_HI         128
#define RT_PREVIEW_H_HI         96
#define RT_FINE_W_DEFAULT       160
#define RT_FINE_H_DEFAULT       120
#define RT_STRESS_W_MED         240
#define RT_STRESS_H_MED         180
#define RT_STRESS_W_MAX         320
#define RT_STRESS_H_MAX         240

/* Fullscreen 9:16 portrait resolutions (exact/clean scale to 480x854, width % 4 == 0 for AIE) */
#define RT_PORTRAIT_PREV_W_FAST 80
#define RT_PORTRAIT_PREV_H_FAST 142
#define RT_PORTRAIT_PREV_W_HI   96
#define RT_PORTRAIT_PREV_H_HI   170
#define RT_PORTRAIT_FINE_W_FAST 120
#define RT_PORTRAIT_FINE_H_FAST 214
#define RT_PORTRAIT_FINE_W_DEF  160
#define RT_PORTRAIT_FINE_H_DEF  284
#define RT_PORTRAIT_FINE_W_MAX  192
#define RT_PORTRAIT_FINE_H_MAX  342

#define RT_DEFAULT_MAX_SPP      16U

/* The floor-mounted air rail spans the downhill edge of the saver table. */
#define RT_SAVER_JET_X_MIN       (-2.60f)
#define RT_SAVER_JET_X_MAX       (-2.12f)
#define RT_SAVER_JET_HALF_Z      2.58f

typedef struct {
    float x, y, z;
} rt_vec3_t;

typedef enum {
    RT_MAT_DIFFUSE = 0,
    RT_MAT_MIRROR  = 1
} rt_mat_type_t;

typedef struct {
    rt_vec3_t center;
    float radius;
    rt_vec3_t albedo;
    float reflectivity;
    rt_mat_type_t mat;
    bool enabled;
} rt_sphere_t;

typedef struct {
    rt_vec3_t center;
    float size;       /* side length of downward-facing square emitter */
    float power;      /* constant total radiant power for area normalization */
    rt_vec3_t color;
    bool visible;     /* show physical emitter quad in primary/reflected rays */
} rt_area_light_t;

typedef struct {
    rt_vec3_t target;
    float yaw;        /* radians around +Y, 0 along +Z */
    float pitch;      /* elevation radians above XZ plane */
    float distance;   /* distance from target */
    float fov_deg;    /* vertical field of view in degrees */
} rt_camera_t;

typedef struct {
    rt_camera_t cam;
    rt_sphere_t spheres[RT_MAX_SPHERES];
    rt_area_light_t light;
    float floor_y;
    float floor_tile_size;
    rt_vec3_t floor_light;
    rt_vec3_t floor_dark;
    rt_vec3_t bg_horizon;
    rt_vec3_t bg_zenith;
    bool studio;
    bool saver_ramp;
    uint32_t seed;
    uint8_t max_mirror_depth;
    bool floor_enabled;
    bool shadows_enabled;
} rt_scene_t;

/* Fixed-step simulation state, separate from the immutable render snapshot. */
typedef struct {
    rt_vec3_t velocity[RT_MAX_SPHERES];
    float jet_impulse_x[RT_MAX_SPHERES], jet_impulse_z[RT_MAX_SPHERES];
    uint8_t jet_steps[RT_MAX_SPHERES], jet_cooldown;
    uint32_t jet_launches, roll_impacts;
    int held;
    float grab_depth;
    rt_vec3_t grab_offset;
    uint32_t remainder_us, phase_ticks, collisions;
    bool awake, saver;
    rt_camera_t home_camera;
    rt_vec3_t home_light;
} rt_play_t;

void rt_play_init(rt_play_t *play);
unsigned rt_scene_ball_count(const rt_scene_t *scene);
int rt_play_add(rt_scene_t *scene, rt_play_t *play, const rt_vec3_t *where);
bool rt_play_grab(const rt_scene_t *scene, rt_play_t *play, int x, int y);
bool rt_play_drag(rt_scene_t *scene, rt_play_t *play, int x, int y, float seconds);
void rt_play_release(rt_play_t *play, bool toss);
bool rt_play_advance(rt_scene_t *scene, rt_play_t *play, uint32_t elapsed_us);
void rt_play_saver(rt_scene_t *scene, rt_play_t *play, bool enable);

/* World-space irradiance for the floor during camera motion. */
#define RT_FLOOR_GRID 129
#define RT_SHADOW_GRID 97
typedef struct {
    float value[RT_FLOOR_GRID][RT_FLOOR_GRID];
    float shadow[RT_SHADOW_GRID][RT_SHADOW_GRID];
    float shadow_x0, shadow_x1, shadow_z0, shadow_z1;
    float shadow_inv_dx, shadow_inv_dz;
    bool shadow_bounds;
    bool has_shadow_grid;
} rt_floor_cache_t;

typedef struct {
    float hx[4], hz[4], dx[4], dy[4], dz[4], mix[4], fog[4];
} rt_floor_view_packet_t;

#define RT_FLOOR_VIEW_PACKETS (RT_PORTRAIT_FINE_W_MAX * RT_PORTRAIT_FINE_H_MAX / 4U)

typedef struct {
    rt_floor_view_packet_t packets[RT_FLOOR_VIEW_PACKETS];
    uint8_t valid[RT_FLOOR_VIEW_PACKETS];
} rt_floor_view_buffer_t;

typedef struct {
    rt_floor_view_packet_t *packets;
    uint8_t *valid;
    bool fill;
    float shadow_x0, shadow_x1, shadow_z0, shadow_z1;
    bool shadow_bounds;
} rt_floor_view_t;

typedef struct {
    int left, right, top, bottom;
} rt_screen_rect_t;

#define RT_SAVER_SHADOW_BINS 16
#define RT_SAVER_SHADOW_BAND_ROWS 64

typedef struct {
    int y0, y1;
    uint8_t caster[RT_SAVER_SHADOW_BAND_ROWS][RT_PORTRAIT_FINE_W_MAX / 4];
} rt_saver_shadow_band_t;

typedef struct {
    float lo, hi, scale;
    uint8_t casters[RT_SAVER_SHADOW_BINS];
} rt_shadow_axis_t;

/* Precomputed per-frame / per-resolution constants to minimize per-ray work. */
typedef struct {
    int width;
    int height;
    const rt_floor_cache_t *floor_cache;
    const rt_floor_view_t *floor_view;
    const rt_saver_shadow_band_t *saver_shadow_scanlines;
    float ray_length_max;
    bool motion; /* single-pass motion shading */
    bool saver_rgb; /* packed recovered RGB8 in an aligned motion preview */
    bool saver_fast; /* use the conservative saver raster bounds */
    bool saver_ramp; /* draw the floor-mounted air rail */
    bool saver_reflect_aie; /* this frame allows AIE for secondary intersections */
    float inv_w;
    float inv_h;

    rt_vec3_t cam_pos;
    rt_vec3_t cam_right;
    rt_vec3_t cam_up;
    rt_vec3_t cam_fwd;

    /* Ray direction before normalization:
     * dir(u, v) = ray_origin_dir + u * ray_du + v * ray_dv
     * where u in [0, width), v in [0, height). */
    rt_vec3_t ray_tl;
    rt_vec3_t ray_du;
    rt_vec3_t ray_dv;

    /* Sphere constants + camera-relative precomputed oc & c = dot(oc,oc) - r^2 */
    unsigned enabled_mask;
    unsigned saver_shadow_mask[RT_MAX_SPHERES];
    float saver_shadow_band[RT_MAX_SPHERES];
    float saver_floor_to_caster_y[RT_MAX_SPHERES];
    float saver_floor_to_caster_y2[RT_MAX_SPHERES];
    rt_shadow_axis_t saver_shadow_x, saver_shadow_z;
    unsigned saver_shadow_unbounded;
    float saver_mirror_min_normal2;
    uint8_t saver_reflect_positive[3], saver_reflect_negative[3];
    /* One reflected ray against four adjacent spheres per AIE load. */
    float saver_reflect_spheres[4][RT_MAX_SPHERES] __attribute__((aligned(16)));
    int sphere_end; /* index after the last enabled sphere */
    rt_screen_rect_t bounds[RT_MAX_SPHERES], light_bounds;
    rt_screen_rect_t floor_shadow[RT_MAX_SPHERES];
    float refine_sh_x0[RT_MAX_SPHERES];
    float refine_sh_x1[RT_MAX_SPHERES];
    float refine_sh_z0[RT_MAX_SPHERES];
    float refine_sh_z1[RT_MAX_SPHERES];
    bool refine_sh_world[RT_MAX_SPHERES];
    bool refine_visibility_ready;
    rt_vec3_t sp_center[RT_MAX_SPHERES];
    float sp_r[RT_MAX_SPHERES];
    float sp_r2[RT_MAX_SPHERES];
    float sp_inv_r[RT_MAX_SPHERES];
    rt_vec3_t sp_cam_oc[RT_MAX_SPHERES];
    float sp_cam_c[RT_MAX_SPHERES];
    rt_vec3_t sp_albedo[RT_MAX_SPHERES];
    float sp_reflect[RT_MAX_SPHERES];
    uint8_t sp_mat[RT_MAX_SPHERES];
    uint8_t sp_enabled[RT_MAX_SPHERES];

    /* Floor constants */
    float floor_y;
    float cam_minus_floor_y;
    float floor_inv_tile;
    float pixel_angle;
    rt_vec3_t floor_light;
    rt_vec3_t floor_dark;
    bool floor_enabled;

    /* Area light constants */
    rt_vec3_t light_center;
    float light_half_size;
    rt_vec3_t light_radiance; /* color * power / (4*pi) scaled for linear studio look */
    rt_vec3_t light_emit_rgb; /* direct visible softbox brightness */
    bool light_visible;

    /* Background gradient */
    rt_vec3_t bg_horizon;
    rt_vec3_t bg_zenith;
    rt_vec3_t bg_delta;

    bool studio;
    uint32_t seed;
    uint8_t max_mirror_depth;
    bool shadows_enabled;
} rt_prepared_scene_t;

void rt_scene_init_reference(rt_scene_t *scene);
void rt_scene_init_default(rt_scene_t *scene);
void rt_scene_orbit_camera(rt_scene_t *scene, float dyaw, float dpitch);
void rt_scene_move_light(rt_scene_t *scene, float dx, float dz);
void rt_scene_set_light_size(rt_scene_t *scene, float size);
void rt_scene_prepare(const rt_scene_t *scene, int width, int height, rt_prepared_scene_t *out);
rt_vec3_t rt_camera_position(const rt_camera_t *cam);

#ifdef __cplusplus
}
#endif

#endif /* HANDHELD_RT_SCENE_H */
