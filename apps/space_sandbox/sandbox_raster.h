#ifndef SANDBOX_RASTER_H
#define SANDBOX_RASTER_H

#include <math.h>
#include <stddef.h>
#include <stdint.h>

#include "sandbox_render.h"

#if defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128
#include <riscv_aie.h>
#define SB_HAVE_AIE 1
typedef aie_vuint16_t sb_rgb8_t __attribute__((aligned(16), may_alias));
#else
#define SB_HAVE_AIE 0
#endif

typedef struct {
    const uint8_t *outline;
    float cosine, sine, inv_thickness, aa, heat, white;
    uint16_t face[8], center[8], ember;
} sb_shard_view_t;

#define SB_SHARD_REACH 1.10f

typedef struct {
    const sb_view_t *view;
    const sb_surface_grid_t *surface;
    const uint32_t *surface_atlas;
    const uint16_t *lava_palette;
    sb_vec3_t light, halfway, impact, surface_eye, surface_sun;
    sb_climate_t climate;
    unsigned dry_alpha, char_alpha;
    uint16_t core_emission;
    float spin_cos, spin_sin;
    float ambient, heat, eye_ratio, entry_heat;
    unsigned smoke_opacity;
    float tide_xx, tide_xy, tide_yy, tide_reach; /* screen-plane inverse stretch */
    unsigned type, spectrum;
    int direct, world_map, fragment, rupturing;
} sb_material_t;

sb_material_t sb_material(const sb_world_t *world, unsigned index, const sb_view_t *view);
void sb_prepare_shard(sb_shard_view_t *out, const sb_body_t *body, const sb_material_t *m,
                      float radius_px);
void sb_prepare_surface_atlas(sb_material_t *m, const sb_texture_t *tex, float spin);
uint16_t sb_surface_shade(const sb_material_t *m, sb_vec3_t n, unsigned u, unsigned v,
                           uint16_t texel, uint16_t color, unsigned *alpha);
void sb_stage_high_texture(const sb_world_t *world);
const sb_texture_t *sb_body_texture(const sb_body_t *body, float radius_px, int prefer_high);
unsigned sb_night_sample(unsigned u, unsigned v);
uint16_t sb_climate_albedo(const sb_material_t *m, sb_vec3_t n, uint16_t texel);
uint16_t sb_lava_emission(const sb_material_t *m, sb_vec3_t n, uint16_t color);
uint16_t sb_lava_emission_uv(const sb_material_t *m, unsigned u, unsigned v, uint16_t color);
void sb_lava_palette(float lava, uint16_t color[256]);
void sb_draw_hz(const sb_world_t *world, const sb_view_t *v, uint16_t *pixels,
                unsigned stride, const sb_viewport_t *vp);

static inline float sb_surface_spin(const sb_body_t *body, float seconds, int world_map)
{
    if (world_map)
        return sb_body_spin(body);
    const float turns = seconds * (0.05f / (body->radius + 0.35f));
    return turns - floorf(turns);
}

static inline sb_vec3_t sb_world_normal(const sb_view_t *v, sb_vec3_t n)
{
    return (sb_vec3_t){
        n.x * v->right[0] + n.y * v->up[0] + n.z * v->fwd[0],
        n.x * v->right[1] + n.y * v->up[1] + n.z * v->fwd[1],
        n.x * v->right[2] + n.y * v->up[2] + n.z * v->fwd[2]
    };
}

static inline void sb_material_uv(const sb_material_t *m, sb_vec3_t normal,
                                  float spin, unsigned *u, unsigned *v)
{
    const sb_vec3_t n = m->world_map ? sb_world_normal(m->view, normal) : normal;
    float longitude, latitude;
    sb_texture_uv_from_normal(NULL, n.x, n.y, n.z, &longitude, &latitude);
    *u = (uint16_t)(unsigned)((longitude + spin) * 65536.0f);
    *v = (unsigned)(latitude * 65535.0f + .5f);
}

static inline uint16_t sb_texel_uv(const sb_texture_t *tex, unsigned u, unsigned v)
{
    const size_t x = (u * tex->width) >> 16;
    const size_t y = (v * (tex->height - 1u) + 32768u) >> 16;
    return tex->pixels[y * tex->width + x];
}

static inline unsigned sb_channel(unsigned value, unsigned max)
{
    return value < max ? value : max;
}

static inline uint16_t sb_pack565(unsigned r, unsigned g, unsigned b)
{
    return (uint16_t)((sb_channel(r, 31u) << 11) |
                      (sb_channel(g, 63u) << 5) | sb_channel(b, 31u));
}

static inline uint16_t sb_add565(uint16_t color, uint16_t add)
{
    return sb_pack565((color >> 11) + (add >> 11),
                      ((color >> 5) & 63u) + ((add >> 5) & 63u),
                      (color & 31u) + (add & 31u));
}

static inline uint16_t sb_star_color(uint16_t color, unsigned spectrum)
{
    if (spectrum == SB_SPECTRUM_DEFAULT)
        return sb_add565(color, 0x18c2u);
    const unsigned luma = (4u * (color >> 11) + 3u * ((color >> 5) & 63u) +
                            2u * (color & 31u) + 4u) >> 3;
    const unsigned light = sb_channel(luma + 7u + (luma >> 3), 63u);
    if (spectrum == SB_SPECTRUM_BLUE)
        return sb_pack565((light * 26u) >> 6, light, (light * 39u) >> 6);
    if (spectrum == SB_SPECTRUM_GOLD)
        return sb_pack565((light * 40u) >> 6, (light * 56u) >> 6, (light * 18u) >> 6);
    return sb_pack565((light * 43u) >> 6, (light * 33u) >> 6, (light * 11u) >> 6);
}

static inline uint16_t sb_impact_debris_albedo(uint16_t tint, unsigned fragment)
{
    if (fragment == SB_FRAGMENT_HOT_GAS)
        return sb_pack565(24u, 23u, 5u);
    /* Tiny fragments use untextured hot rock instead of the generic blue
     * mass tint. The usual surface lighting and residual heat still apply. */
    return fragment == SB_FRAGMENT_IMPACT_CHIP ? sb_pack565(16u, 26u, 8u) : tint;
}

static inline float sb_dot3(sb_vec3_t a, sb_vec3_t b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

static inline float sb_clamp01(float n)
{
    return n < 0.0f ? 0.0f : (n > 1.0f ? 1.0f : n);
}

static inline sb_vec3_t sb_render_center(const sb_body_t *body)
{
    return (sb_vec3_t){body->pos.x + body->shatter.mantle_offset.x,
                      body->pos.y + body->shatter.mantle_offset.y,
                      body->pos.z + body->shatter.mantle_offset.z};
}

static inline float sb_surface_diffuse(const sb_material_t *m, sb_vec3_t n)
{
    if (m->type == SB_TYPE_STAR)
        return 0.77f + 0.23f * fabsf(n.z);
    const float nl = sb_clamp01(sb_dot3(m->light, n));
    return (m->ambient + (1.0f - m->ambient) * nl) * (0.85f + 0.15f * fabsf(n.z));
}

static inline int sb_ocean_texel(uint16_t texel)
{
    const unsigned r = texel >> 11, g = (texel >> 5) & 63u, b = texel & 31u;
    return b > r + 3u && b * 2u > g + 3u;
}

static inline uint16_t sb_night_glow(uint16_t color, unsigned u, unsigned v)
{
    const unsigned light = sb_night_sample(u, v);
    return light ? sb_add565(color, sb_pack565(light >> 3, light >> 3, light >> 6)) : color;
}

static inline uint16_t sb_hotspot(float heat, float alignment, uint16_t texel,
                                   uint16_t color)
{
    if (heat <= 0.015f || alignment <= .83f)
        return color;
    const float patch = sb_clamp01((alignment - 0.83f) * 6.0f);
    const float fissures = (float)((texel >> 5) & 7u) * (1.0f / 7.0f);
    const float h = patch * patch * heat * (0.77f + 0.23f * fissures);
    const float white = sb_clamp01((h - 0.45f) * 2.2f);
    return sb_add565(color, sb_pack565((unsigned)(h * 56.0f),
        (unsigned)(h * 20.0f + white * 54.0f), (unsigned)(white * 29.0f)));
}

/* Two packed products fit without inter-channel carries at Q5 precision. */
static inline uint16_t sb_blend565(uint16_t background, uint16_t foreground,
                                   unsigned alpha)
{
    alpha = sb_channel(alpha, 32u);
    const uint32_t a = (background | ((uint32_t)background << 16)) & 0x07e0f81fu;
    const uint32_t b = (foreground | ((uint32_t)foreground << 16)) & 0x07e0f81fu;
    /* A wrapped negative difference adds only bit 27 after the shift; the
     * channel mask drops that bit along with the packing gaps. */
    const uint32_t mix = (a + (((b - a) * alpha + 0x02008010u) >> 5)) & 0x07e0f81fu;
    return (uint16_t)(mix | (mix >> 16));
}

static inline uint16_t sb_surface_finish(const sb_material_t *m, sb_vec3_t n,
                                         uint16_t texel, uint16_t color)
{
    if (m->type == SB_TYPE_STAR)
        return sb_star_color(color, m->spectrum);
    if (m->type == SB_TYPE_EARTH) {
        const float e = sb_clamp01(1.0f - fabsf(n.z));
        const float nl = sb_clamp01(sb_dot3(m->light, n));
        const float rim = e * e * e * (0.15f + 0.85f * nl);
        float spec = 0.0f;
        /* Blue water remains distinct from land and white baked clouds. */
        if (sb_ocean_texel(texel)) {
            const float h = sb_clamp01(sb_dot3(n, m->halfway));
            const float lobe = h * h * h * h;
            spec = lobe * lobe * lobe * lobe * nl;
        }
        color = sb_add565(color, sb_pack565((unsigned)(rim * 4.0f + spec * 15.0f),
            (unsigned)(rim * 31.0f + spec * 31.0f),
            (unsigned)(rim * 31.0f + spec * 14.0f)));
    }
    if (m->fragment) {
        const float veins = sb_clamp01((float)((texel >> 5) & 63u) * .03125f - .59f);
        const float glow = m->heat * (.35f + .57f * veins);
        const float core = sb_clamp01((glow - .49f) * 1.8f);
        return sb_add565(color, sb_pack565((unsigned)(glow * 35.0f),
            (unsigned)(glow * 15.0f + core * 39.0f), (unsigned)(core * 15.0f)));
    }
    if (m->entry_heat > .02f)
        color = sb_blend565(color, 0xfff7u, (unsigned)(32.0f * m->entry_heat * (.72f + .28f * fabsf(n.z))));
    if (m->climate.lava > 0.0f)
        color = sb_lava_emission(m, n, color);
    return m->heat > 0.015f ? sb_hotspot(m->heat, sb_dot3(n, m->impact), texel, color) : color;
}

static inline uint16_t sb_baked_albedo(const sb_material_t *m, uint16_t texel)
{
    const unsigned green = (texel >> 5) & 63u;
    const uint16_t baked = sb_ocean_texel(texel)
        ? sb_pack565(8u + (green >> 3), 5u + (green >> 3), 3u + (green >> 4))
        : sb_pack565(12u + (green >> 3), 9u + (green >> 2), 3u + (green >> 4));
    texel = m->dry_alpha == 32u ? baked : sb_blend565(texel, baked, m->dry_alpha);
    return m->char_alpha ? sb_blend565(texel, 0x30c3u, m->char_alpha) : texel;
}

/* Approximate atan2 in one octant, then fold it around the 64-entry outline.
 * Linear interpolation makes coverage continuous at sector and turn seams. */
static inline unsigned sb_shard_sample(const sb_shard_view_t *s, float x, float y,
                                        uint16_t *color)
{
    const float u = x * s->cosine + y * s->sine;
    const float v = (y * s->cosine - x * s->sine) * s->inv_thickness;
    const float rr = u * u + v * v;
    if (rr > 1.40f)
        return 0;
    const float ax = fabsf(u), ay = fabsf(v);
    const float ratio = ax >= ay ? ay / (ax + 1e-9f) : ax / ay;
    const float angle = ratio * (10.65f - 2.65f * ratio);
    float phase = ax >= ay ? angle : 16.0f - angle;
    if (u < 0.0f)
        phase = 32.0f - phase;
    if (v < 0.0f)
        phase = 64.0f - phase;
    const unsigned cell = (unsigned)phase;
    const float fraction = phase - (float)cell;
    const unsigned i = cell & 63u;
    const float radius = (s->outline[i] +
        fraction * ((float)s->outline[(i + 1u) & 63u] - s->outline[i])) * (1.0f / 128.0f);
    const float limit = radius * radius;
    const float a = .5f + (limit - rr) * s->aa;
    if (a <= 0.0f)
        return 0;
    const unsigned face = i >> 3;
    const float facet = .21f + .15f * (float)((face * 5u) & 3u);
    const float edge = limit * facet - rr + .12f * u - .14f * v;
    uint16_t rock = edge > .0f ? s->center[face] : s->face[face];
    /* Coarse mineral inclusions stay fixed to the rock as it turns. */
    const unsigned grain_x = (unsigned)((u + 2.0f) * 26.0f);
    const unsigned grain_y = (unsigned)((v + 2.0f) * 23.0f);
    if (((grain_x * 13u ^ grain_y * 21u) & 15u) < 3u)
        rock = sb_add565(rock, 0x1061u);
    if (s->heat > .03f) {
        const float band = (float)(i & 7u) + fraction;
        const float split = fabsf(band - 1.5f - .95f * v + .62f * u);
        const float seam = rr > limit * .84f && ((face + i) & 3u) < 2u ? .64f :
            edge < .024f && edge > -.027f ? .98f : split < .61f && rr > .16f ? .77f : .035f;
        rock = sb_blend565(rock, s->ember, (unsigned)(32.0f * s->heat * seam));
    }
    if (s->white > .02f)
        rock = sb_blend565(rock, 0xfff8u, (unsigned)(32.0f * s->white * (1.0f - .51f * rr)));
    *color = rock;
    return a >= 1.0f ? 32u : (unsigned)(a * 32.0f);
}

/* Preserve a covered edge that falls below half a RGB565 unit. This also
 * keeps the quantized footprint independent of the material's albedo. */
/* Geometry and the base atlas keep their original sample pitch. Only the
 * slowly varying surface fields are prefiltered on this 2x UV lookup. */
enum { SB_RELIEF_W = 128, SB_RELIEF_H = 64 };

/* Use fine albedo variation to break up the middle of the scar transition. */
static inline unsigned sb_scar_texture_edge(unsigned opacity, uint16_t texel)
{
    const int edge = (int)(opacity < 16u ? opacity : 32u - opacity);
    const int grain = (int)(((texel >> 5) ^ (texel >> 1)) & 15u) - 7;
    return (unsigned)((int)opacity + ((edge * grain + 32) >> 6));
}

static inline uint16_t sb_surface_pixel(const sb_material_t *m, sb_vec3_t n, unsigned u, unsigned v,
                                        uint16_t texel, uint16_t color, unsigned *alpha)
{
    if (m->surface_atlas) {
        const unsigned x = u >> 9, east = (x + 1u) & (SB_RELIEF_W - 1u);
        const unsigned latitude = v * (SB_RELIEF_H - 1u);
        const unsigned fy = (latitude >> 11) & 31u, fx = (u >> 4) & 31u;
        const uint32_t *row = m->surface_atlas + (latitude >> 16) * SB_RELIEF_W;
        const uint32_t a = row[x], b = row[east], c = row[x + SB_RELIEF_W], d = row[east + SB_RELIEF_W];
        if (!(a | b | c | d))
            return color;
        const unsigned upper = (a >> 24) * (32u - fx) + (b >> 24) * fx;
        const unsigned lower = (c >> 24) * (32u - fx) + (d >> 24) * fx;
        const unsigned dent = (upper * (32u - fy) + lower * fy + 512u) >> 10;
        if (dent && m->eye_ratio < .98f && n.z > -.66f) {
            const float facing = sb_dot3(n, m->surface_eye) - m->eye_ratio;
            const float cover = sb_clamp01((facing - dent * (1.0f / 512.0f) + .034f) * 30.0f);
            *alpha = (unsigned)(*alpha * cover + .5f);
        }
        const uint16_t ab = sb_blend565((uint16_t)a, (uint16_t)b, fx);
        const uint16_t cd = sb_blend565((uint16_t)c, (uint16_t)d, fx);
        const unsigned coverage_ab = ((a >> 16) & 63u) * (32u - fx) + ((b >> 16) & 63u) * fx;
        const unsigned coverage_cd = ((c >> 16) & 63u) * (32u - fx) + ((d >> 16) & 63u) * fx;
        const unsigned opacity = (coverage_ab * (32u - fy) + coverage_cd * fy + 512u) >> 10;
        return sb_blend565(color, sb_blend565(ab, cd, fy), sb_scar_texture_edge(opacity, texel));
    }
    return m->surface && sb_surface_visible_cell(m->surface, u, v)
        ? sb_surface_shade(m, n, u, v, texel, color, alpha) : color;
}

static inline uint16_t sb_cover565(uint16_t bg, uint16_t fg, unsigned alpha)
{
    if (alpha == 32u) return fg;
    const uint16_t out = sb_blend565(bg, fg, alpha);
    if (out != bg || !alpha || bg == fg) return out;
    if ((bg & 63u * 32u) != (fg & 63u * 32u))
        return (uint16_t)(bg + ((bg & 63u * 32u) < (fg & 63u * 32u) ? 32 : -32));
    if ((bg & 31u) != (fg & 31u))
        return (uint16_t)(bg + ((bg & 31u) < (fg & 31u) ? 1 : -1));
    return (uint16_t)(bg + (bg < fg ? 2048 : -2048));
}

static inline void sb_fill565(uint16_t *row, size_t n, uint16_t color)
{
#if SB_HAVE_AIE
    while (n && ((uintptr_t)row & 15u)) {
        *row++ = color;
        --n;
    }
    const sb_rgb8_t fill = (sb_rgb8_t)_aie_mfcpuw((int32_t)((uint32_t)color * 0x10001u));
    while (n >= 8u) {
        *(sb_rgb8_t *)row = fill;
        row += 8;
        n -= 8u;
    }
#endif
    for (size_t x = 0; x < n; ++x)
        row[x] = color;
}

/* The production renderer runs on one thread. Both sphere kernels use
 * the same reduced-resolution buffer and upsampler. */
uint16_t *sb_sample_storage(void);
void sb_render_effects(const sb_world_t *world, const sb_view_t *v, uint16_t *pixels,
                        unsigned stride, const sb_viewport_t *vp, int cache_rings);

void sb_expand_samples(uint16_t *pixels, unsigned stride, const sb_viewport_t *vp,
                       const uint16_t *samples, unsigned tw, unsigned th,
                       unsigned scale, uint16_t sky);

static inline void sb_clear_view(uint16_t *pixels, unsigned stride,
                                 const sb_viewport_t *vp, uint16_t sky)
{
    for (unsigned y = 0; y < vp->h; ++y)
        sb_fill565(pixels + (size_t)(vp->y + (int)y) * stride + vp->x, vp->w, sky);
}

#endif
