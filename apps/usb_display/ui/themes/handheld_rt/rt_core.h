#ifndef HANDHELD_RT_CORE_H
#define HANDHELD_RT_CORE_H

#include "rt_scene.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    RT_HIT_NONE   = 0,
    RT_HIT_SPHERE = 1,
    RT_HIT_FLOOR  = 2,
    RT_HIT_LIGHT  = 3
} rt_hit_kind_t;

typedef struct {
    float t;
    rt_vec3_t pos;
    rt_vec3_t normal;
    rt_hit_kind_t kind;
    int sphere_idx;
} rt_hit_t;

typedef struct {
    uint32_t primary_rays;
    uint32_t shadow_rays;
    uint32_t saver_contour_floor, saver_contour_diffuse, saver_contour_mirror;
    uint32_t reflect_rays;
    uint32_t mirror_hits_warm; /* diagnostic: mirror reflection rays hitting sphere 1 */
} rt_ray_counts_t;

typedef struct {
    int x0, y0;
    int x1, y1;
    uint32_t sample_idx;       /* 0-based sample index for current pass */
    uint32_t total_samples;    /* sample_idx + 1 (used for tonemap scale) */
    bool area_light_sample;    /* false = light center (preview), true = area jitter (refine) */
    bool subpixel_jitter;      /* false = pixel center, true = AA jitter for sample_idx > 0 */
    bool use_aie;              /* true = use AIE 128-bit 4-wide SIMD path when compiled in */
    bool write_rgb565;         /* true = write tonemapped RGB565 into out_rgb565 */
    bool fuse_preview_rgb565;  /* true = skip accum_rgb buffer and write RGB565 directly (1 spp preview) */
} rt_tile_job_t;

/* Build linear->sRGB ACES filmic lookup tables once before rendering. */
void rt_core_init(void);

/* Returns true if binary was built with RISC-V 128-bit AIE SIMD support. */
bool rt_core_has_aie(void);

/* Diagnostic helper: exercise individual AIE vector ops and format results into buf. */
void rt_core_aie_diag(char *buf, int buf_len);

/* Low-level geometry primitives (also exercised directly by unit tests). */
bool rt_intersect_sphere(rt_vec3_t orig, rt_vec3_t dir,
                         rt_vec3_t center, float r2,
                         float tmin, float tmax, float *t_out);

bool rt_intersect_plane_y(rt_vec3_t orig, rt_vec3_t dir,
                          float plane_y, float tmin, float tmax, float *t_out);

bool rt_intersect_light_quad(rt_vec3_t orig, rt_vec3_t dir,
                             rt_vec3_t center, float half_size,
                             float tmin, float tmax, float *t_out);

bool rt_intersect_closest(const rt_prepared_scene_t *s,
                          rt_vec3_t orig, rt_vec3_t dir,
                          float tmin, float tmax,
                          bool include_light, rt_hit_t *hit);

/* Early-exit any-hit occlusion check strictly in (tmin, tmax). */
bool rt_occluded_any(const rt_prepared_scene_t *s,
                     rt_vec3_t orig, rt_vec3_t dir,
                     float tmin, float tmax);

/* Deterministic stratified sample offset in [-half_size, +half_size] for area light. */
void rt_sample_light_offset(uint32_t seed, int px, int py, uint32_t sample_idx,
                            float half_size, float *ox, float *oz);

/* Deterministic sub-pixel offset in [0, 1) (exact 0.5 for sample_idx == 0 or disabled). */
void rt_sample_pixel_offset(uint32_t seed, int px, int py, uint32_t sample_idx,
                            bool jitter, float *ox, float *oy);

/* Trace a single primary ray (reference scalar implementation). */
rt_vec3_t rt_trace_primary_scalar(const rt_prepared_scene_t *s,
                                  int px, int py, uint32_t sample_idx,
                                  bool area_light, bool subpixel_jitter,
                                  rt_ray_counts_t *counts);

/* Convert a single linear RGB triplet (already averaged by 1/spp) to RGB565 with 2x2 Bayer dither. */
uint16_t rt_tonemap_pixel_rgb565(float r, float g, float b, int px, int py);

/* Convert a single linear RGB triplet to 8-bit sRGB (for host PPM/PNG verification). */
void rt_tonemap_pixel_rgb8(float r, float g, float b, uint8_t out_rgb[3]);

/* Render a tile [x0, x1) x [y0, y1) using scalar or AIE path.
 * accum_rgb has 3 floats per pixel (R,G,B) of size width*height*3; may be NULL if fuse_preview_rgb565 is true.
 * out_rgb565 has width*height pixels; may be NULL if write_rgb565 is false. */
void rt_render_tile(const rt_prepared_scene_t *s,
                    const rt_tile_job_t *job,
                    float *accum_rgb,
                    uint16_t *out_rgb565,
                    rt_ray_counts_t *counts,
                    uint32_t *intersect_us_out,
                    uint32_t *shade_us_out,
                    uint32_t *tonemap_us_out);

/* Four RGB565 quantizations of the same unquantized sRGB sample. Planes
 * are selected by destination pixel parity so the pattern stays panel-sized. */
#define RT_PANEL_PHASES 4
/* Project possible floor shadows once per fine scene. */
void rt_prepare_refine_visibility(rt_prepared_scene_t *s);

/* Build floor caster masks shared by the tiles on these saver scanlines. */
bool rt_prepare_saver_shadow_band(const rt_prepared_scene_t *s, int y0, int y1,
                                  rt_saver_shadow_band_t *band);

/* Accumulate a still-image sample and optionally emit all four panel phases. */
void rt_render_refine_tile(const rt_prepared_scene_t *s, const rt_tile_job_t *job,
                           float *accum, uint16_t *phases, rt_ray_counts_t *counts);

/* Accumulate consecutive still-image samples on one tile, caching sample-invariant
 * per-pixel light-hash terms and keeping tile accumulation L1-resident. If
 * final_batch is true, global accum writeback is skipped after emitting phases. */
void rt_render_refine_tile_batch(const rt_prepared_scene_t *s, const rt_tile_job_t *job,
                                 uint32_t samples, bool final_batch,
                                 float *accum, uint16_t *phases,
                                 rt_ray_counts_t *counts);

void rt_pack_fine_tile(const float *accum, uint16_t *phases, int width, int height,
                       const rt_tile_job_t *job);
void rt_upscale_fine_rgb565(const uint16_t *phases, int sw, int sh,
                            uint16_t *dst, int stride, int x, int y, int w, int h,
                            uint8_t brightness);

/* Centered interpolation of recovered sRGB with panel-space dithering.
 * saver_rgb selects the renderer's packed 0x00RRGGBB preview. */
bool rt_saver_filter_has_aie(void);
uint32_t rt_reconstruct_pixel(const uint16_t *phases, bool saver_rgb, int sw, int sh, int w, int h, int x, int y);
void rt_upscale_saver_rgb565(const uint16_t *src, bool saver_rgb, int sw, int sh, uint16_t *dst, int stride,
                             int dx, int dy, int w, int h, uint8_t brightness);

void rt_prepare_floor_cache(const rt_prepared_scene_t *s, rt_floor_cache_t *cache);
void rt_prepare_floor_view_shadows(const rt_prepared_scene_t *s, rt_floor_view_t *view);
void rt_antialias_motion(const rt_prepared_scene_t *s, const rt_tile_job_t *job,
                         uint16_t *dst, rt_ray_counts_t *counts);

#define RT_COVERAGE_WORDS(pixels) (((pixels)+31U)/32U)
void rt_antialias_saver(const rt_prepared_scene_t *s, const rt_tile_job_t *j,
                        uint16_t *dst, rt_ray_counts_t *count, uint32_t *outline);

void rt_antialias_saver_details(const rt_prepared_scene_t *s, const rt_tile_job_t *j,
                                 uint16_t *dst, rt_ray_counts_t *counts);

/* Fast RGB565 upscaler into an RGB565 framebuffer (panel stride = dst_stride_px).
 * Supports portrait 448x336 target viewport or arbitrary dst_w x dst_h. */
void rt_upscale_rgb565(const uint16_t *src, int src_w, int src_h,
                       uint16_t *dst, int dst_stride_px,
                       int dst_x, int dst_y, int dst_w, int dst_h,
                       uint8_t brightness);

#ifdef __cplusplus
}
#endif

#endif /* HANDHELD_RT_CORE_H */
