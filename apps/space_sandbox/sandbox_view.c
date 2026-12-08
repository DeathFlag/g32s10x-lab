#include "sandbox_view.h"

#include <math.h>
#include <stddef.h>

/*
 * Camera basis and projection: the single implementation.
 *
 * See sandbox_view.h for why this is one file rather than three. The short
 * version: the renderer, the tracer and the touch hit test each had their own
 * copy, they disagreed, and every disagreement showed up as a body that would
 * not stay under the finger.
 */

/* World up. The camera orbits, so this is the axis the pitch rotates around. */
#define k_world_up_y 1.0f

void sb_view_build(const sb_camera_t *cam, sb_view_t *v)
{
    if (!v)
        return;

    if (!cam) {
        *v = (sb_view_t){0};
        v->fwd[2] = -1.0f;
        v->up[1] = 1.0f;
        v->right[0] = 1.0f;
        v->tan_half = 0.5f;
        v->aspect = 1.0f;
        return;
    }

    v->eye = cam->eye;

    float fx = cam->target.x - cam->eye.x;
    float fy = cam->target.y - cam->eye.y;
    float fz = cam->target.z - cam->eye.z;
    float len = sqrtf(fx * fx + fy * fy + fz * fz);
    if (!(len > 1e-6f)) {
        /* Degenerate look-at: aim down -z rather than producing NaNs that would
         * propagate across the whole frame. */
        fx = 0.0f;
        fy = 0.0f;
        fz = -1.0f;
        len = 1.0f;
    }
    v->fwd[0] = fx / len;
    v->fwd[1] = fy / len;
    v->fwd[2] = fz / len;

    /* right = fwd x world_up. Looking straight down +y makes that cross product
     * degenerate, so the reference axis flips to +z -- the same fallback the
     * tracer used, now shared instead of duplicated. */
    float ux = 0.0f, uy = k_world_up_y, uz = 0.0f;
    if (fabsf(v->fwd[1]) > 0.999f) {
        ux = 0.0f;
        uy = 0.0f;
        uz = 1.0f;
    }

    float rx = v->fwd[1] * uz - v->fwd[2] * uy;
    float ry = v->fwd[2] * ux - v->fwd[0] * uz;
    float rz = v->fwd[0] * uy - v->fwd[1] * ux;

    const float rlen = sqrtf(rx * rx + ry * ry + rz * rz);
    if (!(rlen > 1e-6f)) {
        rx = 1.0f;
        ry = 0.0f;
        rz = 0.0f;
    } else {
        rx /= rlen;
        ry /= rlen;
        rz /= rlen;
    }
    v->right[0] = rx;
    v->right[1] = ry;
    v->right[2] = rz;

    /* up = right x fwd. Orthonormal by construction, so no renormalisation. */
    v->up[0] = ry * v->fwd[2] - rz * v->fwd[1];
    v->up[1] = rz * v->fwd[0] - rx * v->fwd[2];
    v->up[2] = rx * v->fwd[1] - ry * v->fwd[0];

    float fov = cam->fov > 0.01f ? cam->fov : 0.9f;
    if (fov > 3.0f)
        fov = 3.0f;
    v->tan_half = tanf(0.5f * fov);
    v->aspect = cam->aspect > 0.01f ? cam->aspect : 1.0f;
}

void sb_view_local(const sb_view_t *v, sb_vec3_t p, float *vx, float *vy,
                   float *vz)
{
    const float dx = p.x - v->eye.x;
    const float dy = p.y - v->eye.y;
    const float dz = p.z - v->eye.z;
    if (vx)
        *vx = dx * v->right[0] + dy * v->right[1] + dz * v->right[2];
    if (vy)
        *vy = dx * v->up[0] + dy * v->up[1] + dz * v->up[2];
    if (vz)
        *vz = dx * v->fwd[0] + dy * v->fwd[1] + dz * v->fwd[2];
}

int sb_view_sphere_visible(const sb_view_t *v, float x, float y, float z, float radius)
{
    if (!(radius > 0.0f) || z + radius <= 0.0f)
        return 0;
    const float horizontal = v->tan_half * v->aspect;
    const float dx = fabsf(x) - z * horizontal;
    const float dy = fabsf(y) - z * v->tan_half;
    const float radius2 = radius * radius;
    return (dx <= 0.0f || dx * dx <= radius2 * (1.0f + horizontal * horizontal)) &&
           (dy <= 0.0f || dy * dy <= radius2 * (1.0f + v->tan_half * v->tan_half));
}

void sb_view_project(const sb_view_t *v, sb_vec3_t p, unsigned w, unsigned h,
                     float *sx, float *sy, float *depth)
{
    if (!v)
        return;

    float vx = 0.0f, vy = 0.0f, vz = 0.0f;
    sb_view_local(v, p, &vx, &vy, &vz);

    const float safe_w = w > 0u ? (float)w : 1.0f;
    const float safe_h = h > 0u ? (float)h : 1.0f;

    if (depth)
        *depth = vz;

    /* Behind or on the eye plane: no meaningful screen position. Writing the
     * un-projected centre keeps the outputs defined for callers that ignore
     * depth, without pretending the point is visible. */
    if (!(vz > 1e-6f)) {
        if (sx)
            *sx = safe_w * 0.5f;
        if (sy)
            *sy = safe_h * 0.5f;
        return;
    }

    const float ndc_x = vx / (vz * v->tan_half * v->aspect);
    const float ndc_y = vy / (vz * v->tan_half);

    if (sx)
        *sx = (ndc_x * 0.5f + 0.5f) * safe_w;
    /* Screen y grows downward, so the view's up axis is negated. */
    if (sy)
        *sy = (0.5f - ndc_y * 0.5f) * safe_h;
}

void sb_project(const sb_camera_t *cam, sb_vec3_t p, unsigned w, unsigned h,
                float *sx, float *sy, float *depth)
{
    sb_view_t v;
    sb_view_build(cam, &v);
    sb_view_project(&v, p, w, h, sx, sy, depth);
}

void sb_view_unproject(const sb_view_t *v, float x, float y, unsigned w,
                       unsigned h, sb_vec3_t focus, sb_vec3_t *out)
{
    if (!v || !out)
        return;

    const float safe_w = w > 0u ? (float)w : 1.0f;
    const float safe_h = h > 0u ? (float)h : 1.0f;

    /* Normalised device coordinates of the pixel. */
    const float ndc_x = (x / safe_w) * 2.0f - 1.0f;
    const float ndc_y = 1.0f - (y / safe_h) * 2.0f;

    /* Half-extent of the view plane at the focus depth, in world units. The
     * focus sits on the camera axis, so its depth is the whole distance and the
     * extent is distance * tan(fov/2). */
    float dx = focus.x - v->eye.x;
    float dy = focus.y - v->eye.y;
    float dz = focus.z - v->eye.z;
    float depth = dx * v->fwd[0] + dy * v->fwd[1] + dz * v->fwd[2];
    if (!(depth > 1e-4f))
        return; /* the focus is behind the eye: nothing sensible to map onto */

    const float half_h = depth * v->tan_half;
    const float half_w = half_h * v->aspect;

    const float r = ndc_x * half_w;
    const float u = ndc_y * half_h;

    out->x = focus.x + v->right[0] * r + v->up[0] * u;
    out->y = focus.y + v->right[1] * r + v->up[1] * u;
    out->z = focus.z + v->right[2] * r + v->up[2] * u;
}

sb_camera_t sb_camera_orbit(sb_vec3_t focus, float yaw, float pitch,
                            float distance, const sb_viewport_t *vp)
{
    /* Clamp the pitch short of the pole: at exactly +/-pi/2 the eye sits on the
     * world-up axis and the basis fallback would roll the scene. */
    const float k_pitch_limit = 1.45f;
    if (pitch > k_pitch_limit)
        pitch = k_pitch_limit;
    if (pitch < -k_pitch_limit)
        pitch = -k_pitch_limit;

    /* A camera inside the scene has no useful view and divides by near-zero
     * distances downstream, so the distance floor is part of the contract rather
     * than a caller's problem. */
    const float k_min_distance = 0.35f;
    if (!(distance > k_min_distance))
        distance = k_min_distance;

    const float cp = cosf(pitch);
    const sb_camera_t cam = {
        .eye = {focus.x + distance * cp * sinf(yaw),
                focus.y - distance * sinf(pitch),
                focus.z + distance * cp * cosf(yaw)},
        .target = focus,
        .fov = 0.95f,
        .aspect = (vp && vp->h > 0u) ? (float)vp->w / (float)vp->h : 1.0f,
    };
    return cam;
}
