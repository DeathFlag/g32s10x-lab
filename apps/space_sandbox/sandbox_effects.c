#include "sandbox_raster.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    sb_vec3_t center;
    float radius, sx, sy, rpx;
    int x0, x1, y0, y1;
    unsigned body;
} effect_sphere_t;

typedef struct {
    uint16_t *pixels;
    unsigned stride;
    const sb_viewport_t *vp;
    const sb_view_t *view;
    float step_x, step_y, tan_x;
} effect_canvas_t;

static int project_sphere(const effect_canvas_t *canvas, const sb_body_t *body,
                          float reach, effect_sphere_t *s)
{
    const sb_view_t *v = canvas->view;
    const sb_viewport_t *vp = canvas->vp;
    sb_view_local(v, body->pos, &s->center.x, &s->center.y, &s->center.z);
    if (!sb_view_sphere_visible(v, s->center.x, s->center.y, s->center.z, reach))
        return 0;
    s->radius = sb_body_render_radius(body);
    if (!(s->center.z > 1e-4f))
        return 0;
    const float fx = 1.0f / canvas->step_x, fy = 1.0f / canvas->step_y;
    s->sx = 0.5f * vp->w + fx * s->center.x / s->center.z;
    s->sy = 0.5f * vp->h - fy * s->center.y / s->center.z;
    const float distance2 = sb_dot3(s->center, s->center) - s->radius * s->radius;
    s->rpx = fy * s->radius / sqrtf(fmaxf(distance2, 1e-4f));

    const float z = s->center.z, r2 = reach * reach;
    const float d = z * z - r2;
    if (d <= 0.001f) {
        s->x0 = 0; s->x1 = (int)vp->w;
        s->y0 = 0; s->y1 = (int)vp->h;
        return 1;
    }
    const float sx = 0.5f * vp->w + fx * s->center.x * z / d;
    const float sy = 0.5f * vp->h - fy * s->center.y * z / d;
    const float rx = fx * reach * sqrtf(s->center.x * s->center.x + d) / d;
    const float ry = fy * reach * sqrtf(s->center.y * s->center.y + d) / d;
    const float x0 = fmaxf(0.0f, sx - rx - 1.0f);
    const float x1 = fminf((float)vp->w, sx + rx + 1.0f);
    const float y0 = fmaxf(0.0f, sy - ry - 1.0f);
    const float y1 = fminf((float)vp->h, sy + ry + 1.0f);
    if (x0 >= x1 || y0 >= y1)
        return 0;
    s->x0 = (int)x0;
    s->x1 = (int)ceilf(x1);
    s->y0 = (int)y0;
    s->y1 = (int)ceilf(y1);
    return 1;
}

typedef struct {
    sb_vec3_t center;
    float quadratic;
    int x0, x1, y0, y1;
} occluder_t;

static unsigned find_occluders(const effect_canvas_t *c, const sb_world_t *world,
                                const effect_sphere_t *effect, int include_self,
                                occluder_t *out)
{
    unsigned n = 0;
    for (unsigned i = 0; i < world->count; ++i) {
        const sb_body_t *body = &world->bodies[i];
        effect_sphere_t s;
        if ((!include_self && i == effect->body) ||
            !project_sphere(c, body, sb_body_render_radius(body), &s))
            continue;
        if (s.x0 >= effect->x1 || s.x1 <= effect->x0 ||
            s.y0 >= effect->y1 || s.y1 <= effect->y0)
            continue;
        out[n++] = (occluder_t){s.center, sb_dot3(s.center, s.center) - s.radius * s.radius,
            s.x0, s.x1, s.y0, s.y1};
    }
    return n;
}

/* Intersection in the interval (0,t) without computing an unnecessary root. */
static int blocked(const occluder_t *list, unsigned n, int x, int y, sb_vec3_t ray, float t)
{
    const float a = sb_dot3(ray, ray);
    for (unsigned i = 0; i < n; ++i) {
        const occluder_t *shape = &list[i];
        if (x < shape->x0 || x >= shape->x1 || y < shape->y0 || y >= shape->y1)
            continue;
        const float b = sb_dot3(shape->center, ray);
        const float disc = b * b - a * shape->quadratic;
        const float along = b - a * t;
        if (b > 0.0f && disc > 0.0f && (along < 0.0f || along * along < disc))
            return 1;
    }
    return 0;
}

static inline uint16_t *effect_row(const effect_canvas_t *c, int y)
{
    return c->pixels + (size_t)(c->vp->y + y) * c->stride + c->vp->x;
}

static inline sb_vec3_t view_ray(const effect_canvas_t *c, int x, int y)
{
    return (sb_vec3_t){((float)x + 0.5f) * c->step_x - c->tan_x,
        c->view->tan_half - ((float)y + 0.5f) * c->step_y, 1.0f};
}

static void corona(const effect_canvas_t *canvas, const sb_world_t *world,
                   const effect_sphere_t *s)
{
    if (s->rpx < 1.0f)
        return;
    enum { CORONA_SAMPLES = 512 };
    static uint16_t profile[SB_SPECTRUM_COUNT][CORONA_SAMPLES];
    static float reach2[SB_SPECTRUM_COUNT];
    static int initialized;
    if (!initialized) {
        for (unsigned i = 0; i < CORONA_SAMPLES; ++i) {
            const float d2 = .92f + (6.0f - .92f) * i / (CORONA_SAMPLES - 1u);
            const float outer = (6.0f - d2) * .2f;
            const float halo = outer * outer * outer;
            const float rim = sb_clamp01((1.62f - d2) * 1.6f);
            profile[SB_SPECTRUM_DEFAULT][i] = sb_pack565((unsigned)(halo * 8.0f + rim * 20.0f),
                (unsigned)(halo * 7.0f + rim * 33.0f), (unsigned)(halo * 1.6f + rim * 14.0f));
            profile[SB_SPECTRUM_BLUE][i] = sb_pack565((unsigned)(halo * 3.0f + rim * 14.0f),
                (unsigned)(halo * 12.0f + rim * 36.0f), (unsigned)(halo * 12.0f + rim * 26.0f));
            profile[SB_SPECTRUM_GOLD][i] = sb_pack565((unsigned)(halo * 9.0f + rim * 22.0f),
                (unsigned)(halo * 10.0f + rim * 38.0f), (unsigned)(halo * 2.0f + rim * 11.0f));
            profile[SB_SPECTRUM_ORANGE][i] = sb_pack565((unsigned)(halo * 12.0f + rim * 27.0f),
                (unsigned)(halo * 5.0f + rim * 23.0f), (unsigned)(halo + rim * 9.0f));
        }
        for (unsigned spectrum = 0; spectrum < SB_SPECTRUM_COUNT; ++spectrum) {
            unsigned end = CORONA_SAMPLES - 1u;
            while (end && !profile[spectrum][end - 1u])
                --end;
            reach2[spectrum] = .92f + (6.0f - .92f) * end / (CORONA_SAMPLES - 1u);
        }
        initialized = 1;
    }
    const unsigned spectrum = world->bodies[s->body].spectrum;
    const unsigned index = spectrum < SB_SPECTRUM_COUNT ? spectrum : SB_SPECTRUM_DEFAULT;
    const uint16_t *palette = profile[index];
    const float outer2 = reach2[index];
    occluder_t foreground[SANDBOX_MAX_BODIES];
    const unsigned n = find_occluders(canvas, world, s, 0, foreground);
    const float inv_r = 1.0f / s->rpx;
    for (int y = s->y0; y < s->y1; ++y) {
        uint16_t *row = effect_row(canvas, y);
        const float h = ((float)y + 0.5f - s->sy) * inv_r;
        const float h2 = h * h;
        if (h2 >= outer2)
            continue;
        const float span = s->rpx * sqrtf(outer2 - h2);
        const int left = (int)fmaxf((float)s->x0, ceilf(s->sx - span - .5f));
        const int right = (int)fminf((float)s->x1, floorf(s->sx + span + .5f));
        int overlap_left = right, overlap_right = left;
        for (unsigned i = 0; i < n; ++i) {
            const occluder_t *o = &foreground[i];
            if (y < o->y0 || y >= o->y1)
                continue;
            if (o->x0 < overlap_left) overlap_left = o->x0;
            if (o->x1 > overlap_right) overlap_right = o->x1;
        }
        float w = ((float)left + 0.5f - s->sx) * inv_r;
        for (int x = left; x < right; ++x, w += inv_r) {
            const float d2 = w * w + h2;
            if (d2 < .92f || d2 >= outer2)
                continue;
            const unsigned sample = (unsigned)((d2 - .92f) * ((CORONA_SAMPLES - 1u) / (6.0f - .92f)));
            const uint16_t color = palette[sample];
            if (color && (x < overlap_left || x >= overlap_right ||
                          !blocked(foreground, n, x, y, view_ray(canvas, x, y), s->center.z)))
                row[x] = sb_add565(row[x], color);
        }
    }
}

static int planet_shadow(sb_vec3_t from_center, sb_vec3_t light, float radius2)
{
    const float ray_dot = sb_dot3(from_center, light);
    return ray_dot < 0.0f &&
           sb_dot3(from_center, from_center) - ray_dot * ray_dot < radius2;
}

typedef struct {
    uint16_t color;
    uint8_t opacity;
} ring_sample_t;

static void ring_palette(ring_sample_t *profile, unsigned length, int hot,
                          float inner, float outer)
{
    for (unsigned i = 0; i < length; ++i) {
        const float r = inner + (outer - inner) * ((float)i / (float)(length - 1u));
        const float phase = (float)i * .22f;
        const float pattern = .67f + .17f * cosf(phase) + .14f * sinf(3.1f * phase);
        const float taper = sb_clamp01((r - inner) * 21.0f) * sb_clamp01((outer - r) * 14.0f);
        if (hot) {
            const float fire = sb_clamp01((2.48f - r) / 1.12f);
            profile[i].color = sb_pack565((unsigned)(18 + 13 * fire),
                (unsigned)(13 + 50 * fire), (unsigned)(2 + 26 * fire * fire));
            profile[i].opacity = (uint8_t)(32.0f * taper * pattern * (.57f + .43f * fire));
        } else {
            const float dust = pattern * (r > 1.62f && r < 1.92f ? 1.18f : .88f);
            const float cassini = r > 1.91f && r < 2.04f ? .05f : 1.0f;
            profile[i].color = sb_pack565((unsigned)(12 + dust * 18),
                (unsigned)(21 + dust * 34), (unsigned)(11 + dust * 14));
            profile[i].opacity = (uint8_t)sb_channel((unsigned)(31.0f * taper * dust * cassini), 32u);
        }
    }
}

typedef struct {
    float depth;
    uint16_t color;
    uint8_t alpha;
} projected_ring_pixel_t;

typedef struct {
    projected_ring_pixel_t *pixels;
    size_t capacity;
    effect_sphere_t projection;
    sb_vec3_t normal;
    unsigned panel_w, panel_h;
    float step_x, step_y;
    int hot;
} projected_ring_t;

static projected_ring_t s_projected_ring;

static int ring_cache(const effect_canvas_t *c, const effect_sphere_t *s,
                      sb_vec3_t plane, int hot)
{
    const size_t count = (size_t)(s->x1 - s->x0) * (size_t)(s->y1 - s->y0);
    const float tolerance = 0.000035f;
    projected_ring_t *cache = &s_projected_ring;
    const effect_sphere_t *prev = &cache->projection;
    const sb_vec3_t o = prev->center;
    if (cache->pixels && cache->panel_w == c->vp->w && cache->panel_h == c->vp->h &&
        cache->hot == hot && cache->step_x == c->step_x && cache->step_y == c->step_y &&
        fabsf(prev->radius - s->radius) < tolerance &&
        fabsf(o.x - s->center.x) < tolerance && fabsf(o.y - s->center.y) < tolerance &&
        fabsf(o.z - s->center.z) < tolerance &&
        fabsf(cache->normal.x - plane.x) < tolerance &&
        fabsf(cache->normal.y - plane.y) < tolerance &&
        fabsf(cache->normal.z - plane.z) < tolerance &&
        prev->x0 == s->x0 && prev->x1 == s->x1 && prev->y0 == s->y0 && prev->y1 == s->y1)
        return 2;
    if (cache->capacity < count) {
        projected_ring_pixel_t *next = realloc(cache->pixels, count * sizeof(*next));
        if (!next)
            return 0;
        cache->capacity = count;
        cache->pixels = next;
    }
    memset(cache->pixels, 0, count * sizeof(*cache->pixels));
    cache->projection = *s;
    cache->normal = plane;
    cache->hot = hot;
    cache->panel_w = c->vp->w;
    cache->panel_h = c->vp->h;
    cache->step_x = c->step_x;
    cache->step_y = c->step_y;
    return 1;
}

static inline uint16_t composite_ring(uint16_t dest, uint16_t color, unsigned alpha, int hot)
{
    return hot ? sb_add565(dest, color) : sb_blend565(dest, color, alpha);
}

static void cached_ring(const effect_canvas_t *c, const effect_sphere_t *s,
                         const occluder_t *list, unsigned n, int hot)
{
    const unsigned pitch = (unsigned)(s->x1 - s->x0);
    for (int y = s->y0; y < s->y1; ++y) {
        uint16_t *dst = effect_row(c, y);
        const projected_ring_pixel_t *from = s_projected_ring.pixels +
            (size_t)(y - s->y0) * pitch;
        occluder_t active[SANDBOX_MAX_BODIES];
        unsigned count = 0;
        for (unsigned i = 0; i < n; ++i)
            if (y >= list[i].y0 && y < list[i].y1)
                active[count++] = list[i];
        for (int x = s->x0; x < s->x1; ++x, ++from) {
            const unsigned alpha = from->alpha;
            if (!alpha || (count && blocked(active, count, x, y, view_ray(c, x, y), from->depth)))
                continue;
            dst[x] = composite_ring(dst[x], from->color, alpha, hot);
        }
    }
}

/* Project a circle in the tilted ring plane into the current row. This
 * clips work to the projected annulus before the per-pixel plane divide. */
static int ring_interval(sb_vec3_t column, sb_vec3_t constant, float nx,
                         float denominator, float radius2, float *lo, float *hi)
{
    const float a = sb_dot3(column, column) - radius2 * nx * nx;
    if (a <= 1e-8f)
        return -1; /* ring crosses the near plane */
    const float b = sb_dot3(column, constant) - radius2 * nx * denominator;
    const float c = sb_dot3(constant, constant) - radius2 * denominator * denominator;
    const float disc = b * b - a * c;
    if (disc < 0.0f)
        return 0;
    const float root = sqrtf(disc);
    *lo = (-b - root) / a;
    *hi = (-b + root) / a;
    return 1;
}

static void ring(const effect_canvas_t *c, const sb_world_t *world,
                 const effect_sphere_t *s, float inner, float outer, int hot, int cache_rings,
                 float visibility)
{
    enum { RING_SAMPLES = 128 };
    static ring_sample_t profiles[2][RING_SAMPLES];
    static int ready[2];
    ring_sample_t *profile = profiles[hot];
    if (!ready[hot]) {
        ring_palette(profile, RING_SAMPLES, hot, inner, outer);
        ready[hot] = 1;
    }
    const sb_vec3_t normal = hot ? (sb_vec3_t){-.19f, .93f, -.31f}
                                 : (sb_vec3_t){.28f, .94f, -.19f};
    const sb_view_t *v = c->view;
    const sb_vec3_t plane = {
        normal.x * v->right[0] + normal.y * v->right[1] + normal.z * v->right[2],
        normal.x * v->up[0] + normal.y * v->up[1] + normal.z * v->up[2],
        normal.x * v->fwd[0] + normal.y * v->fwd[1] + normal.z * v->fwd[2]
    };
    const float plane_d = sb_dot3(plane, s->center);
    const float radius2 = s->radius * s->radius;
    const float low = inner * inner * radius2, high = outer * outer * radius2;
    const float inv_high = 1.0f / high, inv_radius = 1.0f / s->radius;
    const float profile_scale = (float)(RING_SAMPLES - 1u) / (outer - inner);
    const sb_material_t m = sb_material(world, s->body, v);
    const int centered = (fabsf(s->center.x) + fabsf(s->center.y)) < s->radius * .016f;
    const int cache = cache_rings && visibility == 1.0f && centered && (hot || !m.direct) && s->rpx >= 16.0f
                    ? ring_cache(c, s, plane, hot) : 0;
    occluder_t foreground[SANDBOX_MAX_BODIES];
    const unsigned n = find_occluders(c, world, s, cache == 0, foreground);
    if (cache == 2) {
        cached_ring(c, s, foreground, n, hot);
        return;
    }
    const occluder_t own = {.center = s->center,
        .quadratic = sb_dot3(s->center, s->center) - radius2,
        .x0 = s->x0, .x1 = s->x1, .y0 = s->y0, .y1 = s->y1};
    const unsigned pitch = (unsigned)(s->x1 - s->x0);
    const sb_vec3_t column = {plane_d - s->center.x * plane.x,
        -s->center.y * plane.x, -s->center.z * plane.x};
    const float inv_step = 1.0f / c->step_x;

    for (int y = s->y0; y < s->y1; ++y) {
        uint16_t *row = effect_row(c, y);
        const float ry = v->tan_half - ((float)y + 0.5f) * c->step_y;
        const float d0 = plane.y * ry + plane.z;
        const sb_vec3_t constant = {-s->center.x * d0,
            plane_d * ry - s->center.y * d0, plane_d - s->center.z * d0};
        float start, end;
        int left = s->x0, right = s->x1, gap_left = s->x1, gap_right = s->x1;
        const int outer_result = ring_interval(column, constant, plane.x, d0, high, &start, &end);
        if (!outer_result)
            continue;
        if (outer_result > 0) {
            left = (int)fmaxf((float)left, floorf((start + c->tan_x) * inv_step - .5f));
            right = (int)fminf((float)right, ceilf((end + c->tan_x) * inv_step + .5f));
            if (ring_interval(column, constant, plane.x, d0, low, &start, &end) > 0) {
                gap_left = (int)fminf((float)right,
                    fmaxf((float)left, ceilf((start + c->tan_x) * inv_step + .5f)));
                gap_right = (int)fminf((float)right,
                    fmaxf((float)gap_left, floorf((end + c->tan_x) * inv_step - .5f)));
            }
        }
        for (int x = left; x < right; ++x) {
            if (x == gap_left && gap_right > gap_left) {
                x = gap_right;
                if (x >= right)
                    break;
            }
            const sb_vec3_t ray = {((float)x + 0.5f) * c->step_x - c->tan_x, ry, 1.0f};
            const float denom = plane.x * ray.x + d0;
            if (fabsf(denom) < 1e-5f)
                continue;
            const float t = plane_d / denom;
            if (!(t > 0.0f))
                continue;
            const sb_vec3_t q = {ray.x * t - s->center.x, ry * t - s->center.y, t - s->center.z};
            const float radial = sb_dot3(q, q);
            if (radial < low || radial >= high)
                continue;
            if (cache ? blocked(&own, 1, x, y, ray, t) : blocked(foreground, n, x, y, ray, t))
                continue;
            const float r = outer * sb_sqrt_unit(radial * inv_high);
            const unsigned i = sb_channel((unsigned)(fmaxf(0.0f, r - inner) * profile_scale),
                                           RING_SAMPLES - 1u);
            const ring_sample_t p = profile[i];
            unsigned alpha;
            uint16_t color;
            if (hot) {
                const float boost = .79f + .21f * sb_clamp01(.5f - q.x * inv_radius * .24f);
                alpha = (unsigned)(p.opacity * boost);
                color = sb_blend565(0, p.color, alpha);
            } else {
                const int shadow = planet_shadow(q, m.light, radius2);
                const unsigned light = shadow ? (unsigned)p.opacity * 3u / 4u : p.opacity;
                alpha = (unsigned)(light * visibility + .5f);
                color = shadow ? sb_blend565(0, p.color, 8u) : p.color;
            }
            if (!alpha)
                continue;
            if (cache) {
                const size_t index = (size_t)(y - s->y0) * pitch + (unsigned)(x - s->x0);
                s_projected_ring.pixels[index] = (projected_ring_pixel_t){t, color, (uint8_t)alpha};
                if (blocked(foreground, n, x, y, ray, t))
                    continue;
            }
            row[x] = composite_ring(row[x], color, alpha, hot);
        }
    }
}

/* Two curved images of the rear disk plus a thin photon ring. The warp is
 * artistic, with the black sphere used by the gravity model as its horizon. */
static void lens(const effect_canvas_t *c, const effect_sphere_t *s)
{
    if (s->rpx < 2.0f)
        return;
    const float inv_r = 1.0f / s->rpx;
    const int top = (int)fmaxf((float)s->y0, floorf(s->sy - 2.20f * s->rpx));
    const int bottom = (int)fminf((float)s->y1, ceilf(s->sy + 2.20f * s->rpx));
    const int left = (int)fmaxf((float)s->x0, floorf(s->sx - 2.20f * s->rpx));
    const int right = (int)fminf((float)s->x1, ceilf(s->sx + 2.20f * s->rpx));
    for (int y = top; y < bottom; ++y) {
        uint16_t *row = effect_row(c, y);
        const float v = ((float)y + 0.5f - s->sy) * inv_r;
        for (int x = left; x < right; ++x) {
            const float u = ((float)x + 0.5f - s->sx) * inv_r;
            const float d2 = u * u + v * v;
            if (d2 < 1.0f || d2 > 4.84f)
                continue;
            const float sweep = v + .10f * u;
            const float curvature = 1.27f - .48f * u * u;
            const float arc = sb_clamp01(1.0f - 6.8f * fabsf(fabsf(sweep) - curvature)) *
                              sb_clamp01((1.58f - fabsf(u)) * 1.3f);
            const float curve = sb_clamp01(1.0f - 4.2f * fabsf(d2 - 1.26f)) * .64f;
            const float weight = fmaxf(curve, arc * (sweep < 0.0f ? .88f : .60f));
            if (weight <= 0.0f)
                continue;
            row[x] = sb_add565(row[x], sb_pack565((unsigned)(weight * 36.0f),
                (unsigned)(weight * 55.0f), (unsigned)(weight * weight * 23.0f)));
        }
    }
}

void sb_render_effects(const sb_world_t *world, const sb_view_t *v, uint16_t *pixels,
                        unsigned stride, const sb_viewport_t *vp, int cache_rings)
{
    const effect_canvas_t canvas = {.pixels = pixels, .stride = stride, .vp = vp, .view = v,
        .step_x = 2.0f * v->tan_half * v->aspect / vp->w,
        .step_y = 2.0f * v->tan_half / vp->h, .tan_x = v->tan_half * v->aspect};
    for (unsigned i = 0; i < world->count; ++i) {
        const sb_body_t *body = &world->bodies[i];
        if (body->type != SB_TYPE_STAR && body->type != SB_TYPE_RINGED &&
            body->type != SB_TYPE_BLACKHOLE)
            continue;
        const int hot = body->type == SB_TYPE_BLACKHOLE;
        float visibility = 1.0f;
        if (body->type == SB_TYPE_RINGED && body->gas_tide.ring_loss > 0.0f) {
            const float t = 1.0f - body->gas_tide.ring_loss;
            visibility = t * t * (3.0f - 2.0f * t);
            if (visibility <= 0.0f)
                continue;
        }
        const float extent = hot ? 3.45f : (body->type == SB_TYPE_STAR ? 2.48f : 2.47f);
        effect_sphere_t s = {.body = i};
        if (!project_sphere(&canvas, body, extent * sb_body_render_radius(body), &s))
            continue;
        if (body->type == SB_TYPE_STAR) {
            corona(&canvas, world, &s);
        } else {
            ring(&canvas, world, &s, hot ? 1.20f : 1.32f, extent, hot, cache_rings, visibility);
            if (hot)
                lens(&canvas, &s);
        }
    }
}

static int s_show_hz;

void sb_render_set_hz(int visible)
{
    s_show_hz = visible;
}

void sb_draw_hz(const sb_world_t *world, const sb_view_t *v, uint16_t *pixels,
                unsigned stride, const sb_viewport_t *vp)
{
    if (!s_show_hz)
        return;
    const float tan_x = v->tan_half * v->aspect;
    const float sx = 2.0f * tan_x / vp->w, sy = 2.0f * v->tan_half / vp->h;
    for (unsigned i = 0; i < world->count; ++i) {
        const sb_body_t *star = &world->bodies[i];
        float inner, outer;
        if (!sb_habitable_zone(star, &inner, &outer))
            continue;
        const float height = star->pos.z - v->eye.z;
        if (fabsf(height) < .001f)
            continue;
        const float ix = v->eye.x - star->pos.x, iy = v->eye.y - star->pos.y;
        const float low = inner * inner, high = outer * outer;
        const float inv_width = 1.0f / (high - low);
        const float dz_dx = sx * v->right[2];
        const float qx_dx = sx * (ix * v->right[2] + height * v->right[0]);
        const float qy_dx = sx * (iy * v->right[2] + height * v->right[1]);
        const float outer_curve = qx_dx * qx_dx + qy_dx * qy_dx - high * dz_dx * dz_dx;
        const float x_start = .5f * sx - tan_x;
        for (unsigned y = 0; y < vp->h; ++y) {
            const float dy = v->tan_half - ((float)y + .5f) * sy;
            const float ray_x = v->fwd[0] + dy * v->up[0] + x_start * v->right[0];
            const float ray_y = v->fwd[1] + dy * v->up[1] + x_start * v->right[1];
            float dz = v->fwd[2] + dy * v->up[2] + x_start * v->right[2];
            float qx = ix * dz + height * ray_x, qy = iy * dz + height * ray_y;
            unsigned first = 0, end = vp->w;
            if (outer_curve > 1e-8f) {
                const float b = qx * qx_dx + qy * qy_dx - high * dz * dz_dx;
                const float c = qx * qx + qy * qy - high * dz * dz;
                const float disc = b * b - outer_curve * c;
                if (disc <= 0.0f)
                    continue;
                const float root = sqrtf(disc);
                const float left = (-b - root) / outer_curve;
                const float right = (-b + root) / outer_curve;
                if (right < 0.0f || left >= vp->w)
                    continue;
                first = (unsigned)fmaxf(0.0f, floorf(left));
                end = (unsigned)fminf((float)vp->w, ceilf(right) + 1.0f);
                dz += first * dz_dx;
                qx += first * qx_dx;
                qy += first * qy_dx;
            }
            uint16_t *row = pixels + (size_t)(vp->y + (int)y) * stride + vp->x;
            for (unsigned x = first; x < end; ++x, dz += dz_dx, qx += qx_dx, qy += qy_dx) {
                const float denom = dz * dz, r = qx * qx + qy * qy;
                if (height * dz <= 0.0f || denom < 1e-8f || r < low * denom || r > high * denom)
                    continue;
                const float t = (r / denom - low) * inv_width;
                const float feather = sb_clamp01(4.0f * fminf(t, 1.0f - t));
                const float opacity = feather * feather * (3.0f - 2.0f * feather);
                row[x] = sb_blend565(row[x], sb_pack565(4u, 54u, 14u),
                                     (unsigned)(6.0f * opacity + .5f));
            }
        }
    }
}
