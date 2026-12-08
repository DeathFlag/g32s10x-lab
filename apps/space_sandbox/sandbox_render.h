#ifndef SANDBOX_RENDER_H
#define SANDBOX_RENDER_H

/*
 * Sphere impostor renderer.
 *
 * A body is drawn as a screen-space disc whose pixels are shaded as if they were
 * points on a lit sphere. This is the cheap half of the dual-path design: it
 * costs one disc per body per frame and needs no geometry, so it carries the
 * far field and the whole scene until the ray-traced path exists.
 *
 * Depends only on the portable physics types, so it builds for both the board
 * and the host regression.
 */

#include <stdint.h>

#include "sandbox_sim.h"
#include "sandbox_texture.h"
#include "sandbox_view.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Bind the surface texture.
 *
 * Pass NULL to fall back to the flat shaded tint. The renderer keeps the
 * pointer, not a copy, so the texture must outlive the frames drawn with it.
 */
void sb_render_set_texture(const sb_texture_t *texture);

/*
 * Two-level LOD (design doc §5.4): every body samples `low`; a body flagged as
 * selected samples `high` instead. Either may be NULL, in which case that level
 * falls back to the flat tint.
 *
 * The reason for two levels rather than one big map: a 512x256 RGB565 texture is
 * 256 KiB, and the panel shows a body at under 300 px most of the time, where
 * the difference from 256x128 is invisible.
 */
void sb_render_set_texture_lod(const sb_texture_t *high, const sb_texture_t *low);

/*
 * Per-body-class textures.
 *
 * The first version of this renderer bound one map for the whole frame, chosen
 * from the mass of body 0. Every body in the scene therefore came out with
 * Earth's continents painted on it, including the Mars-sized impactor and the
 * gravel, which is why the on-board capture showed "grey plastic balls" for
 * everything below planet size. A body now looks up its own class.
 *
 * `high` is the 512x256 map and `low` the 256x128 one for the same class; both
 * are bound at once and the choice between them is per body, by projected size.
 * Pass NULL for either to fall back to the other, or to the flat tint.
 */
void sb_render_set_class_textures(const sb_texture_t *earth_lo,
                                  const sb_texture_t *earth_hi,
                                  const sb_texture_t *mars_lo,
                                  const sb_texture_t *mars_hi,
                                  const sb_texture_t *rock_lo,
                                  const sb_texture_t *rock_hi);

/* How many class textures were actually staged into internal RAM, for the
 * status line. Staging is best-effort: a map that does not fit keeps its
 * flash-mapped pointer and still renders. */
unsigned sb_render_staged_classes(void);
void sb_render_set_type_texture(sb_body_type_t type, const sb_texture_t *low,
                                const sb_texture_t *high);

/*
 * Simulated time, for the surface spin.
 *
 * The spin phase must be a function of simulated time, not of the frame count:
 * a frame counter keeps the planet turning while the simulation is paused and
 * makes two captures of the same physics state disagree. Set once per frame
 * before rendering.
 */
void sb_render_set_sim_seconds(float seconds);
void sb_render_set_hz(int visible);

/* sb_camera_t is defined in sandbox_sim.h, next to the rest of the scene types.
 * Both render paths share it and neither includes the other. */

/*
 * Project a world point to pixel coordinates.
 *
 * Writes the pixel centre into *sx / *sy and the view-space distance into
 * *depth. A point at or behind the eye plane yields *depth <= 0 and must not be
 * drawn; sx/sy are still written but are meaningless in that case.
 */
void sb_project(const sb_camera_t *cam, sb_vec3_t p, unsigned w, unsigned h,
                float *sx, float *sy, float *depth);

/*
 * Draw every body in the world as a lit sphere impostor into a packed RGB565
 * buffer of w_px*h_px pixels, row stride = w_px.
 *
 * Bodies are drawn far to near so nearer ones win; a 16-bit depth buffer does
 * the same job more precisely, but painter's order is enough here because the
 * bodies are spheres that rarely interpenetrate. Bodies under three pixels
 * across are drawn as a single pixel so distant debris does not vanish.
 *
 * sky is the colour left in pixels no body covers.
 */
void sb_render_impostors(const sb_world_t *world, const sb_camera_t *cam,
                         uint16_t *pixels, unsigned w_px, unsigned h_px,
                         uint16_t sky);

/*
 * The same, but into a sub-rectangle of a larger buffer.
 *
 * stride is the destination row stride in pixels, vp is where the viewport
 * starts and how big it is. The camera's aspect ratio must already describe the
 * viewport, not the buffer; sb_camera_orbit takes care of that.
 *
 * This is the only entry point the board uses. Rendering the full panel and
 * painting the drawer over it wasted 40% of the rasterisation on every frame and
 * was why the planet sat off-centre: the camera was told the panel was the
 * viewport.
 */
void sb_render_impostors_view(const sb_world_t *world, const sb_camera_t *cam,
                              uint16_t *pixels, unsigned stride,
                              const sb_viewport_t *vp, uint16_t sky);

/*
 * Fraction of the frame covered by the projected discs of visible bodies,
 * summed and clamped to 1.0.
 *
 * This is the input to the dual-path decision: when a few bodies fill most of
 * the screen, per-pixel sphere shading is the right tool and the impostors'
 * small-angle approximation starts to show; when the screen is mostly empty,
 * impostors are far cheaper and indistinguishable.
 */
float sb_coverage(const sb_world_t *world, const sb_camera_t *cam,
                  unsigned w_px, unsigned h_px);

typedef enum {
    SB_PATH_NEAR = 0,    /* per-pixel sphere hit, higher detail */
    SB_PATH_IMPOSTOR = 1 /* screen-space impostor, cheaper */
} sb_path_t;

/* Hysteresis thresholds. Entering the impostor path needs more coverage than
 * staying on it: with a single threshold a camera parked on the boundary would
 * flip every frame and the detail would visibly shimmer. */
float sb_path_threshold_enter(void);
float sb_path_threshold_leave(void);

/* Choose a path for this coverage, honouring the hysteresis state. Stateful on
 * purpose; see sb_path_threshold_enter. */
sb_path_t sb_path_for_coverage(float coverage);

/* Forget which path was last used, so the next call decides from scratch. */
void sb_path_reset(void);

/*
 * Render one frame, picking the path from sb_coverage.
 *
 * Both paths write the same kind of buffer; the switch is an optimisation, not
 * a correctness boundary, and either path must always produce a usable frame.
 */
void sb_render_frame(const sb_world_t *world, const sb_camera_t *cam,
                     uint16_t *pixels, unsigned w_px, unsigned h_px,
                     uint16_t sky);

/*
 * The same, into a viewport sub-rectangle. This is what the board calls.
 *
 * The near/far decision is made from coverage measured against the *viewport*,
 * not the panel, so opening the drawer does not change which path is chosen.
 */
void sb_render_frame_view(const sb_world_t *world, const sb_camera_t *cam,
                          uint16_t *pixels, unsigned stride,
                          const sb_viewport_t *vp, uint16_t sky);

/*
 * Orbit trails.
 *
 * A short ring buffer of recent positions per body, sampled at a fixed simulated
 * interval rather than every step: sampling every step at 4 ms would fill 32
 * slots with the last 128 ms of motion, which is a smudge, not an orbit. At the
 * interval chosen here the buffer holds between a third and a whole orbit for a
 * body near the focus, which is where the shape of the trajectory is legible.
 *
 * The trail is drawn as segments with the tail fading out, so the line reads as
 * direction, not just as a path.
 */
enum { SB_TRAIL_POINTS = 64 };

typedef struct {
    sb_vec3_t point[SB_TRAIL_POINTS];
    sb_vec3_t sample_velocity;
    float sample_age;
    uint32_t body_id, anchor_id;
    uint8_t count; /* valid entries, oldest first */
    uint8_t head;  /* next write position */
} sb_trail_t;

typedef struct {
    sb_trail_t trail[SANDBOX_MAX_BODIES];
    float since_sample; /* simulated seconds since the last curvature check */
    int saver; /* Keep longer trails on the main bodies during unattended runs. */
} sb_trails_t;

void sb_trails_clear(sb_trails_t *t);

/* Append every body's current position. Call once per simulated step; the
 * function itself decides whether enough simulated time has passed. */
void sb_trails_sample(sb_trails_t *t, const sb_world_t *world, float dt);

/* Draw the trails for bodies with enough history, into a viewport sub-rect.
 * alpha strength fades linearly to the tail. */
void sb_trails_render(const sb_trails_t *t, const sb_world_t *world,
                      const sb_view_t *v, uint16_t *pixels, unsigned stride,
                      const sb_viewport_t *vp);

/* Scratch grid shared by the reduced-resolution sphere renderers. */
#define SB_RENDER_SCRATCH (256u * 448u) /* room for 1/2 of a 512x854 viewport */

/**
 * @brief Render the far scene at full size or use a smaller sample grid.
 * Half-size grids use bilinear reconstruction.
 *
 * Design doc §2 puts this trade explicitly: prefer lowering the internal render
 * resolution over letting the physics step drift with frame rate. One sample per
 * scale x scale block drops the rasterisation cost by scale squared, which is
 * what makes the far view fit its budget here.
 *
 * The output is still the viewport rectangle. scale 1 is the same as
 * sb_render_impostors_view.
 */
void sb_render_impostors_scaled(const sb_world_t *world, const sb_camera_t *cam,
                                uint16_t *pixels, unsigned stride,
                                const sb_viewport_t *vp, uint16_t sky,
                                unsigned scale);
void sb_render_saver(const sb_world_t *world, const sb_camera_t *cam,
                       uint16_t *pixels, unsigned stride, const sb_viewport_t *vp,
                       uint16_t sky, unsigned opacity);

#ifdef __cplusplus
}
#endif

#endif /* SANDBOX_RENDER_H */

