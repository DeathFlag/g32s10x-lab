#include "rt_scene.h"
#include <math.h>
#include <string.h>

#define RT_PI_F          3.14159265f
#define RT_DEG2RAD_F     (RT_PI_F / 180.0f)
#define RT_PITCH_MIN_F   0.08f   /* ~4.6 deg, keeps camera strictly above y=0 floor */
#define RT_PITCH_MAX_F   1.38f   /* ~79.1 deg, avoids zenith gimbal degeneracy */
#define RT_LIGHT_MIN_X   -3.00f
#define RT_LIGHT_MAX_X    3.00f
#define RT_LIGHT_MIN_Z   -2.60f
#define RT_LIGHT_MAX_Z    3.20f
#define RT_LIGHT_MIN_SZ   0.15f
#define RT_LIGHT_MAX_SZ   1.80f

static inline float rt_clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static inline rt_vec3_t v3(float x, float y, float z)
{
    rt_vec3_t r = {x, y, z};
    return r;
}

static inline rt_vec3_t v3_sub(rt_vec3_t a, rt_vec3_t b)
{
    return v3(a.x - b.x, a.y - b.y, a.z - b.z);
}

static inline rt_vec3_t v3_add(rt_vec3_t a, rt_vec3_t b)
{
    return v3(a.x + b.x, a.y + b.y, a.z + b.z);
}

static inline rt_vec3_t v3_scale(rt_vec3_t a, float s)
{
    return v3(a.x * s, a.y * s, a.z * s);
}

static inline float v3_dot(rt_vec3_t a, rt_vec3_t b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

static inline rt_vec3_t v3_cross(rt_vec3_t a, rt_vec3_t b)
{
    return v3(a.y * b.z - a.z * b.y,
              a.z * b.x - a.x * b.z,
              a.x * b.y - a.y * b.x);
}

static inline rt_vec3_t v3_norm(rt_vec3_t a)
{
    float d = v3_dot(a, a);
    if (d <= 1e-20f) {
        return v3(0.0f, 0.0f, -1.0f);
    }
    return v3_scale(a, 1.0f / sqrtf(d));
}

rt_vec3_t rt_camera_position(const rt_camera_t *cam)
{
    float cp = cosf(cam->pitch);
    float sp = sinf(cam->pitch);
    float sy = sinf(cam->yaw);
    float cy = cosf(cam->yaw);
    return v3(cam->target.x + cam->distance * cp * sy,
              cam->target.y + cam->distance * sp,
              cam->target.z + cam->distance * cp * cy);
}

void rt_scene_init_reference(rt_scene_t *s)
{
    memset(s, 0, sizeof(*s));

    /* Exact default camera: pos (1.60, 1.95, 4.90), target (0, 0.65, 0), fov 42 deg */
    const float dx = 1.60f - 0.0f;
    const float dy = 1.95f - 0.65f;
    const float dz = 4.90f - 0.0f;
    const float horiz = sqrtf(dx * dx + dz * dz);
    s->cam.target = v3(0.0f, 0.65f, 0.0f);
    s->cam.distance = sqrtf(dx * dx + dy * dy + dz * dz);
    s->cam.yaw = atan2f(dx, dz);
    s->cam.pitch = atan2f(dy, horiz);
    s->cam.fov_deg = 42.0f;

    /* Sphere 0: neutral high-reflectivity mirror sphere */
    s->spheres[0].center = v3(-0.95f, 0.72f, 0.0f);
    s->spheres[0].radius = 0.72f;
    s->spheres[0].albedo = v3(0.94f, 0.96f, 0.98f);
    s->spheres[0].reflectivity = 0.92f;
    s->spheres[0].mat = RT_MAT_MIRROR;
    s->spheres[0].enabled = true;

    /* Sphere 1: warm matte orange sphere */
    s->spheres[1].center = v3(0.48f, 0.65f, 0.0f);
    s->spheres[1].radius = 0.65f;
    s->spheres[1].albedo = v3(0.96f, 0.36f, 0.09f);
    s->spheres[1].reflectivity = 0.0f;
    s->spheres[1].mat = RT_MAT_DIFFUSE;
    s->spheres[1].enabled = true;

    /* Procedural dual-gray checkerboard floor at y = 0 */
    s->floor_y = 0.0f;
    s->floor_tile_size = 0.55f;
    s->floor_light = v3(0.76f, 0.77f, 0.79f);
    s->floor_dark  = v3(0.20f, 0.22f, 0.26f);
    s->floor_enabled = true;

    /* Square ceiling area light at (-1.2, 2.65, 1.15), facing down, side 0.65 */
    s->light.center = v3(-1.20f, 2.65f, 1.15f);
    s->light.size = 0.65f;
    s->light.power = 12.5f;
    s->light.color = v3(1.00f, 0.97f, 0.92f);
    s->light.visible = true;

    /* Deep blue-gray studio backdrop for crisp mirror sphere silhouette */
    s->bg_horizon = v3(0.10f, 0.14f, 0.22f);
    s->bg_zenith  = v3(0.025f, 0.04f, 0.08f);

    s->seed = RT_DEFAULT_SEED;
    s->max_mirror_depth = 1U;
    s->shadows_enabled = true;
}

void rt_scene_init_default(rt_scene_t *s)
{
    rt_scene_init_reference(s);
    s->studio = true;
    s->cam.target = v3(-0.20f, 0.85f, 0.08f);
    s->cam.distance = 4.65f;
    s->cam.yaw = 0.18f;
    s->cam.pitch = 0.21f;
    s->cam.fov_deg = 35.0f;
    s->spheres[0].center = v3(-0.48f, 0.93f, -0.12f);
    s->spheres[0].radius = 0.93f;
    s->spheres[1].center = v3(0.62f, 0.45f, 0.65f);
    s->spheres[1].radius = 0.45f;
    s->spheres[1].albedo = v3(0.92f, 0.19f, 0.045f);
    s->light.center = v3(0.05f, 2.85f, 0.95f);
    s->light.size = 0.85f;
    s->light.power = 12.0f;
    s->floor_light = v3(0.20f, 0.24f, 0.28f);
    s->floor_dark = v3(0.11f, 0.14f, 0.17f);
    s->floor_tile_size = 0.68f;
    s->bg_horizon = v3(0.090f, 0.134f, 0.155f);
    s->bg_zenith = v3(0.009f, 0.018f, 0.034f);
}

void rt_scene_orbit_camera(rt_scene_t *s, float dyaw, float dpitch)
{
    s->cam.yaw += dyaw;
    if (s->cam.yaw > RT_PI_F) {
        s->cam.yaw -= 2.0f * RT_PI_F;
    } else if (s->cam.yaw < -RT_PI_F) {
        s->cam.yaw += 2.0f * RT_PI_F;
    }
    s->cam.pitch = rt_clampf(s->cam.pitch + dpitch, RT_PITCH_MIN_F, RT_PITCH_MAX_F);
}

void rt_scene_move_light(rt_scene_t *s, float dx, float dz)
{
    s->light.center.x = rt_clampf(s->light.center.x + dx, RT_LIGHT_MIN_X, RT_LIGHT_MAX_X);
    s->light.center.z = rt_clampf(s->light.center.z + dz, RT_LIGHT_MIN_Z, RT_LIGHT_MAX_Z);
}

void rt_scene_set_light_size(rt_scene_t *s, float size)
{
    s->light.size = rt_clampf(size, RT_LIGHT_MIN_SZ, RT_LIGHT_MAX_SZ);
}

/* Project a camera-aligned bounding box around the sphere. Taking extrema
 * at both depths keeps the bound conservative for off-axis spheres. */
static void projected_interval(float c, float z, float r, float half, int pixels,
                               int *start, int *end)
{
    *start = 0;
    *end = pixels;
    if (z <= r + 0.001f) return;
    float lo = fminf((c-r)/(z-r), (c-r)/(z+r));
    float hi = fmaxf((c+r)/(z-r), (c+r)/(z+r));
    *start = (int)rt_clampf((0.5f + 0.5f * lo / half) * pixels - 1, 0, (float)pixels);
    *end = (int)rt_clampf((0.5f + 0.5f * hi / half) * pixels + 2, 0, (float)pixels);
}

/* Project the emitter corners. If it crosses the near plane, keep the full
 * screen conservative bound. Reflected rays never use this camera bound. */
static void prepare_light_bounds(rt_prepared_scene_t *p, float half_w, float half_h)
{
    p->light_bounds.right = p->width;
    p->light_bounds.bottom = p->height;
    if (!p->light_visible) return;

    float lo_x = 1.0f, hi_x = 0.0f, lo_y = 1.0f, hi_y = 0.0f;
    for (int i = 0; i < 4; ++i) {
        rt_vec3_t corner = p->light_center;
        corner.x += (i & 1) ? p->light_half_size : -p->light_half_size;
        corner.z += (i & 2) ? p->light_half_size : -p->light_half_size;
        rt_vec3_t to_corner = v3_sub(corner, p->cam_pos);
        float depth = v3_dot(to_corner, p->cam_fwd);
        if (depth <= 0.001f) return;

        float x = 0.5f + 0.5f * v3_dot(to_corner, p->cam_right) / (half_w * depth);
        float y = 0.5f - 0.5f * v3_dot(to_corner, p->cam_up) / (half_h * depth);
        lo_x = fminf(lo_x, x);
        hi_x = fmaxf(hi_x, x);
        lo_y = fminf(lo_y, y);
        hi_y = fmaxf(hi_y, y);
    }
    p->light_bounds.left = (int)rt_clampf(lo_x * p->width - 2, 0, (float)p->width);
    p->light_bounds.right = (int)rt_clampf(hi_x * p->width + 2, 0, (float)p->width);
    p->light_bounds.top = (int)rt_clampf(lo_y * p->height - 2, 0, (float)p->height);
    p->light_bounds.bottom = (int)rt_clampf(hi_y * p->height + 2, 0, (float)p->height);
}

void rt_scene_prepare(const rt_scene_t *s, int width, int height, rt_prepared_scene_t *p)
{
    memset(p, 0, sizeof(*p));
    p->width = width > 0 ? width : 1;
    p->height = height > 0 ? height : 1;
    p->inv_w = 1.0f / (float)p->width;
    p->inv_h = 1.0f / (float)p->height;

    p->cam_pos = rt_camera_position(&s->cam);
    p->cam_fwd = v3_norm(v3_sub(s->cam.target, p->cam_pos));
    p->cam_right = v3_norm(v3_cross(p->cam_fwd, v3(0.0f, 1.0f, 0.0f)));
    p->cam_up = v3_cross(p->cam_right, p->cam_fwd);

    float aspect = (float)p->width * p->inv_h;
    float half_h = tanf(0.5f * s->cam.fov_deg * RT_DEG2RAD_F);
    float half_w;
    if (aspect < 1.0f) {
        /* Portrait fullscreen (9:16): preserve comfortable horizontal framing so
         * both spheres, mirror reflection, floor shadows, and softbox fit cleanly. */
        half_w = half_h * 1.15f;
        half_h = half_w / aspect;
    } else {
        half_w = half_h * aspect;
    }

    /* Unnormalized ray direction for continuous pixel coordinates (px, py)
     * where pixel center is (x + 0.5, y + 0.5):
     *   ndc_x = (2 * px / W - 1) * half_w
     *   ndc_y = (1 - 2 * py / H) * half_h
     *   dir   = cam_fwd + ndc_x * cam_right + ndc_y * cam_up
     *         = ray_tl + px * ray_du + py * ray_dv */
    p->ray_length_max = sqrtf(1.0f + half_w*half_w + half_h*half_h);
    p->ray_du = v3_scale(p->cam_right, 2.0f * half_w * p->inv_w);
    p->ray_dv = v3_scale(p->cam_up, -2.0f * half_h * p->inv_h);
    p->ray_tl = v3_add(p->cam_fwd,
                       v3_sub(v3_scale(p->cam_up, half_h),
                              v3_scale(p->cam_right, half_w)));

    for (int i = 0; i < RT_MAX_SPHERES; i++) {
        if (!s->spheres[i].enabled) continue;
        p->sphere_end = i + 1;
        p->enabled_mask |= 1U << i;
        p->sp_center[i] = s->spheres[i].center;
        rt_vec3_t rel = v3_sub(p->sp_center[i], p->cam_pos);
        float z = v3_dot(rel, p->cam_fwd);
        projected_interval(v3_dot(rel, p->cam_right), z, s->spheres[i].radius,
                           half_w, p->width, &p->bounds[i].left, &p->bounds[i].right);
        projected_interval(-v3_dot(rel, p->cam_up), z, s->spheres[i].radius,
                           half_h, p->height, &p->bounds[i].top, &p->bounds[i].bottom);
        p->sp_r[i] = s->spheres[i].radius;
        p->sp_r2[i] = s->spheres[i].radius * s->spheres[i].radius;
        p->sp_inv_r[i] = (s->spheres[i].radius > 1e-6f) ? (1.0f / s->spheres[i].radius) : 0.0f;
        p->sp_cam_oc[i] = v3_sub(p->cam_pos, s->spheres[i].center);
        p->sp_cam_c[i] = v3_dot(p->sp_cam_oc[i], p->sp_cam_oc[i]) - p->sp_r2[i];
        p->sp_albedo[i] = s->spheres[i].albedo;
        p->sp_reflect[i] = s->spheres[i].reflectivity;
        p->sp_mat[i] = (uint8_t)s->spheres[i].mat;
        p->sp_enabled[i] = s->spheres[i].enabled ? 1U : 0U;
    }

    p->saver_ramp = s->saver_ramp;
    p->studio = s->studio && !s->saver_ramp;
    p->pixel_angle = 2.0f * half_w * p->inv_w;
    p->floor_y = s->floor_y;
    p->cam_minus_floor_y = p->cam_pos.y - s->floor_y;
    p->floor_inv_tile = (s->floor_tile_size > 1e-5f) ? (1.0f / s->floor_tile_size) : 1.0f;
    p->floor_light = s->floor_light;
    p->floor_dark = s->floor_dark;
    p->floor_enabled = s->floor_enabled;

    p->light_center = s->light.center;
    p->light_half_size = 0.5f * s->light.size;
    /* Total power is held constant regardless of emitter area so resizing the
     * square light changes shadow softness cleanly without exposure shift. */
    p->light_radiance = v3_scale(s->light.color, s->light.power);
    /* Physical emitter appearance: slightly brighter when smaller (same flux/area),
     * softly clamped so it reads as a crisp studio softbox. */
    float area = s->light.size * s->light.size;
    float emit_gain = rt_clampf(0.85f / (area + 0.15f), 1.4f, 4.0f);
    p->light_emit_rgb = v3_scale(s->light.color, emit_gain);
    p->light_visible = s->light.visible && !s->saver_ramp;
    prepare_light_bounds(p, half_w, half_h);

    p->bg_horizon = s->bg_horizon;
    p->bg_zenith = s->bg_zenith;
    p->bg_delta = v3_sub(s->bg_zenith, s->bg_horizon);

    p->seed = s->seed;
    p->max_mirror_depth = s->max_mirror_depth > RT_MAX_REFLECT_DEPTH
                              ? RT_MAX_REFLECT_DEPTH
                              : s->max_mirror_depth;
    p->shadows_enabled = s->shadows_enabled;
}

/* The sandbox is a shallow tabletop with open sky. The grab plane stays
 * parallel to the displayed camera so an upward swipe can lift a sphere. */
#define PLAY_EDGE 2.65f
#define PLAY_STEP_US 8333U
#define PLAY_GRAVITY 6.2f
#define SAVER_JET_STEPS 30U
#define SAVER_JET_SPACING_STEPS 60U
/* Gravity resolved along and into the floor, tilted 1.6 degrees. The
 * renderer and checkerboard stay in table coordinates. */
#define SAVER_SLOPE_SIN 0.02792164f
#define SAVER_SLOPE_COS 0.99961012f

void rt_play_init(rt_play_t *p)
{
    memset(p, 0, sizeof(*p));
    p->held = -1;
}

unsigned rt_scene_ball_count(const rt_scene_t *s)
{
    unsigned count = 0;
    for (int i = 0; i < RT_MAX_SPHERES; ++i) count += s->spheres[i].enabled;
    return count;
}

int rt_play_add(rt_scene_t *s, rt_play_t *p, const rt_vec3_t *where)
{
    static const rt_vec3_t colors[] = {
        {0.12f,0.61f,0.83f}, {0.66f,0.20f,0.46f}, {0.16f,0.68f,0.39f},
        {0.88f,0.59f,0.14f}, {0.48f,0.31f,0.82f}, {0.85f,0.47f,0.29f}
    };
    for (int i = 0; i < RT_MAX_SPHERES; ++i) {
        if (s->spheres[i].enabled) continue;
        int k = (i + 4) % 6;
        float r = 0.29f + 0.04f * (k % 3);
        float a = 0.8f + 2.4f * k;
        rt_vec3_t at = where ? *where : v3(1.32f * cosf(a), s->floor_y + 1.65f, 1.32f * sinf(a));
        at.x = rt_clampf(at.x, -PLAY_EDGE+r, PLAY_EDGE-r);
        at.z = rt_clampf(at.z, -PLAY_EDGE+r, PLAY_EDGE-r);
        at.y = rt_clampf(at.y, s->floor_y+r, s->floor_y+3.3f);
        s->spheres[i] = (rt_sphere_t){at,r,colors[k],0.0f,RT_MAT_DIFFUSE,true};
        p->velocity[i] = v3(-0.36f * cosf(a), 0, -0.36f * sinf(a));
        p->jet_steps[i] = 0;
        p->awake = true;
        return i;
    }
    return -1;
}

static rt_vec3_t screen_ray(const rt_camera_t *cam, int x, int y, rt_vec3_t *eye)
{
    *eye = rt_camera_position(cam);
    rt_vec3_t forward = v3_norm(v3_sub(cam->target, *eye));
    rt_vec3_t right = v3_norm(v3_cross(forward,v3(0,1,0)));
    rt_vec3_t up = v3_cross(right,forward);
    float half_w = tanf(0.5f * cam->fov_deg * RT_DEG2RAD_F) * 1.15f;
    float u = ((x + 0.5f) - 240.0f) * half_w / 240.0f;
    float v = (427.0f - (y + 0.5f)) * half_w / 240.0f;
    return v3_add(forward, v3_add(v3_scale(right,u),v3_scale(up,v)));
}

bool rt_play_grab(const rt_scene_t *s, rt_play_t *p, int x, int y)
{
    rt_vec3_t eye;
    rt_vec3_t ray = screen_ray(&s->cam,x,y,&eye);
    float len2 = v3_dot(ray,ray);
    float best = 10000.0f;
    if (s->floor_enabled && ray.y < -1e-5f) best = (s->floor_y-eye.y) / ray.y;
    if (s->light.visible && ray.y > 1e-5f) {
        float t = (s->light.center.y-eye.y)/ray.y;
        rt_vec3_t hit = v3_add(eye,v3_scale(ray,t));
        if (t > 0 && fabsf(hit.x-s->light.center.x) <= s->light.size*0.5f &&
            fabsf(hit.z-s->light.center.z) <= s->light.size*0.5f) best = t;
    }
    p->held = -1;
    for (int i = 0; i < RT_MAX_SPHERES; ++i) {
        const rt_sphere_t *b = &s->spheres[i];
        if (!b->enabled) continue;
        rt_vec3_t oc = v3_sub(eye,b->center);
        float near_b = v3_dot(oc,ray);
        float disc = near_b*near_b - len2*(v3_dot(oc,oc)-b->radius*b->radius);
        if (disc < 0) continue;
        float t = (-near_b-sqrtf(disc))/len2;
        if (t <= 0 || t >= best) continue;
        best = t;
        p->held = i;
    }
    if (p->held < 0) return false;
    p->grab_depth = best;
    p->grab_offset = v3_sub(s->spheres[p->held].center,v3_add(eye,v3_scale(ray,best)));
    p->velocity[p->held] = v3(0,0,0);
    return true;
}

bool rt_play_drag(rt_scene_t *s, rt_play_t *p, int x, int y, float seconds)
{
    if (p->held < 0) return false;
    rt_sphere_t *b = &s->spheres[p->held];
    rt_vec3_t eye;
    rt_vec3_t ray = screen_ray(&s->cam,x,y,&eye);
    rt_vec3_t next = v3_add(v3_add(eye,v3_scale(ray,p->grab_depth)),p->grab_offset);
    float edge = PLAY_EDGE - b->radius;
    next.x = rt_clampf(next.x,-edge,edge);
    next.z = rt_clampf(next.z,-edge,edge);
    next.y = rt_clampf(next.y,s->floor_y+b->radius,s->floor_y+3.3f);
    rt_vec3_t velocity = v3_scale(v3_sub(next,b->center),1.0f/rt_clampf(seconds,0.008f,0.12f));
    float speed2 = v3_dot(velocity,velocity);
    if (speed2 > 25.0f) velocity = v3_scale(velocity,5.0f/sqrtf(speed2));
    p->velocity[p->held] = v3_add(v3_scale(p->velocity[p->held],0.25f),v3_scale(velocity,0.75f));
    b->center = next;
    p->awake = true;
    return true;
}

void rt_play_release(rt_play_t *p, bool toss)
{
    if (p->held >= 0) {
        if (!toss) p->velocity[p->held] = v3(0,0,0);
        p->held = -1;
        p->awake = true;
    }
}

static void wall(float *coord, float *speed, float limit, float bounce)
{
    if (*coord > limit) {
        *coord = limit;
        if (*speed > 0) *speed *= -bounce;
    } else if (*coord < -limit) {
        *coord = -limit;
        if (*speed < 0) *speed *= -bounce;
    }
}

static void contain(rt_sphere_t *b, rt_vec3_t *v, float floor_y, bool saver)
{
    float limit = PLAY_EDGE - b->radius;
    float wall_bounce = saver ? 0.36f : 0.76f;
    wall(&b->center.x,&v->x,limit,wall_bounce);
    wall(&b->center.z,&v->z,limit,wall_bounce);
    if (b->center.y <= floor_y + b->radius) {
        b->center.y = floor_y + b->radius;
        if (v->y < 0) v->y = !saver && v->y < -0.32f ? -v->y * 0.64f : 0.0f;
    }
}

static inline bool ball_grounded(const rt_sphere_t *b, rt_vec3_t v, float floor_y)
{
    return b->center.y <= floor_y+b->radius+0.0001f && v.y <= 0.0f;
}

static void ball_contact(rt_scene_t *s, rt_play_t *p, int i, int j)
{
    rt_sphere_t *a = &s->spheres[i], *b = &s->spheres[j];
    rt_vec3_t delta = v3_sub(b->center,a->center);
    float d2 = v3_dot(delta,delta);
    float r = a->radius+b->radius;
    if (d2 >= r*r) return;
    bool rolling = p->saver && ball_grounded(a,p->velocity[i],s->floor_y) &&
                   ball_grounded(b,p->velocity[j],s->floor_y);
    if (rolling) {
        /* The floor supports both balls. Their contact changes horizontal
         * motion even when their radii place their centers at different heights. */
        r = sqrtf(r*r-delta.y*delta.y);
        delta.y = 0.0f;
        d2 = v3_dot(delta,delta);
    }
    float d = sqrtf(d2);
    rt_vec3_t n = d > 1e-5f ? v3_scale(delta,1.0f/d) : v3(1,0,0);
    float ma = a->radius*a->radius*a->radius, mb = b->radius*b->radius*b->radius;
    float wa = i == p->held ? 0.0f : (j == p->held ? 1.0f : mb/(ma+mb));
    float wb = 1.0f-wa;
    float overlap = r-d;
    a->center = v3_sub(a->center,v3_scale(n,overlap*wa));
    b->center = v3_add(b->center,v3_scale(n,overlap*wb));
    float vn = v3_dot(v3_sub(p->velocity[j],p->velocity[i]),n);
    if (vn >= 0) return;
    float restitution = p->saver ? 0.49f : 0.78f;
    float impulse = -vn * (vn < -0.35f ? 1.0f + restitution : 1.0f);
    p->velocity[i] = v3_sub(p->velocity[i],v3_scale(n,wa*impulse));
    p->velocity[j] = v3_add(p->velocity[j],v3_scale(n,wb*impulse));
    if (vn < -0.35f) {
        ++p->collisions;
        if (rolling) ++p->roll_impacts;
    }
}

void rt_play_saver(rt_scene_t *s, rt_play_t *p, bool enable)
{
    p->saver = enable;
    s->saver_ramp = enable;
    p->phase_ticks = 0;
    p->held = -1;
    if (!enable) return;
    p->awake = true;
    p->home_camera = s->cam;
    p->home_light = s->light.center;
    p->jet_launches = 0;
    p->roll_impacts = 0;
    p->jet_cooldown = 0;
    memset(p->jet_steps, 0, sizeof(p->jet_steps));
    memset(p->velocity, 0, sizeof(p->velocity));
}

static inline float saver_roll_drag(float speed)
{
    float excess = rt_clampf((fabsf(speed)-0.62f)*1.7f,0.0f,1.0f);
    return speed*(0.9982f-0.036f*excess);
}

static void saver_air_rail(rt_play_t *p, int i, const rt_sphere_t *ball, bool ground)
{
    rt_vec3_t *v = &p->velocity[i];
    if (ground && !p->jet_cooldown && !p->jet_steps[i] && v->x <= 0.16f &&
        ball->center.x-ball->radius <= RT_SAVER_JET_X_MAX) {
        const float flight = 0.88f;
        float return_x = PLAY_EDGE-ball->radius-0.36f;
        float side = (p->jet_launches & 1U) ? -1.0f : 1.0f;
        float return_z = rt_clampf(-0.62f*ball->center.z + side*(0.80f+0.26f*(i%3)),
                                   -1.65f,1.65f);
        float lateral = rt_clampf((return_z-ball->center.z)/flight,-1.62f,1.62f);
        p->jet_impulse_x[i] = (return_x-ball->center.x)/flight-v->x;
        p->jet_impulse_z[i] = lateral-v->z;
        p->jet_steps[i] = SAVER_JET_STEPS;
        p->jet_cooldown = SAVER_JET_SPACING_STEPS;
        ++p->jet_launches;
    }
    if (p->jet_steps[i]) {
        /* Parabolic pulse envelope with unit integral. Ramp the thrust up
         * and down over 250 ms, starting only at the rail. */
        float u = (SAVER_JET_STEPS-p->jet_steps[i]+0.5f)/SAVER_JET_STEPS;
        float push = (6.0f/SAVER_JET_STEPS)*u*(1.0f-u);
        v->x += push*p->jet_impulse_x[i];
        v->y += push*2.8f;
        v->z += push*p->jet_impulse_z[i];
        --p->jet_steps[i];
    } else if (ground) {
        v->x = saver_roll_drag(v->x);
        v->z = saver_roll_drag(v->z);
        /* A shallow crossfall curves the paths toward each other. Balls
         * retain their momentum through the crossing and after contact. */
        float x = ball->center.x;
        float trough = x*(0.29f-0.095f*x);
        float bank = rt_clampf(0.31f*(trough-ball->center.z),-0.14f,0.14f);
        v->z += bank*(PLAY_STEP_US*0.000001f);
    }
}

bool rt_play_advance(rt_scene_t *s, rt_play_t *p, uint32_t elapsed_us)
{
    if (!p->awake && !p->saver) return false;
    p->remainder_us += elapsed_us > 125000U ? 125000U : elapsed_us;
    if (p->remainder_us < PLAY_STEP_US) return false;
    const float dt = PLAY_STEP_US * 0.000001f;
    bool awake = true;
    while (p->remainder_us >= PLAY_STEP_US) {
        p->remainder_us -= PLAY_STEP_US;
        ++p->phase_ticks;
        if (p->jet_cooldown) --p->jet_cooldown;
        for (int i=0; i<RT_MAX_SPHERES; ++i) {
            rt_sphere_t *b = &s->spheres[i];
            if (!b->enabled || i == p->held) continue;
            rt_vec3_t *v = &p->velocity[i];
            bool ground = ball_grounded(b,*v,s->floor_y);
            if (p->saver) {
                saver_air_rail(p,i,b,ground);
                v->x -= PLAY_GRAVITY*SAVER_SLOPE_SIN*dt;
            } else if (ground) {
                v->x *= 0.988f;
                v->z *= 0.988f;
                if (v->x*v->x+v->z*v->z < 0.0009f) v->x = v->z = 0;
            }
            v->y -= PLAY_GRAVITY * (p->saver ? SAVER_SLOPE_COS : 1.0f) * dt;
            b->center = v3_add(b->center,v3_scale(*v,dt));
            contain(b,v,s->floor_y,p->saver);
        }
        awake = false;
        for (int i=0; i<RT_MAX_SPHERES; ++i) {
            if (!s->spheres[i].enabled) continue;
            for (int j=i+1; j<RT_MAX_SPHERES; ++j)
                if (s->spheres[j].enabled) ball_contact(s,p,i,j);
        }
        for (int i=0; i<RT_MAX_SPHERES; ++i) {
            rt_sphere_t *b = &s->spheres[i];
            if (!b->enabled || i == p->held) continue;
            contain(b,&p->velocity[i],s->floor_y,p->saver);
            if (v3_dot(p->velocity[i],p->velocity[i]) > 0.00001f ||
                b->center.y > s->floor_y+b->radius+0.0002f) awake = true;
        }
    }
    p->awake = awake;
    if (p->saver) {
        const float ticks = (float)p->phase_ticks;
        const float period = 2.0f * RT_PI_F;
        const float orbit = period * (p->phase_ticks % 8400U) / 8400.0f;
        const float pitch = period * (p->phase_ticks % 4260U) / 4260.0f;
        const float light_x = period * (p->phase_ticks % 2380U) / 2380.0f;
        const float light_z = period * (p->phase_ticks % 3310U) / 3310.0f;
        const float blend = rt_clampf(ticks / 205.0f,0,1);
        const float ease = blend * blend * (3.0f - 2.0f * blend);
        s->cam.yaw = p->home_camera.yaw + orbit;
        s->cam.pitch = rt_clampf(p->home_camera.pitch + (0.10f + 0.10f*sinf(pitch))*ease,0.14f,1.26f);
        s->cam.distance = p->home_camera.distance + fmaxf(0,5.75f-p->home_camera.distance)*ease;
        s->light.center.x = rt_clampf(p->home_light.x + 1.16f*sinf(light_x),-3,3);
        s->light.center.z = rt_clampf(p->home_light.z + 1.05f*sinf(light_z),-2.6f,3.2f);
    }
    return true;
}
