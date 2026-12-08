/**
 * @file sandbox_ray.h
 * @brief 近景光线追踪路径。
 *
 * 远景用 impostor（见 sandbox_render.h），近景用这里。两条路互补的原因在
 * 设计文档 §5.3：拉远时视野里几十个天体，逐像素求交是 O(像素 × 天体数)；
 * 拉近时只剩一两个天体，代价反而低一个数量级。
 *
 * 与 impostor 的关键差别：impostor 反算的是**视空间**球面法线，等价于假设
 * 球心就在视线正下方；光追用真实的射球求交，法线由真实交点得出。天体在
 * 屏幕边缘或被拉近时，两者的差别就出来了。
 */
#ifndef SANDBOX_RAY_H
#define SANDBOX_RAY_H

#include <stdint.h>

#include "sandbox_sim.h"
#include "sandbox_texture.h"
#include "sandbox_view.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Bind the surface texture, or NULL for flat shading. */
void sb_ray_set_texture(const sb_texture_t *texture);

/**
 * @brief Bind one high-detail texture per body class (earth, mars, rock).
 *
 * The near path has at most a handful of bodies and the one that matters is the
 * subject of the close-up, so it always samples the 512x256 map of the body's own
 * class. Pass NULL for a class to fall back to the single texture set by
 * sb_ray_set_texture, then to the flat tint.
 */
void sb_ray_set_class_textures(const sb_texture_t *earth,
                               const sb_texture_t *mars,
                               const sb_texture_t *rock);

/**
 * @brief Simulated time, driving the surface spin.
 *
 * Must be simulated time, not frame count: a frame counter keeps the surface
 * turning while the simulation is paused and makes two captures of the same
 * physics state disagree.
 */
void sb_ray_set_sim_seconds(float seconds);

/**
 * @brief Render the scene by tracing one ray per pixel.
 *
 * Clears to `sky` first, then shades the nearest surface along each ray, so the
 * result is a complete frame -- the caller does not have to pre-fill.
 */
void sb_ray_render(const sb_world_t *world, const sb_camera_t *cam,
                   uint16_t *pixels, unsigned w_px, unsigned h_px, uint16_t sky);

/**
 * @brief Same, but trace at 1/scale resolution and replicate pixels.
 *
 * Design doc §7.2: the near view is usually one large body, so a 2x reduction is
 * invisible but costs a quarter of the rays. scale must be >= 1; 1 is the same
 * as sb_ray_render.
 *
 * The buffer is still w_px*h_px: only the internal trace grid shrinks.
 */
void sb_ray_render_scaled(const sb_world_t *world, const sb_camera_t *cam,
                          uint16_t *pixels, unsigned w_px, unsigned h_px,
                          uint16_t sky, unsigned scale);

/**
 * @brief Same, into a viewport sub-rectangle of a larger buffer.
 *
 * Only samples inside the union of the bodies' screen-space bounding boxes are
 * traced; the rest of the viewport is cleared and left alone. On the board this
 * is what makes the near path affordable at a third of the resolution instead of
 * a sixth: a close-up has one body in the middle and empty sky around it, and the
 * old code traced every ray of that emptiness.
 */
void sb_ray_render_scaled_view(const sb_world_t *world, const sb_camera_t *cam,
                               uint16_t *pixels, unsigned stride,
                               const sb_viewport_t *vp, uint16_t sky,
                               unsigned scale);

#ifdef __cplusplus
}
#endif

#endif /* SANDBOX_RAY_H */
