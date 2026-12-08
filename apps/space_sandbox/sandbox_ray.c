/**
 * @file sandbox_ray.c
 * @brief 近景光追实现。
 *
 * 每像素一条射线，对场景里每个球做解析求交，取最近交点着色。天体数在近景
 * 里是个位数（其余被视锥剔除），所以这里的 O(像素 × 天体数) 比远景的
 * impostor 便宜——这正是设计文档 §5.3 的立论。
 *
 * 2026-12-07 补上的关键优化：**只对球体投影包围盒内的像素发射射线**。
 * 之前的版本对整个视口的每一格都跑一遍求交循环，而近景恰恰是"少数几个球
 * 占满画面、其余全是黑太空"的情形——大片黑色背景上每一格都在做无用功。
 * 按包围盒裁剪后，射线数从"视口尺寸"降到"所有球的投影面积之和"，这是
 * 近景光追从 1/6 分辨率提到 1/3 还能保住帧率的唯一原因。
 */
#include "sandbox_ray.h"
#include "sandbox_raster.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>

#include "sandbox_view.h"

static const sb_texture_t *s_texture;

void sb_ray_set_texture(const sb_texture_t *texture)
{
    s_texture = texture;
}

/* Per-body texture binding for the near path.
 *
 * The near path only ever has a handful of bodies, and the interesting one is the
 * subject of the close-up, so every body here gets the high-detail map of its own
 * class. That is what makes a 512x256 map worth carrying. */
static const sb_texture_t *s_class_tex[3];

void sb_ray_set_class_textures(const sb_texture_t *earth,
                               const sb_texture_t *mars,
                               const sb_texture_t *rock)
{
    s_class_tex[0] = earth;
    s_class_tex[1] = mars;
    s_class_tex[2] = rock;
}

/* Surface spin, in turns, for the near path's texture lookup. Set per frame from
 * simulated time; see sb_render_set_sim_seconds. */
static float s_sim_seconds;

void sb_ray_set_sim_seconds(float seconds)
{
    if (isfinite(seconds) && seconds >= 0.0f)
        s_sim_seconds = seconds;
}

/* Mass to a surface tint, matching the impostor path so the switch between them
 * does not change the palette. */
static void body_tint(float mass, unsigned *r, unsigned *g, unsigned *b)
{
    const float t = mass < 0.05f ? mass * 20.0f : 1.0f;
    *r = (unsigned)(10.0f + 14.0f * t);
    *g = (unsigned)(12.0f + 18.0f * t);
    *b = (unsigned)(13.0f + 20.0f * (1.0f - t * 0.5f));
}

/* Ray-sphere intersection. Returns the nearest positive t, or a negative value
 * when the ray misses.
 *
 * dir need not be unit length. The quadratic is
 *
 *     (d.d) t^2 + 2 (o.d) t + (o.o - r^2) = 0
 *
 * and dividing through by (d.d) would reintroduce the per-pixel divide, so both
 * coefficients keep the direction's scale and the roots are formed directly.
 * The hit point is origin + t*dir either way.
 */
typedef struct {
    float cx, cy, cz;
    float warped_cx, warped_cy;
    float inv_radius, c, min_depth;
    float inverse_root_scale, root_scale, coverage_scale;
    float spin;
    unsigned r, g, b;
    const sb_texture_t *tex;
    const sb_shard_view_t *shard;
    float shard_x, shard_y, shard_scale;
    int selected;
    sb_material_t material;
} ray_sphere_t;

static inline float intersect_sphere(const ray_sphere_t *s, float x, float y,
                                      float a, float inv_a, unsigned *alpha)
{
    if (s->material.tide_reach > 1.0f) {
        const sb_material_t *m = &s->material;
        const float dx = m->tide_xx * x + m->tide_xy * y;
        y = m->tide_xy * x + m->tide_yy * y;
        x = dx;
        a = 1.0f + x * x + y * y;
        inv_a = 1.0f / a;
    }
    const float b = s->warped_cx * x + s->warped_cy * y + s->cz;
    const float disc = b * b - a * s->c;
    const float coverage = 0.5f + disc * s->coverage_scale;
    if (coverage <= 0.0f || (s->c > 0.0f && b <= 0.0f))
        return -1.0f;
    *alpha = s->c <= 0.0f || coverage >= 1.0f ? 32u : (unsigned)(coverage * 32.0f);
    const float root = sb_sqrt_unit(disc * s->inverse_root_scale) * s->root_scale;
    return (b + (s->c > 0.0f ? -root : root)) * inv_a;
}

static uint16_t shade(const ray_sphere_t *s, sb_vec3_t n, unsigned *alpha)
{
    const sb_material_t *m = &s->material;
    if (m->type == SB_TYPE_BLACKHOLE)
        return 0;
    const float k = sb_surface_diffuse(m, n);
    unsigned u = 0, v = 0;
    const int cities = s->tex && m->direct && m->climate.habitable && m->heat < .22f &&
        sb_dot3(m->light, n) < .08f;
    if (m->surface || cities)
        sb_material_uv(m, n, s->spin, &u, &v);
    uint16_t texel;
    if (s->tex) {
        if (m->surface || cities) {
            texel = sb_texel_uv(s->tex, u, v);
        } else {
            const sb_vec3_t uv = m->world_map ? sb_world_normal(m->view, n) : n;
            texel = sb_texture_surface(s->tex, uv.x, uv.y, uv.z, s->spin);
        }
    } else {
        texel = sb_impact_debris_albedo(sb_pack565(s->r, s->g, s->b), m->fragment);
    }
    if (m->climate.freeze > 0.0f || m->climate.dry > 0.0f)
        texel = sb_climate_albedo(m, n, texel);
    const uint16_t lit = sb_pack565((unsigned)((texel >> 11) * k + 0.5f),
        (unsigned)(((texel >> 5) & 63u) * k + 0.5f), (unsigned)((texel & 31u) * k + 0.5f));
    uint16_t color = sb_surface_finish(m, n, texel, lit);
    if (cities && !sb_ocean_texel(texel))
        color = sb_night_glow(color, u, v);
    return sb_surface_pixel(m, n, u, v, texel, color, alpha);
}

/* One body's screen-space bounding box, clipped to the viewport.
 *
 * Returns 0 when the body cannot contribute any pixel. This is the whole reason
 * the near path is affordable at 1/3 resolution: without it every frame traced
 * the full viewport, and a close-up of a planet filling a third of the screen
 * spent two thirds of its rays on empty sky. */
static int body_bounds(const sb_view_t *v, sb_vec3_t pos, float radius,
                       const sb_viewport_t *vp, int *x0, int *y0, int *x1,
                       int *y1)
{
    float vx = 0.0f, vy = 0.0f, vz = 0.0f;
    sb_view_local(v, pos, &vx, &vy, &vz);
    const float radius2 = radius * radius;
    if (vx * vx + vy * vy + vz * vz < radius2)
        return 1;
    if (!sb_view_sphere_visible(v, vx, vy, vz, radius))
        return 0;
    const float d = vz * vz - radius2;
    if (!(d > 1e-6f))
        return 1; /* the sphere may intersect the near plane */
    const float fx = 0.5f * (float)vp->w / (v->tan_half * v->aspect);
    const float fy = 0.5f * (float)vp->h / v->tan_half;
    const float rx = fx * radius * sqrtf(vx * vx + d) / d;
    const float ry = fy * radius * sqrtf(vy * vy + d) / d;
    /* The exact perspective silhouette is displaced from the projected center. */
    const float sx = 0.5f * (float)vp->w + fx * vx * vz / d;
    const float sy = 0.5f * (float)vp->h - fy * vy * vz / d;
    const float left = fmaxf(0.0f, sx - rx - 1.0f), top = fmaxf(0.0f, sy - ry - 1.0f);
    const float right = fminf((float)vp->w, sx + rx + 1.0f);
    const float bottom = fminf((float)vp->h, sy + ry + 1.0f);
    if (left >= right || top >= bottom)
        return 0;
    const int bx0 = (int)left, by0 = (int)top;
    const int bx1 = (int)ceilf(right), by1 = (int)ceilf(bottom);
    *x0 = bx0; *y0 = by0; *x1 = bx1; *y1 = by1;
    return 2;
}

/* Keep one reusable view of the largest sphere. Rotating or following the
 * camera changes its world-space position, but a centered sphere keeps the
 * same ray directions, UVs and fallback-light factors. Reuse those values
 * while looking at it and sample the spinning texture anew each frame.
 * Secondary spheres are depth tested against it only where their boxes touch. */
/* All eight halfword lanes in a field can be loaded directly by AIE.
 * The allocation is also aligned when the SDK heap gives out 8-byte blocks. */
typedef struct {
    uint16_t longitude[8], latitude[8], light[8];
    int16_t nx[8], ny[8], nz[8], rim[8], depth[8];
} ray_tile_t;

typedef struct { unsigned first, solid, end; } ray_span_t;

typedef struct {
    void *storage;
    ray_tile_t *tiles;
    size_t capacity;
    unsigned row_tiles;
    ray_span_t span[512];  /* Covers the full half-resolution panel. */
    unsigned w, h, scale, tex_h;
    int x0, x1, y0, y1;
    unsigned type;
    int world_map;
    float cx, cy, cz, tan_x, tan_y;
    float forward[3], up[3];
} ray_cache_t;

static ray_cache_t s_large_sphere;

static inline unsigned ray_alpha(const ray_tile_t *row, unsigned x)
{
    return row[x / 8u].light[x & 7u] & 63u;
}

static int cache_sphere(const ray_sphere_t *s, unsigned width, unsigned height,
                        unsigned scale, float tan_x, float tan_y,
                        int *left, int *top, int *right, int *bottom)
{
    const int x0 = *left, y0 = *top, x1 = *right, y1 = *bottom;
    ray_cache_t *cache = &s_large_sphere;
    const float cx = s->cx * s->inv_radius;
    const float cy = s->cy * s->inv_radius;
    const float cz = s->cz * s->inv_radius;
    const float tolerance = 0.00003f;
    /* Rebuild once the projected center or limb moves by roughly half a
     * sample. Subpixel camera follow can otherwise rebuild the atlas every frame. */
    const sb_material_t *m = &s->material;
    const float tolerance_px = (m->rupturing || m->surface) ? 4.0f : .91f;
    const float subpixel = tolerance_px * tan_y * fmaxf(1.0f, fabsf(cz)) / (float)height;
    const int margin = (m->rupturing || m->surface) ? 8 : 0;
    if (cache->w == width && cache->h == height && cache->scale == scale &&
        cache->tex_h == s->tex->height && cache->type == m->type &&
        abs(cache->x0 - x0) <= margin && abs(cache->x1 - x1) <= margin &&
        abs(cache->y0 - y0) <= margin && abs(cache->y1 - y1) <= margin &&
        cache->world_map == m->world_map &&
        (!m->world_map || (fabsf(cache->forward[0] - m->view->fwd[0]) < tolerance &&
                          fabsf(cache->forward[1] - m->view->fwd[1]) < tolerance &&
                          fabsf(cache->forward[2] - m->view->fwd[2]) < tolerance &&
                          fabsf(cache->up[0] - m->view->up[0]) < tolerance &&
                          fabsf(cache->up[1] - m->view->up[1]) < tolerance &&
                          fabsf(cache->up[2] - m->view->up[2]) < tolerance)) &&
        cache->tan_x == tan_x && cache->tan_y == tan_y &&
        fabsf(cache->cx - cx) < subpixel && fabsf(cache->cy - cy) < subpixel &&
        fabsf(cache->cz - cz) < subpixel) {
        *left = cache->x0; *right = cache->x1;
        *top = cache->y0; *bottom = cache->y1;
        return 1;
    }

    const unsigned box_width = (unsigned)(x1 - x0);
    const unsigned row_tiles = (box_width + 7u) / 8u;
    const size_t count = (size_t)row_tiles * (unsigned)(y1 - y0);
    if ((size_t)(y1 - y0) > sizeof(cache->span) / sizeof(cache->span[0]))
        return 0;
    if (cache->capacity < count) {
        const size_t capacity = (count + 511u) & ~(size_t)511u;
        void *next = realloc(cache->storage, capacity * sizeof(ray_tile_t) + 15u);
        if (!next)
            return 0;
        cache->storage = next;
        cache->tiles = (ray_tile_t *)(((uintptr_t)next + 15u) & ~(uintptr_t)15u);
        cache->capacity = capacity;
    }
    cache->row_tiles = row_tiles;
    cache->w = width;
    cache->h = height;
    cache->x0 = x0; cache->x1 = x1;
    cache->y0 = y0; cache->y1 = y1;
    cache->scale = scale;
    cache->tex_h = s->tex->height;
    cache->type = m->type;
    cache->world_map = m->world_map;
    for (unsigned i = 0; i < 3u; ++i) {
        cache->forward[i] = m->view->fwd[i];
        cache->up[i] = m->view->up[i];
    }
    cache->cx = cx;
    cache->cy = cy;
    cache->cz = cz;
    cache->tan_x = tan_x;
    cache->tan_y = tan_y;
    const float dx = 2.0f * tan_x / (float)width;
    const float dy = 2.0f * tan_y / (float)height;
    const sb_material_t fallback = {.ambient = m->type == SB_TYPE_EARTH ? .18f : SB_LIGHT_AMBIENT,
        .type = m->type, .light = {SB_LIGHT_X, SB_LIGHT_Y, SB_LIGHT_Z}};
    const float start = ((float)x0 + 0.5f) * dx - tan_x;
    for (int py = y0; py < y1; ++py) {
        const float y = tan_y - ((float)py + 0.5f) * dy;
        const float y2 = 1.0f + y * y;
        ray_tile_t *row = cache->tiles + (size_t)(py - y0) * row_tiles;
        float x = start;
        for (unsigned px = 0; px < box_width; ++px, x += dx) {
            ray_tile_t *tile = &row[px / 8u];
            const unsigned lane = px & 7u;
            const float a = y2 + x * x;
            unsigned alpha = 0;
            const float t = intersect_sphere(s, x, y, a, 1.0f / a, &alpha);
            tile->light[lane] = 0;
            if (!alpha || !(t > 0.0f))
                continue;
            const float nx = (x * t - s->cx) * s->inv_radius;
            const float ny = (y * t - s->cy) * s->inv_radius;
            const float nz = (t - s->cz) * s->inv_radius;
            const sb_vec3_t normal = {nx, ny, nz};
            const sb_vec3_t uv = m->world_map ? sb_world_normal(m->view, normal) : normal;
            float u, v;
            sb_texture_uv_from_normal(s->tex, uv.x, uv.y, uv.z, &u, &v);
            const float e = sb_clamp01(1.0f - fabsf(nz));
            tile->rim[lane] = (uint8_t)(128.0f * e * e * e + 0.5f);
            const unsigned q7 = (unsigned)(sb_surface_diffuse(&fallback, normal) * 128.0f + 0.5f);
            tile->longitude[lane] = (uint16_t)(unsigned)(u * 65536.0f);
            tile->latitude[lane] = (uint16_t)(v * 65535.0f + 0.5f);
            tile->light[lane] = (uint16_t)(alpha | (q7 << 6));
            tile->nx[lane] = (int8_t)(127.0f * (2.0f * sb_clamp01(0.5f + 0.5f * nx) - 1.0f));
            tile->ny[lane] = (int8_t)(127.0f * (2.0f * sb_clamp01(0.5f + 0.5f * ny) - 1.0f));
            tile->nz[lane] = (int8_t)(127.0f * (2.0f * sb_clamp01(0.5f + 0.5f * nz) - 1.0f));
            tile->depth[lane] = (int16_t)(32767.0f *
                (2.0f * sb_clamp01(.5f + .5f * nz) - 1.0f));
        }
        unsigned first = 0u, end = box_width;
        while (first < end && !ray_alpha(row, first))
            ++first;
        while (end > first && !ray_alpha(row, end - 1u))
            --end;
        unsigned solid = end;
        while (solid > first && ray_alpha(row, solid - 1u) != 32u)
            --solid;
        cache->span[py - y0] = (ray_span_t){first, solid, end};
    }
    return 1;
}


typedef struct {
    int lx, ly, lz, hx, hy, hz, ambient;
    int direct, earth, star, heated, cities;
} ray_light_t;

static inline __attribute__((always_inline)) uint16_t cached_texel(
    const sb_texture_t *tex, unsigned u, unsigned v)
{
    const unsigned tx = u * tex->width;
    const unsigned col = tx >> 16;
    const unsigned next = col + 1u == tex->width ? 0u : col + 1u;
    const unsigned vy = v * (tex->height - 1u);
    const uint16_t *top = tex->pixels + (size_t)(vy >> 16) * tex->width;
    const unsigned ax = (tx >> 11) & 31u;
    if (tex->height == 1u)
        return sb_blend565(top[col], top[next], ax);
    const uint16_t *bottom = top + tex->width;
    const unsigned ay = (vy >> 11) & 31u;
    /* A continuous three-tap filter. The two triangles agree on the
     * diagonal, and both interpolate the original texels at their corners. */
    const int lower = ax + ay > 32u;
    const unsigned a = lower ? bottom[next] : top[col];
    const unsigned b = lower ? bottom[col] : top[next];
    const unsigned c = lower ? top[next] : bottom[col];
    const unsigned x = lower ? 32u - ax : ax;
    const unsigned y = lower ? 32u - ay : ay;
    const uint32_t mask = 0x07e0f81fu;
    const uint32_t p = (a | (a << 16)) & mask;
    const uint32_t q = (b | (b << 16)) & mask;
    const uint32_t r = (c | (c << 16)) & mask;
    const uint32_t mixed = (p + (((q - p) * x + (r - p) * y + 0x02008010u) >> 5)) & mask;
    return (uint16_t)(mixed | (mixed >> 16));
}

static inline uint16_t sample_atlas(const sb_texture_t *tex, unsigned u, unsigned v)
{
    /* The staged 512-wide atlas is sampled at half panel resolution and
     * the final reconstruction filters the projected samples bilinearly. */
    if (tex->width != 512u || tex->height != 256u)
        return cached_texel(tex, u, v);
    const unsigned y = (v * 255u + 32768u) >> 16;
    const unsigned x = ((u + 64u) >> 7) & 511u;
    return tex->pixels[y * 512u + x];
}

static inline sb_vec3_t tile_normal(const ray_tile_t *t, unsigned lane)
{
    const float unit = 1.0f / 127.0f;
    return (sb_vec3_t){t->nx[lane] * unit, t->ny[lane] * unit, t->nz[lane] * unit};
}

static inline __attribute__((always_inline)) uint16_t finish_cached(const ray_tile_t *tile, unsigned lane,
                                     const sb_material_t *m, const ray_light_t *l,
                                     unsigned u, int lambert,
                                     uint16_t texel, uint16_t color)
{
    if (l->earth && m->dry_alpha < 32u) {
        const int ocean = sb_ocean_texel(texel);
        if (l->cities && lambert < 10 && !ocean) {
            color = sb_night_glow(color, u, tile->latitude[lane]);
        } else if (l->direct && lambert > 3 && ocean) {
            const int half = tile->nx[lane] * l->hx + tile->ny[lane] * l->hy + tile->nz[lane] * l->hz;
            if (half > 13600) {
                const float h = sb_clamp01((float)half * (1.0f / (127 * 127)));
                const float h2 = h * h, h4 = h2 * h2, h8 = h4 * h4;
                const float shoulder = sb_clamp01((float)(half - 13600) * (1.0f / 700.0f));
                const float spec = shoulder * h8 * h8 * (float)lambert / 128.0f;
                color = sb_add565(color, sb_pack565((unsigned)(spec * 15.0f),
                    (unsigned)(spec * 31.0f), (unsigned)(spec * 14.0f)));
            }
        }
    } else if (l->star) {
        color = sb_star_color(color, m->spectrum);
    }
    if (m->entry_heat > .02f)
        color = sb_blend565(color, 0xfff7u, (unsigned)(32.0f * m->entry_heat));
    if (m->climate.lava > 0.0f)
        color = sb_lava_emission_uv(m, u, tile->latitude[lane], color);
    if (m->fragment && l->heated)
        return sb_surface_finish(m, (sb_vec3_t){0}, texel, color);
    if (l->heated) {
        const float dot = (tile->nx[lane] * m->impact.x + tile->ny[lane] * m->impact.y +
                           tile->nz[lane] * m->impact.z) / 127.0f;
        color = sb_hotspot(m->heat, dot, texel, color);
    }
    return color;
}

static inline uint16_t shade_cached(const ray_sphere_t *sphere, const ray_tile_t *tile,
                                    unsigned lane, const ray_light_t *l, unsigned spin,
                                    unsigned *alpha)
{
    const int nx = tile->nx[lane], ny = tile->ny[lane], nz = tile->nz[lane];
    const unsigned u = (uint16_t)(tile->longitude[lane] + spin);
    const sb_material_t *m = &sphere->material;
    uint16_t texel = sample_atlas(sphere->tex, u, tile->latitude[lane]);
    if (m->climate.freeze > 0.0f || m->climate.dry > 0.0f)
        texel = sb_climate_albedo(m, tile_normal(tile, lane), texel);
    int lambert = (nx * l->lx + ny * l->ly + nz * l->lz + 64) >> 7;
    lambert = lambert < 0 ? 0 : (lambert > 128 ? 128 : lambert);
    const unsigned facing = 109u + ((19u * (unsigned)abs(nz) + 64u) >> 7);
    const unsigned diffuse = l->direct
        ? ((l->ambient + (((128 - l->ambient) * lambert + 64) >> 7)) * facing + 64) >> 7
        : tile->light[lane] >> 6;
    const unsigned rim = l->earth
        ? (tile->rim[lane] * (19u + ((109u * lambert + 64u) >> 7)) + 64u) >> 7 : 0u;
    const unsigned r = ((texel >> 11) * diffuse + 64u) >> 7;
    const unsigned g = (((texel >> 5) & 63u) * diffuse + 64u) >> 7;
    const unsigned b = ((texel & 31u) * diffuse + 64u) >> 7;
    const uint16_t color = sb_pack565(r + ((rim * 4u) >> 7),
                                      g + ((rim * 31u) >> 7), b + ((rim * 31u) >> 7));
    const uint16_t shaded = finish_cached(tile, lane, m, l, u, lambert, texel, color);
    const unsigned v = tile->latitude[lane];
    return m->surface ? sb_surface_pixel(m, tile_normal(tile, lane), u, v, texel, shaded, alpha) : shaded;
}

#if SB_HAVE_AIE
typedef union {
    aie_vint16_t v;
    aie_vuint16_t uv;
    int16_t s[8];
    uint16_t u[8];
} ray_lanes_t;

static inline aie_vint16_t round7(aie_vint16_t value)
{
    return (aie_vint16_t)_aie_srlih((aie_vuint16_t)_aie_addh(value, _aie_lih(64)), 7);
}

static inline aie_vint16_t ray_channel8(aie_vuint16_t samples, aie_vint16_t diffuse,
                                       aie_vint16_t add, int max)
{
    return _aie_minsh(_aie_mfcpuh((int16_t)max), _aie_addh(
        round7(_aie_mulh((aie_vint16_t)_aie_andh(samples,
            (aie_vuint16_t)_aie_mfcpuh((int16_t)max)), diffuse)), add));
}

static inline void shade_cached8(const ray_sphere_t *sphere, const ray_tile_t *tile,
                                  const ray_light_t *l, unsigned spin, uint16_t *row)
{
    ray_lanes_t texel, u, rim, diffuse, daylight, rgb;
    u.v = _aie_addh((aie_vint16_t)*(const sb_rgb8_t *)tile->longitude,
                    _aie_mfcpuh((int16_t)spin));
    const sb_texture_t *tex = sphere->tex;
    if (tex->width == 512u && tex->height == 256u) {
        const aie_vuint16_t tex_x = _aie_srlih((aie_vuint16_t)_aie_addh(u.v, _aie_lih(64)), 7);
        const ray_lanes_t column = {.uv = tex_x};
        for (unsigned i = 0; i < 8u; ++i) {
            const unsigned offset = ((tile->latitude[i] * 255u + 32768u) >> 16) * 512u;
            texel.u[i] = tex->pixels[offset + column.u[i]];
        }
    } else {
        for (unsigned i = 0; i < 8u; ++i)
            texel.u[i] = cached_texel(tex, u.u[i], tile->latitude[i]);
    }
    const sb_material_t *m = &sphere->material;
    if (m->dry_alpha) {
        for (unsigned i = 0; i < 8u; ++i)
            texel.u[i] = sb_baked_albedo(m, texel.u[i]);
    } else if (m->climate.freeze > 0.0f) {
        for (unsigned i = 0; i < 8u; ++i)
            texel.u[i] = sb_climate_albedo(m, tile_normal(tile, i), texel.u[i]);
    }
    const aie_vint16_t nx = (aie_vint16_t)*(const sb_rgb8_t *)tile->nx;
    const aie_vint16_t ny = (aie_vint16_t)*(const sb_rgb8_t *)tile->ny;
    const aie_vint16_t nz = (aie_vint16_t)*(const sb_rgb8_t *)tile->nz;
    const aie_vint16_t dot = _aie_addh(_aie_addh(_aie_mulh(nx, _aie_mfcpuh((int16_t)l->lx)),
          _aie_mulh(ny, _aie_mfcpuh((int16_t)l->ly))), _aie_mulh(nz, _aie_mfcpuh((int16_t)l->lz)));
    daylight.v = _aie_minsh(_aie_lih(128), _aie_maxsh(_aie_lih(0),
        _aie_sraih(_aie_addh(dot, _aie_lih(64)), 7)));
    if (l->direct) {
        const aie_vint16_t face = _aie_addh(_aie_lih(109), round7(_aie_mulh(_aie_absh(nz), _aie_lih(19))));
        const aie_vint16_t lit = _aie_addh(_aie_mfcpuh((int16_t)l->ambient),
            round7(_aie_mulh(daylight.v, _aie_mfcpuh((int16_t)(128 - l->ambient)))));
        diffuse.v = round7(_aie_mulh(face, lit));
    } else {
        diffuse.uv = _aie_srlih(*(const sb_rgb8_t *)tile->light, 6);
    }
    aie_vint16_t red_rim = _aie_lih(0), blue_rim = _aie_lih(0);
    if (l->earth) {
        rim.v = round7(_aie_mulh((aie_vint16_t)*(const sb_rgb8_t *)tile->rim, _aie_addh(_aie_lih(19),
            round7(_aie_mulh(_aie_lih(109), daylight.v)))));
        red_rim = (aie_vint16_t)_aie_srlih(rim.uv, 5);
        blue_rim = (aie_vint16_t)_aie_srlih((aie_vuint16_t)_aie_mulh(rim.v, _aie_lih(31)), 7);
    }
    const aie_vint16_t r = ray_channel8(_aie_srlih(texel.uv, 11), diffuse.v, red_rim, 31);
    const aie_vint16_t g = ray_channel8(_aie_srlih(texel.uv, 5), diffuse.v, blue_rim, 63);
    const aie_vint16_t b = ray_channel8(texel.uv, diffuse.v, blue_rim, 31);
    rgb.uv = _aie_orh((aie_vuint16_t)b, _aie_orh(
        (aie_vuint16_t)_aie_sllih(r, 11), (aie_vuint16_t)_aie_sllih(g, 5)));
    if (m->surface) {
        for (unsigned i = 0; i < 8u; ++i) {
            const unsigned v = tile->latitude[i];
            const uint16_t color = finish_cached(tile, i, m, l, u.u[i], daylight.s[i], texel.u[i], rgb.u[i]);
            unsigned alpha = 32u;
            const uint16_t marked = sb_surface_pixel(m, tile_normal(tile, i), u.u[i], v, texel.u[i], color, &alpha);
            row[i] = alpha == 32u ? marked : sb_cover565(row[i], marked, alpha);
        }
    } else if (l->earth || l->star || l->heated || m->core_emission) {
        for (unsigned i = 0; i < 8u; ++i)
            rgb.u[i] = finish_cached(tile, i, m, l, u.u[i], daylight.s[i], texel.u[i], rgb.u[i]);
        *(sb_rgb8_t *)row = rgb.uv;
    } else {
        *(sb_rgb8_t *)row = rgb.uv;
    }
}
#endif

static void draw_cached_sphere(const ray_sphere_t *s, uint16_t *target,
                               unsigned pitch, const sb_viewport_t *vp,
                               int x0, int y0, int y1)
{
    const unsigned spin = (unsigned)(s->spin * 65536.0f);
    const sb_material_t *m = &s->material;
    const ray_light_t light = {
        .lx = (int)(127.0f * m->light.x), .ly = (int)(127.0f * m->light.y),
        .lz = (int)(127.0f * m->light.z), .hx = (int)(127.0f * m->halfway.x),
        .hy = (int)(127.0f * m->halfway.y), .hz = (int)(127.0f * m->halfway.z),
        .ambient = (int)(128.0f * m->ambient + 0.5f),
        .direct = m->direct && m->type != SB_TYPE_STAR, .earth = m->type == SB_TYPE_EARTH,
        .star = m->type == SB_TYPE_STAR, .heated = m->heat > .015f || m->entry_heat > .02f,
        .cities = m->direct && m->world_map && m->climate.habitable && m->heat < .22f,
    };
    for (int y = y0; y < y1; ++y) {
        const ray_tile_t *sample = s_large_sphere.tiles + (size_t)(y - y0) * s_large_sphere.row_tiles;
        uint16_t *row = target + (size_t)(vp->y + y) * pitch + vp->x + x0;
        const ray_span_t span = s_large_sphere.span[y - y0];
        unsigned x = span.first;
        const unsigned end = span.end;
#if SB_HAVE_AIE
        if (!((uintptr_t)row & 15u)) {
            while (x < end && ((x & 7) || ray_alpha(sample, (unsigned)x) != 32u)) {
                unsigned alpha = ray_alpha(sample, (unsigned)x);
                if (alpha) {
                    const uint16_t color = shade_cached(s, &sample[x / 8], (unsigned)x & 7u, &light, spin, &alpha);
                    row[x] = sb_cover565(row[x], color, alpha);
                }
                ++x;
            }
            for (; x + 8u <= span.solid; x += 8u)
                shade_cached8(s, &sample[x / 8], &light, spin, row + x);
        }
#endif
        for (; x < end; ++x) {
            unsigned alpha = ray_alpha(sample, (unsigned)x);
            if (alpha) {
                const uint16_t color = shade_cached(s, &sample[x / 8], (unsigned)x & 7u, &light, spin, &alpha);
                row[x] = sb_cover565(row[x], color, alpha);
            }
        }
    }
}

void sb_ray_render_scaled_view(const sb_world_t *world, const sb_camera_t *cam,
                               uint16_t *pixels, unsigned stride,
                               const sb_viewport_t *vp, uint16_t sky,
                               unsigned scale)
{
    if (!pixels || !vp || vp->w == 0u || vp->h == 0u)
        return;
    if (scale == 0u)
        scale = 1u;

    if (!world || !cam || world->count == 0u) {
        sb_clear_view(pixels, stride, vp, sky);
        return;
    }

    sb_view_t v;
    sb_view_build(cam, &v);
    if (!(v.tan_half > 0.0f)) {
        sb_clear_view(pixels, stride, vp, sky);
        return;
    }

    unsigned tw = (vp->w - 1u) / scale + 1u;
    unsigned th = (vp->h - 1u) / scale + 1u;
    if (scale > 1u && (size_t)tw * th > SB_RENDER_SCRATCH) {
        scale = 1u;
        tw = vp->w;
        th = vp->h;
    }
    uint16_t *scratch = sb_sample_storage();
    const sb_viewport_t sample_view = scale == 1u ? *vp : (sb_viewport_t){.w = tw, .h = th};
    uint16_t *target = scale == 1u ? pixels : scratch;
    const unsigned pitch = scale == 1u ? stride : tw;
    sb_clear_view(target, pitch, &sample_view, sky);
    sb_draw_hz(world, &v, target, pitch, &sample_view);
    sb_texture_init();
    sb_stage_high_texture(world);

    ray_sphere_t spheres[SANDBOX_MAX_BODIES];
    static sb_shard_view_t shards[SANDBOX_MAX_BODIES];
    int bx0[SANDBOX_MAX_BODIES], by0[SANDBOX_MAX_BODIES];
    int bx1[SANDBOX_MAX_BODIES], by1[SANDBOX_MAX_BODIES];
    unsigned n = 0;
    const float max_ray_length = sqrtf(1.0f + v.tan_half * v.tan_half *
                                      (1.0f + v.aspect * v.aspect));
    for (unsigned i = 0; i < world->count && n < SANDBOX_MAX_BODIES; ++i) {
        const sb_body_t *b = &world->bodies[i];
        const sb_vec3_t center = sb_render_center(b);
        const float radius = sb_body_render_radius(b);
        if (!(radius > 0.0f))
            continue;
        const sb_material_t material = sb_material(world, i, &v);
        const int jagged = sb_body_is_shard(b) && b->shatter.duration == 0.0f;
        const float bounds = jagged ? 1.184f : fmaxf(1.0f, material.tide_reach);
        const int ok = body_bounds(&v, center, radius * bounds,
                                    &sample_view, &bx0[n], &by0[n], &bx1[n], &by1[n]);
        if (!ok)
            continue;
        if (ok == 1) {
            bx0[n] = 0; by0[n] = 0; bx1[n] = (int)tw; by1[n] = (int)th;
        }
        ray_sphere_t *s = &spheres[n++];
        sb_view_local(&v, center, &s->cx, &s->cy, &s->cz);
        s->inv_radius = 1.0f / radius;
        s->min_depth = s->cz - radius;
        s->selected = b->kind == SB_BODY_SELECTED;
        s->material = material;
        s->shard = NULL;
        if (jagged && s->cz > 1e-4f) {
            const float distance = sqrtf(fmaxf(s->cz * s->cz - radius * radius, .04f * radius * radius));
            const float rpx = radius * (0.5f * th / v.tan_half) / distance;
            s->shard_x = s->cx / s->cz;
            s->shard_y = s->cy / s->cz;
            s->shard_scale = distance * s->inv_radius;
            sb_prepare_shard(&shards[n - 1u], b, &material, rpx);
            /* Tight screen-aligned bounds of the rolled ellipse used by
             * sb_shard_sample, including its antialiasing fringe. */
            const sb_shard_view_t *shape = &shards[n - 1u];
            const float thickness = 1.0f / shape->inv_thickness;
            const float sq = shape->sine * shape->sine;
            const float limit = sqrtf(fminf(1.40f, 1.164f + .5f / fmaxf(shape->aa, .001f)));
            const float shortfall = (1.0f - thickness * thickness);
            const float fx = .5f * tw / (v.tan_half * v.aspect), fy = .5f * th / v.tan_half;
            const float sx = .5f * tw + fx * s->shard_x, sy = .5f * th - fy * s->shard_y;
            const float hx = fx * limit * sqrtf(1.0f - shortfall * sq) / s->shard_scale;
            const float hy = fy * limit * sqrtf(1.0f - shortfall * (1.0f - sq)) / s->shard_scale;
            const unsigned k = n - 1u;
            bx0[k] = (int)fmaxf(0.0f, floorf(sx - hx - .5f));
            bx1[k] = (int)fminf((float)tw, ceilf(sx + hx + .5f));
            by0[k] = (int)fmaxf(0.0f, floorf(sy - hy - .5f));
            by1[k] = (int)fminf((float)th, ceilf(sy + hy + .5f));
            if (bx0[k] >= bx1[k] || by0[k] >= by1[k]) {
                --n;
                continue;
            }
            s->shard = &shards[n - 1u];
            s->tex = NULL;
            continue;
        }
        s->warped_cx = s->cx;
        s->warped_cy = s->cy;
        float reach = max_ray_length;
        if (material.tide_reach > 1.0f) {
            s->warped_cx = material.tide_xx * s->cx + material.tide_xy * s->cy;
            s->warped_cy = material.tide_xy * s->cx + material.tide_yy * s->cy;
            reach *= material.tide_reach;
        }
        s->c = s->warped_cx * s->warped_cx + s->warped_cy * s->warped_cy +
               s->cz * s->cz - radius * radius;
        s->root_scale = radius * reach;
        s->inverse_root_scale = 1.0f / (s->root_scale * s->root_scale);
        const float rpx = s->c > 1e-6f
                        ? radius * (0.5f * th / v.tan_half) / sqrtf(s->c) : 1.0f;
        s->coverage_scale = 0.5f * (float)scale * rpx * s->inv_radius * s->inv_radius;
        if (rpx * scale < 8.0f) s->material.surface = NULL;
        s->spin = sb_surface_spin(b, s_sim_seconds, material.world_map);
        const unsigned cls = s->material.type == SB_TYPE_EARTH ? 0u :
                             (s->material.type == SB_TYPE_MARS ? 1u : 2u);
        s->tex = b->type == SB_TYPE_AUTO && s_class_tex[cls] ? s_class_tex[cls] : s_texture;
        if (b->fragment == SB_FRAGMENT_HOT_GAS) {
            s->tex = NULL;
        } else if (!s->tex) {
            /* The selected/large body can use the 512-wide map. Small moons
             * and rocks fit the staged 256-wide map at this sample pitch. */
            s->tex = sb_body_texture(b, rpx * scale, 0);
        }
        if (s->tex && (!s->tex->pixels || !s->tex->width || !s->tex->height))
            s->tex = NULL;
        body_tint(b->mass, &s->r, &s->g, &s->b);
        if (s->material.type == SB_TYPE_STAR) {
            s->r = 31u;
            s->g = 57u;
            s->b = 24u;
        }
    }

    unsigned primary = n;
    unsigned area = (unsigned)(((size_t)tw * th) / 19u);
    if (area < 4096u)
        area = 4096u;
    if ((size_t)tw * th <= SB_RENDER_SCRATCH) {
        for (unsigned k = 0; k < n; ++k) {
            const unsigned box = (unsigned)(bx1[k] - bx0[k]) * (unsigned)(by1[k] - by0[k]);
            const ray_sphere_t *sphere = &spheres[k];
            const sb_texture_t *tex = sphere->tex;
            const int centered = (fabsf(sphere->cx) + fabsf(sphere->cy)) * sphere->inv_radius < .42f;
            if (box > area && centered && sphere->material.tide_reach <= 1.0f && tex && tex->width <= 1024u && tex->height <= 1024u) {
                area = box;
                primary = k;
                if (sphere->selected)
                    break;
            }
        }
        if (primary < n) {
            bx0[primary] &= ~7;
            bx1[primary] = (bx1[primary] + 7) & ~7;
            by0[primary] &= ~7;
            by1[primary] = (by1[primary] + 7) & ~7;
            if ((unsigned)bx1[primary] > tw) bx1[primary] = (int)tw;
            if ((unsigned)by1[primary] > th) by1[primary] = (int)th;
        }
        if (primary < n && cache_sphere(&spheres[primary], tw, th, scale,
                                         v.tan_half * v.aspect, v.tan_half,
                                         &bx0[primary], &by0[primary], &bx1[primary], &by1[primary])) {
            sb_material_t *m = &spheres[primary].material;
            if (m->climate.lava > 0.0f) {
                static uint16_t palette[256];
                sb_lava_palette(m->climate.lava, palette);
                m->lava_palette = palette;
            }
            sb_prepare_surface_atlas(m, spheres[primary].tex, spheres[primary].spin);
            draw_cached_sphere(&spheres[primary], target, pitch, &sample_view,
                               bx0[primary], by0[primary], by1[primary]);
        } else {
            primary = n;
        }
    }

    /* Sort once by box start. Each row then walks consecutive intervals
     * with a fixed candidate list, skipping the sky between fragments. */
    unsigned order[SANDBOX_MAX_BODIES];
    unsigned sorted = 0;
    for (unsigned k = 0; k < n; ++k) {
        if (k == primary)
            continue;
        unsigned j = sorted++;
        while (j > 0 && bx0[order[j - 1u]] > bx0[k]) {
            order[j] = order[j - 1u];
            --j;
        }
        order[j] = k;
    }
    const ray_sphere_t *spher = primary < n ? &spheres[primary] : NULL;
    const float depth_unit = spher ? 1.0f / (32767.0f * spher->inv_radius) : 0.0f;
    const float tan_x = v.tan_half * v.aspect;
    const float step_y = 2.0f * v.tan_half / (float)th;
    const float step_x = 2.0f * tan_x / (float)tw;
    for (unsigned py = 0; py < th; ++py) {
        unsigned active[SANDBOX_MAX_BODIES], len = 0;
        for (unsigned j = 0; j < sorted; ++j) {
            const unsigned k = order[j];
            if ((int)py >= by0[k] && (int)py < by1[k])
                active[len++] = k;
        }
        if (!len)
            continue;
        const float y = v.tan_half - ((float)py + 0.5f) * step_y;
        const float y2 = 1.0f + y * y;
        uint16_t *row = target + (size_t)(sample_view.y + (int)py) * pitch + sample_view.x;
        const ray_tile_t *primary_row = NULL;
        if (spher && (int)py >= by0[primary] && (int)py < by1[primary]) {
            const unsigned box_y = py - (unsigned)by0[primary];
            primary_row = s_large_sphere.tiles + (size_t)box_y * s_large_sphere.row_tiles;
        }

        int left = bx0[active[0]];
        while (left < (int)tw) {
            int right = (int)tw;
            const ray_sphere_t *candidates[SANDBOX_MAX_BODIES];
            unsigned count = 0;
            int has_spheres = 0;
            for (unsigned j = 0; j < len; ++j) {
                const unsigned k = active[j];
                if (bx0[k] > left) {
                    if (right > bx0[k]) right = bx0[k];
                    break;
                }
                if (bx1[k] <= left)
                    continue;
                candidates[count++] = &spheres[k];
                has_spheres |= spheres[k].shard == NULL;
                if (right > bx1[k]) right = bx1[k];
            }
            if (!count) {
                left = right;
                continue;
            }
            float x = ((float)left + 0.5f) * step_x - tan_x;
            for (int px = left; px < right; ++px, x += step_x) {
                const float a = y2 + x * x;
                const float inv_a = has_spheres ? 1.0f / a : 0.0f;
                float best_t = 1e30f;
                const ray_sphere_t *best = NULL;
                unsigned best_alpha = 0;
                uint16_t best_color = 0;
                if (primary_row && px >= bx0[primary] && px < bx1[primary]) {
                    const unsigned k = (unsigned)(px - bx0[primary]);
                    const sb_surface_grid_t *surface = spher->material.surface;
                    if (ray_alpha(primary_row, k) && (!surface || surface->atmospheric || row[px] != sky))
                        best_t = spher->cz + primary_row[k / 8u].depth[k & 7u] * depth_unit;
                }
                for (unsigned j = 0; j < count; ++j) {
                    const ray_sphere_t *s = candidates[j];
                    if (s->min_depth > best_t)
                        continue;
                    if (s->shard) {
                        const float dx = (x - s->shard_x) * s->shard_scale;
                        const float dy = (y - s->shard_y) * s->shard_scale;
                        const float front = .79f - .60f * (dx * dx + dy * dy);
                        const float t = s->cz - front * (s->cz - s->min_depth);
                        if (t <= 0.0f || t >= best_t)
                            continue;
                        uint16_t color;
                        const unsigned alpha = sb_shard_sample(s->shard, dx, dy, &color);
                        if (alpha) {
                            best = s;
                            best_t = t;
                            best_color = color;
                            best_alpha = alpha;
                        }
                        continue;
                    }
                    unsigned alpha = 0;
                    const float t = intersect_sphere(s, x, y, a, inv_a, &alpha);
                    if (alpha && t > 0.0f && t < best_t) {
                        best_alpha = alpha;
                        best = s;
                        best_t = t;
                    }
                }
                if (best) {
                    if (best->shard) {
                        row[px] = sb_cover565(row[px], best_color, best_alpha);
                        continue;
                    }
                    float dx = x, dy = y;
                    const sb_material_t *m = &best->material;
                    if (m->tide_reach > 1.0f) {
                        dx = m->tide_xx * x + m->tide_xy * y;
                        dy = m->tide_xy * x + m->tide_yy * y;
                    }
                    const float nx = (dx * best_t - best->warped_cx) * best->inv_radius;
                    const float ny = (dy * best_t - best->warped_cy) * best->inv_radius;
                    const float nz = (best_t - best->cz) * best->inv_radius;
                    const uint16_t color = shade(best, (sb_vec3_t){nx, ny, nz}, &best_alpha);
                    row[px] = sb_cover565(row[px], color, best_alpha);
                }
            }
            left = right;
        }
    }
    sb_render_effects(world, &v, target, pitch, &sample_view, 1);
    if (scale > 1u)
        sb_expand_samples(pixels, stride, vp, scratch, tw, th, scale, sky);
}

void sb_ray_render_scaled(const sb_world_t *world, const sb_camera_t *cam,
                          uint16_t *pixels, unsigned w_px, unsigned h_px,
                          uint16_t sky, unsigned scale)
{
    const sb_viewport_t vp = {.x = 0, .y = 0, .w = w_px, .h = h_px};
    sb_ray_render_scaled_view(world, cam, pixels, w_px, &vp, sky, scale);
}

void sb_ray_render(const sb_world_t *world, const sb_camera_t *cam,
                   uint16_t *pixels, unsigned w_px, unsigned h_px, uint16_t sky)
{
    sb_ray_render_scaled(world, cam, pixels, w_px, h_px, sky, 1u);
}
