#ifndef SANDBOX_VIEW_H
#define SANDBOX_VIEW_H

/*
 * One camera, one projection, one viewport -- shared by every consumer.
 *
 * This module exists because the three previous copies of the view maths drifted
 * apart, and each copy drifted in a way that was invisible in its own test:
 *
 *   sandbox_render.c  built a basis from the camera struct
 *   sandbox_ray.c     built a second basis, with its own up-vector fallback
 *   sandbox_ui.c      built a third, and used the *screen* height for the aspect
 *                     ratio while the renderer used another height
 *
 * The result on the board was a scene rendered as if the viewport were the whole
 * panel, hit-tested against a viewport that was not, and drag-mapped through a
 * third set of numbers. A touch on a body missed by tens of pixels, and the
 * drawer sliced the planet in half. None of those failures is a bug in any one
 * file; they are what happens when the same arithmetic lives in three places.
 *
 * So: the camera is built here, the basis is built here, and the projection and
 * its inverse are here. Renderers and the UI both call into this, which makes
 * "where is that body on screen" have exactly one answer.
 */

#include <stdint.h>

#include "sandbox_sim.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The rectangle of the panel the 3D scene may touch.
 *
 * The drawer covers the bottom 40% of a 480x854 panel. Before this type existed
 * the renderers wrote the whole panel and the drawer was painted over the
 * result: 40% of every frame's rasterisation was thrown away, and -- because the
 * camera's aspect ratio came from the full 480x854 -- the part that survived was
 * squeezed. Rendering only into the viewport is both faster and the only way the
 * planet can sit in the middle of the part of the screen the player can see.
 */
typedef struct {
    int x, y;      /* top-left corner, in destination-buffer pixels */
    unsigned w, h; /* size in pixels; both must be non-zero to draw */
} sb_viewport_t;

/*
 * A built camera basis: right / up / forward in world space, plus the two
 * scalars projection needs.
 *
 * Kept separate from sb_camera_t so a frame builds it once and every body, every
 * ray and every hit test reuses it. The ray tracer previously rebuilt the basis
 * per pixel row; the UI rebuilt it per touch sample.
 */
typedef struct {
    sb_vec3_t eye;
    float right[3];
    float up[3];
    float fwd[3];
    float tan_half; /* tan(vertical fov / 2) */
    float aspect;   /* viewport width / height */
} sb_view_t;

/*
 * The orbit camera the game actually uses: eye on a sphere of `distance` around
 * `focus`, looking at it, with the aspect ratio taken from the viewport.
 *
 * pitch is clamped a little short of vertical because the up-vector falls back
 * to +z at the pole and the world would roll under the player's finger.
 *
 * Returned by value: it is 40 bytes of plain floats and callers build one per
 * frame.
 */
sb_camera_t sb_camera_orbit(sb_vec3_t focus, float yaw, float pitch,
                            float distance, const sb_viewport_t *vp);

/*
 * Fill *v from a camera. Safe on a degenerate camera (eye on target): the basis
 * falls back to looking down -z instead of producing NaNs, which would otherwise
 * spread across the whole frame through the projection.
 */
void sb_view_build(const sb_camera_t *cam, sb_view_t *v);

/*
 * Eye-relative view-space coordinates of a world point.
 *
 * Writes the point's position in the camera frame: vx along right, vy along up,
 * vz along forward (so vz is the distance in front of the eye).
 */
void sb_view_local(const sb_view_t *v, sb_vec3_t p, float *vx, float *vy,
                   float *vz);

/* Reject spheres lying beyond a side plane of the perspective viewport. */
int sb_view_sphere_visible(const sb_view_t *v, float x, float y, float z, float radius);

/*
 * Project a world point to pixels **local to the viewport**: (0,0) is its
 * top-left corner and (w,h) its bottom-right.
 *
 * *depth receives the distance in front of the eye. A point at or behind the eye
 * plane yields *depth <= 0 and must not be drawn; sx/sy are still written but
 * are meaningless in that case. Callers that want panel coordinates add the
 * viewport's own origin, which is the only place the two coordinate systems
 * differ.
 */
void sb_view_project(const sb_view_t *v, sb_vec3_t p, unsigned w, unsigned h,
                     float *sx, float *sy, float *depth);

/*
 * Convenience: build the basis from a camera and project in one call.
 *
 * Kept because a caller that has a camera but not a basis -- a test, or the
 * touch hit test -- should not have to spell out two steps. Hot paths build the
 * basis once and call sb_view_project.
 */
void sb_project(const sb_camera_t *cam, sb_vec3_t p, unsigned w, unsigned h,
                float *sx, float *sy, float *depth);

/*
 * Inverse of sb_view_project, for dragging: map a viewport pixel back onto the
 * plane through `focus` that faces the camera.
 *
 * The mapping is deliberately plane-based rather than ray-based. A body is
 * dragged by its own depth, and the camera focus is the only depth the scene has
 * a stable answer for; using the body's actual depth would make the body jump
 * the first time it moved toward or away from the eye.
 */
void sb_view_unproject(const sb_view_t *v, float x, float y, unsigned w,
                       unsigned h, sb_vec3_t focus, sb_vec3_t *out);

#ifdef __cplusplus
}
#endif

#endif /* SANDBOX_VIEW_H */
